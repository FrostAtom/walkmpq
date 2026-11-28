#include "StormGuards.h"

#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/Strings.h"

#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <memory>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

// Public symbols of the static library that StormLib.h leaves out.
void InitializeMpqCryptography();
void DecryptMpqBlock(void* pvDataBlock, DWORD dwLength, DWORD dwKey);
DWORD DecryptFileKey(const char* szFileName, ULONGLONG MpqPos, DWORD dwFileSize, DWORD dwFlags);
TMPQFile* CreateFileHandle(TMPQArchive* ha, TFileEntry* pFileEntry);
void FreeFileHandle(TMPQFile*& hf);
DWORD AllocatePatchInfo(TMPQFile* hf, bool bLoadFromFile);
DWORD AllocateSectorBuffer(TMPQFile* hf);
DWORD AllocateSectorOffsets(TMPQFile* hf, bool bLoadFromFile);
ULONGLONG CalculateRawSectorOffset(TMPQFile* hf, DWORD dwSectorOffset);
int WINAPI SCompDecompressX(TMPQArchive* ha, void* pvOutBuffer, int* pcbOutBuffer, void* pvInBuffer, int cbInBuffer);
void* LoadMpqTable(TMPQArchive* ha, ULONGLONG ByteOffset, LPBYTE pbTableHash, DWORD dwCompressedSize, DWORD dwTableSize, DWORD dwKey, DWORD* PtrRealTableSize);
TMPQBlock* LoadBlockTable(TMPQArchive* ha, bool bDontFixEntries);
TMPQBetTable* LoadBetTable(TMPQArchive* ha);
void FreeBetTable(TMPQBetTable* pBetTable);
DWORD BuildFileTable(TMPQArchive* ha);

namespace mpq
{
    namespace
    {
        // PartStream_LoadBitmap divides by a block size of zero. It also keeps the block count in 32 bits, so a larger stream indexes past the map it loaded.
        void RequireSoundPartMap(const fs::path& path)
        {
            constexpr size_t kStreamSizeAt = 0x28;
            constexpr size_t kBlockSizeAt = 0x30;
            constexpr uint64_t kMapEntryBytes = 0x14;
            std::array<char, kBlockSizeAt + sizeof(uint32_t)> header{};
            if (!std::ifstream(path, std::ios::binary).read(header.data(), header.size()))
                return;
            uint64_t streamSize = 0;
            uint32_t blockSize = 0;
            std::memcpy(&streamSize, header.data() + kStreamSizeAt, sizeof(streamSize));
            std::memcpy(&blockSize, header.data() + kBlockSizeAt, sizeof(blockSize));
            std::error_code ec;
            const uint64_t fileSize = fs::file_size(path, ec);
            if (blockSize == 0 || streamSize / blockSize > fileSize / kMapEntryBytes)
                throw ArchiveError(Failure::DecodeFailed, fmt::format("{} has a broken block map", PathToUtf8(path)));
        }

        // Block4Stream_Open takes a tail shorter than its MD5 for a stream of nearly 2^64 bytes, and past 0x2000 blocks in one file Block4Stream_BlockRead indexes past its array of files.
        void RequireSoundBlock4Set(const fs::path& path)
        {
            constexpr uint64_t kBlockMd5Bytes = 0x20;
            constexpr uint64_t kBlockBytes = 0x4000 + kBlockMd5Bytes;
            constexpr uint64_t kFileBytes = 0x2000 * kBlockBytes;
            constexpr int kMaxFiles = 30;
            std::string base = PathToUtf8(path);
            if (base.ends_with(".0"))
                base.resize(base.size() - 2);
            for (int part = 0; part < kMaxFiles; ++part)
            {
                std::error_code ec;
                const uint64_t size = fs::file_size(PathFromUtf8(fmt::format("{}.{}", base, part)), ec);
                if (ec)
                    return;
                const uint64_t tail = size % kBlockBytes;
                if (size > kFileBytes || (tail != 0 && tail < kBlockMd5Bytes))
                    throw ArchiveError(Failure::DecodeFailed, fmt::format("{}.{} is not a file of whole blocks", base, part));
                if (size < kFileBytes)
                    return;
            }
        }

        [[noreturn]] void ThrowBrokenTable(std::string_view table)
        {
            throw ArchiveError(Failure::DecodeFailed, fmt::format("the archive has a broken {} table", table));
        }

        // LoadExtTable of SBaseFileTable.cpp. Empty means that StormLib goes without the table, which is safe. Past that it trusts what the table says.
        std::vector<uint8_t> LoadExtTableCopy(TFileStream* stream, uint64_t position, uint64_t size, DWORD signature, DWORD key, std::string_view name)
        {
            constexpr uint64_t kLargestTable = 1 << 28;
            if (position == 0 || size < sizeof(signature) || size >= BET_TABLE_MAX_SIZE)
                return {};
            std::vector<uint8_t> table((size_t)size);
            if (!FileStream_Read(stream, &position, table.data(), (DWORD)size))
                return {};
            if (std::memcmp(table.data(), &signature, sizeof(signature)) != 0)
                return {};
            // Decrypting what follows the header takes a size of less than the header for nearly 4 GB.
            if (size < sizeof(TMPQExtHeader))
                ThrowBrokenTable(name);
            TMPQExtHeader header;
            std::memcpy(&header, table.data(), sizeof(header));
            DecryptMpqBlock(table.data() + sizeof(header), (DWORD)(size - sizeof(header)), key);
            if (header.dwDataSize + sizeof(header) <= size)
                return table;
            if (header.dwDataSize > kLargestTable)
                ThrowBrokenTable(name);
            std::vector<uint8_t> unpacked(sizeof(header) + header.dwDataSize);
            std::memcpy(unpacked.data(), &header, sizeof(header));
            int unpackedBytes = (int)header.dwDataSize;
            if (!SCompDecompress2(unpacked.data() + sizeof(header), &unpackedBytes, table.data() + sizeof(header), (int)(size - sizeof(header))))
                return {};
            return unpacked;
        }

