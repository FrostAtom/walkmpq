#pragma once

#include <MpqCore/GameFileSystem.h>
#include <MpqCore/Json.h>
#include <MpqCore/MpqArchive.h>
#include <MpqCore/Strings.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/container/flat_map.hpp>
#include <boost/uuid/detail/md5.hpp>
#include <fmt/format.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <process.h>

namespace test
{
    using ByteVector = std::vector<uint8_t>;

    constexpr int kFormats[] = { 1, 2, 3, 4 };
    constexpr uint32_t kEnUs = 0x409;
    constexpr uint32_t kRuRu = 0x419;
    constexpr uint32_t kFrFr = 0x40C;

    class TempFolder
    {
    public:
        TempFolder()
        {
            static std::atomic<int> counter{ 0 };
            m_base = std::filesystem::temp_directory_path() / fmt::format("walkmpq-archive-tests-{}-{}", _getpid(), counter++);
            m_path = m_base / mpq::PathFromUtf8("Папка архивов");
            std::filesystem::remove_all(m_base);
            std::filesystem::create_directories(m_path);
        }
        ~TempFolder()
        {
            std::error_code ec;
            std::filesystem::remove_all(m_base, ec);
        }
        TempFolder(const TempFolder&) = delete;
        TempFolder& operator=(const TempFolder&) = delete;

        const std::filesystem::path& Path() const { return m_path; }
        std::filesystem::path operator/(std::string_view name) const { return m_path / mpq::PathFromUtf8(name); }

    private:
        std::filesystem::path m_base;
        std::filesystem::path m_path;
    };

    class HeldFile
    {
    public:
        explicit HeldFile(const std::filesystem::path& path) : HeldFile(path, GENERIC_READ | GENERIC_WRITE, 0, OPEN_ALWAYS) {}
        HeldFile(const std::filesystem::path& path, DWORD access, DWORD share) : HeldFile(path, access, share, OPEN_EXISTING) {}
        ~HeldFile() { Release(); }
        HeldFile(const HeldFile&) = delete;
        HeldFile& operator=(const HeldFile&) = delete;

        void Release()
        {
            if (m_file != INVALID_HANDLE_VALUE)
                CloseHandle(std::exchange(m_file, INVALID_HANDLE_VALUE));
        }

    private:
        HeldFile(const std::filesystem::path& path, DWORD access, DWORD share, DWORD disposition)
        {
            m_file = CreateFileW(path.c_str(), access, share, nullptr, disposition, 0, nullptr);
            if (m_file == INVALID_HANDLE_VALUE)
                throw std::runtime_error("cannot hold the file");
        }

        HANDLE m_file = INVALID_HANDLE_VALUE;
    };

    inline void NoProgress(std::string_view, uint64_t, uint64_t) {}

    inline bool Has(std::string_view text, std::string_view part)
    {
        return text.find(part) != std::string_view::npos;
    }

    inline std::string Joined(const std::vector<std::string>& names)
    {
        return boost::algorithm::join(names, "|");
    }

    inline std::string Joined(const std::vector<mpq::FileEntry>& files)
    {
        std::string out;
        for (const mpq::FileEntry& file : files)
            out += (out.empty() ? "" : "|") + file.name;
        return out;
    }

    inline ByteVector TextBytes(std::string_view text)
    {
        return ByteVector(text.begin(), text.end());
    }

    inline ByteVector Concatenated(std::span<const uint8_t> first, std::span<const uint8_t> second)
    {
        ByteVector out(first.begin(), first.end());
        out.insert(out.end(), second.begin(), second.end());
        return out;
    }

    inline void WriteDisk(const std::filesystem::path& path, std::span<const uint8_t> bytes)
    {
        if (!mpq::WriteDiskFile(path, bytes))
            throw std::runtime_error("cannot write " + mpq::PathToUtf8(path));
    }

    inline void WriteText(const std::filesystem::path& path, std::string_view text)
    {
        WriteDisk(path, TextBytes(text));
    }

    inline std::filesystem::path WorkFile(const std::filesystem::path& path, std::wstring_view suffix)
    {
        return std::filesystem::path(path.native() + std::wstring(suffix));
    }

    inline bool NoWorkFiles(const std::filesystem::path& path)
    {
        for (std::wstring_view suffix : { L".tmp", L".tmp.tmp", L".lock" })
            if (std::filesystem::exists(WorkFile(path, suffix)))
                return false;
        return true;
    }

    inline ByteVector NoiseBytes(size_t size, uint64_t seed = 0x9E3779B97F4A7C15ull)
    {
        ByteVector bytes(size);
        uint64_t state = seed | 1;
        for (uint8_t& byte : bytes)
        {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            byte = (uint8_t)(state >> 32);
        }
        return bytes;
    }

