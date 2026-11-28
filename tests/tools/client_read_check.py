import argparse
import bz2
import collections
import functools
import hashlib
import os
import struct
import sys
import time
import zlib

sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")

try:
    from unicorn import UC_ARCH_X86, UC_MODE_32, Uc, UcError
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_ESP
except ImportError:
    sys.exit("the Python module unicorn is missing, install it with: py -m pip install unicorn")

M = 0xFFFFFFFF
F_IMPLODE, F_COMPRESS = 0x100, 0x200
F_ENCRYPTED, F_FIX_KEY = 0x10000, 0x20000
F_PATCH, F_SINGLE = 0x100000, 0x1000000
F_DELETE, F_EXISTS = 0x2000000, 0x80000000
LISTFILE, ATTRIBUTES, SIGNATURE = b"(listfile)", b"(attributes)", b"(signature)"
KEY_HASH_TABLE, KEY_BLOCK_TABLE = 0xC3AF3770, 0xEC83B3A3
MAX_REPORTED_FAILURES = 20


class Fail(Exception):
    pass


def build_crypt_table():
    table = [0] * 0x500
    seed = 0x00100001
    for first in range(0x100):
        at = first
        for _ in range(5):
            seed = (seed * 125 + 3) % 0x2AAAAB
            high = (seed & 0xFFFF) << 16
            seed = (seed * 125 + 3) % 0x2AAAAB
            table[at] = high | (seed & 0xFFFF)
            at += 0x100
    return table


CRYPT = build_crypt_table()


@functools.lru_cache(maxsize=None)
def hash_name(name, kind):
    s1, s2 = 0x7FED7FED, 0xEEEEEEEE
    base = kind << 8
    for ch in name.upper().replace(b"/", b"\\"):
        s1 = (CRYPT[base + ch] ^ (s1 + s2)) & M
        s2 = (ch + s1 + s2 + (s2 << 5) + 3) & M
    return s1


def decrypt(data, key):
    count = len(data) // 4
    values = struct.unpack("<%dI" % count, data[: count * 4])
    out = []
    s2 = 0xEEEEEEEE
    for value in values:
        s2 = (s2 + CRYPT[0x400 + (key & 0xFF)]) & M
        plain = value ^ ((key + s2) & M)
        key = ((((~key) & M) << 21 & M) + 0x11111111) & M | (key >> 11)
        s2 = (plain + s2 + (s2 << 5) + 3) & M
        out.append(plain)
    return struct.pack("<%dI" % count, *out) + data[count * 4 :]


def read_pe_bytes(path, address, size):
    with open(path, "rb") as f:
        image = f.read()
    if image[:2] != b"MZ":
        raise Fail("%s is not an executable" % path)
    nt = struct.unpack_from("<I", image, 0x3C)[0]
    sections, optional_size = struct.unpack_from("<HxxxxxxxxxxxxH", image, nt + 6)
    image_base = struct.unpack_from("<I", image, nt + 24 + 28)[0]
    first = nt + 24 + optional_size
    rva = address - image_base
    for i in range(sections):
        virtual_size, virtual_address, raw_size, raw_pointer = struct.unpack_from("<IIII", image, first + i * 40 + 8)
        if virtual_address <= rva and rva + size <= virtual_address + min(virtual_size, raw_size):
            at = raw_pointer + rva - virtual_address
            return image[at : at + size]
    raise Fail("%s has no section with the address 0x%X" % (path, address))