        uint32_t BitsAt(std::span<const uint8_t> bytes, uint64_t bit, uint32_t count)
        {
            uint32_t value = 0;
            for (uint32_t i = 0; i < count; ++i, ++bit)
                value |= (uint32_t)(bytes[(size_t)(bit / 8)] >> (bit % 8) & 1) << i;
            return value;
        }

        // TranslateHetTable and CreateHetTable compare a sum that overflows and then copy by a size of their own making. Zero entries in the table divide by zero. False: StormLib goes without the table.
        bool HetTableIsUsable(std::span<const uint8_t> table)
        {
            TMPQHetHeader het;
            if (table.size() < sizeof(het))
                return false;
            std::memcpy(&het, table.data(), sizeof(het));
            constexpr uint32_t kOwnBytes = sizeof(het) - sizeof(TMPQExtHeader);
            if (het.ExtHdr.dwDataSize < kOwnBytes || het.ExtHdr.dwDataSize < het.dwTableSize || kOwnBytes + het.dwTotalCount + het.dwIndexTableSize != het.dwTableSize)
                return false;
            const uint64_t room = table.size() - sizeof(het);
            const uint32_t totalCount = het.dwTotalCount ? het.dwTotalCount : het.dwEntryCount * 4 / 3;
            const uint32_t indexBits = totalCount * (uint32_t)std::bit_width(het.dwEntryCount);
            if ((het.dwEntryCount != 0 && totalCount == 0) || (uint64_t)totalCount + (indexBits + 7ull) / 8 > room)
                ThrowBrokenTable("HET");
            return true;
        }

        // TranslateBetTable checks the size of less than it copies, in numbers that overflow. BuildFileTable_HetBet goes on through as many entries as the BET table says into a file table of another size, and takes flags from it by any index.
        void RequireSoundBetTable(std::span<const uint8_t> table, uint64_t fileTableEntries)
        {
            TMPQBetHeader bet;
            if (table.size() < sizeof(bet))
                return;
            std::memcpy(&bet, table.data(), sizeof(bet));
            constexpr uint32_t kOwnBytes = sizeof(bet) - sizeof(TMPQExtHeader);
            if (bet.ExtHdr.dwDataSize < kOwnBytes || bet.ExtHdr.dwDataSize < bet.dwTableSize)
                return;
            const uint32_t entryBits = bet.dwEntryCount * bet.dwTableEntrySize;
            if (sizeof(bet) + bet.dwFlagCount * uint64_t(sizeof(DWORD)) + entryBits / 8 > bet.dwTableSize + uint64_t(sizeof(TMPQExtHeader)))
                return;
            const uint64_t flagBytes = bet.dwFlagCount * uint64_t(sizeof(DWORD));
            const uint64_t entryBytes = (entryBits + 7ull) / 8;
            const uint64_t hashBytes = ((uint32_t)(bet.dwEntryCount * bet.dwBitTotal_NameHash2) + 7ull) / 8;
            if (sizeof(bet) + flagBytes + entryBytes + hashBytes > table.size() || bet.dwEntryCount > fileTableEntries || bet.dwBitCount_FlagIndex > 32)
                ThrowBrokenTable("BET");
            if (bet.dwFlagCount == 0)
                return;
            const std::span<const uint8_t> entries = table.subspan((size_t)(sizeof(bet) + flagBytes), (size_t)entryBytes);
            for (uint32_t i = 0; i < bet.dwEntryCount; ++i)
            {
                const uint64_t bit = (uint64_t)((uint32_t)(i * bet.dwTableEntrySize) + bet.dwBitIndex_FlagIndex);
                if (bit + bet.dwBitCount_FlagIndex > entryBits)
                    return;
                if (BitsAt(entries, bit, bet.dwBitCount_FlagIndex) >= bet.dwFlagCount)
                    ThrowBrokenTable("BET");
            }
        }