    inline ByteVector CompressibleBytes(size_t size)
    {
        constexpr std::string_view kText = "Interface\\FrameXML\\Fixture.lua -- compressible;";
        ByteVector bytes(size);
        for (size_t i = 0; i < size; ++i)
            bytes[i] = i % 512 < 256 ? 0 : (uint8_t)kText[i % kText.size()];
        return bytes;
    }

    inline void PutLe(ByteVector& bytes, uint64_t value, int width)
    {
        for (int i = 0; i < width; ++i)
            bytes.push_back((uint8_t)(value >> (8 * i)));
    }

    inline void PutText(ByteVector& bytes, std::string_view text)
    {
        bytes.insert(bytes.end(), text.begin(), text.end());
    }

    using ChunkList = std::vector<std::pair<std::string, ByteVector>>;

    inline ByteVector Chunked(const ChunkList& chunks)
    {
        ByteVector out;
        for (const auto& [tag, data] : chunks)
        {
            out.insert(out.end(), tag.rbegin(), tag.rend());
            PutLe(out, data.size(), 4);
            out.insert(out.end(), data.begin(), data.end());
        }
        return out;
    }

    inline ByteVector NameTable(const std::vector<std::string>& names)
    {
        ByteVector table;
        for (const std::string& name : names)
        {
            PutText(table, name);
            table.push_back(0);
        }
        return table;
    }

    inline ByteVector Words(const std::vector<uint32_t>& values)
    {
        ByteVector bytes;
        for (const uint32_t value : values)
            PutLe(bytes, value, 4);
        return bytes;
    }

    inline ByteVector PcmWave(uint16_t channels, uint32_t samples)
    {
        constexpr uint32_t kRate = 22050;
        constexpr uint16_t kBits = 16;
        const uint32_t dataBytes = samples * channels * (kBits / 8);
        ByteVector bytes;
        PutText(bytes, "RIFF");
        PutLe(bytes, 36 + dataBytes, 4);
        PutText(bytes, "WAVEfmt ");
        PutLe(bytes, 16, 4);
        PutLe(bytes, 1, 2);
        PutLe(bytes, channels, 2);
        PutLe(bytes, kRate, 4);
        PutLe(bytes, kRate * channels * (kBits / 8), 4);
        PutLe(bytes, channels * (kBits / 8), 2);
        PutLe(bytes, kBits, 2);
        PutText(bytes, "data");
        PutLe(bytes, dataBytes, 4);
        for (uint32_t i = 0; i < samples * channels; ++i)
        {
            const int phase = (int)(i / channels % 64);
            const int value = (phase < 32 ? phase : 64 - phase) * 700 - 11200;
            PutLe(bytes, (uint16_t)(int16_t)value, 2);
        }
        return bytes;
    }

    inline std::array<uint8_t, 16> Md5Of(std::span<const uint8_t> bytes)
    {
        boost::uuids::detail::md5 md5;
        md5.process_bytes(bytes.data(), bytes.size());
        boost::uuids::detail::md5::digest_type digest;
        md5.get_digest(digest);
        std::array<uint8_t, 16> out{};
        std::copy(std::begin(digest), std::end(digest), out.begin());
        return out;
    }

    constexpr size_t kBlock4Data = 0x4000;

    // Blocks of 0x4000 bytes, each with the text MD5 of the block behind it.
    inline ByteVector Block4FileOf(std::span<const uint8_t> stream)
    {
        ByteVector out;
        for (size_t position = 0; position < stream.size(); position += kBlock4Data)
        {
            const std::span<const uint8_t> chunk = stream.subspan(position, std::min(kBlock4Data, stream.size() - position));
            out.insert(out.end(), chunk.begin(), chunk.end());
            for (uint8_t byte : Md5Of(chunk))
                PutText(out, fmt::format("{:02x}", byte));
        }
        return out;
    }

    // A strong signature is NGIS and 256 bytes at the end of the file.
    inline ByteVector StrongSignatureTail(uint8_t fill = 1)
    {
        constexpr size_t kStrongSignatureBytes = 256;
        ByteVector tail = TextBytes("NGIS");
        tail.resize(tail.size() + kStrongSignatureBytes, fill);
        return tail;
    }