class ClientLzma:
    # LzmaMemDecode 0x463FD0 with its decoder, cdecl (in, in size, out, out size, &produced, alloc, free), low byte of EAX is the result.
    CODE_ADDRESS, CODE_SIZE, ENTRY = 0x463500, 2949, 0x463FD0
    CODE_SHA256 = "1af2d752d47ae803628232c1559dbe138f74819246808721748b26f015d84da2"
    STUB, STACK, PROBS, IN, OUT = 0x10000, 0x200000, 0x600000, 0x10000000, 0x90000000
    PROBS_SIZE = 0x800000

    def __init__(self, wow_exe):
        code = read_pe_bytes(wow_exe, self.CODE_ADDRESS, self.CODE_SIZE)
        if hashlib.sha256(code).hexdigest() != self.CODE_SHA256:
            raise Fail("%s is not build 12340: the code at 0x%X differs" % (wow_exe, self.CODE_ADDRESS))
        self.uc = Uc(UC_ARCH_X86, UC_MODE_32)
        page = self.CODE_ADDRESS & ~0xFFF
        self.uc.mem_map(page, (self.CODE_ADDRESS + self.CODE_SIZE - page + 0xFFF) & ~0xFFF)
        self.uc.mem_write(self.CODE_ADDRESS, code)
        self.uc.mem_map(self.STUB, 0x1000)
        self.alloc, self.free, self.done, self.produced = self.STUB, self.STUB + 0x10, self.STUB + 0x20, self.STUB + 0x100
        self.uc.mem_write(self.alloc, b"\xB8" + struct.pack("<I", self.PROBS) + b"\xC3")
        self.uc.mem_write(self.free, b"\xC3")
        self.uc.mem_write(self.done, b"\xC3")
        self.uc.mem_map(self.STACK, 0x100000)
        self.uc.mem_map(self.PROBS, self.PROBS_SIZE)
        self.capacity = {self.IN: 0, self.OUT: 0}

    def reserve(self, base, need):
        if need > self.capacity[base]:
            if self.capacity[base]:
                self.uc.mem_unmap(base, self.capacity[base])
            self.capacity[base] = (need + 0xFFFFF) & ~0xFFFFF
            self.uc.mem_map(base, self.capacity[base])

    def decode(self, body, want):
        try:
            self.reserve(self.IN, len(body))
            self.reserve(self.OUT, want)
            self.uc.mem_write(self.IN, bytes(body))
            self.uc.mem_write(self.produced, struct.pack("<I", want))
            esp = self.STACK + 0xFF000
            frame = struct.pack("<8I", self.done, self.IN, len(body), self.OUT, want, self.produced, self.alloc, self.free)
            self.uc.mem_write(esp, frame)
            self.uc.reg_write(UC_X86_REG_ESP, esp)
            self.uc.emu_start(self.ENTRY, self.done)
            if self.uc.reg_read(UC_X86_REG_EAX) & 0xFF == 0:
                raise Fail("the client's LZMA decoder refused the data")
            produced = struct.unpack("<I", self.uc.mem_read(self.produced, 4))[0]
            return bytes(self.uc.mem_read(self.OUT, produced))
        except UcError as e:
            raise Fail("the client's LZMA decoder failed under the emulator: %s" % e)


def explode_table(runs):
    lengths = []
    for run in runs:
        lengths += [run & 15] * ((run >> 4) + 1)
    table = [None] * (1 << 13)
    code = 0
    for length in range(1, 14):
        for symbol, symbol_length in enumerate(lengths):
            if symbol_length == length:
                stream = int(format(~code & ((1 << length) - 1), "0%db" % length)[::-1], 2)
                for high in range(1 << (13 - length)):
                    table[stream | high << length] = (symbol, length)
                code += 1
        code <<= 1
    return table


EXPLODE_LITERALS = explode_table([
    11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8, 9, 7, 6, 7, 8, 7, 6, 55, 8, 23, 24, 12, 11, 7, 9, 11, 12, 6, 7, 22, 5, 7, 24, 6, 11, 9, 6, 7, 22, 7, 11, 38, 7, 9, 8, 25, 11, 8, 11, 9, 12,
    8, 12, 5, 38, 5, 38, 5, 11, 7, 5, 6, 21, 6, 10, 53, 8, 7, 24, 10, 27, 44, 253, 253, 253, 252, 252, 252, 13, 12, 45, 12, 45, 12, 61, 12, 45, 44, 173,
])
EXPLODE_LENGTHS = explode_table([2, 35, 36, 53, 38, 23])
EXPLODE_DISTANCES = explode_table([2, 20, 53, 230, 247, 151, 248])
EXPLODE_LENGTH_BASE = (3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264)
EXPLODE_LENGTH_EXTRA = (0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8)
EXPLODE_END = 519