        // HET and BET are the only tables StormLib reads with no bounds, and they are checked by what ConvertMpqHeaderToFormat4 makes of the header.
        void RequireSoundExtTablesAt(TFileStream* stream, uint64_t headerAt, const TMPQHeader& header)
        {
            InitializeMpqCryptography();
            uint64_t hetBytes = header.HetTableSize64;
            uint64_t betBytes = header.BetTableSize64;
            if (header.wFormatVersion == MPQ_FORMAT_VERSION_3)
            {
                if (header.dwHeaderSize < MPQ_HEADER_SIZE_V3)
                    return;
                uint64_t end = header.ArchiveSize64;
                const uint64_t hashAt = (uint64_t)header.wHashTablePosHi << 32 | header.dwHashTablePos;
                const uint64_t blockAt = (uint64_t)header.wBlockTablePosHi << 32 | header.dwBlockTablePos;
                for (const uint64_t position : { header.HiBlockTablePos64, blockAt, hashAt })
                    if (position)
                        end = position;
                betBytes = end - header.BetTablePos64;
                hetBytes = (header.BetTablePos64 ? header.BetTablePos64 : end) - header.HetTablePos64;
            }
            const uint64_t hetAt = header.HetTablePos64 ? headerAt + header.HetTablePos64 : 0;
            const std::vector<uint8_t> het = LoadExtTableCopy(stream, hetAt, hetBytes, HET_TABLE_SIGNATURE, MPQ_KEY_HASH_TABLE, "HET");
            if (het.empty() || !HetTableIsUsable(het))
                return;
            const uint64_t betAt = header.BetTablePos64 ? headerAt + header.BetTablePos64 : 0;
            const std::vector<uint8_t> bet = LoadExtTableCopy(stream, betAt, betBytes, BET_TABLE_SIGNATURE, MPQ_KEY_BLOCK_TABLE, "BET");
            const uint32_t hashEntries = header.dwHashTableSize & BLOCK_INDEX_MASK;
            if (!bet.empty())
                RequireSoundBetTable(bet, std::max<uint64_t>(header.dwBlockTableSize & BLOCK_INDEX_MASK, hashEntries ? hashEntries : HASH_TABLE_SIZE_MAX));
        }

        // The search of OpenArchiveFromStream up to the first header that it does not take for a fake.
        void RequireSoundExtTables(const fs::path& path, DWORD flags)
        {
            constexpr uint64_t kSearchStep = 0x200;
            constexpr uint64_t kSearchEnd = 0x08000000;
            if ((flags & MPQ_OPEN_FORCE_MPQ_V1) || MapKindOf(path))
                return;
            const std::unique_ptr<TFileStream, decltype(&FileStream_Close)> stream(FileStream_OpenFile(PathToUtf8(path).c_str(), (flags & STREAM_FLAGS_MASK) | STREAM_FLAG_READ_ONLY | STREAM_FLAG_USE_BITMAP), FileStream_Close);
            if (!stream)
                return;
            ULONGLONG streamSize = 0;
            FileStream_GetSize(stream.get(), &streamSize);
            const auto readHeader = [&](uint64_t at, TMPQHeader& header) {
                header = {};
                ULONGLONG position = at;
                return at < streamSize && FileStream_Read(stream.get(), &position, &header, (DWORD)std::min<uint64_t>(sizeof(header), streamSize - at));
            };
            for (uint64_t at = 0; at < std::min<uint64_t>(streamSize, kSearchEnd); at += kSearchStep)
            {
                TMPQHeader header;
                uint64_t headerAt = at;
                if (!readHeader(at, header))
                    return;
                if (header.dwID == ID_MPQ_USERDATA)
                {
                    TMPQUserData userData;
                    std::memcpy(&userData, &header, sizeof(userData));
                    if (userData.cbUserDataHeader <= userData.cbUserDataSize && userData.cbUserDataSize <= userData.dwHeaderOffs && at + userData.dwHeaderOffs + MPQ_HEADER_SIZE_V1 < streamSize)
                    {
                        headerAt = at + userData.dwHeaderOffs;
                        if (!readHeader(headerAt, header))
                            return;
                    }
                }
                if (header.dwID != ID_MPQ || header.dwHeaderSize < MPQ_HEADER_SIZE_V1)
                    continue;
                if (header.wFormatVersion == MPQ_FORMAT_VERSION_1 && (((headerAt + header.dwHashTablePos) & 0xFFFFFFFF) > streamSize || ((headerAt + header.dwBlockTablePos) & 0xFFFFFFFF) > streamSize))
                    continue;
                if (header.wFormatVersion == MPQ_FORMAT_VERSION_4 && (std::all_of(std::begin(header.MD5_MpqHeader), std::end(header.MD5_MpqHeader), [](uint8_t byte) { return byte == 0; }) || !VerifyDataBlockHash(&header, MPQ_HEADER_SIZE_V4 - MD5_DIGEST_SIZE, header.MD5_MpqHeader)))
                    continue;
                if (header.wFormatVersion == MPQ_FORMAT_VERSION_3 || header.wFormatVersion == MPQ_FORMAT_VERSION_4)
                    RequireSoundExtTablesAt(stream.get(), headerAt, header);
                return;
            }
        }

        // ADPCM gives back about as much as it was given, and the zeros StormLib adds to that are silence.
        bool ComesOutInexact(DWORD flags, std::span<const uint8_t> raw)
        {
            return (flags & MPQ_FILE_COMPRESS) && IsLossyMask(raw[0]);
        }

        // What ReadMpqSectors and ReadMpqFileSingleUnit keep of a block of raw bytes.
        int UnpackedBytes(TMPQArchive& archive, DWORD flags, std::span<uint8_t> raw, uint32_t room)
        {
            std::vector<uint8_t> out(room);
            int bytes = (int)room;
            const int unpacked = flags & MPQ_FILE_COMPRESS ? SCompDecompressX(&archive, out.data(), &bytes, raw.data(), (int)raw.size()) : SCompExplode(out.data(), &bytes, raw.data(), (int)raw.size());
            return unpacked ? bytes : 0;
        }