    // An incremental patch as StormLib applies it: PTCH, MD5_, XFRM, then BSDIFF40 under Blizzard's RLE. The two files must be mostly alike: StormLib reads the patch data as uncompressed when RLE did not shorten it, but still takes the patched size out of RLE.
    inline ByteVector BsdiffPatch(std::span<const uint8_t> before, std::span<const uint8_t> after)
    {
        const size_t common = std::min(before.size(), after.size());
        ByteVector diff;
        PutText(diff, "BSDIFF40");
        PutLe(diff, 12, 8);
        PutLe(diff, common, 8);
        PutLe(diff, after.size(), 8);
        PutLe(diff, common, 4);
        PutLe(diff, after.size() - common, 4);
        PutLe(diff, 0, 4);
        for (size_t i = 0; i < common; ++i)
            diff.push_back((uint8_t)(after[i] - before[i]));
        diff.insert(diff.end(), after.begin() + common, after.end());

        ByteVector packed;
        PutLe(packed, diff.size(), 4);
        for (size_t i = 0; i < diff.size();)
        {
            const bool zeros = diff[i] == 0;
            size_t run = 1;
            while (run < 128 && i + run < diff.size() && (diff[i + run] == 0) == zeros)
                ++run;
            packed.push_back((uint8_t)(zeros ? run - 1 : 0x80 | (run - 1)));
            if (!zeros)
                packed.insert(packed.end(), diff.begin() + i, diff.begin() + i + run);
            i += run;
        }

        constexpr size_t kHeaderBytes = 0x44;
        constexpr size_t kXfrmHeaderBytes = 12;
        constexpr size_t kMd5BlockBytes = 0x28;
        ByteVector patch;
        PutText(patch, "PTCH");
        PutLe(patch, kHeaderBytes + diff.size(), 4);
        PutLe(patch, before.size(), 4);
        PutLe(patch, after.size(), 4);
        PutText(patch, "MD5_");
        PutLe(patch, kMd5BlockBytes, 4);
        const std::array<uint8_t, 16> md5Before = Md5Of(before);
        const std::array<uint8_t, 16> md5After = Md5Of(after);
        patch.insert(patch.end(), md5Before.begin(), md5Before.end());
        patch.insert(patch.end(), md5After.begin(), md5After.end());
        PutText(patch, "XFRM");
        PutLe(patch, kXfrmHeaderBytes + packed.size(), 4);
        PutText(patch, "BSD0");
        patch.insert(patch.end(), packed.begin(), packed.end());
        return patch;
    }

    inline uint32_t GetU32(std::span<const uint8_t> bytes, size_t offset)
    {
        uint32_t value = 0;
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
        return value;
    }

    inline uint64_t GetU64(std::span<const uint8_t> bytes, size_t offset)
    {
        uint64_t value = 0;
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
        return value;
    }

    inline void SetU32(std::span<uint8_t> bytes, size_t offset, uint32_t value)
    {
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    }

    inline void SetU64(std::span<uint8_t> bytes, size_t offset, uint64_t value)
    {
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    }

    constexpr size_t kPartEntryBytes = 0x14;

    // PART_FILE_HEADER, then one PART_FILE_MAP_ENTRY per block, then the blocks: last on disk comes first, which only the map can tell.
    inline ByteVector PartContainer(std::span<const uint8_t> stream, uint32_t blockSize, std::span<const uint32_t> missing = {})
    {
        const uint32_t blocks = (uint32_t)((stream.size() + blockSize - 1) / blockSize);
        ByteVector out;
        PutLe(out, 2, 4);
        std::string build("10958");
        build.resize(0x20);
        PutText(out, build);
        PutLe(out, 0, 4);
        PutLe(out, stream.size(), 8);
        PutLe(out, blockSize, 4);
        const size_t mapAt = out.size();
        out.resize(mapAt + blocks * kPartEntryBytes);
        for (uint32_t block = blocks; block-- > 0;)
        {
            if (std::find(missing.begin(), missing.end(), block) != missing.end())
                continue;
            const size_t entry = mapAt + block * kPartEntryBytes;
            SetU32(out, entry, 3);
            SetU64(out, entry + 4, out.size());
            const size_t begin = (size_t)block * blockSize;
            const size_t end = std::min(begin + blockSize, stream.size());
            out.insert(out.end(), stream.begin() + begin, stream.begin() + end);
        }
        return out;
    }

    constexpr size_t kMpqeChunk = 0x40;
    constexpr std::string_view kKnownAuthCodes[] = { "S48B6CDTN5XEQAKQDJNDLJBJ73FDFM3U", "EJ2R5TM6XFE2GUNG5QDGHKQ9UAKPWZSZ", "3DH5RE5NVM5GTFD85LXGWT6FK859ETR5" };