def explode(data, want):
    if len(data) < 2 or data[0] > 1 or not 4 <= data[1] <= 6:
        raise Fail("PKWARE header %r" % bytes(data[:2]))
    coded_literals, dictionary_bits = data[0], data[1]
    out = bytearray()
    pos, bits, have = 2, 0, 0
    while True:
        if have < 40:
            chunk = data[pos : pos + 8]
            bits |= int.from_bytes(chunk, "little") << have
            have += 8 * len(chunk)
            pos += 8
        if have <= 0:
            raise Fail("PKWARE stream without its end")
        if bits & 1:
            bits >>= 1
            symbol, used = EXPLODE_LENGTHS[bits & 0x1FFF]
            extra = EXPLODE_LENGTH_EXTRA[symbol]
            bits >>= used
            length = EXPLODE_LENGTH_BASE[symbol] + (bits & ((1 << extra) - 1))
            bits >>= extra
            have -= 1 + used + extra
            if length == EXPLODE_END:
                return bytes(out)
            low_bits = 2 if length == 2 else dictionary_bits
            symbol, used = EXPLODE_DISTANCES[bits & 0x1FFF]
            bits >>= used
            distance = (symbol << low_bits) + (bits & ((1 << low_bits) - 1)) + 1
            bits >>= low_bits
            have -= used + low_bits
            start = len(out) - distance
            if start < 0 or len(out) + length > want:
                raise Fail("PKWARE stream points outside its data")
            if distance >= length:
                out += out[start : start + length]
            else:
                out += (out[start:] * (length // distance + 1))[:length]
        else:
            if len(out) >= want:
                raise Fail("PKWARE stream is longer than its sector")
            if coded_literals:
                symbol, used = EXPLODE_LITERALS[(bits >> 1) & 0x1FFF]
                out.append(symbol)
                bits >>= 1 + used
                have -= 1 + used
            else:
                out.append((bits >> 1) & 0xFF)
                bits >>= 9
                have -= 9


# 0x42BE30: a run of literals is cut by the size left to write, not by the input, StormLib's flush writes 0xFF before the last few bytes
def unsparse(data, want):
    if len(data) < 5:
        raise Fail("sparse data is too short")
    left = int.from_bytes(data[:4], "big")
    if left > want:
        raise Fail("sparse size above its sector")
    out = bytearray()
    pos = 4
    while pos < len(data):
        head = data[pos]
        pos += 1
        if head & 0x80:
            count = min((head & 0x7F) + 1, left)
            out += data[pos : pos + count]
            pos += count
        else:
            count = min((head & 0x7F) + 3, left)
            out += bytes(count)
        left -= count
    return bytes(out)


def unzip(data):
    try:
        return zlib.decompress(data)
    except zlib.error as e:
        raise Fail("zlib: %s" % e)


def unbzip(data):
    try:
        return bz2.decompress(data)
    except (OSError, ValueError) as e:
        raise Fail("bzip2: %s" % e)


class ClientArchive:
    def __init__(self, path, lzma_decoder):
        self.lzma_decoder = lzma_decoder
        self.stats = collections.Counter()
        self.f = open(path, "rb", buffering=1 << 20)
        self.size = os.path.getsize(path)
        self.read_header()
        self.load_tables()
        self.block_crc = None
        self.attributes = "missing"
        self.lookup_table = self.build_lookup_table()
        self.load_attributes()

    # ReadHeader 0x45BFE0
    def read_header(self):
        pos = 0
        while True:
            self.f.seek(pos)
            head = self.f.read(44)
            if len(head) < 44 or pos + 44 >= self.size:
                raise Fail("no MPQ header the client would take")
            signature = head[:4]
            if signature == b"MPQ\x1b":
                offset = struct.unpack_from("<I", head, 8)[0]
                if offset == 0:
                    raise Fail("the user data header points at itself")
                pos += offset
                continue
            if signature == b"MPQ\x1a":
                header_size, _, version, shift, hash_pos, block_pos, hash_count, block_count = struct.unpack_from("<IIHHIIII", head, 4)
                hi_block_pos, hash_high, block_high = struct.unpack_from("<QHH", head, 32)
                if version == 0:
                    good = header_size == 32
                    hi_block_pos, hash_high, block_high = 0, 0, 0
                elif version == 1:
                    good = header_size == 44
                else:
                    good = header_size >= 44
                ends = max(hash_pos + (hash_high << 32) + 16 * hash_count, block_pos + (block_high << 32) + 16 * block_count, hi_block_pos + 2 * block_count)
                end = min(ends, self.size) + pos
                if good and hash_pos + (hash_high << 32) < end and block_pos + (block_high << 32) < end:
                    break
            pos += 512
        self.base, self.format, self.header_size, self.sector = pos, version + 1, header_size, 512 << shift
        self.hash_pos, self.block_pos, self.hash_count, self.block_count = hash_pos, block_pos, hash_count, block_count
        self.hi_block_pos, self.hash_high, self.block_high, self.end = hi_block_pos, hash_high, block_high, end

    def read_table(self, position, size):
        self.f.seek(self.base + position)
        data = self.f.read(size)
        if len(data) != size:
            raise Fail("a table goes past the end of the file")
        return data

    # LoadTables 0x45B8B0
    def load_tables(self):
        if self.hash_count == 0:
            raise Fail("format %d, the hash table is empty: the client reads no HET and BET" % self.format)
        if ((self.block_pos - self.hash_pos) & M) != 16 * self.hash_count:
            raise Fail("the block table does not follow the hash table, the client would take the hash table as compressed")
        if self.hash_count & (self.hash_count - 1):
            raise Fail("the size of the hash table is not a power of two")
        if self.hi_block_pos:
            block_bytes = ((self.hi_block_pos & M) - self.block_pos) & M
        else:
            block_bytes = (self.end - self.block_pos - self.base) & M
        if block_bytes != 16 * self.block_count:
            raise Fail("the client would take the block table as compressed: %d bytes for %d entries" % (block_bytes, self.block_count))
        table = decrypt(self.read_table(self.hash_pos + (self.hash_high << 32), 16 * self.hash_count), KEY_HASH_TABLE)
        self.hash = list(struct.iter_unpack("<IIHHI", table))
        table = decrypt(self.read_table(self.block_pos + (self.block_high << 32), 16 * self.block_count), KEY_BLOCK_TABLE)
        high = [0] * self.block_count
        if self.hi_block_pos:
            high = struct.unpack("<%dH" % self.block_count, self.read_table(self.hi_block_pos, 2 * self.block_count))
        self.block = []
        for i, (offset, packed, size, flags) in enumerate(struct.iter_unpack("<IIII", table)):
            self.block.append((self.base + offset + (high[i] << 32), packed, size, flags))
        self.stats["hi_block_table"] = 1 if self.hi_block_pos else 0
        self.stats["blocks_above_4gb"] = sum(1 for block in self.block if block[0] >> 32)

    # SearchHashTable 0x42C7E0, a3 = 1: the client asks for locale 0, platform 0 only
    def search(self, name):
        mask = self.hash_count - 1
        start = hash_name(name, 0) & mask
        a, b = hash_name(name, 1), hash_name(name, 2)
        i = start
        while True:
            hash_a, hash_b, locale, platform, block = self.hash[i]
            if block == 0xFFFFFFFF:
                return None
            if hash_a == a and hash_b == b and block != 0xFFFFFFFE and locale == 0 and platform == 0:
                if block >= self.block_count:
                    raise Fail("the hash table points past the block table")
                return block
            i = (i + 1) & mask
            if i == start:
                return None

    # 0x426A40: a last line without CR or LF is lost
    @staticmethod
    def split_lines(text):
        lines = []
        pos = 0
        while pos < len(text):
            stop = pos
            while stop < len(text) and text[stop] not in (13, 10):
                stop += 1
            if stop >= len(text):
                break
            lines.append(text[pos:stop])
            pos = stop + 1
            if pos < len(text) and text[pos] == 10:
                pos += 1
        return lines

    # 0x45B6A0, conditions of the lookup table 0x45B830: without it the plain hash table stays and finds files by name
    def build_lookup_table(self):
        self.names = None
        self.lookup_problem = None
        block = self.search(LISTFILE)
        if block is None:
            return "not built, no (listfile)"
        self.names = self.split_lines(self.read_entry(LISTFILE, block))
        if self.search(ATTRIBUTES) is None:
            return "not built, no (attributes)"
        seen = set()
        for name in self.names + [LISTFILE, ATTRIBUTES]:
            if self.search(name) is None:
                self.lookup_problem = "no entry for %s" % show(name)
                return "not built, %s" % self.lookup_problem
            key = name.upper().replace(b"/", b"\\")
            if key in seen:
                self.lookup_problem = "repeated line %s" % show(name)
                return "not built, %s" % self.lookup_problem
            seen.add(key)
        return "built"

    # 0x431B50
    def load_attributes(self):
        block = self.search(ATTRIBUTES)
        if block is None:
            return
        try:
            data = self.read_entry(ATTRIBUTES, block)
        except Fail as e:
            self.attributes = "unreadable, dropped: %s" % e
            return
        if len(data) < 8 or len(data) > (self.block_count << 9) + 8:
            self.attributes = "wrong size, dropped"
            return
        columns = struct.unpack_from("<I", data, 4)[0]
        need = 0
        rest = columns
        for bit, width in ((1, 4), (2, 8), (4, 16)):
            if columns & bit:
                need += width * self.block_count
                rest &= ~bit
        if len(data) - 8 < need or (rest == 0 and len(data) - 8 != need):
            self.attributes = "wrong size, dropped"
            return
        self.attributes = "columns 0x%X" % columns
        if columns & 1:
            self.block_crc = struct.unpack_from("<%dI" % self.block_count, data, 8)

    def invisible_entries(self, names):
        listed = {(hash_name(name, 1), hash_name(name, 2)) for name in names + [LISTFILE, ATTRIBUTES, SIGNATURE]}
        return sum(1 for a, b, locale, platform, block in self.hash if block < self.block_count and ((a, b) not in listed or locale or platform))

    # 0x426360
    def read_range(self, offset, packed, start, length, may_shorten):
        if start + length > packed:
            if start >= packed or not may_shorten:
                raise Fail("a read past the block: %d+%d > %d" % (start, length, packed))
            length = packed - start
        self.f.seek(offset + start)
        return self.f.read(length)

    # Decompress 0x4585F0: other masks, ADPCM and Huffman among them, are not read
    def decompress(self, raw, want):
        if want < len(raw) or not raw:
            raise Fail("the packed sector is larger than the file part")
        if len(raw) == want:
            self.stats["stored_sectors"] += 1
            return raw
        mask = raw[0]
        self.stats["mask_0x%02x" % mask] += 1
        body = raw[1:]
        if mask == 0x02:
            return unzip(body)
        if mask == 0x12:
            return self.lzma(body, want)
        if mask == 0x08:
            return explode(body, want)
        if mask == 0x10:
            return unbzip(body)
        if mask == 0x20:
            return unsparse(body, want)
        if mask == 0x22:
            return unsparse(unzip(body), want)
        if mask == 0x30:
            return unsparse(unbzip(body), want)
        raise Fail("the client does not read the compression mask 0x%02X" % mask)

    # 0x453C70, 0x463FD0
    def lzma(self, body, want):
        if len(body) < 14 or body[0] != 0:
            raise Fail("LZMA layout")
        out = self.lzma_decoder.decode(body, want)
        self.stats["lzma_by_client_code"] += 1
        self.stats["lzma_bytes_by_client_code"] += want
        return out

    # 0x4609B0
    def read_entry(self, name, block):
        offset, packed, size, flags = self.block[block]
        if not flags & F_EXISTS:
            raise Fail("the block does not exist")
        if flags & F_PATCH:
            raise Fail("an incremental patch file, not confirmed for the client")
        if not flags & 0xFFF00:
            if packed != size:
                raise Fail("a stored file with packed size %d, size %d" % (packed, size))
            return self.read_range(offset, packed, 0, size, False)
        if size == 0:
            return b""
        key = 0
        encrypted = bool(flags & 0xF0000)
        if encrypted:
            key = hash_name(name.replace(b"/", b"\\").rsplit(b"\\", 1)[-1], 3)
            if flags & F_FIX_KEY:
                key = ((key + (offset - self.base)) & M) ^ size
        if flags & F_SINGLE:
            return self.read_sectors(offset, packed, size, flags, key, encrypted, size, [0, packed], None)
        return self.read_sectored(offset, packed, size, flags, key, encrypted)

    # 0x459A00: the client expects a sector table, a stored encrypted file has none
    def read_sectored(self, offset, packed, size, flags, key, encrypted):
        count = (size + self.sector - 1) // self.sector
        table_bytes = 4 * (count + 1)
        raw = self.read_range(offset, packed, 0, table_bytes + 4, True)
        if len(raw) < table_bytes:
            raise Fail("a short sector table")
        raw = raw[: len(raw) & ~3]
        if encrypted:
            raw = decrypt(raw, (key - 1) & M)
        table = struct.unpack("<%dI" % (len(raw) // 4), raw)
        for i in range(1, count + 1):
            if not table[i - 1] < table[i] <= packed:
                raise Fail("the sector table does not grow at %d" % i)
        checksums = None
        if table[0] - table_bytes >= 4:
            sum_bytes = (table[count + 1] - table[count]) & M
            if sum_bytes:
                if sum_bytes > 4 * count:
                    raise Fail("the checksum block is too large")
                blob = self.read_range(offset, packed, table[count], sum_bytes, False)
                plain = self.decompress(blob, 4 * count)
                if len(plain) != 4 * count:
                    raise Fail("the size of the checksum block")
                checksums = struct.unpack("<%dI" % count, plain)
                self.stats["checksum_blocks"] += 1
        return self.read_sectors(offset, packed, size, flags, key, encrypted, self.sector, table, checksums)

    # 0x459B90, 0x42BAC0; 0x45D860 takes a sector of the full size as stored, 0x459B90 explodes the others of an imploded file
    def read_sectors(self, offset, packed, size, flags, key, encrypted, sector, table, checksums):
        count = (size + sector - 1) // sector
        last = size % sector or sector
        out = bytearray()
        for i in range(count):
            raw = self.read_range(offset, packed, table[i], table[i + 1] - table[i], False)
            want = last if i == count - 1 else sector
            if encrypted:
                raw = decrypt(raw, (key + i) & M)
            if checksums is not None and checksums[i] != 0:
                if (zlib.adler32(raw, 0) or 0xFFFFFFFF) != checksums[i]:
                    raise Fail("the sum of sector %d does not match" % i)
                self.stats["adler_checked"] += 1
            if flags & 0xFF00 == F_COMPRESS:
                data = self.decompress(raw, want)
            elif flags & 0xFF00 == F_IMPLODE:
                data = raw if len(raw) == want else explode(raw, want)
            elif flags & 0xFF00 == 0:
                data = raw
            else:
                raise Fail("the client reads no file with the flags 0x%X" % (flags & 0xFF00))
            if len(data) != want:
                raise Fail("sector %d gave %d bytes, needs %d" % (i, len(data), want))
            out += data
        return bytes(out)


def show(name):
    return name.decode("utf-8", "backslashreplace")


def read_names_file(path):
    with open(path, "rb") as f:
        text = f.read().removeprefix(b"\xef\xbb\xbf")
    return {line.strip().upper().replace(b"/", b"\\") for line in text.splitlines() if line.strip()}


class Totals:
    def __init__(self):
        self.read = self.failed = self.same = self.changed = self.differs = self.by_crc = self.unchecked = self.markers = self.only_in_source = 0
        self.failures = []

    def fail(self, name, reason):
        self.failed += 1
        self.failures.append("%s: %s" % (show(name), reason))

    def differ(self, name):
        self.differs += 1
        self.failures.append("%s: differs from the source" % show(name))

    def passed(self):
        return not (self.failed or self.differs or self.unchecked)


def check_file(archive, source, name, expected_change, totals):
    block = archive.search(name)
    if block is None:
        return totals.fail(name, "no entry the client can find")
    size, flags = archive.block[block][2], archive.block[block][3]
    if flags & F_DELETE:
        totals.markers += 1
        return
    data = archive.read_entry(name, block)
    totals.read += 1
    if len(data) != size:
        return totals.fail(name, "read %d bytes of %d" % (len(data), size))
    crc = archive.block_crc[block] if archive.block_crc is not None else 0
    if crc and zlib.crc32(data) != crc:
        return totals.fail(name, "CRC32 from (attributes) does not match")
    if crc:
        archive.stats["crc32_ok"] += 1
    source_block = source.search(name) if source is not None and name != LISTFILE else None
    if source_block is not None and not source.block[source_block][3] & F_DELETE:
        equal = data == source.read_entry(name, source_block)
        must_change = name.upper().replace(b"/", b"\\") in expected_change
        if equal and must_change:
            totals.fail(name, "expected to change, but equals the source")
        elif equal:
            totals.same += 1
        elif must_change:
            totals.changed += 1
        else:
            totals.differ(name)
    elif crc:
        totals.by_crc += 1
    elif size and name != LISTFILE:
        totals.unchecked += 1
        totals.failures.append("%s: no source to compare with and no CRC32" % show(name))


def source_files_missing_here(archive, source):
    missing = 0
    for name in source.names:
        block = source.search(name)
        if block is not None and not source.block[block][3] & F_DELETE and archive.search(name) is None:
            missing += 1
    return missing


def run(args):
    started = time.time()
    lzma_decoder = ClientLzma(os.path.join(args.client, "Wow.exe"))
    source = None
    if args.source != "-":
        try:
            source = ClientArchive(args.source, lzma_decoder)
        except Fail as e:
            print("%s: the source does not open: %s" % (os.path.basename(args.source), e))
            return 2
    try:
        archive = ClientArchive(args.archive, lzma_decoder)
    except Fail as e:
        print("%s: size %d, the client does not open it: %s" % (os.path.basename(args.archive), os.path.getsize(args.archive), e))
        return 1
    print("%s: size %d, format %d, header %d, sector %d, hash %d, blocks %d, lookup table: %s, (attributes): %s" % (
        os.path.basename(args.archive), archive.size, archive.format, archive.header_size, archive.sector, archive.hash_count, archive.block_count, archive.lookup_table, archive.attributes))

    if archive.format >= 3:
        print("  format %d: ReadHeader 0x45BFE0 takes any header of 44 bytes and more, the client goes on with the hash and block tables and ignores HET and BET" % archive.format)
    if archive.names is None and (source is None or source.names is None):
        print("  refused: no (listfile) and no source with names, the files cannot be named")
        return 2
    names = archive.names if archive.names is not None else source.names
    expected_change = read_names_file(args.changed) if args.changed else set()
    totals = Totals()
    for name in names + ([LISTFILE] if archive.names is not None else []):
        try:
            check_file(archive, source, name, expected_change, totals)
        except Fail as e:
            totals.fail(name, e)
    invisible = archive.invisible_entries(names)
    if source is not None and source.names is not None:
        totals.only_in_source = source_files_missing_here(archive, source)
    print("  read %d, failed %d, same as the source %d, changed %d, differs %d, by CRC32 only %d, unchecked %d, markers %d, invisible to the client %d, source files missing here %d, %.1f s" % (
        totals.read, totals.failed, totals.same, totals.changed, totals.differs, totals.by_crc, totals.unchecked, totals.markers, invisible, totals.only_in_source, time.time() - started))
    print("  %s" % dict(sorted(archive.stats.items())))
    for line in totals.failures[:MAX_REPORTED_FAILURES]:
        print("  " + line)
    if len(totals.failures) > MAX_REPORTED_FAILURES:
        print("  and %d more" % (len(totals.failures) - MAX_REPORTED_FAILURES))
    return 0 if totals.passed() and not invisible and archive.lookup_problem is None else 1


def main():
    parser = argparse.ArgumentParser(description="Reads an MPQ along the steps of Wow.exe 12340.")
    parser.add_argument("archive")
    parser.add_argument("source", help="the archive to compare with, or - for none")
    parser.add_argument("client", help="the client folder, LZMA goes through the code of its Wow.exe")
    parser.add_argument("--changed", help="a file with names, one per line, that have to differ from the source")
    args = parser.parse_args()
    try:
        return run(args)
    except (Fail, OSError, struct.error) as e:
        print("cannot run the check: %s" % e)
        return 2


sys.exit(main())