        bool IsPlainSectoredFile(const TFileEntry& entry)
        {
            constexpr DWORD kOtherLayouts = MPQ_FILE_SINGLE_UNIT | MPQ_FILE_ENCRYPTED | MPQ_FILE_PATCH_FILE | MPQ_FILE_DELETE_MARKER;
            return (entry.dwFlags & MPQ_FILE_EXISTS) && (entry.dwFlags & MPQ_FILE_COMPRESS_MASK) && !(entry.dwFlags & kOtherLayouts) && entry.dwFileSize > kMinSectorSize;
        }

        uint32_t SectorTableEntries(const TFileEntry& entry, uint32_t sectorSize)
        {
            const uint32_t sectors = (entry.dwFileSize - 1) / sectorSize + 1;
            return sectors + 1 + (entry.dwFlags & MPQ_FILE_SECTOR_CRC ? 1 : 0);
        }

        uint32_t FirstSectorTableWord(TMPQArchive& archive, const TFileEntry& entry)
        {
            uint32_t word = 0;
            ReadStream(archive, FileOffsetFromMpqOffset(&archive, entry.ByteOffset), std::span((uint8_t*)&word, sizeof(word)));
            return word;
        }

        // Protectors put extra words behind a sector table, and such a table does not add up here.
        bool FileIsInSectorsOf(TMPQArchive& archive, const TFileEntry& entry, uint32_t sectorSize)
        {
            const uint64_t at = FileOffsetFromMpqOffset(&archive, entry.ByteOffset);
            std::vector<uint32_t> table(SectorTableEntries(entry, sectorSize));
            if (!ReadStream(archive, at, std::span((uint8_t*)table.data(), table.size() * sizeof(uint32_t))))
                return false;
            if (table.front() != table.size() * sizeof(uint32_t) || table.back() != entry.dwCmpSize)
                return false;
            const uint32_t sectors = (entry.dwFileSize - 1) / sectorSize + 1;
            bool triedOne = false;
            for (uint32_t sector = 0; sector < sectors; ++sector)
            {
                const uint32_t expected = std::min<uint32_t>(sectorSize, entry.dwFileSize - sector * sectorSize);
                if (table[sector + 1] <= table[sector] || table[sector + 1] - table[sector] > expected)
                    return false;
                const uint32_t raw = table[sector + 1] - table[sector];
                if (raw == expected || triedOne)
                    continue;
                std::vector<uint8_t> bytes(raw);
                if (!ReadStream(archive, at + table[sector], bytes))
                    return false;
                if (ComesOutInexact(entry.dwFlags, bytes))
                    continue;
                if (UnpackedBytes(archive, entry.dwFlags, bytes, expected) != (int)expected)
                    return false;
                triedOne = true;
            }
            return true;
        }

        // MPQ_PATCH_HEADER and the head of BLIZZARD_BSDIFF40_FILE of SFilePatchArchives.cpp, which StormLib.h does not give out.
        struct PatchHeader
        {
            uint32_t signature;
            uint32_t patchBytes;
            uint32_t sizeBefore;
            uint32_t sizeAfter;
            uint32_t md5Signature;
            uint32_t md5BlockBytes;
            uint8_t md5Before[16];
            uint8_t md5After[16];
            uint32_t xfrmSignature;
            uint32_t xfrmBlockBytes;
            uint32_t patchType;
        };
        static_assert(sizeof(PatchHeader) == 0x44);

        struct BsdiffHeader
        {
            uint64_t signature;
            uint64_t controlBytes;
            uint64_t dataBytes;
            uint64_t newSize;
        };

        struct BsdiffControl
        {
            uint32_t addBytes;
            uint32_t extraBytes;
            uint32_t oldMove;
        };

        constexpr uint32_t kPatchTypeBsd0 = 0x30445342;
        constexpr uint32_t kXfrmHeaderBytes = 12;

        // Decompress_RLE of SFilePatchArchives.cpp: a DWORD of size, then runs of literals with the high bit, or of zeros without it.
        std::vector<uint8_t> UnpackPatchBody(std::span<const uint8_t> packed, size_t limit)
        {
            std::vector<uint8_t> out;
            out.reserve(limit);
            for (size_t at = sizeof(uint32_t); at < packed.size() && out.size() < limit;)
            {
                const uint8_t code = packed[at++];
                const size_t run = (code & 0x7F) + 1;
                if (code & 0x80)
                {
                    const size_t literals = std::min({ run, packed.size() - at, limit - out.size() });
                    out.insert(out.end(), packed.begin() + at, packed.begin() + at + literals);
                    at += literals;
                }
                else
                    out.resize(std::min(out.size() + run, limit), 0);
            }
            out.resize(limit, 0);
            return out;
        }
    }

    bool ReadStream(TMPQArchive& archive, uint64_t position, std::span<uint8_t> into)
    {
        ULONGLONG at = position;
        return FileStream_Read(archive.pStream, &at, into.data(), (DWORD)into.size());
    }

    // ConvertMpqHeaderToFormat4 rewrites the header it keeps: the format of a map or of an unknown word, and the number of blocks that do not fit the file.
    TMPQHeader RawHeader(TMPQArchive& archive)
    {
        TMPQHeader header{};
        const uint64_t available = archive.FileSize > archive.MpqPos ? archive.FileSize - archive.MpqPos : 0;
        ReadStream(archive, archive.MpqPos, std::span((uint8_t*)&header, (size_t)std::min<uint64_t>(sizeof(header), available)));
        return header;
    }