    // The keystream of FileStream.cpp DecryptFileChunk, which is XORed in, so it also encrypts: a Salsa20 with its state shuffled and the chunk number at 5 and 8.
    inline void CryptMpqeChunks(std::span<uint8_t> data, std::string_view authCode)
    {
        struct Step
        {
            uint8_t target, left, right, rotate;
        };
        static constexpr Step kSteps[] = {
            { 0x0A, 0x0E, 0x02, 7 }, { 0x03, 0x0A, 0x0E, 9 }, { 0x02, 0x03, 0x0A, 13 }, { 0x0E, 0x02, 0x03, 18 },
            { 0x07, 0x0C, 0x04, 7 }, { 0x06, 0x07, 0x0C, 9 }, { 0x04, 0x06, 0x07, 13 }, { 0x0C, 0x04, 0x06, 18 },
            { 0x0B, 0x05, 0x01, 7 }, { 0x08, 0x0B, 0x05, 9 }, { 0x01, 0x08, 0x0B, 13 }, { 0x05, 0x01, 0x08, 18 },
            { 0x09, 0x0F, 0x00, 7 }, { 0x0D, 0x09, 0x0F, 9 }, { 0x00, 0x0D, 0x09, 13 }, { 0x0F, 0x00, 0x0D, 18 },
            { 0x04, 0x0E, 0x09, 7 }, { 0x08, 0x04, 0x0E, 9 }, { 0x09, 0x08, 0x04, 13 }, { 0x0E, 0x09, 0x08, 18 },
            { 0x01, 0x0C, 0x0A, 7 }, { 0x0D, 0x01, 0x0C, 9 }, { 0x0A, 0x0D, 0x01, 13 }, { 0x0C, 0x0A, 0x0D, 18 },
            { 0x00, 0x05, 0x07, 7 }, { 0x03, 0x00, 0x05, 9 }, { 0x07, 0x03, 0x00, 13 }, { 0x05, 0x07, 0x03, 18 },
            { 0x02, 0x0F, 0x0B, 7 }, { 0x06, 0x02, 0x0F, 9 }, { 0x0B, 0x06, 0x02, 13 }, { 0x0F, 0x0B, 0x06, 18 },
        };
        static constexpr uint8_t kShuffle[16] = { 0x0E, 0x0C, 0x05, 0x0F, 0x0A, 0x07, 0x0B, 0x09, 0x03, 0x06, 0x08, 0x0D, 0x02, 0x04, 0x01, 0x00 };
        static constexpr uint8_t kOutShuffled[16] = { 0x0E, 0x04, 0x08, 0x09, 0x0A, 0x0C, 0x01, 0x0D, 0x03, 0x07, 0x05, 0x00, 0x02, 0x06, 0x0B, 0x0F };
        static constexpr uint8_t kOutMirror[16] = { 0x00, 0x0D, 0x0A, 0x07, 0x04, 0x01, 0x0E, 0x0B, 0x08, 0x05, 0x02, 0x0F, 0x0C, 0x09, 0x06, 0x03 };

        std::array<uint32_t, 16> key{};
        std::memcpy(key.data(), "expand 32-byte k000000000000000000000000000000000000000000000000", sizeof(key));
        const auto codeWord = [&](size_t index) { return GetU32(std::span((const uint8_t*)authCode.data(), authCode.size()), index * 4); };
        key[4 + 0x00] = codeWord(3);
        key[4 + 0x02] = codeWord(7);
        key[4 + 0x03] = codeWord(2);
        key[4 + 0x05] = codeWord(6);
        key[4 + 0x06] = codeWord(1);
        key[4 + 0x08] = codeWord(5);
        key[4 + 0x09] = codeWord(0);
        key[4 + 0x0B] = codeWord(4);

        for (size_t chunk = 0; chunk * kMpqeChunk < data.size(); ++chunk)
        {
            key[5] = (uint32_t)((uint64_t)chunk >> 32);
            key[8] = (uint32_t)chunk;
            std::array<uint32_t, 16> shuffled{};
            for (size_t i = 0; i < shuffled.size(); ++i)
                shuffled[kShuffle[i]] = key[i];
            for (int round = 0; round < 10; ++round)
                for (const Step& step : kSteps)
                    shuffled[step.target] ^= std::rotl(shuffled[step.left] + shuffled[step.right], step.rotate);
            std::array<uint32_t, 16> keystream{};
            for (size_t i = 0; i < keystream.size(); ++i)
                keystream[i] = shuffled[kOutShuffled[i]] + key[kOutMirror[i]];
            const size_t at = chunk * kMpqeChunk;
            for (size_t i = 0; i < kMpqeChunk && at + i < data.size(); ++i)
                data[at + i] ^= ((const uint8_t*)keystream.data())[i];
        }
    }