    // LoadBlockTable raises the flags of a cut table again for every packed one.
    BlockTable LoadBlocks(TMPQArchive& archive)
    {
        const DWORD flags = archive.dwFlags;
        BlockTable table(LoadBlockTable(&archive, false), std::free);
        archive.dwFlags = flags;
        return table;
    }

    // LoadMpqTable answers the packed size of a table for how much of it the file holds, so LoadHashTable and LoadBlockTable take every packed table for one cut by the end of the file. BuildFileTableFromBlockTable then numbers the blocks in the order of the hash table, which (attributes) and BET are not in, and SFileOpenArchive leaves the archive read-only and without (attributes).
    bool MendPackedTables(TMPQArchive& archive)
    {
        constexpr DWORD kCutFlags = MPQ_FLAG_HASH_TABLE_CUT | MPQ_FLAG_BLOCK_TABLE_CUT;
        if (!(archive.dwFlags & kCutFlags) || archive.dwSubType != MPQ_SUBTYPE_MPQ)
            return false;
        TMPQHeader& header = *archive.pHeader;
        const uint64_t hashAt = FileOffsetFromMpqOffset(&archive, (uint64_t)header.wHashTablePosHi << 32 | header.dwHashTablePos);
        const uint64_t blockAt = FileOffsetFromMpqOffset(&archive, (uint64_t)header.wBlockTablePosHi << 32 | header.dwBlockTablePos);
        const uint32_t hashBytes = header.dwHashTableSize * sizeof(TMPQHash);
        const uint32_t blockBytes = header.dwBlockTableSize * sizeof(TMPQBlock);
        const auto packedAndWhole = [&](uint64_t at, uint64_t stored, uint32_t unpacked) { return stored < unpacked && at + stored <= archive.FileSize; };
        if ((archive.dwFlags & MPQ_FLAG_HASH_TABLE_CUT) && !packedAndWhole(hashAt, header.HashTableSize64, hashBytes))
            return false;
        if ((archive.dwFlags & MPQ_FLAG_BLOCK_TABLE_CUT) && !packedAndWhole(blockAt, header.BlockTableSize64, blockBytes))
            return false;
        const TMPQHeader raw = RawHeader(archive);
        // With more blocks than hash entries BuildFileTableFromBlockTable has thrown the rest of them away. The other two are what ConvertMpqHeaderToFormat4 calls malformed by itself.
        const bool headerIsMalformed = raw.wFormatVersion != header.wFormatVersion || (header.wFormatVersion == MPQ_FORMAT_VERSION_4 && (archive.MpqPos + raw.ArchiveSize64 > archive.FileSize || archive.MpqPos + raw.HiBlockTablePos64 >= archive.FileSize));
        if ((raw.dwBlockTableSize & BLOCK_INDEX_MASK) != header.dwBlockTableSize || headerIsMalformed)
            return false;

        std::unique_ptr<TMPQHash, decltype(&std::free)> hash((TMPQHash*)LoadMpqTable(&archive, hashAt, header.MD5_HashTable, (DWORD)header.HashTableSize64, hashBytes, MPQ_KEY_HASH_TABLE, nullptr), std::free);
        const BlockTable blocks = LoadBlocks(archive);
        if (!hash || (header.dwBlockTableSize != 0 && !blocks))
            return false;
        std::vector<uint16_t> high(header.HiBlockTablePos64 != 0 ? header.dwBlockTableSize : 0);
        if (!high.empty() && !ReadStream(archive, archive.MpqPos + header.HiBlockTablePos64, std::span((uint8_t*)high.data(), high.size() * sizeof(uint16_t))))
            return false;

        archive.dwFlags &= ~(kCutFlags | MPQ_FLAG_MALFORMED);
        std::for_each(archive.pFileTable, archive.pFileTable + archive.dwFileTableSize, [](TFileEntry& entry) { std::free(entry.szFileName); });
        std::free(std::exchange(archive.pFileTable, nullptr));
        archive.dwFileTableSize = 0;
        std::free(std::exchange(archive.pHashTable, nullptr));
        // With no hash table BuildFileTable only makes the table empty and fills it in from BET.
        BuildFileTable(&archive);
        archive.pHashTable = hash.release();
        for (const TMPQHash& entry : std::span<const TMPQHash>(archive.pHashTable, header.dwHashTableSize))
        {
            const DWORD index = MPQ_BLOCK_INDEX(&entry);
            if (index >= header.dwBlockTableSize)
                continue;
            const TMPQBlock& block = blocks.get()[index];
            if (!(block.dwFlags & MPQ_FILE_EXISTS) || FileOffsetFromMpqOffset(&archive, block.dwFilePos) >= archive.FileSize)
                continue;
            TFileEntry& file = archive.pFileTable[index];
            file.ByteOffset = block.dwFilePos == 0 && block.dwFSize == 0 ? header.dwHeaderSize : block.dwFilePos;
            file.dwFlags = block.dwFlags & archive.dwValidFileFlags;
            file.dwFileSize = block.dwFSize;
            file.dwCmpSize = block.dwCSize;
        }
        for (uint32_t i = 0; i < high.size(); ++i)
            archive.pFileTable[i].ByteOffset |= (uint64_t)high[i] << 32;
        return true;
    }

    // BuildFileTable leaves an archive read-only when a table does not load, and MPQ_OPEN_NO_LISTFILE, which comes first, looks the same afterwards.
    bool FileTablesLoaded(TMPQArchive& archive)
    {
        // VerifyBetHeaderSize leaves the header of the table out of its size, and what StormLib writes for fewer than two entries does not pass. The hash table has those files all the same.
        constexpr DWORD kFewestEntriesOfBet = 2;
        if (archive.pHetTable && (archive.pHetTable->dwEntryCount >= kFewestEntriesOfBet || !archive.pHashTable))
        {
            TMPQBetTable* const bet = LoadBetTable(&archive);
            const bool fits = bet && bet->dwBitCount_NameHash2 + 8 == archive.pHetTable->dwNameHashBitSize;
            FreeBetTable(bet);
            if (!fits)
                return false;
        }
        if (!archive.pHashTable || archive.pHeader->dwBlockTableSize == 0)
            return true;
        if (!LoadBlocks(archive))
            return false;
        std::vector<uint16_t> high(archive.pHeader->dwBlockTableSize);
        return archive.pHeader->HiBlockTablePos64 == 0 || ReadStream(archive, archive.MpqPos + archive.pHeader->HiBlockTablePos64, std::span((uint8_t*)high.data(), high.size() * sizeof(uint16_t)));
    }

    uint64_t TableBytesPastEnd(TMPQArchive& archive)
    {
        if (archive.dwSubType != MPQ_SUBTYPE_MPQ)
            return 0;
        const TMPQHeader& header = *archive.pHeader;
        const uint64_t rawBlockBytes = (uint64_t)(RawHeader(archive).dwBlockTableSize & BLOCK_INDEX_MASK) * sizeof(TMPQBlock);
        const uint64_t blockBytes = header.wFormatVersion == MPQ_FORMAT_VERSION_1 ? rawBlockBytes : std::min(header.BlockTableSize64, rawBlockBytes);
        const uint64_t hashBytes = std::min<uint64_t>(header.HashTableSize64, (uint64_t)header.dwHashTableSize * sizeof(TMPQHash));
        const auto pastEnd = [&](uint64_t mpqOffset, uint64_t bytes) -> uint64_t {
            const uint64_t at = FileOffsetFromMpqOffset(&archive, mpqOffset);
            return at + bytes > archive.FileSize ? at + bytes - std::max<uint64_t>(at, archive.FileSize) : 0;
        };
        return pastEnd((uint64_t)header.wHashTablePosHi << 32 | header.dwHashTablePos, hashBytes) + pastEnd((uint64_t)header.wBlockTablePosHi << 32 | header.dwBlockTablePos, blockBytes);
    }

    // FileStream_OpenFile takes "part-file:" and the like for a stream provider, and what follows '*' for a master file that it writes a mirror of. No file of Windows is called so.
    void RequirePlainPath(const fs::path& path)
    {
        const std::string name = PathToUtf8(path);
        DWORD provider = 0;
        if (name.find('*') != std::string::npos || FileStream_Prefix(name.c_str(), &provider) != 0)
            throw ArchiveError(Failure::NotFound, fmt::format("no such file: {}", name));
    }

    void RequireSoundArchiveFile(const fs::path& path, DWORD flags)
    {
        RequirePlainPath(path);
        if ((flags & STREAM_PROVIDER_MASK) == STREAM_PROVIDER_PARTIAL)
            RequireSoundPartMap(path);
        if ((flags & STREAM_PROVIDER_MASK) == STREAM_PROVIDER_BLOCK4)
            RequireSoundBlock4Set(path);
        RequireSoundExtTables(path, flags);
    }

    // SFileHasFile on an archive with patches leaves its file handle open, and with it the archives for good.
    bool HasStoredFile(void* archive, const char* name)
    {
        HANDLE file = nullptr;
        if (!SFileOpenFileEx(archive, name, SFILE_OPEN_BASE_FILE, &file))
            return false;
        SFileCloseFile(file);
        return true;
    }

    // GetPatchFileName copies the name after the prefix of each patch into MAX_PATH characters on the stack.
    bool NameFitsPatchChain(void* archive, std::string_view name)
    {
        for (const TMPQArchive* patch = Native(archive).haPatch; patch; patch = patch->haPatch)
            if (name.size() + (patch->pPatchPrefix ? patch->pPatchPrefix->nLength : 0) >= MAX_PATH)
                return false;
        return true;
    }

    // FindPatchPrefix_SC2 runs for a base with this file. It copies the path of the base into MAX_PATH characters and the names of (patch_metadata) files into 0x400 before it looks at their lengths.
    void RequireSafePrefixSearch(void* base, const fs::path& basePath, const fs::path& patchPath)
    {
        constexpr size_t kLongestPatchName = 0x400 - sizeof("StreamingBuckets.txt");
        if (!HasStoredFile(base, "StreamingBuckets.txt"))
            return;
        if (PathToUtf8(basePath).size() > MAX_PATH)
            throw ArchiveError(Failure::DecodeFailed, fmt::format("{} has too long a path to look for a patch prefix", PathToUtf8(basePath)));
        HANDLE patch = nullptr;
        if (!SFileOpenArchive(PathToUtf8(patchPath).c_str(), 0, STREAM_FLAG_READ_ONLY, &patch))
            return;
        const TMPQArchive& native = Native(patch);
        const bool tooLong = std::any_of(native.pFileTable, native.pFileTable + native.dwFileTableSize, [&](const TFileEntry& entry) { return entry.szFileName && std::strlen(entry.szFileName) > kLongestPatchName; });
        SFileCloseArchive(patch);
        if (tooLong)
            throw ArchiveError(Failure::DecodeFailed, fmt::format("{} has too long a name to look for a patch prefix", PathToUtf8(patchPath)));
    }