    inline ByteVector ReadDisk(const std::filesystem::path& file)
    {
        return mpq::ReadDiskFile(file).value();
    }

    inline void FlipDiskByte(const std::filesystem::path& path, uint64_t offset)
    {
        std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
        file.seekg((std::streamoff)offset);
        const char byte = (char)file.get();
        file.seekp((std::streamoff)offset);
        file.put((char)~byte);
    }

    inline uint64_t DiskOffsetOf(const std::filesystem::path& path, std::span<const uint8_t> needle)
    {
        const ByteVector bytes = ReadDisk(path);
        const auto found = std::search(bytes.begin(), bytes.end(), needle.begin(), needle.end());
        if (found == bytes.end())
            throw std::runtime_error("the bytes are not in the archive");
        return (uint64_t)(found - bytes.begin());
    }

    using DiskTree = boost::container::flat_map<std::string, ByteVector>;

    inline void WriteTree(const std::filesystem::path& root, const DiskTree& files)
    {
        for (const auto& [name, bytes] : files)
            WriteDisk(root / mpq::PathFromUtf8(name), bytes);
    }

    inline void AddBytes(mpq::MpqArchive& archive, mpq::EntryKey key, std::span<const uint8_t> bytes, std::string_view method = "zlib")
    {
        archive.AddFile(key, mpq::MemoryContent(bytes), mpq::ParseMethod(method), 0);
    }

    inline ByteVector ReadEntry(const mpq::MpqArchive& archive, mpq::EntryKey key)
    {
        std::optional<mpq::ArchiveFile> file = archive.OpenVariant(key);
        if (!file)
            throw std::runtime_error(fmt::format("no entry {} ({})", key.name, mpq::LocaleToken(key.locale)));
        return file->ReadAll();
    }

    inline mpq::ArchiveLayout Room(int format = 2, uint32_t entries = 32)
    {
        mpq::ArchiveLayout layout;
        layout.format = format;
        layout.maxFiles = mpq::MaxFilesFor(entries);
        return layout;
    }

    inline mpq::ArchiveLayout RoomWithoutListfile(int format = 2, uint32_t entries = 32)
    {
        mpq::ArchiveLayout layout = Room(format, entries);
        layout.listfile = false;
        return layout;
    }

    template <class Fill>
    void BuildArchive(const std::filesystem::path& path, const mpq::ArchiveLayout& layout, Fill&& fill)
    {
        mpq::MpqArchive archive = mpq::MpqArchive::Create(path, layout);
        fill(archive);
        archive.Finish();
    }

    inline const mpq::ArchiveRecord* FindRecord(const std::vector<mpq::ArchiveRecord>& records, std::string_view name, uint32_t locale = 0)
    {
        const auto found = std::find_if(records.begin(), records.end(), [&](const mpq::ArchiveRecord& r) { return r.locale == locale && mpq::EqualsI(r.name, name); });
        return found == records.end() ? nullptr : &*found;
    }

    inline std::string MethodOf(const std::filesystem::path& path, std::string_view name, uint32_t locale = 0)
    {
        const std::optional<mpq::FileMethod> method = mpq::MpqArchive::OpenForList({ path }).DetectMethod({ name, locale });
        return method ? mpq::MethodToken(*method) : "?";
    }

    inline mpq::json Op(std::string_view name, const mpq::json& fields = mpq::json::object())
    {
        mpq::json op = mpq::json::object();
        op["op"] = name;
        for (const auto& [key, value] : fields.items())
            op[key] = value;
        return op;
    }

    template <class... Ops>
    mpq::json List(Ops&&... ops)
    {
        mpq::json list = mpq::json::array();
        (list.push_back(std::forward<Ops>(ops)), ...);
        return list;
    }

    inline void WriteArchiveFile(const std::filesystem::path& path, const DiskTree& files, int format = 2)
    {
        mpq::ArchiveLayout layout;
        layout.format = format;
        layout.maxFiles = mpq::MaxFilesFor((uint32_t)files.size());
        mpq::MpqArchive archive = mpq::MpqArchive::Create(path, layout);
        for (const auto& [name, bytes] : files)
            AddBytes(archive, { name }, bytes);
        archive.Finish();
    }

    template <class Action>
    std::optional<mpq::Failure> FailureOf(Action&& action)
    {
        try
        {
            action();
            return std::nullopt;
        }
        catch (const mpq::ArchiveError& error)
        {
            return error.Reason();
        }
    }

    template <class Action>
    bool Refused(mpq::Failure failure, Action&& action)
    {
        return FailureOf(action) == failure;
    }
}