    std::optional<PatchMd5> ReadPatchMd5(std::span<const uint8_t> head)
    {
        constexpr uint32_t kPatchSignature = 0x48435450;   // 'PTCH'
        constexpr uint32_t kMd5Signature = 0x5F35444D;     // 'MD5_'
        static_assert(offsetof(PatchHeader, xfrmSignature) == kPatchMd5HeadBytes);
        PatchHeader header{};
        if (head.size() < kPatchMd5HeadBytes)
            return std::nullopt;
        std::memcpy(&header, head.data(), kPatchMd5HeadBytes);
        if (header.signature != kPatchSignature || header.md5Signature != kMd5Signature)
            return std::nullopt;
        PatchMd5 md5;
        std::memcpy(md5.before.data(), header.md5Before, md5.before.size());
        std::memcpy(md5.after.data(), header.md5After, md5.after.size());
        return md5;
    }

    // ApplyFilePatch_BSD0 trusts the sizes and the control block: it runs past the patch and the buffers it has, which are as long as the largest file of the chain.
    bool PatchIsSafeToApply(std::span<const uint8_t> patch, uint64_t largestFile)
    {
        PatchHeader header;
        if (patch.size() < sizeof(header))
            return false;
        std::memcpy(&header, patch.data(), sizeof(header));
        if (header.patchBytes < sizeof(header) || header.sizeAfter > largestFile)
            return false;
        if (header.patchType != kPatchTypeBsd0)
            return true;

        const std::span<const uint8_t> body = patch.subspan(sizeof(header));
        const uint64_t unpackedBytes = header.patchBytes - sizeof(header);
        const uint32_t packedBytes = header.xfrmBlockBytes - kXfrmHeaderBytes;
        const bool packed = packedBytes < unpackedBytes;
        if (unpackedBytes < sizeof(BsdiffHeader) || body.size() < (packed ? packedBytes : unpackedBytes))
            return false;
        const auto unpack = [&](size_t limit) {
            return packed ? UnpackPatchBody(body.first(packedBytes), limit) : std::vector<uint8_t>(body.begin(), body.begin() + limit);
        };

        BsdiffHeader bsdiff;
        std::memcpy(&bsdiff, unpack(sizeof(bsdiff)).data(), sizeof(bsdiff));
        const uint64_t blocksRoom = unpackedBytes - sizeof(bsdiff);
        if (bsdiff.controlBytes > blocksRoom || bsdiff.dataBytes > blocksRoom - bsdiff.controlBytes)
            return false;
        const uint32_t newSize = (uint32_t)bsdiff.newSize;
        if (newSize > largestFile)
            return false;
        uint64_t dataLeft = bsdiff.dataBytes;
        uint64_t extraLeft = blocksRoom - bsdiff.controlBytes - bsdiff.dataBytes;

        const std::vector<uint8_t> unpacked = unpack((size_t)(sizeof(bsdiff) + bsdiff.controlBytes));
        uint64_t newOffset = 0;
        uint32_t oldOffset = 0;
        for (size_t at = sizeof(bsdiff); newOffset < newSize; at += sizeof(BsdiffControl))
        {
            if (at + sizeof(BsdiffControl) > unpacked.size() || oldOffset > largestFile)
                return false;
            BsdiffControl control;
            std::memcpy(&control, unpacked.data() + at, sizeof(control));
            if (control.addBytes > newSize - newOffset || control.addBytes > dataLeft)
                return false;
            newOffset += control.addBytes;
            dataLeft -= control.addBytes;
            oldOffset += control.addBytes;
            if (control.extraBytes > newSize - newOffset || control.extraBytes > extraLeft)
                return false;
            newOffset += control.extraBytes;
            extraLeft -= control.extraBytes;
            oldOffset += control.oldMove & 0x80000000 ? 0x80000000 - control.oldMove : control.oldMove;
        }
        return true;
    }

    // CopyMpqFiles dereferences the sector table of a stored file with the sector CRC flag, divides by the sector size of a patch of no data and reads as much as the sector table says into the block of checksums.
    bool CanCopyWhenCompacting(TMPQArchive& archive, TFileEntry& entry)
    {
        if (!(entry.dwFlags & MPQ_FILE_EXISTS) || entry.dwFileSize == 0 || !entry.szFileName)
            return true;
        if (SectorSizeOfFile(archive, entry) != DeclaredSectorSize(archive))
            return false;
        TMPQFile* file = CreateFileHandle(&archive, &entry);
        if (!file)
            return true;
        file->dwFileKey = DecryptFileKey(entry.szFileName, entry.ByteOffset, entry.dwFileSize, entry.dwFlags);
        bool sound = true;
        if ((!(entry.dwFlags & MPQ_FILE_PATCH_FILE) || AllocatePatchInfo(file, true) == ERROR_SUCCESS) && AllocateSectorBuffer(file) == ERROR_SUCCESS)
        {
            sound = file->dwSectorSize != 0;
            if (sound && AllocateSectorOffsets(file, true) == ERROR_SUCCESS && (entry.dwFlags & MPQ_FILE_SECTOR_CRC) && !(entry.dwFlags & MPQ_FILE_SINGLE_UNIT))
            {
                const DWORD* const offsets = file->SectorOffsets;
                const DWORD sectors = file->dwSectorCount;
                sound = offsets && (offsets[0] != (sectors + 2) * sizeof(DWORD) || offsets[sectors + 1] - offsets[sectors] <= sectors * sizeof(DWORD));
            }
        }
        FreeFileHandle(file);
        return sound;
    }

    uint32_t DeclaredSectorSize(const TMPQArchive& archive)
    {
        constexpr uint32_t kShiftMask = 31;
        return 0x200u << (archive.pHeader->wSectorSize & kShiftMask);
    }

    // Data\enUS\backup-enUS.MPQ of the client says 16384 in its header and keeps 83 files in sectors of 4096 next to 3 in sectors of 16384. StormLib takes the header at its word for all of them.
    uint32_t SectorSizeOfFile(TMPQArchive& archive, const TFileEntry& entry)
    {
        const uint32_t declared = DeclaredSectorSize(archive);
        if (!IsPlainSectoredFile(entry))
            return declared;
        const uint32_t word = FirstSectorTableWord(archive, entry);
        if (word == SectorTableEntries(entry, declared) * sizeof(uint32_t))
            return declared;
        for (uint32_t smaller = declared / 2; smaller >= kMinSectorSize; smaller /= 2)
            if (word == SectorTableEntries(entry, smaller) * sizeof(uint32_t) && FileIsInSectorsOf(archive, entry, smaller))
                return smaller;
        return declared;
    }

    // AllocateSectorBuffer fills the field in at the first read. For a single unit it is the size of the file.
    uint32_t SectorSizeOfOpenFile(void* handle)
    {
        const TMPQFile* const file = static_cast<const TMPQFile*>(handle);
        if (file->dwSectorSize != 0 && !(file->pFileEntry->dwFlags & MPQ_FILE_SINGLE_UNIT))
            return file->dwSectorSize;
        return SectorSizeOfFile(*file->ha, *file->pFileEntry);
    }

    bool ReadFileBytes(void* file, void* into, DWORD bytes, DWORD* got)
    {
        const SectorSizeScope sectors(*static_cast<TMPQFile*>(file)->ha, SectorSizeOfOpenFile(file));
        return SFileReadFile(file, into, bytes, got, nullptr);
    }

    // ReadMpqSectors fills out a sector that comes short with zeros and takes a sector of no bytes for zeros, and ReadMpqFileSingleUnit leaves the rest of its buffer as it was.
    bool SectorComesOutWhole(TMPQFile* file, uint32_t sector)
    {
        const DWORD flags = file->pFileEntry->dwFlags;
        const uint32_t expected = std::min(file->dwSectorSize, file->dwDataSize - sector * file->dwSectorSize);
        uint64_t at = 0;
        uint32_t rawBytes = 0;
        uint32_t packedBytes = 0;
        uint32_t key = file->dwFileKey;
        if (flags & MPQ_FILE_SINGLE_UNIT)
        {
            at = file->RawFilePos + (file->pPatchInfo ? file->pPatchInfo->dwLength : 0);
            rawBytes = file->pFileEntry->dwCmpSize;
            packedBytes = (flags & MPQ_FILE_PATCH_FILE) && rawBytes > sizeof(TPatchInfo) ? rawBytes - (uint32_t)sizeof(TPatchInfo) : rawBytes;
        }
        else
        {
            if (!file->SectorOffsets || sector >= file->dwSectorCount)
                return true;
            const uint32_t offset = file->SectorOffsets[sector];
            rawBytes = file->SectorOffsets[sector + 1] - offset;
            if (rawBytes >= expected)
                return true;
            at = CalculateRawSectorOffset(file, offset);
            packedBytes = rawBytes;
            key += sector;
        }
        if (packedBytes == 0)
            return false;
        std::vector<uint8_t> raw(rawBytes);
        if (!ReadStream(*file->ha, at, raw))
            return false;
        if (flags & MPQ_FILE_ENCRYPTED)
            DecryptMpqBlock(raw.data(), rawBytes, key);
        return ComesOutInexact(flags, raw) || UnpackedBytes(*file->ha, flags, std::span(raw).first(packedBytes), expected) == (int)expected;
    }

    FilesInOtherSectors FindFilesInOtherSectors(TMPQArchive& archive)
    {
        constexpr int kSamples = 3;
        const uint32_t declared = DeclaredSectorSize(archive);
        const std::span<const TFileEntry> files(archive.pFileTable, archive.dwFileTableSize);
        const auto samplesFit = [&](auto first, auto last) {
            int samples = 0;
            for (; first != last && samples < kSamples; ++first)
            {
                if (!IsPlainSectoredFile(*first) || first->dwFileSize <= declared / 2)
                    continue;
                if (SectorSizeOfFile(archive, *first) != declared)
                    return false;
                ++samples;
            }
            return true;
        };
        if (samplesFit(files.begin(), files.end()) && samplesFit(files.rbegin(), files.rend()))
            return {};
        FilesInOtherSectors found;
        for (const TFileEntry& entry : files)
        {
            const uint32_t sectorSize = SectorSizeOfFile(archive, entry);
            if (sectorSize == declared)
                continue;
            ++found.count;
            found.sectorSize = sectorSize;
        }
        return found;
    }
}
