#include "ArchiveFixture.h"

#include <MpqCore/ArchiveEdit.h>
#include <MpqCore/ArchiveRead.h>

// For the foreign archives a test puts together past MpqArchive on purpose.
#include <StormLib.h>

#include <boost/test/unit_test.hpp>

#include <chrono>
#include <cstring>

namespace fs = std::filesystem;
using mpq::ArchiveFacts;
using mpq::ArchiveFile;
using mpq::ArchiveLayout;
using mpq::ArchiveRecord;
using mpq::ArchiveSource;
using mpq::ArchiveSummary;
using mpq::EntryKey;
using mpq::Failure;
using mpq::FileEntry;
using mpq::FileVerification;
using mpq::GameFileSystem;
using mpq::MpqArchive;
using mpq::SignatureKind;
using mpq::SignatureState;
using mpq::VerifyReport;
using namespace test;

namespace
{
    std::string NamesOf(const std::vector<ArchiveRecord>& records)
    {
        std::vector<std::string> names;
        for (const ArchiveRecord& record : records)
            names.push_back(record.name);
        return Joined(names);
    }

    std::string ErrorsOf(const VerifyReport& report)
    {
        std::vector<std::string> errors;
        for (const mpq::VerifyFailure& error : report.errors)
            errors.push_back(fmt::format("{}: {}", error.name, error.reason));
        return Joined(errors);
    }

    ArchiveSource SourceWith(const fs::path& path, uint32_t openFlags)
    {
        ArchiveSource source{ path };
        source.openFlags = openFlags;
        return source;
    }

    void SetU16(std::span<uint8_t> bytes, size_t offset, uint16_t value)
    {
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    }

    constexpr size_t kBlock4Hash = 0x20;
    constexpr size_t kBlock4PerFile = 0x2000;

    void WriteBlock4(const fs::path& base, std::span<const uint8_t> stream)
    {
        constexpr size_t kPartBytes = kBlock4Data * kBlock4PerFile;
        int part = 0;
        for (size_t position = 0; position < stream.size(); position += kPartBytes)
            WriteDisk(fs::path(base) += fmt::format(".{}", part++), Block4FileOf(stream.subspan(position, std::min(kPartBytes, stream.size() - position))));
    }

    const std::array<uint32_t, 0x500>& CryptTable()
    {
        static const std::array<uint32_t, 0x500> kTable = [] {
            std::array<uint32_t, 0x500> table{};
            uint32_t seed = 0x00100001;
            for (uint32_t first = 0; first < 0x100; ++first)
                for (uint32_t index = first, round = 0; round < 5; ++round, index += 0x100)
                {
                    seed = (seed * 125 + 3) % 0x2AAAAB;
                    const uint32_t high = (seed & 0xFFFF) << 16;
                    seed = (seed * 125 + 3) % 0x2AAAAB;
                    table[index] = high | (seed & 0xFFFF);
                }
            return table;
        }();
        return kTable;
    }

    constexpr uint32_t kHashIndex = 0;
    constexpr uint32_t kHashNameA = 1;
    constexpr uint32_t kHashNameB = 2;
    constexpr uint32_t kHashKey = 3;

    uint32_t HashName(std::string_view name, uint32_t kind)
    {
        uint32_t seed1 = 0x7FED7FED;
        uint32_t seed2 = 0xEEEEEEEE;
        for (const char c : name)
        {
            const uint32_t upper = c >= 'a' && c <= 'z' ? (uint32_t)(uint8_t)c - 0x20 : c == '/' ? (uint32_t)'\\' : (uint32_t)(uint8_t)c;
            seed1 = CryptTable()[kind * 0x100 + upper] ^ (seed1 + seed2);
            seed2 = upper + seed1 + seed2 + (seed2 << 5) + 3;
        }
        return seed1;
    }

    void EncryptBytes(std::span<uint8_t> bytes, uint32_t key)
    {
        uint32_t seed = 0xEEEEEEEE;
        for (size_t at = 0; at + 4 <= bytes.size(); at += 4)
        {
            seed += CryptTable()[0x400 + (key & 0xFF)];
            const uint32_t plain = GetU32(bytes, at);
            SetU32(bytes, at, plain ^ (key + seed));
            key = ((~key << 21) + 0x11111111) | (key >> 11);
            seed = plain + seed + (seed << 5) + 3;
        }
    }

    void DecryptBytes(std::span<uint8_t> bytes, uint32_t key)
    {
        uint32_t seed = 0xEEEEEEEE;
        for (size_t at = 0; at + 4 <= bytes.size(); at += 4)
        {
            seed += CryptTable()[0x400 + (key & 0xFF)];
            const uint32_t plain = GetU32(bytes, at) ^ (key + seed);
            SetU32(bytes, at, plain);
            key = ((~key << 21) + 0x11111111) | (key >> 11);
            seed = plain + seed + (seed << 5) + 3;
        }
    }

    struct HashEntry
    {
        uint32_t nameA;
        uint32_t nameB;
        uint16_t locale;
        uint8_t platform;
        uint8_t flags;
        uint32_t block;
    };
    static_assert(sizeof(HashEntry) == 16);

    struct BlockEntry
    {
        uint32_t position;
        uint32_t packed;
        uint32_t size;
        uint32_t flags;
    };
    static_assert(sizeof(BlockEntry) == 16);

    constexpr uint32_t kHashFree = 0xFFFFFFFF;
    constexpr uint32_t kHashDeleted = 0xFFFFFFFE;

    constexpr size_t kHeaderArchiveSizeAt = 8;
    constexpr size_t kHeaderFormatAt = 12;
    constexpr size_t kHeaderSectorAt = 14;
    constexpr size_t kHeaderHashPosAt = 16;
    constexpr size_t kHeaderBlockPosAt = 20;
    constexpr size_t kHeaderHashCountAt = 24;
    constexpr size_t kHeaderBlockCountAt = 28;

    // The hash and block tables of a format 1 or 2 archive, decrypted for a test to change them as a protector or a damaged disk would.
    class RawArchive
    {
    public:
        explicit RawArchive(const fs::path& path, uint64_t headerAt = 0) : bytes(ReadDisk(path)), headerAt(headerAt)
        {
            hash.resize(GetU32(bytes, headerAt + kHeaderHashCountAt));
            blocks.resize(GetU32(bytes, headerAt + kHeaderBlockCountAt));
            LoadTable(hash, HashPosition(), "(hash table)");
            LoadTable(blocks, BlockPosition(), "(block table)");
        }

        uint64_t HashPosition() const { return headerAt + GetU32(bytes, headerAt + kHeaderHashPosAt); }
        uint64_t BlockPosition() const { return headerAt + GetU32(bytes, headerAt + kHeaderBlockPosAt); }

        HashEntry& Hash(std::string_view name)
        {
            const uint32_t nameA = HashName(name, kHashNameA);
            const uint32_t nameB = HashName(name, kHashNameB);
            const auto found = std::find_if(hash.begin(), hash.end(), [&](const HashEntry& e) { return e.nameA == nameA && e.nameB == nameB && e.block < kHashDeleted; });
            if (found == hash.end())
                throw std::runtime_error(fmt::format("no hash entry for {}", name));
            return *found;
        }

        BlockEntry& Block(std::string_view name) { return blocks[Hash(name).block]; }

        size_t ProbeStart(std::string_view name) const { return HashName(name, kHashIndex) & (hash.size() - 1); }

        void Insert(std::string_view name, uint32_t block, uint16_t locale = 0, uint8_t platform = 0)
        {
            for (size_t at = ProbeStart(name);; at = (at + 1) & (hash.size() - 1))
                if (hash[at].block >= kHashDeleted)
                {
                    hash[at] = { HashName(name, kHashNameA), HashName(name, kHashNameB), locale, platform, 0, block };
                    return;
                }
        }

        void Rename(std::string_view from, std::string_view to)
        {
            HashEntry& old = Hash(from);
            const uint32_t block = old.block;
            old.block = kHashDeleted;
            Insert(to, block);
        }

        void StoreTables()
        {
            StoreTable(hash, HashPosition(), "(hash table)");
            StoreTable(blocks, BlockPosition(), "(block table)");
        }

        void Save(const fs::path& path)
        {
            StoreTables();
            WriteDisk(path, bytes);
        }

        ByteVector bytes;
        uint64_t headerAt;
        std::vector<HashEntry> hash;
        std::vector<BlockEntry> blocks;

    private:
        template <class Entry>
        void LoadTable(std::vector<Entry>& table, uint64_t position, std::string_view keyName) const
        {
            const std::span<uint8_t> raw((uint8_t*)table.data(), table.size() * sizeof(Entry));
            std::copy_n(bytes.begin() + position, raw.size(), raw.begin());
            DecryptBytes(raw, HashName(keyName, kHashKey));
        }

        template <class Entry>
        void StoreTable(const std::vector<Entry>& table, uint64_t position, std::string_view keyName)
        {
            const std::span<const uint8_t> raw((const uint8_t*)table.data(), table.size() * sizeof(Entry));
            std::copy(raw.begin(), raw.end(), bytes.begin() + position);
            EncryptBytes(std::span(bytes).subspan(position, raw.size()), HashName(keyName, kHashKey));
        }
    };

    mpq::EditReport EditWith(const fs::path& path, const mpq::json& ops)
    {
        return mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(ops)), NoProgress);
    }

    constexpr std::string_view kPatched = "dir\\a.bin";
    constexpr size_t kPatchHeaderBytes = 0x44;
    constexpr size_t kPatchSizeOfDataAt = 4;

    constexpr size_t kPatchAfterAt = 12;

    constexpr size_t kPatchMd5AfterAt = 0x28;
    constexpr size_t kPatchXfrmSizeAt = 0x3C;
    constexpr size_t kPatchTypeAt = 0x40;
    constexpr uint32_t kPatchInfoBytes = 0x1C;

    ByteVector MidVersion(const ByteVector& before)
    {
        ByteVector mid = before;
        mid[100] ^= 0x7F;
        mid[before.size() / 2] ^= 0x33;
        mid.resize(before.size() + 1500, 0x21);
        return mid;
    }

    ByteVector FinalVersion(const ByteVector& mid)
    {
        ByteVector after = mid;
        after[200] ^= 0x41;
        after.resize(mid.size() - 4000);
        return after;
    }

    void AddRealPatch(MpqArchive& archive, std::string_view name, std::span<const uint8_t> before, std::span<const uint8_t> after, std::string_view method = "zlib")
    {
        archive.AddPatchFile({ name }, mpq::MemoryContent(BsdiffPatch(before, after)), mpq::ParseMethod(method), 0);
    }

    // A COPY patch carries the whole new file with no RLE. SFileWriteFile only flags BSD0 as a patch, so CraftPatchEntry does it for this one.
    ByteVector CopyPatch(std::span<const uint8_t> before, std::span<const uint8_t> after)
    {
        ByteVector patch;
        PutText(patch, "PTCH");
        PutLe(patch, kPatchHeaderBytes + after.size(), 4);
        PutLe(patch, before.size(), 4);
        PutLe(patch, after.size(), 4);
        PutText(patch, "MD5_");
        PutLe(patch, 0x28, 4);
        const std::array<uint8_t, 16> md5Before = Md5Of(before);
        const std::array<uint8_t, 16> md5After = Md5Of(after);
        patch.insert(patch.end(), md5Before.begin(), md5Before.end());
        patch.insert(patch.end(), md5After.begin(), md5After.end());
        PutText(patch, "XFRM");
        PutLe(patch, 12 + after.size(), 4);
        PutText(patch, "COPY");
        patch.insert(patch.end(), after.begin(), after.end());
        return patch;
    }

    // The bytes of a patch entry on disk: TPatchInfo, then the patch. Written as a plain stored file and flagged in the block table, any patch can be made, also a broken one.
    void CraftPatchEntry(const fs::path& path, std::string_view name, std::span<const uint8_t> patch, uint32_t patchedSize)
    {
        ByteVector entry;
        PutLe(entry, kPatchInfoBytes, 4);
        PutLe(entry, MPQ_PATCH_INFO_VALID, 4);
        PutLe(entry, patch.size(), 4);
        const std::array<uint8_t, 16> md5 = Md5Of(patch);
        entry.insert(entry.end(), md5.begin(), md5.end());
        entry.insert(entry.end(), patch.begin(), patch.end());
        const ByteVector filler = NoiseBytes(patchedSize + 0x1000);
        BuildArchive(path, Room(), [&](MpqArchive& archive) {
            AddBytes(archive, { name }, entry, "stored-single");
            AddBytes(archive, { "filler.bin" }, filler, "stored");
        });
        RawArchive raw(path);
        BlockEntry& block = raw.Block(name);
        block.flags |= MPQ_FILE_PATCH_FILE;
        block.size = patchedSize;
        raw.Save(path);
    }

    ArchiveSource Chain(const fs::path& base, std::vector<fs::path> patches)
    {
        ArchiveSource source{ base };
        source.patches = std::move(patches);
        return source;
    }

    void CheckPatchedFile(const ArchiveSource& source, const ByteVector& expected)
    {
        const MpqArchive reader = MpqArchive::OpenForList(source);
        std::optional<ArchiveFile> file = reader.OpenFile(kPatched);
        BOOST_REQUIRE(file.has_value());
        BOOST_TEST(file->Size() == expected.size());
        BOOST_TEST((file->ReadAll() == expected));
        file.reset();

        file = reader.OpenFile(kPatched);
        ByteVector inPortions(expected.size());
        for (size_t filled = 0; filled < inPortions.size();)
        {
            const size_t step = std::min<size_t>(1000, inPortions.size() - filled);
            file->ReadInto(std::span(inPortions).subspan(filled, step));
            filled += step;
        }
        BOOST_TEST((inPortions == expected));

        const std::vector<ArchiveRecord> records = reader.Records();
        const ArchiveRecord* record = FindRecord(records, kPatched);
        BOOST_REQUIRE(record != nullptr);
        BOOST_TEST(record->size == expected.size());

        GameFileSystem view;
        view.OpenArchive(source);
        BOOST_TEST((view.Read(std::string(kPatched)) == std::optional(expected)));
        BOOST_TEST((view.FileSize(0, std::string(kPatched)) == std::optional((uint32_t)expected.size())));
        BOOST_TEST((view.ReadHead(0, std::string(kPatched), 10) == std::optional(ByteVector(expected.begin(), expected.begin() + 10))));
    }

    void CheckPatchFails(const ArchiveSource& source)
    {
        const MpqArchive reader = MpqArchive::OpenForList(source);
        std::optional<ArchiveFile> file = reader.OpenFile(kPatched);
        BOOST_REQUIRE(file.has_value());
        BOOST_TEST(Refused(Failure::DecodeFailed, [&] { file->ReadAll(); }));
        GameFileSystem view;
        view.OpenArchive(source);
        BOOST_TEST((view.Read(std::string(kPatched)) == std::nullopt));
        BOOST_TEST((view.Read("kept.txt") == std::optional(TextBytes("kept"))));
    }

    void WriteBase(const fs::path& path, const ByteVector& before)
    {
        WriteArchiveFile(path, { { std::string(kPatched), before }, { "kept.txt", TextBytes("kept") } });
    }

    constexpr std::string_view kStreamFileName = "dir\\inner.txt";

    struct StreamFixture
    {
        ByteVector inner = CompressibleBytes(70000);
        ByteVector noise = NoiseBytes(50000);
    };

    ByteVector FlatArchiveBytes(const TempFolder& folder, const StreamFixture& content, int format = 2)
    {
        const fs::path path = folder / "flat-source.mpq";
        fs::remove(path);
        WriteArchiveFile(path, { { std::string(kStreamFileName), content.inner }, { "noise.bin", content.noise } }, format);
        return ReadDisk(path);
    }

    ByteVector WithBlockMap(std::span<const uint8_t> flat, uint32_t blockSize, std::optional<uint32_t> missing)
    {
        constexpr uint32_t kFooterId = 0x33767470;
        const uint32_t blocks = (uint32_t)((flat.size() - 1) / blockSize + 1);
        ByteVector bytes(flat.begin(), flat.end());
        ByteVector bitmap((blocks + 7) / 8, 0);
        for (uint32_t block = 0; block < blocks; ++block)
            if (block != missing)
                bitmap[block / 8] |= (uint8_t)(1 << (block & 7));
        bytes.insert(bytes.end(), bitmap.begin(), bitmap.end());
        PutLe(bytes, kFooterId, 4);
        PutLe(bytes, 3, 4);
        PutLe(bytes, 12340, 4);
        PutLe(bytes, flat.size(), 8);
        PutLe(bytes, blockSize, 4);
        return bytes;
    }

    void CheckStreamContent(const ArchiveSource& source, const StreamFixture& content, uint64_t streamSize)
    {
        const MpqArchive reader = MpqArchive::OpenForList(source);
        BOOST_TEST(reader.Facts().readOnly);
        BOOST_TEST(reader.Format() == 2);
        BOOST_TEST((ReadEntry(reader, { kStreamFileName }) == content.inner));
        BOOST_TEST((ReadEntry(reader, { "noise.bin" }) == content.noise));
        const std::vector<ArchiveRecord> records = mpq::ListEntries(reader, "");
        BOOST_TEST(NamesOf(records) == "(attributes)|(listfile)|dir\\inner.txt|noise.bin");

        GameFileSystem view;
        view.OpenArchive(source);
        BOOST_TEST(Joined(view.Files()) == "dir\\inner.txt|noise.bin");
        BOOST_TEST((view.Read(std::string(kStreamFileName)) == std::optional(content.inner)));

        const ArchiveSummary summary = mpq::ReadArchiveSummary(source);
        BOOST_TEST(summary.files == 2u);
        BOOST_TEST(summary.unnamed == 0u);
        BOOST_TEST(summary.facts.readOnly);
        BOOST_TEST(summary.fileSize == streamSize);

        const VerifyReport report = mpq::VerifyArchive(source, NoProgress);
        BOOST_TEST(ErrorsOf(report) == "");
        BOOST_TEST(report.checked >= 2u);
        BOOST_TEST(report.unnamed == 0u);
    }
}

BOOST_AUTO_TEST_SUITE(niche_stream_part)

BOOST_AUTO_TEST_CASE(a_whole_part_file_reads_like_the_flat_archive)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    const fs::path part = folder / "whole.MPQ.part";
    WriteDisk(part, PartContainer(flat, 0x4000));
    CheckStreamContent(SourceWith(part, STREAM_PROVIDER_PARTIAL), content, flat.size());
}

BOOST_AUTO_TEST_CASE(any_block_size_that_is_a_power_of_two_reads_alike)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    for (uint32_t blockSize : { 0x200u, 0x1000u, 0x4000u, 0x10000u, 0x100000u })
    {
        BOOST_TEST_CONTEXT(blockSize)
        {
            const fs::path part = folder / fmt::format("blocks-{}.part", blockSize);
            WriteDisk(part, PartContainer(flat, blockSize));
            const MpqArchive reader = MpqArchive::OpenForList(SourceWith(part, STREAM_PROVIDER_PARTIAL));
            BOOST_TEST((ReadEntry(reader, { "noise.bin" }) == content.noise));
            BOOST_TEST((ReadEntry(reader, { kStreamFileName }) == content.inner));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_missing_block_fails_the_read_of_that_file_only)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    const uint64_t noiseAt = (uint64_t)(std::search(flat.begin(), flat.end(), content.noise.begin() + 100, content.noise.begin() + 164) - flat.begin());
    constexpr uint32_t kBlockSize = 0x1000;
    const uint32_t missing = (uint32_t)((noiseAt + 20000) / kBlockSize);
    const fs::path part = folder / "holed.part";
    WriteDisk(part, PartContainer(flat, kBlockSize, std::span(&missing, 1)));
    const ArchiveSource source = SourceWith(part, STREAM_PROVIDER_PARTIAL);

    const MpqArchive reader = MpqArchive::OpenForList(source);
    BOOST_TEST((ReadEntry(reader, { kStreamFileName }) == content.inner));
    std::optional<ArchiveFile> holed = reader.OpenVariant({ "noise.bin" });
    BOOST_REQUIRE(holed.has_value());
    BOOST_TEST((FailureOf([&] { holed->ReadAll(); }) == Failure::DecodeFailed));

    GameFileSystem view;
    view.OpenArchive(source);
    BOOST_TEST(Joined(view.Files()) == "dir\\inner.txt|noise.bin");
    BOOST_TEST((view.Read("noise.bin") == std::nullopt));
    BOOST_TEST((view.Read(std::string(kStreamFileName)) == std::optional(content.inner)));

    const VerifyReport report = mpq::VerifyArchive(source, NoProgress);
    BOOST_TEST(report.notDownloaded == 1u);
    BOOST_TEST(ErrorsOf(report) == "(block map): blocks not downloaded: 1");
    BOOST_TEST(report.checked >= 1u);
}

BOOST_AUTO_TEST_CASE(a_part_file_without_its_header_or_tables_does_not_open)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    constexpr uint32_t kBlockSize = 0x1000;
    const uint32_t lastBlock = (uint32_t)((flat.size() - 1) / kBlockSize);
    for (const uint32_t missing : { 0u, lastBlock })
    {
        BOOST_TEST_CONTEXT(missing)
        {
            const fs::path part = folder / fmt::format("noheader-{}.part", missing);
            WriteDisk(part, PartContainer(flat, kBlockSize, std::span(&missing, 1)));
            BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(SourceWith(part, STREAM_PROVIDER_PARTIAL)); }));
        }
    }
}

BOOST_AUTO_TEST_CASE(broken_part_headers_are_refused)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    const ByteVector good = PartContainer(flat, 0x1000);
    constexpr size_t kVersionAt = 0;
    constexpr size_t kBuildAt = 4;
    constexpr size_t kSizeAt = 0x28;
    constexpr size_t kBlockSizeAt = 0x30;

    struct Damage
    {
        std::string_view what;
        std::function<void(ByteVector&)> apply;
    };
    const Damage damages[] = {
        { "other version", [](ByteVector& bytes) { SetU32(bytes, kVersionAt, 1); } },
        { "build is not a number", [](ByteVector& bytes) { bytes[kBuildAt] = 'x'; } },
        { "zero block size", [](ByteVector& bytes) { SetU32(bytes, kBlockSizeAt, 0); } },
        { "block size not a power of two", [](ByteVector& bytes) { SetU32(bytes, kBlockSizeAt, 0x1001); } },
        { "stream of no bytes", [](ByteVector& bytes) { SetU64(bytes, kSizeAt, 0); } },
        { "map larger than the file", [](ByteVector& bytes) { SetU64(bytes, kSizeAt, 1ull << 40); } },
        { "block count past 32 bits", [](ByteVector& bytes) { SetU64(bytes, kSizeAt, 0x1000ull << 32); } },
        { "map size past 32 bits", [](ByteVector& bytes) { SetU64(bytes, kSizeAt, 0x1000ull * 0x33333334ull); } },
        { "truncated to the header", [](ByteVector& bytes) { bytes.resize(0x34); } },
        { "truncated in the map", [](ByteVector& bytes) { bytes.resize(0x34 + kPartEntryBytes); } },
    };
    for (const Damage& damage : damages)
    {
        BOOST_TEST_CONTEXT(damage.what)
        {
            ByteVector bytes = good;
            damage.apply(bytes);
            const fs::path part = folder / "broken.part";
            WriteDisk(part, bytes);
            BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(SourceWith(part, STREAM_PROVIDER_PARTIAL)); }));
        }
    }
}

BOOST_AUTO_TEST_CASE(map_entries_pointing_past_the_file_fail_the_read)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    const uint64_t noiseAt = (uint64_t)(std::search(flat.begin(), flat.end(), content.noise.begin() + 100, content.noise.begin() + 164) - flat.begin());
    constexpr uint32_t kBlockSize = 0x1000;
    ByteVector bytes = PartContainer(flat, kBlockSize);
    SetU64(bytes, 0x34 + (noiseAt + 20000) / kBlockSize * kPartEntryBytes + 4, 1ull << 50);
    const fs::path part = folder / "wild.part";
    WriteDisk(part, bytes);
    const MpqArchive reader = MpqArchive::OpenForList(SourceWith(part, STREAM_PROVIDER_PARTIAL));
    BOOST_TEST((ReadEntry(reader, { kStreamFileName }) == content.inner));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { ReadEntry(reader, { "noise.bin" }); }));
}

BOOST_AUTO_TEST_CASE(a_part_file_opened_as_a_plain_archive_does_not_crash)
{
    const StreamFixture content;
    TempFolder folder;
    const fs::path part = folder / "plain.part";
    WriteDisk(part, PartContainer(FlatArchiveBytes(folder, content), 0x1000));
    const std::optional<Failure> failure = FailureOf([&] { MpqArchive::OpenForList({ part }).Records(); });
    BOOST_TEST((!failure.has_value() || *failure == Failure::DecodeFailed));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_stream_block4)

BOOST_AUTO_TEST_CASE(a_short_stream_in_one_file_reads_by_the_name_of_the_set_and_of_its_first_file)
{
    const StreamFixture content;
    TempFolder folder;
    const fs::path base = folder / "set.MPQ";
    const ByteVector flat = FlatArchiveBytes(folder, content);
    WriteBlock4(base, flat);
    BOOST_TEST(fs::exists(fs::path(base) += ".0"));
    BOOST_TEST(!fs::exists(fs::path(base) += ".1"));
    CheckStreamContent(SourceWith(base, STREAM_PROVIDER_BLOCK4), content, flat.size());
    CheckStreamContent(SourceWith(fs::path(base) += ".0", STREAM_PROVIDER_BLOCK4), content, flat.size());
}

BOOST_AUTO_TEST_CASE(a_stream_goes_on_in_the_next_file)
{
    constexpr size_t kPastFirstFile = kBlock4Data * kBlock4PerFile + 123456;
    const ByteVector big = NoiseBytes(kPastFirstFile);
    const ByteVector text = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path flat = folder / "big.mpq";
    WriteArchiveFile(flat, { { "text.txt", text } });
    {
        MpqArchive archive = MpqArchive::OpenForEdit(flat);
        AddBytes(archive, { "big.bin" }, big, "stored");
        archive.Finish();
    }
    const fs::path base = folder / "big-set.mpq";
    WriteBlock4(base, ReadDisk(flat));
    BOOST_TEST(fs::file_size(fs::path(base) += ".0") == kBlock4PerFile * (kBlock4Data + kBlock4Hash));
    BOOST_TEST(fs::exists(fs::path(base) += ".1"));
    BOOST_TEST(!fs::exists(fs::path(base) += ".2"));

    {
        const MpqArchive reader = MpqArchive::OpenForList(SourceWith(base, STREAM_PROVIDER_BLOCK4));
        BOOST_TEST((ReadEntry(reader, { "big.bin" }) == big));
        BOOST_TEST((ReadEntry(reader, { "text.txt" }) == text));
    }
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive(SourceWith(base, STREAM_PROVIDER_BLOCK4), NoProgress)) == "");

    fs::remove(fs::path(base) += ".1");
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(SourceWith(base, STREAM_PROVIDER_BLOCK4)); }));
}

BOOST_AUTO_TEST_CASE(damage_in_a_block_is_found_by_the_sums_of_the_archive)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    const fs::path base = folder / "damaged.mpq";
    WriteBlock4(base, flat);
    const fs::path first = fs::path(base) += ".0";
    const uint64_t noiseAt = (uint64_t)(std::search(flat.begin(), flat.end(), content.noise.begin() + 100, content.noise.begin() + 164) - flat.begin());
    const uint64_t streamOffset = noiseAt + 200;
    FlipDiskByte(first, streamOffset / kBlock4Data * (kBlock4Data + kBlock4Hash) + streamOffset % kBlock4Data);

    const ArchiveSource source = SourceWith(base, STREAM_PROVIDER_BLOCK4);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive(source, NoProgress)).find("noise.bin") != std::string::npos);
    const MpqArchive reader = MpqArchive::OpenForList(source);
    BOOST_TEST((ReadEntry(reader, { "noise.bin" }) != content.noise));
    BOOST_TEST((ReadEntry(reader, { kStreamFileName }) == content.inner));
}

BOOST_AUTO_TEST_CASE(stormlib_does_not_look_at_the_md5_after_a_block)
{
    const StreamFixture content;
    TempFolder folder;
    const fs::path base = folder / "md5.mpq";
    const ByteVector flat = FlatArchiveBytes(folder, content);
    WriteBlock4(base, flat);
    FlipDiskByte(fs::path(base) += ".0", kBlock4Data + 3);
    CheckStreamContent(SourceWith(base, STREAM_PROVIDER_BLOCK4), content, flat.size());
}

BOOST_AUTO_TEST_CASE(sets_of_a_wrong_shape_are_refused)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    const fs::path base = folder / "shape.mpq";
    WriteBlock4(base, flat);
    const fs::path first = fs::path(base) += ".0";
    const ByteVector good = ReadDisk(first);
    const ArchiveSource source = SourceWith(base, STREAM_PROVIDER_BLOCK4);

    for (size_t tail : { 1u, 5u, 0x1Fu, 0x20u })
    {
        BOOST_TEST_CONTEXT(tail)
        {
            ByteVector bytes(good.begin(), good.begin() + (good.size() / (kBlock4Data + kBlock4Hash)) * (kBlock4Data + kBlock4Hash));
            bytes.resize(bytes.size() + tail, 0x41);
            WriteDisk(first, bytes);
            BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(source); }));
        }
    }

    WriteDisk(first, {});
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(source); }));
    fs::remove(first);
    BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForList(source); }));
}

BOOST_AUTO_TEST_CASE(a_first_file_past_its_limit_is_refused)
{
    TempFolder folder;
    const fs::path base = folder / "over.mpq";
    constexpr uint64_t kPastLimit = kBlock4PerFile * (kBlock4Data + kBlock4Hash) + (kBlock4Data + kBlock4Hash) * 4;
    {
        const fs::path built = folder / "built.mpq";
        WriteArchiveFile(built, { { "a", TextBytes("a") } });
        ByteVector bytes(ReadDisk(built));
        bytes.resize(kBlock4Data, 0);
        ByteVector first = Concatenated(bytes, TextBytes("00000000000000000000000000000000"));
        WriteDisk(fs::path(base) += ".0", first);
        std::filesystem::resize_file(fs::path(base) += ".0", kPastLimit);
    }
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(SourceWith(base, STREAM_PROVIDER_BLOCK4)); }));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_stream_mpqe)

BOOST_AUTO_TEST_CASE(an_encrypted_archive_reads_with_any_of_the_known_codes)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    for (std::string_view code : kKnownAuthCodes)
    {
        BOOST_TEST_CONTEXT(code)
        {
            ByteVector bytes = flat;
            CryptMpqeChunks(bytes, code);
            BOOST_TEST(!std::equal(bytes.begin(), bytes.begin() + 4, flat.begin()));
            const fs::path path = folder / fmt::format("{}.mpqe", code);
            WriteDisk(path, bytes);
            CheckStreamContent(SourceWith(path, STREAM_PROVIDER_MPQE), content, flat.size());
        }
    }
}

BOOST_AUTO_TEST_CASE(a_size_that_is_not_a_whole_number_of_chunks_reads_too)
{
    const StreamFixture content;
    TempFolder folder;
    ByteVector bytes = FlatArchiveBytes(folder, content);
    bytes.resize(bytes.size() + 13, 0);
    BOOST_TEST(bytes.size() % kMpqeChunk != 0u);
    CryptMpqeChunks(bytes, kKnownAuthCodes[0]);
    const fs::path path = folder / "odd.mpqe";
    WriteDisk(path, bytes);
    const MpqArchive reader = MpqArchive::OpenForList(SourceWith(path, STREAM_PROVIDER_MPQE));
    BOOST_TEST((ReadEntry(reader, { "noise.bin" }) == content.noise));
}

BOOST_AUTO_TEST_CASE(an_unknown_code_and_a_short_file_are_refused)
{
    const StreamFixture content;
    TempFolder folder;
    ByteVector bytes = FlatArchiveBytes(folder, content);
    CryptMpqeChunks(bytes, "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
    const fs::path path = folder / "unknown.mpqe";
    WriteDisk(path, bytes);
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(SourceWith(path, STREAM_PROVIDER_MPQE)); }));

    bytes.resize(kMpqeChunk - 1);
    WriteDisk(path, bytes);
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(SourceWith(path, STREAM_PROVIDER_MPQE)); }));
}

BOOST_AUTO_TEST_CASE(damage_in_an_encrypted_archive_is_found_by_its_sums)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    ByteVector bytes = flat;
    CryptMpqeChunks(bytes, kKnownAuthCodes[1]);
    const uint64_t noiseAt = (uint64_t)(std::search(flat.begin(), flat.end(), content.noise.begin() + 100, content.noise.begin() + 164) - flat.begin());
    bytes[noiseAt + 200] ^= 0x10;
    const fs::path path = folder / "damaged.mpqe";
    WriteDisk(path, bytes);
    const ArchiveSource source = SourceWith(path, STREAM_PROVIDER_MPQE);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive(source, NoProgress)).find("noise.bin") != std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_stream_flags)

BOOST_AUTO_TEST_CASE(stormlib_takes_the_providers_as_numbers_so_two_of_them_are_a_third)
{
    BOOST_TEST((STREAM_PROVIDER_PARTIAL | STREAM_PROVIDER_MPQE) == STREAM_PROVIDER_BLOCK4);
    const StreamFixture content;
    TempFolder folder;
    const fs::path base = folder / "set.mpq";
    WriteBlock4(base, FlatArchiveBytes(folder, content));
    const MpqArchive reader = MpqArchive::OpenForList(SourceWith(base, STREAM_PROVIDER_PARTIAL | STREAM_PROVIDER_MPQE));
    BOOST_TEST((ReadEntry(reader, { "noise.bin" }) == content.noise));
}

BOOST_AUTO_TEST_CASE(stream_flags_go_with_the_other_open_flags)
{
    const StreamFixture content;
    TempFolder folder;
    const fs::path part = folder / "flags.part";
    WriteDisk(part, PartContainer(FlatArchiveBytes(folder, content), 0x1000));
    for (const uint32_t extra : { (uint32_t)MPQ_OPEN_CHECK_SECTOR_CRC, (uint32_t)MPQ_OPEN_NO_HEADER_SEARCH, (uint32_t)MPQ_OPEN_NO_LISTFILE })
    {
        BOOST_TEST_CONTEXT(extra)
        {
            const MpqArchive reader = MpqArchive::OpenForList(SourceWith(part, STREAM_PROVIDER_PARTIAL | extra));
            BOOST_TEST((ReadEntry(reader, { "noise.bin" }) == content.noise));
        }
    }
    const MpqArchive forced = MpqArchive::OpenForList(SourceWith(part, STREAM_PROVIDER_PARTIAL | MPQ_OPEN_FORCE_MPQ_V1));
    BOOST_TEST(forced.Format() == 1);
    BOOST_TEST((ReadEntry(forced, { "noise.bin" }) == content.noise));
}

BOOST_AUTO_TEST_CASE(a_file_opened_for_editing_cannot_be_written_under_a_stream_flag)
{
    BOOST_TEST(!mpq::OpenFlagsAllowEditing(STREAM_PROVIDER_PARTIAL | MPQ_OPEN_CHECK_SECTOR_CRC));
    BOOST_TEST(!mpq::OpenFlagsAllowEditing(MPQ_OPEN_FORCE_MPQ_V1 | MPQ_OPEN_NO_HEADER_SEARCH));

    const StreamFixture content;
    TempFolder folder;
    const fs::path part = folder / "read-only.part";
    WriteDisk(part, PartContainer(FlatArchiveBytes(folder, content), 0x1000));
    MpqArchive reader = MpqArchive::OpenForList(SourceWith(part, STREAM_PROVIDER_PARTIAL));
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { AddBytes(reader, { "new" }, TextBytes("new")); }));
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { reader.Compact([](uint64_t, uint64_t) {}); }));
}

BOOST_AUTO_TEST_CASE(a_name_stormlib_would_take_for_a_stream_description_is_no_file)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    const fs::path plain = folder / "plain.mpq";
    WriteDisk(plain, flat);
    const fs::path mirror = folder / "mirror.mpq";
    const auto fails = [](const fs::path& path) {
        BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForList({ path }); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForRead({ path }); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForVerify({ path }); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForEdit(path); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForNames(path); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::Create(path, Room()); }));
    };
    fails(mpq::PathFromUtf8(fmt::format("{}*{}", mpq::PathToUtf8(mirror), mpq::PathToUtf8(plain))));
    BOOST_TEST(!fs::exists(mirror));
    for (const std::string_view prefix : { "part-file:", "mpqe-file:", "blk4-file:", "flat-file:", "file:", "map:", "http:" })
        fails(mpq::PathFromUtf8(fmt::format("{}{}", prefix, mpq::PathToUtf8(plain))));

    ArchiveSource chained{ plain };
    chained.patches = { mpq::PathFromUtf8(fmt::format("part-file:{}", mpq::PathToUtf8(plain))) };
    BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForList(chained); }));
    BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ plain }), { "noise.bin" }) == content.noise));
}

BOOST_AUTO_TEST_CASE(a_number_that_is_no_stream_provider_is_refused)
{
    const StreamFixture content;
    TempFolder folder;
    const fs::path plain = folder / "plain.mpq";
    WriteDisk(plain, FlatArchiveBytes(folder, content));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(SourceWith(plain, 0x40)); }));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(SourceWith(plain, 0xF0)); }));
}

BOOST_AUTO_TEST_CASE(a_file_with_a_trailing_block_bitmap_reads_what_it_holds)
{
    const StreamFixture content;
    TempFolder folder;
    const ByteVector flat = FlatArchiveBytes(folder, content);
    constexpr uint32_t kBlockSize = 0x1000;
    const uint32_t blocks = (uint32_t)((flat.size() - 1) / kBlockSize + 1);
    const auto withBitmap = [&](std::optional<uint32_t> missing) { return WithBlockMap(flat, kBlockSize, missing); };

    const fs::path whole = folder / "bitmap.mpq";
    WriteDisk(whole, withBitmap(std::nullopt));
    CheckStreamContent({ whole }, content, flat.size());
    {
        const MpqArchive forced = MpqArchive::OpenForList(SourceWith(whole, MPQ_OPEN_FORCE_MPQ_V1));
        BOOST_TEST((ReadEntry(forced, { "noise.bin" }) == content.noise));
    }

    const uint64_t noiseAt = (uint64_t)(std::search(flat.begin(), flat.end(), content.noise.begin() + 100, content.noise.begin() + 164) - flat.begin());
    const fs::path holed = folder / "bitmap-holed.mpq";
    WriteDisk(holed, withBitmap((uint32_t)((noiseAt + 20000) / kBlockSize)));
    {
        const MpqArchive reader = MpqArchive::OpenForList({ holed });
        BOOST_TEST((ReadEntry(reader, { kStreamFileName }) == content.inner));
        BOOST_TEST(Refused(Failure::DecodeFailed, [&] { ReadEntry(reader, { "noise.bin" }); }));
        const ArchiveFacts facts = reader.Facts();
        BOOST_TEST(facts.blocks == blocks);
        BOOST_TEST(facts.missingBlocks == 1u);
        BOOST_TEST(mpq::IsDamaged(facts));
        GameFileSystem view;
        view.OpenArchive({ holed });
        BOOST_TEST(mpq::SelectFiles(view, [](std::string_view) { return true; }).skipped.lost == 1u);
    }
    const VerifyReport report = mpq::VerifyArchive({ holed }, NoProgress);
    BOOST_TEST(report.notDownloaded == 1u);
    BOOST_TEST(ErrorsOf(report) == "(block map): blocks not downloaded: 1");
    BOOST_TEST(report.checked >= 1u);

    const fs::path noTables = folder / "bitmap-no-tables.mpq";
    WriteDisk(noTables, withBitmap(blocks - 1));
    try
    {
        MpqArchive::OpenForList({ noTables });
        BOOST_TEST(false, "an archive without its tables opened");
    }
    catch (const mpq::ArchiveError& error)
    {
        BOOST_TEST((error.Reason() == Failure::DecodeFailed));
        BOOST_TEST(Has(error.what(), "1 of its "));
        BOOST_TEST(Has(error.what(), "not downloaded"));
    }

    for (const fs::path& path : { whole, holed })
    {
        BOOST_TEST(Refused(Failure::BadUsage, [&] { MpqArchive::OpenForEdit(path); }));
        try
        {
            mpq::TargetAllowingUnnamed(path);
            BOOST_TEST(false, "an archive with a map of blocks is a target");
        }
        catch (const mpq::ArchiveError& error)
        {
            BOOST_TEST((error.Reason() == Failure::BadUsage));
            BOOST_TEST(Has(error.what(), "create and copy"));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_patch_file_that_reads_past_its_end_into_a_missing_block_is_not_downloaded)
{
    constexpr uint32_t kBlockSize = 0x1000;
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector after = MidVersion(before);
    const ByteVector patch = BsdiffPatch(before, after);
    ByteVector entry;
    PutLe(entry, kPatchInfoBytes, 4);
    PutLe(entry, MPQ_PATCH_INFO_VALID, 4);
    PutLe(entry, patch.size(), 4);
    const std::array<uint8_t, 16> md5 = Md5Of(patch);
    entry.insert(entry.end(), md5.begin(), md5.end());
    entry.insert(entry.end(), patch.begin(), patch.end());

    TempFolder folder;
    const fs::path path = folder / "flat.mpq";
    const ByteVector filler = NoiseBytes(3 * kBlockSize);
    const auto build = [&](size_t padding) {
        fs::remove(path);
        BuildArchive(path, Room(), [&](MpqArchive& archive) {
            AddBytes(archive, { "pad.bin" }, NoiseBytes(padding, 3), "stored");
            AddBytes(archive, { kPatched }, entry, "stored-single");
            AddBytes(archive, { "filler.bin" }, filler, "stored");
        });
    };
    build(100);
    RawArchive first(path);
    const uint32_t end = first.Block(kPatched).position + first.Block(kPatched).packed;
    build(100 + (kBlockSize - end % kBlockSize) % kBlockSize);
    RawArchive raw(path);
    BlockEntry& block = raw.Block(kPatched);
    BOOST_REQUIRE((block.position + block.packed) % kBlockSize == 0u);
    const uint32_t nextBlock = (block.position + block.packed) / kBlockSize;
    block.flags |= MPQ_FILE_PATCH_FILE;
    block.size = (uint32_t)after.size();
    raw.Save(path);

    const fs::path holed = folder / "holed.mpq";
    WriteDisk(holed, WithBlockMap(ReadDisk(path), kBlockSize, nextBlock));
    const VerifyReport report = mpq::VerifyArchive({ holed }, NoProgress);
    BOOST_TEST(ErrorsOf(report) == "(block map): blocks not downloaded: 1");
    BOOST_TEST(report.notDownloaded == 2u);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_embedded_archive)

namespace
{
    ByteVector PrefixWithoutHeaders(size_t size)
    {
        ByteVector prefix = NoiseBytes(size, 77);
        for (size_t at = 0; at < size; at += 0x200)
            prefix[at] = 0;
        return prefix;
    }

    void CheckPrefixSurvivesEdits(const fs::path& path, std::span<const uint8_t> prefix, std::span<const uint8_t> kept, uint64_t headerOffset)
    {
        const auto prefixIsWhole = [&] {
            std::ifstream file(path, std::ios::binary);
            ByteVector head(prefix.size());
            file.read((char*)head.data(), (std::streamsize)head.size());
            return std::equal(prefix.begin(), prefix.end(), head.begin());
        };
        {
            MpqArchive edited = MpqArchive::OpenForEdit(path);
            BOOST_TEST(edited.Facts().headerOffset == headerOffset);
            AddBytes(edited, { "added" }, TextBytes("added"));
            edited.Finish();
        }
        BOOST_TEST(prefixIsWhole());
        {
            MpqArchive edited = MpqArchive::OpenForEdit(path);
            edited.Rename({ "added" }, "renamed");
            edited.Compact([](uint64_t, uint64_t) {});
            edited.Finish();
        }
        BOOST_TEST(prefixIsWhole());
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        BOOST_TEST(reader.Facts().headerOffset == headerOffset);
        BOOST_TEST((ReadEntry(reader, { "kept" }) == ByteVector(kept.begin(), kept.end())));
        BOOST_TEST((ReadEntry(reader, { "renamed" }) == TextBytes("added")));
        BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
    }

    void WriteKeptArchive(const fs::path& path, std::span<const uint8_t> kept)
    {
        WriteArchiveFile(path, { { "kept", ByteVector(kept.begin(), kept.end()) } });
    }
}

BOOST_AUTO_TEST_CASE(prefixes_on_0x200_of_any_size_read_and_stay_whole_through_edits)
{
    const ByteVector kept = NoiseBytes(9000);
    TempFolder folder;
    const fs::path plain = folder / "plain.mpq";
    WriteKeptArchive(plain, kept);
    const ByteVector archive = ReadDisk(plain);
    for (const size_t size : { size_t(0x200), size_t(0x1000), size_t(0x100000), size_t(0x08000000 - 0x200) })
    {
        BOOST_TEST_CONTEXT(size)
        {
            const ByteVector prefix = PrefixWithoutHeaders(size);
            const fs::path path = folder / "self.exe";
            WriteDisk(path, Concatenated(prefix, archive));
            const ArchiveFacts facts = MpqArchive::OpenForList({ path }).Facts();
            BOOST_TEST(facts.headerOffset == size);
            BOOST_TEST(facts.userDataSize == 0u);
            CheckPrefixSurvivesEdits(path, prefix, kept, size);
        }
    }
}

BOOST_AUTO_TEST_CASE(stormlib_searches_128_mib_on_0x200_steps_only)
{
    TempFolder folder;
    const fs::path plain = folder / "plain.mpq";
    WriteKeptArchive(plain, NoiseBytes(100));
    const ByteVector archive = ReadDisk(plain);
    for (const size_t size : { size_t(0x08000000), size_t(0x100), size_t(0x201) })
    {
        BOOST_TEST_CONTEXT(size)
        {
            const fs::path path = folder / "hidden.exe";
            WriteDisk(path, Concatenated(PrefixWithoutHeaders(size), archive));
            BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList({ path }); }));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_fake_header_in_the_prefix_does_not_hide_the_archive)
{
    const ByteVector kept = NoiseBytes(100);
    TempFolder folder;
    const fs::path plain = folder / "plain.mpq";
    WriteKeptArchive(plain, kept);
    ByteVector prefix = PrefixWithoutHeaders(0x400);
    std::copy_n("MPQ\x1A", 4, prefix.begin() + 0x200);
    SetU32(prefix, 0x200 + 4, 0x20);
    SetU32(prefix, 0x200 + kHeaderFormatAt, 0);
    SetU32(prefix, 0x200 + kHeaderHashPosAt, 0x7FFFFFF0);
    SetU32(prefix, 0x200 + kHeaderBlockPosAt, 0x7FFFFFF0);
    const fs::path path = folder / "fake.exe";
    WriteDisk(path, Concatenated(prefix, ReadDisk(plain)));
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST(reader.Facts().headerOffset == 0x400u);
    BOOST_TEST((ReadEntry(reader, { "kept" }) == kept));
}

BOOST_AUTO_TEST_CASE(a_prefix_without_user_data_shows_no_offset_of_user_data)
{
    constexpr uint32_t kPrefix = 0x400;
    TempFolder folder;
    const fs::path plain = folder / "plain.mpq";
    WriteKeptArchive(plain, NoiseBytes(9000));
    const fs::path path = folder / "sfx.bin";
    WriteDisk(path, Concatenated(PrefixWithoutHeaders(kPrefix), ReadDisk(plain)));
    const ArchiveFacts facts = MpqArchive::OpenForList({ path }).Facts();
    BOOST_TEST(facts.headerOffset == kPrefix);
    BOOST_TEST(facts.userDataSize == 0u);
    BOOST_TEST(facts.userDataOffset == 0u);
}

BOOST_AUTO_TEST_CASE(user_data_behind_a_prefix_is_found_and_stays_whole)
{
    const ByteVector kept = NoiseBytes(9000);
    TempFolder folder;
    const fs::path plain = folder / "plain.mpq";
    WriteKeptArchive(plain, kept);
    constexpr uint32_t kPrefix = 0x400;
    constexpr uint32_t kUserBlock = 0x600;
    constexpr uint32_t kUserBytes = 0x500;
    ByteVector head = PrefixWithoutHeaders(kPrefix);
    PutText(head, "MPQ\x1B");
    PutLe(head, kUserBytes, 4);
    PutLe(head, kUserBlock, 4);
    PutLe(head, 16, 4);
    head.resize(kPrefix + kUserBlock, 0x5A);
    const fs::path path = folder / "user.bin";
    WriteDisk(path, Concatenated(head, ReadDisk(plain)));

    const ArchiveFacts facts = MpqArchive::OpenForList({ path }).Facts();
    BOOST_TEST(facts.userDataOffset == kPrefix);
    BOOST_TEST(facts.headerOffset == kPrefix + kUserBlock);
    BOOST_TEST(facts.userDataSize == kUserBytes);
    CheckPrefixSurvivesEdits(path, head, kept, kPrefix + kUserBlock);
    BOOST_TEST(mpq::ReadArchiveSummary({ path }).facts.userDataSize == kUserBytes);
}

BOOST_AUTO_TEST_CASE(the_header_search_flag_still_follows_user_data_at_the_start)
{
    const ByteVector kept = NoiseBytes(100);
    TempFolder folder;
    const fs::path plain = folder / "plain.mpq";
    WriteKeptArchive(plain, kept);
    constexpr uint32_t kUserBlock = 0x200;
    ByteVector head;
    PutText(head, "MPQ\x1B");
    PutLe(head, kUserBlock - 16, 4);
    PutLe(head, kUserBlock, 4);
    PutLe(head, 16, 4);
    head.resize(kUserBlock, 0x11);
    const fs::path path = folder / "user.bin";
    WriteDisk(path, Concatenated(head, ReadDisk(plain)));
    const MpqArchive reader = MpqArchive::OpenForList(SourceWith(path, MPQ_OPEN_NO_HEADER_SEARCH));
    BOOST_TEST(reader.Facts().headerOffset == kUserBlock);
    BOOST_TEST((ReadEntry(reader, { "kept" }) == kept));
}

BOOST_AUTO_TEST_CASE(maps_and_the_v1_flag_do_not_look_at_user_data)
{
    const ByteVector kept = NoiseBytes(100);
    TempFolder folder;
    const fs::path plain = folder / "plain.mpq";
    WriteKeptArchive(plain, kept);
    constexpr uint32_t kUserBlock = 0x400;
    ByteVector head;
    PutText(head, "MPQ\x1B");
    PutLe(head, kUserBlock - 16, 4);
    PutLe(head, kUserBlock, 4);
    PutLe(head, 16, 4);
    head.resize(kUserBlock, 0x11);
    const ByteVector bytes = Concatenated(head, ReadDisk(plain));

    const fs::path map = folder / "map.w3x";
    WriteDisk(map, bytes);
    const ArchiveFacts mapFacts = MpqArchive::OpenForList({ map }).Facts();
    BOOST_TEST(mapFacts.headerOffset == kUserBlock);
    BOOST_TEST(mapFacts.userDataSize == 0u);
    BOOST_TEST(mapFacts.userDataOffset == 0u);

    const fs::path other = folder / "other.bin";
    WriteDisk(other, bytes);
    const MpqArchive forced = MpqArchive::OpenForList(SourceWith(other, MPQ_OPEN_FORCE_MPQ_V1));
    BOOST_TEST(forced.Facts().headerOffset == kUserBlock);
    BOOST_TEST(forced.Facts().userDataSize == 0u);
    BOOST_TEST((ReadEntry(forced, { "kept" }) == kept));
}

BOOST_AUTO_TEST_CASE(wrong_user_data_leaves_the_header_search_to_find_the_archive)
{
    const ByteVector kept = NoiseBytes(100);
    TempFolder folder;
    const fs::path plain = folder / "plain.mpq";
    WriteKeptArchive(plain, kept);
    constexpr uint32_t kUserBlock = 0x400;
    struct Fields
    {
        std::string_view what;
        uint32_t size, headerAt, headerBytes;
    };
    const Fields cases[] = {
        { "header size larger than the data", 16, kUserBlock, 32 },
        { "data larger than the distance to the header", kUserBlock + 1, kUserBlock, 16 },
        { "header past the end of the file", 16, 0x7FFFFFFF, 16 },
        { "header not where it points", 16, 0x200, 16 },
    };
    for (const Fields& fields : cases)
    {
        BOOST_TEST_CONTEXT(fields.what)
        {
            ByteVector head;
            PutText(head, "MPQ\x1B");
            PutLe(head, fields.size, 4);
            PutLe(head, fields.headerAt, 4);
            PutLe(head, fields.headerBytes, 4);
            head.resize(kUserBlock, 0x11);
            const fs::path path = folder / "wrong.bin";
            WriteDisk(path, Concatenated(head, ReadDisk(plain)));
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST(reader.Facts().headerOffset == kUserBlock);
            BOOST_TEST(reader.Facts().userDataSize == 0u);
            BOOST_TEST((ReadEntry(reader, { "kept" }) == kept));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_format_version_faked_by_a_map_protector_opens_only_as_version_1)
{
    const ByteVector first = NoiseBytes(5000);
    const ByteVector second = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path built = folder / "built.mpq";
    BuildArchive(built, Room(1), [&](MpqArchive& archive) {
        AddBytes(archive, { "first" }, first, "stored");
        AddBytes(archive, { "second" }, second);
    });
    ByteVector bytes = ReadDisk(built);
    SetU16(bytes, kHeaderFormatAt, 1);
    SetU32(bytes, 4, 0x2C);
    const fs::path path = folder / "protected.mpq";
    WriteDisk(path, bytes);

    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList({ path }); }));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForEdit(path); }));

    const ArchiveSource forced = SourceWith(path, MPQ_OPEN_FORCE_MPQ_V1);
    {
        const MpqArchive reader = MpqArchive::OpenForList(forced);
        BOOST_TEST(reader.Format() == 1);
        BOOST_TEST(reader.Facts().readOnly);
        BOOST_TEST((ReadEntry(reader, { "first" }) == first));
        BOOST_TEST((ReadEntry(reader, { "second" }) == second));
    }
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive(forced, NoProgress)) == "");
    GameFileSystem view;
    view.OpenArchive(forced);
    BOOST_TEST(Joined(view.Files()) == "first|second");
    BOOST_TEST((view.Read("second") == std::optional(second)));

    const fs::path map = folder / "protected.w3x";
    WriteDisk(map, bytes);
    const MpqArchive reader = MpqArchive::OpenForList({ map });
    BOOST_TEST(reader.Format() == 1);
    BOOST_TEST((ReadEntry(reader, { "second" }) == second));
}

BOOST_AUTO_TEST_CASE(an_unknown_format_version_reads_as_a_malformed_version_1)
{
    const ByteVector kept = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path path = folder / "unknown.mpq";
    WriteArchiveFile(path, { { "kept", kept } }, 1);
    ByteVector bytes = ReadDisk(path);
    SetU16(bytes, kHeaderFormatAt, 0x77);
    WriteDisk(path, bytes);
    MpqArchive archive = MpqArchive::OpenForEdit(path);
    BOOST_TEST(archive.Format() == 1);
    BOOST_TEST(archive.Facts().readOnly);
    BOOST_TEST((ReadEntry(archive, { "kept" }) == kept));
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { AddBytes(archive, { "new" }, TextBytes("new")); }));
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.Compact([](uint64_t, uint64_t) {}); }));
}

BOOST_AUTO_TEST_CASE(a_sector_size_of_zero_in_a_foreign_header_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "zero.mpq";
    WriteArchiveFile(path, { { "kept", TextBytes("kept") } });
    ByteVector bytes = ReadDisk(path);
    SetU16(bytes, kHeaderSectorAt, 0);
    WriteDisk(path, bytes);
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList({ path }); }));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForEdit(path); }));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_patch_chain)

BOOST_AUTO_TEST_CASE(one_and_two_bsd0_patches_give_the_right_bytes)
{
    const ByteVector before = CompressibleBytes(20000);
    const ByteVector mid = MidVersion(before);
    const ByteVector after = FinalVersion(mid);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path first = folder / "first.mpq";
    const fs::path second = folder / "second.mpq";
    WriteBase(base, before);
    BuildArchive(first, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, before, mid); });
    BuildArchive(second, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, mid, after, "lzma"); });

    CheckPatchedFile({ base }, before);
    CheckPatchedFile(Chain(base, { first }), mid);
    CheckPatchedFile(Chain(base, { first, second }), after);

    const std::vector<ArchiveRecord> records = MpqArchive::OpenForList(Chain(base, { first })).Records();
    BOOST_TEST(FindRecord(records, kPatched)->patch);
    BOOST_TEST(!FindRecord(records, "kept.txt")->patch);

    TempFolder out;
    GameFileSystem view;
    view.OpenArchive(Chain(base, { first, second }));
    const mpq::ExtractReport report = mpq::ExtractFiles(view, mpq::SelectFiles(view, [](std::string_view) { return true; }), out.Path(), NoProgress);
    BOOST_TEST(report.written == 2u);
    BOOST_TEST((ReadDisk(out.Path() / "dir" / "a.bin") == after));
}

BOOST_AUTO_TEST_CASE(a_patch_made_against_another_version_fails_unless_a_later_one_fits_the_base)
{
    const ByteVector before = CompressibleBytes(20000);
    const ByteVector mid = MidVersion(before);
    const ByteVector after = FinalVersion(mid);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path first = folder / "first.mpq";
    const fs::path second = folder / "second.mpq";
    WriteBase(base, before);
    BuildArchive(first, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, before, mid); });
    BuildArchive(second, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, mid, after); });
    CheckPatchFails(Chain(base, { second }));
    // Patch_Process skips to the last patch in a row whose MD5 before patching is that of the version it has.
    CheckPatchedFile(Chain(base, { second, first }), mid);
}

BOOST_AUTO_TEST_CASE(patches_all_made_against_the_base_give_the_last_one)
{
    const ByteVector before = CompressibleBytes(20000);
    const ByteVector older = MidVersion(before);
    ByteVector newer = before;
    newer[3000] ^= 0x55;
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path first = folder / "first.mpq";
    const fs::path second = folder / "second.mpq";
    WriteBase(base, before);
    BuildArchive(first, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, before, older); });
    BuildArchive(second, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, before, newer); });
    CheckPatchedFile(Chain(base, { first, second }), newer);

    const fs::path bare = folder / "bare.mpq";
    ArchiveLayout noAttributes = Room();
    noAttributes.attributeColumns = 0;
    BuildArchive(bare, noAttributes, [&](MpqArchive& archive) {
        AddBytes(archive, { kPatched }, before);
        AddBytes(archive, { "kept.txt" }, TextBytes("kept"));
    });
    CheckPatchFails(Chain(bare, { first, second }));
}

BOOST_AUTO_TEST_CASE(markers_and_whole_files_in_patches_win_over_what_came_before)
{
    const ByteVector before = CompressibleBytes(20000);
    const ByteVector mid = MidVersion(before);
    const ByteVector whole = NoiseBytes(3000);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path patched = folder / "patched.mpq";
    const fs::path marked = folder / "marked.mpq";
    const fs::path replaced = folder / "replaced.mpq";
    WriteBase(base, before);
    BuildArchive(patched, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, before, mid); });
    BuildArchive(marked, Room(), [&](MpqArchive& archive) { archive.AddMarker({ kPatched }); });
    BuildArchive(replaced, Room(), [&](MpqArchive& archive) { AddBytes(archive, { kPatched }, whole); });

    {
        const ArchiveSource source = Chain(base, { patched, marked });
        const MpqArchive reader = MpqArchive::OpenForList(source);
        BOOST_TEST(!reader.OpenFile(kPatched).has_value());
        GameFileSystem view;
        view.OpenArchive(source);
        BOOST_TEST(Joined(view.Files()) == "kept.txt");
        BOOST_TEST(Joined(view.DeletedNames()) == std::string(kPatched));
        BOOST_TEST(view.FindDeletion(std::string(kPatched)) == 0);
        BOOST_TEST(view.FindDeletion("kept.txt") == -1);
        BOOST_TEST(Has(view.NotFoundMessage(std::string(kPatched)), "is deleted by marked.mpq"));
        BOOST_TEST(Has(view.NotFoundMessage(std::string(kPatched)), "a copy remains in base.mpq"));
    }
    CheckPatchedFile(Chain(base, { marked, replaced }), whole);
    CheckPatchedFile(Chain(base, { replaced }), whole);

    // OpenPatchedFile takes the last entry without the patch flag as the base, so a patch over a marker starts from nothing.
    const MpqArchive overMarker = MpqArchive::OpenForList(Chain(base, { marked, patched }));
    std::optional<ArchiveFile> file = overMarker.OpenFile(kPatched);
    BOOST_REQUIRE(file.has_value());
    BOOST_TEST(file->IsMarker());
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { file->ReadAll(); }));
}

BOOST_AUTO_TEST_CASE(a_file_that_is_only_in_a_patch_archive)
{
    const ByteVector before = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path patches = folder / "patches.mpq";
    WriteBase(base, before);
    BuildArchive(patches, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "whole.txt" }, TextBytes("whole"));
        AddRealPatch(archive, "orphan.bin", before, MidVersion(before));
    });
    const ArchiveSource source = Chain(base, { patches });
    const MpqArchive reader = MpqArchive::OpenForList(source);
    BOOST_TEST((reader.OpenFile("whole.txt")->ReadAll() == TextBytes("whole")));
    BOOST_TEST(!reader.OpenFile("orphan.bin").has_value());
    const std::vector<ArchiveRecord> records = reader.Records();
    BOOST_TEST(FindRecord(records, "whole.txt") != nullptr);
    BOOST_TEST(FindRecord(records, "orphan.bin") == nullptr);

    GameFileSystem view;
    view.OpenArchive(source);
    BOOST_TEST(Joined(view.Files()) == "dir\\a.bin|kept.txt|whole.txt");
    BOOST_TEST(view.OtherLocaleNames().empty());

    const MpqArchive alone = MpqArchive::OpenForList({ patches });
    const std::vector<ArchiveRecord> own = alone.Records();
    BOOST_TEST(FindRecord(own, "orphan.bin")->patch);
    BOOST_TEST(alone.OpenFile("orphan.bin")->IsPatch());
    BOOST_TEST((alone.OpenFile("orphan.bin")->ReadAll() == BsdiffPatch(before, MidVersion(before))));
}

BOOST_AUTO_TEST_CASE(stormlib_applies_a_copy_patch_as_copying_the_previous_version)
{
    const ByteVector before = CompressibleBytes(9000);
    ByteVector after = before;
    after[50] ^= 0x11;
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path same = folder / "same.mpq";
    const fs::path changing = folder / "changing.mpq";
    WriteBase(base, before);
    // ApplyFilePatch_COPY copies its source, not the data of the patch, then checks the MD5 the patch promises.
    CraftPatchEntry(same, kPatched, CopyPatch(before, before), (uint32_t)before.size());
    CraftPatchEntry(changing, kPatched, CopyPatch(before, after), (uint32_t)after.size());
    CheckPatchedFile(Chain(base, { same }), before);
    CheckPatchFails(Chain(base, { changing }));
}

BOOST_AUTO_TEST_CASE(wrong_md5s_fail_the_read_with_decode_failed)
{
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector mid = MidVersion(before);
    const ByteVector after = FinalVersion(mid);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    WriteBase(base, before);

    ByteVector badAfter = BsdiffPatch(before, mid);
    badAfter[kPatchMd5AfterAt] ^= 1;
    const fs::path firstBad = folder / "first-bad.mpq";
    BuildArchive(firstBad, Room(), [&](MpqArchive& archive) { archive.AddPatchFile({ kPatched }, mpq::MemoryContent(badAfter), mpq::ParseMethod("zlib"), 0); });
    CheckPatchFails(Chain(base, { firstBad }));

    const fs::path good = folder / "good.mpq";
    BuildArchive(good, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, before, mid); });
    ByteVector badSecond = BsdiffPatch(mid, after);
    badSecond[kPatchMd5AfterAt + 15] ^= 0x80;
    const fs::path secondBad = folder / "second-bad.mpq";
    BuildArchive(secondBad, Room(), [&](MpqArchive& archive) { archive.AddPatchFile({ kPatched }, mpq::MemoryContent(badSecond), mpq::ParseMethod("zlib"), 0); });
    CheckPatchFails(Chain(base, { good, secondBad }));

    ByteVector otherBase = before;
    otherBase[10] ^= 0x10;
    const fs::path other = folder / "other-base.mpq";
    WriteBase(other, otherBase);
    CheckPatchFails(Chain(other, { good }));

    TempFolder out;
    GameFileSystem view;
    view.OpenArchive(Chain(base, { firstBad }));
    const mpq::ExtractReport report = mpq::ExtractFiles(view, mpq::SelectFiles(view, [](std::string_view) { return true; }), out.Path(), NoProgress);
    BOOST_TEST(report.written == 1u);
    BOOST_REQUIRE(report.failures.size() == 1u);
    BOOST_TEST(report.failures[0].name == std::string(kPatched));
    BOOST_TEST(!fs::exists(out.Path() / "dir" / "a.bin"));
}

BOOST_AUTO_TEST_CASE(a_patch_that_changes_nothing)
{
    const ByteVector before = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path nothing = folder / "nothing.mpq";
    WriteBase(base, before);
    BuildArchive(nothing, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, before, before); });
    CheckPatchedFile(Chain(base, { nothing }), before);
}

BOOST_AUTO_TEST_CASE(a_broken_patch_header_fails_the_read_and_does_not_crash)
{
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector mid = MidVersion(before);
    const ByteVector good = BsdiffPatch(before, mid);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    WriteBase(base, before);

    struct Damage
    {
        std::string_view what;
        std::function<void(ByteVector&)> apply;
    };
    const Damage damages[] = {
        { "no signature", [](ByteVector& p) { p[0] ^= 1; } },
        { "no MD5 block", [](ByteVector& p) { p[0x10] ^= 1; } },
        { "no XFRM block", [](ByteVector& p) { p[0x38] ^= 1; } },
        { "unknown type", [](ByteVector& p) { std::copy_n("ABCD", 4, p.begin() + kPatchTypeAt); } },
        { "patch size of nothing", [](ByteVector& p) { SetU32(p, kPatchSizeOfDataAt, 0); } },
        { "patch size smaller than the header", [](ByteVector& p) { SetU32(p, kPatchSizeOfDataAt, 8); } },
        { "patch size of the header alone", [](ByteVector& p) { SetU32(p, kPatchSizeOfDataAt, kPatchHeaderBytes); } },
        { "patched size larger than the buffer", [](ByteVector& p) { SetU32(p, kPatchAfterAt, 0x7FFFFFFF); } },
        { "XFRM block smaller than its header", [](ByteVector& p) { SetU32(p, kPatchXfrmSizeAt, 4); } },
        { "XFRM block larger than the patch", [](ByteVector& p) { SetU32(p, kPatchXfrmSizeAt, 0x7FFFFFFF); } },
        { "cut to its header", [](ByteVector& p) { p.resize(kPatchHeaderBytes); } },
        { "cut inside its header", [](ByteVector& p) { p.resize(0x20); } },
        { "cut inside its data", [](ByteVector& p) { p.resize(kPatchHeaderBytes + 40); } },
    };
    for (const Damage& damage : damages)
    {
        BOOST_TEST_CONTEXT(damage.what)
        {
            ByteVector patch = good;
            damage.apply(patch);
            const fs::path broken = folder / "broken.mpq";
            fs::remove(broken);
            CraftPatchEntry(broken, kPatched, patch, (uint32_t)mid.size());
            CheckPatchFails(Chain(base, { broken }));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_patch_that_promises_more_bytes_than_it_has_still_applies)
{
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector mid = MidVersion(before);
    ByteVector patch = BsdiffPatch(before, mid);
    SetU32(patch, kPatchSizeOfDataAt, 0x1000000);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path promising = folder / "promising.mpq";
    WriteBase(base, before);
    CraftPatchEntry(promising, kPatched, patch, (uint32_t)mid.size());
    CheckPatchedFile(Chain(base, { promising }), mid);
}

BOOST_AUTO_TEST_CASE(a_broken_bsdiff_body_fails_the_read_and_does_not_crash)
{
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector after = MidVersion(before);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    WriteBase(base, before);

    const auto patchWith = [&](std::span<const uint8_t> diff) {
        ByteVector patch;
        PutText(patch, "PTCH");
        PutLe(patch, kPatchHeaderBytes + diff.size(), 4);
        PutLe(patch, before.size(), 4);
        PutLe(patch, after.size(), 4);
        PutText(patch, "MD5_");
        PutLe(patch, 0x28, 4);
        const std::array<uint8_t, 16> md5Before = Md5Of(before);
        const std::array<uint8_t, 16> md5After = Md5Of(after);
        patch.insert(patch.end(), md5Before.begin(), md5Before.end());
        patch.insert(patch.end(), md5After.begin(), md5After.end());
        PutText(patch, "XFRM");
        PutLe(patch, 12 + diff.size(), 4);
        PutText(patch, "BSD0");
        patch.insert(patch.end(), diff.begin(), diff.end());
        return patch;
    };
    const auto diffOf = [](uint64_t ctrl, uint64_t data, uint64_t newSize, std::initializer_list<uint32_t> control, size_t rest) {
        ByteVector diff;
        PutText(diff, "BSDIFF40");
        PutLe(diff, ctrl, 8);
        PutLe(diff, data, 8);
        PutLe(diff, newSize, 8);
        for (const uint32_t word : control)
            PutLe(diff, word, 4);
        diff.resize(diff.size() + rest, 0);
        return diff;
    };
    const uint32_t size = (uint32_t)after.size();
    struct Damage
    {
        std::string_view what;
        ByteVector diff;
    };
    const Damage damages[] = {
        { "no room for its own header", TextBytes("BSDIFF40") },
        { "control block past the data", diffOf(1ull << 40, 0, size, { size, 0, 0 }, 16) },
        { "data block past the data", diffOf(12, 1ull << 40, size, { size, 0, 0 }, 16) },
        { "patched size past the buffer", diffOf(12, 16, 0x10000000, { 0x10000000, 0, 0 }, 16) },
        { "add length past the data block", diffOf(12, 16, size, { size, 0, 0 }, 16) },
        { "extra length past the extra block", diffOf(12, 16, size, { 16, size - 16, 0 }, 16) },
        { "no control at all", diffOf(0, 0, size, {}, 0) },
        { "control that does not advance", diffOf(12, 16, size, { 0, 0, 0 }, 16) },
        { "old offset before the start", diffOf(24, size, size, { 0, 0, 0x80000010, size, 0, 0 }, size) },
        { "old offset past the old file", diffOf(24, size, size, { 0, 0, 0x70000000, size, 0, 0 }, size) },
    };
    for (const Damage& damage : damages)
    {
        BOOST_TEST_CONTEXT(damage.what)
        {
            const fs::path broken = folder / "broken.mpq";
            fs::remove(broken);
            CraftPatchEntry(broken, kPatched, patchWith(damage.diff), size);
            CheckPatchFails(Chain(base, { broken }));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_patch_entry_with_broken_info_fails_the_read)
{
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector mid = MidVersion(before);
    const ByteVector patch = BsdiffPatch(before, mid);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    WriteBase(base, before);
    const fs::path broken = folder / "broken.mpq";
    CraftPatchEntry(broken, kPatched, patch, (uint32_t)mid.size());
    const ByteVector good = ReadDisk(broken);
    const uint64_t infoAt = DiskOffsetOf(broken, std::span(patch).first(16)) - kPatchInfoBytes;

    for (const auto& [field, value] : { std::pair{ 0, 0x7FFFFFFFu }, std::pair{ 0, 0u }, std::pair{ 4, 0u }, std::pair{ 8, 0x7FFFFFFFu }, std::pair{ 8, 0u } })
    {
        BOOST_TEST_CONTEXT(fmt::format("{} {}", field, value))
        {
            ByteVector bytes = good;
            SetU32(bytes, infoAt + field, value);
            WriteDisk(broken, bytes);
            CheckPatchFails(Chain(base, { broken }));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_patch_archive_can_be_read_on_its_own_with_the_patch_flag)
{
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector patch = BsdiffPatch(before, MidVersion(before));
    TempFolder folder;
    const fs::path path = folder / "patches.mpq";
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        archive.AddPatchFile({ kPatched }, mpq::MemoryContent(patch), mpq::ParseMethod("zlib"), 0);
        AddBytes(archive, { "whole.txt" }, TextBytes("whole"));
    });
    const MpqArchive reader = MpqArchive::OpenForList(SourceWith(path, MPQ_OPEN_PATCH));
    BOOST_TEST((ReadEntry(reader, { "whole.txt" }) == TextBytes("whole")));
    BOOST_TEST((ReadEntry(reader, { kPatched }) == patch));
}

BOOST_AUTO_TEST_CASE(the_patch_flag_on_a_base_archive_with_patches_does_not_crash)
{
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector mid = MidVersion(before);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path patches = folder / "patches.mpq";
    WriteBase(base, before);
    BuildArchive(patches, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, before, mid); });
    ArchiveSource source = Chain(base, { patches });
    source.openFlags = MPQ_OPEN_PATCH;
    BOOST_TEST(Refused(Failure::BadUsage, [&] { MpqArchive::OpenForList(source).OpenFile(kPatched); }));
}

BOOST_AUTO_TEST_CASE(what_a_chain_holds_does_not_keep_the_files_open)
{
    const ByteVector before = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path patches = folder / "patches.mpq";
    WriteBase(base, before);
    BuildArchive(patches, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, before, MidVersion(before)); });
    const ArchiveSource source = Chain(base, { patches });
    {
        const ArchiveFacts facts = MpqArchive::OpenForList(source).Facts();
        BOOST_TEST(facts.hasListfile);
        BOOST_TEST(facts.hasAttributes);
    }
    BOOST_TEST(mpq::ReadArchiveSummary(source).files == 2u);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive(source, NoProgress)) == "");
    for (const fs::path& path : { base, patches })
    {
        BOOST_TEST_CONTEXT(mpq::PathToUtf8(path))
        {
            MpqArchive edited = MpqArchive::OpenForEdit(path);
            AddBytes(edited, { "added.txt" }, TextBytes("added"));
            edited.Finish();
            BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ path }), { "added.txt" }) == TextBytes("added")));
        }
    }
}

BOOST_AUTO_TEST_CASE(names_longer_than_a_path_on_a_chain_are_not_found)
{
    const ByteVector before = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path patches = folder / "patches.mpq";
    WriteBase(base, before);
    BuildArchive(patches, Room(), [&](MpqArchive& archive) { AddBytes(archive, { "base\\(patch_metadata)" }, TextBytes("meta")); });
    const MpqArchive reader = MpqArchive::OpenForList(Chain(base, { patches }));
    for (const size_t length : { size_t(255), size_t(259), size_t(260), size_t(261), size_t(300), size_t(1000), size_t(70000) })
    {
        BOOST_TEST_CONTEXT(length)
        {
            const std::string name(length, 'n');
            BOOST_TEST(!reader.OpenFile(name).has_value());
            BOOST_TEST(!reader.OpenVariant({ name }).has_value());
            BOOST_TEST(!reader.HasNamedEntry({ name }));
        }
    }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_patch_prefix)

namespace
{
    void WritePrefixedPatch(const fs::path& path, std::string_view prefix, std::span<const uint8_t> before, std::span<const uint8_t> after, std::span<const std::string_view> extraNames = {})
    {
        BuildArchive(path, Room(), [&](MpqArchive& archive) {
            AddRealPatch(archive, fmt::format("{}\\{}", prefix, kPatched), before, after);
            for (std::string_view name : extraNames)
                AddBytes(archive, { name }, TextBytes("x"));
        });
    }
}

BOOST_AUTO_TEST_CASE(a_base_metadata_file_means_a_prefix_by_the_language_of_the_base)
{
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector mid = MidVersion(before);
    TempFolder folder;

    const fs::path plainBase = folder / "plain-base.mpq";
    WriteBase(plainBase, before);
    const std::string_view metadata[] = { "base\\(patch_metadata)" };
    const fs::path basePatch = folder / "base-patch.mpq";
    WritePrefixedPatch(basePatch, "Base", before, mid, metadata);
    CheckPatchedFile(Chain(plainBase, { basePatch }), mid);

    const fs::path localeBase = folder / "locale-base.mpq";
    WriteArchiveFile(localeBase, { { std::string(kPatched), before }, { "kept.txt", TextBytes("kept") }, { "locale-enUS-md5.lst", TextBytes("x") } });
    const fs::path localePatch = folder / "locale-patch.mpq";
    WritePrefixedPatch(localePatch, "enUS", before, mid, metadata);
    CheckPatchedFile(Chain(localeBase, { localePatch }), mid);

    CheckPatchedFile(Chain(localeBase, { basePatch }), before);
}

BOOST_AUTO_TEST_CASE(a_chain_answers_by_the_name_each_archive_keeps_a_file_under)
{
    const ByteVector before = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path plainBase = folder / "plain-base.mpq";
    WriteBase(plainBase, before);
    const std::string_view metadata[] = { "base\\(patch_metadata)" };
    const fs::path basePatch = folder / "base-patch.mpq";
    WritePrefixedPatch(basePatch, "Base", before, MidVersion(before), metadata);

    const MpqArchive reader = MpqArchive::OpenForList(Chain(plainBase, { basePatch }));
    const std::vector<mpq::ChainEntry> chain = reader.ChainEntries(kPatched);
    BOOST_REQUIRE(chain.size() == 2u);
    BOOST_TEST(chain[0].archive == "base-patch.mpq");
    BOOST_TEST(chain[0].position == 1);
    BOOST_TEST(chain[0].patch);
    BOOST_TEST(chain[1].archive == "plain-base.mpq");
    BOOST_TEST(chain[1].position == 0);
    BOOST_TEST(!chain[1].patch);
    BOOST_TEST(reader.ChainEntries("kept.txt").size() == 1u);
    BOOST_TEST(reader.ChainEntries("absent.txt").empty());
    BOOST_TEST(reader.ChainEntries("File00000000.xxx").empty());
    BOOST_TEST(MpqArchive::OpenForList({ plainBase }).ChainEntries(kPatched).empty());
}

BOOST_AUTO_TEST_CASE(without_a_metadata_file_there_is_no_prefix)
{
    const ByteVector before = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    WriteBase(base, before);
    const fs::path patches = folder / "patches.mpq";
    WritePrefixedPatch(patches, "Base", before, MidVersion(before));
    CheckPatchedFile(Chain(base, { patches }), before);
}

BOOST_AUTO_TEST_CASE(a_starcraft_2_base_reads_its_prefix_from_a_helper_file)
{
    constexpr std::string_view kPrefix = "Mods\\Core.SC2Mod\\Base.SC2Data";
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector mid = MidVersion(before);
    TempFolder folder;
    const fs::path base = folder / "Base1.SC2Data";
    WriteArchiveFile(base, { { std::string(kPatched), before }, { "kept.txt", TextBytes("kept") }, { "StreamingBuckets.txt", TextBytes("buckets") } });
    const std::string metadataName = fmt::format("{}\\(patch_metadata)", kPrefix);
    const std::string_view metadata[] = { metadataName };
    const fs::path patches = folder / "patches.mpq";
    WritePrefixedPatch(patches, kPrefix, before, mid, metadata);

    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(Chain(base, { patches })); }));

    WriteDisk(fs::path(base) += "-PATCH", TextBytes(fmt::format("PatchPrefix={}\r\n", kPrefix)));
    CheckPatchedFile(Chain(base, { patches }), mid);

    WriteDisk(fs::path(base) += "-PATCH", TextBytes("PatchPrefix=Mods\\Other.SC2Mod\\Base.SC2Data\r\n"));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(Chain(base, { patches })); }));
}

BOOST_AUTO_TEST_CASE(a_starcraft_2_base_finds_its_prefix_in_its_path)
{
    constexpr std::string_view kPrefix = "Mods\\Liberty.SC2Mod\\enGB.SC2Data";
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector mid = MidVersion(before);
    TempFolder folder;
    const std::string metadataName = fmt::format("{}\\(patch_metadata)", kPrefix);
    const std::string_view metadata[] = { metadataName };
    const fs::path patches = folder / "patches.mpq";
    WritePrefixedPatch(patches, kPrefix, before, mid, metadata);

    for (const fs::path& base : { folder / "x#Mods#Liberty.SC2Mod#enGB.SC2Data", folder / "game" / "Mods" / "Liberty.SC2Mod" / "enGB.SC2Data" })
    {
        BOOST_TEST_CONTEXT(mpq::PathToUtf8(base))
        {
            fs::create_directories(base.parent_path());
            WriteArchiveFile(base, { { std::string(kPatched), before }, { "kept.txt", TextBytes("kept") }, { "StreamingBuckets.txt", TextBytes("buckets") } });
            CheckPatchedFile(Chain(base, { patches }), mid);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_starcraft_2_base_finds_its_prefix_by_the_md5_of_the_buckets_file)
{
    constexpr std::string_view kPrefix = "Mods\\Core.SC2Mod\\Base.SC2Data";
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector mid = MidVersion(before);
    const ByteVector buckets = CompressibleBytes(5000);
    TempFolder folder;
    const fs::path base = folder / "Base2.SC2Data";
    WriteArchiveFile(base, { { std::string(kPatched), before }, { "kept.txt", TextBytes("kept") }, { "StreamingBuckets.txt", buckets } });
    const fs::path patches = folder / "patches.mpq";
    BuildArchive(patches, Room(), [&](MpqArchive& archive) {
        AddRealPatch(archive, fmt::format("{}\\{}", kPrefix, kPatched), before, mid);
        AddRealPatch(archive, fmt::format("{}\\StreamingBuckets.txt", kPrefix), buckets, MidVersion(buckets));
        AddBytes(archive, { fmt::format("{}\\(patch_metadata)", kPrefix) }, TextBytes("meta"));
    });
    CheckPatchedFile(Chain(base, { patches }), mid);

    const fs::path second = folder / "second.mpq";
    BuildArchive(second, Room(), [&](MpqArchive& archive) {
        AddRealPatch(archive, fmt::format("{}\\{}", kPrefix, kPatched), mid, FinalVersion(mid));
        AddBytes(archive, { fmt::format("{}\\(patch_metadata)", kPrefix) }, TextBytes("meta"));
    });
    CheckPatchedFile(Chain(base, { patches, second }), FinalVersion(mid));
}

BOOST_AUTO_TEST_CASE(a_long_path_of_a_starcraft_2_base_does_not_crash_the_helper_file_search)
{
    const ByteVector before = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path level = mpq::PathFromUtf8("очень длинная папка");
    fs::path deep = folder.Path();
    while (deep.native().size() + level.native().size() + 16 < MAX_PATH - 12)
        deep /= level;
    fs::create_directories(deep);
    const fs::path base = deep / "Base.SC2Data";
    BOOST_TEST(mpq::PathToUtf8(base).size() > (size_t)MAX_PATH);
    BOOST_REQUIRE(base.native().size() < (size_t)MAX_PATH);
    WriteArchiveFile(base, { { std::string(kPatched), before }, { "StreamingBuckets.txt", TextBytes("buckets") } });
    const fs::path patches = folder / "patches.mpq";
    BuildArchive(patches, Room(), [&](MpqArchive& archive) { AddBytes(archive, { "whole.txt" }, TextBytes("whole")); });
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(Chain(base, { patches })); }));
}

BOOST_AUTO_TEST_CASE(a_long_name_in_a_patch_does_not_crash_the_search_by_md5)
{
    const ByteVector before = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path base = folder / "Base3.SC2Data";
    WriteArchiveFile(base, { { std::string(kPatched), before }, { "StreamingBuckets.txt", TextBytes("buckets") } });
    const fs::path patches = folder / "patches.mpq";
    const std::string longFolder(3000, 'n');
    BuildArchive(patches, Room(), [&](MpqArchive& archive) { AddBytes(archive, { fmt::format("{}\\(patch_metadata)", longFolder) }, TextBytes("meta")); });
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(Chain(base, { patches })); }));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_patch_bit)

BOOST_AUTO_TEST_CASE(a_patch_file_brings_the_column_into_the_attributes)
{
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector mid = MidVersion(before);
    for (uint32_t blocksBefore : { 0u, 1u, 2u, 5u, 6u, 7u, 8u, 9u })
    {
        BOOST_TEST_CONTEXT(blocksBefore)
        {
            TempFolder folder;
            const fs::path path = folder / "patches.mpq";
            BuildArchive(path, Room(2, blocksBefore + 4), [&](MpqArchive& archive) {
                AddRealPatch(archive, kPatched, before, mid);
                for (uint32_t index = 0; index < blocksBefore; ++index)
                    AddBytes(archive, { fmt::format("file{}", index) }, TextBytes("x"));
            });
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            const ArchiveFacts facts = reader.Facts();
            BOOST_TEST((facts.attributeColumns & MPQ_ATTRIBUTE_PATCH_BIT) != 0u);
            BOOST_TEST(!MpqArchive::OpenForVerify({ path }).VerifyFile({ kPatched }).Failed());
            const std::vector<ArchiveRecord> records = reader.Records();
            BOOST_TEST(FindRecord(records, kPatched)->patch);
            for (uint32_t index = 0; index < blocksBefore; ++index)
            {
                const ArchiveRecord* record = FindRecord(records, fmt::format("file{}", index));
                BOOST_REQUIRE(record != nullptr);
                BOOST_TEST(!record->patch);
            }
            BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
        }
    }
}

BOOST_AUTO_TEST_CASE(the_column_alone_marks_no_entry)
{
    TempFolder folder;
    const fs::path path = folder / "bit.mpq";
    ArchiveLayout layout = Room();
    layout.attributeColumns = MPQ_ATTRIBUTE_PATCH_BIT;
    BuildArchive(path, layout, [&](MpqArchive& archive) {
        AddBytes(archive, { "a" }, TextBytes("aaaa"), "stored");
        AddBytes(archive, { "b" }, TextBytes("bbbb"), "stored");
    });
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST(reader.Facts().attributeColumns == (uint32_t)MPQ_ATTRIBUTE_PATCH_BIT);
    const std::vector<ArchiveRecord> records = reader.Records();
    BOOST_TEST(!FindRecord(records, "a")->patch);
    BOOST_TEST(!FindRecord(records, "b")->patch);
    BOOST_TEST((ReadEntry(reader, { "a" }) == TextBytes("aaaa")));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_het_bet)

namespace
{
    constexpr size_t kHeaderBetPosAt = 52;
    constexpr size_t kHeaderHetPosAt = 60;

    constexpr size_t kHeaderBetBytesAt = 100;

    void Zero(std::span<uint8_t> bytes)
    {
        std::fill(bytes.begin(), bytes.end(), (uint8_t)0);
    }

    struct TableFixture
    {
        ByteVector noise = NoiseBytes(30000);
        ByteVector text = CompressibleBytes(9000);
        std::string name = "dir\\sub\\deep.bin";

        void Write(const fs::path& path, int format) const
        {
            WriteArchiveFile(path, { { "noise.bin", noise }, { name, text } }, format);
        }

        void CheckFiles(const MpqArchive& archive) const
        {
            BOOST_TEST((ReadEntry(archive, { "noise.bin" }) == noise));
            BOOST_TEST((ReadEntry(archive, { name }) == text));
            const std::vector<ArchiveRecord> records = mpq::ListEntries(archive, "");
            BOOST_TEST(FindRecord(records, "noise.bin") != nullptr);
            BOOST_TEST(FindRecord(records, name) != nullptr);
        }
    };

    void WipeClassicTables(ByteVector& bytes)
    {
        const uint32_t hashPos = GetU32(bytes, kHeaderHashPosAt);
        const uint32_t blockPos = GetU32(bytes, kHeaderBlockPosAt);
        Zero(std::span(bytes).subspan(hashPos, GetU32(bytes, kHeaderHashCountAt) * sizeof(HashEntry)));
        Zero(std::span(bytes).subspan(blockPos, GetU32(bytes, kHeaderBlockCountAt) * sizeof(BlockEntry)));
    }
}

BOOST_AUTO_TEST_CASE(files_are_found_through_het_when_the_classic_tables_are_gone)
{
    const TableFixture content;
    for (const int format : { 3, 4 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "het.mpq";
            content.Write(path, format);
            ByteVector bytes = ReadDisk(path);
            WipeClassicTables(bytes);
            WriteDisk(path, bytes);
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            const ArchiveFacts facts = reader.Facts();
            BOOST_TEST(facts.hasHet);
            BOOST_TEST(facts.hasBet);
            BOOST_TEST((ReadEntry(reader, { "noise.bin" }) == content.noise));
            BOOST_TEST((ReadEntry(reader, { content.name }) == content.text));
            GameFileSystem view;
            view.OpenArchive({ path });
            BOOST_TEST((view.Read("noise.bin") == std::optional(content.noise)));
            // DoMPQSearch goes by the hash table when it has one, and format 3 has no MD5 to tell that it is garbage.
            BOOST_TEST(!ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)).empty());
            BOOST_TEST((FindRecord(reader.Records(), "noise.bin") != nullptr) == (format == 4));
        }
    }
}

BOOST_AUTO_TEST_CASE(an_archive_with_only_het_and_bet_can_be_edited_or_refuses_cleanly)
{
    const TableFixture content;
    TempFolder folder;
    const fs::path path = folder / "het.mpq";
    content.Write(path, 4);
    ByteVector bytes = ReadDisk(path);
    WipeClassicTables(bytes);
    WriteDisk(path, bytes);
    const std::optional<Failure> failure = FailureOf([&] {
        MpqArchive archive = MpqArchive::OpenForEdit(path);
        AddBytes(archive, { "added" }, TextBytes("added"));
        archive.Compact([](uint64_t, uint64_t) {});
        archive.Finish();
    });
    BOOST_TEST((!failure.has_value() || *failure == Failure::WriteFailed));
    if (!failure)
        BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ path }), { "added" }) == TextBytes("added")));
}

BOOST_AUTO_TEST_CASE(files_are_found_through_the_classic_tables_when_het_is_gone)
{
    const TableFixture content;
    for (const int format : { 3, 4 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "classic.mpq";
            content.Write(path, format);
            ByteVector bytes = ReadDisk(path);
            const uint64_t hetAt = GetU64(bytes, kHeaderHetPosAt);
            BOOST_REQUIRE(hetAt != 0u);
            Zero(std::span(bytes).subspan(hetAt, 16));
            WriteDisk(path, bytes);
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            content.CheckFiles(reader);
            BOOST_TEST(reader.Facts().hasHet);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_damaged_bet_leaves_the_classic_tables_and_makes_the_archive_read_only)
{
    const TableFixture content;
    for (const int format : { 3, 4 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "bet.mpq";
            content.Write(path, format);
            ByteVector bytes = ReadDisk(path);
            const uint64_t betAt = GetU64(bytes, kHeaderBetPosAt);
            BOOST_REQUIRE(betAt != 0u);
            Zero(std::span(bytes).subspan(betAt, 16));
            WriteDisk(path, bytes);
            {
                const MpqArchive reader = MpqArchive::OpenForList({ path });
                content.CheckFiles(reader);
                BOOST_TEST(reader.Facts().readOnly);
            }
            MpqArchive edited = MpqArchive::OpenForEdit(path);
            BOOST_TEST(edited.Facts().readOnly);
            BOOST_TEST(Refused(Failure::WriteFailed, [&] { AddBytes(edited, { "new" }, TextBytes("new")); }));
        }
    }
}

BOOST_AUTO_TEST_CASE(all_tables_gone_is_decode_failed_or_an_empty_view)
{
    const TableFixture content;
    for (const int format : { 3, 4 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "gone.mpq";
            content.Write(path, format);
            ByteVector bytes = ReadDisk(path);
            WipeClassicTables(bytes);
            Zero(std::span(bytes).subspan(GetU64(bytes, kHeaderHetPosAt), 16));
            Zero(std::span(bytes).subspan(GetU64(bytes, kHeaderBetPosAt), 16));
            WriteDisk(path, bytes);
            const std::optional<Failure> failure = FailureOf([&] {
                const MpqArchive reader = MpqArchive::OpenForList({ path });
                BOOST_TEST(!reader.OpenFile("noise.bin").has_value());
            });
            BOOST_TEST((!failure.has_value() || *failure == Failure::DecodeFailed));
        }
    }
    {
        TempFolder folder;
        const fs::path path = folder / "gone.mpq";
        content.Write(path, 4);
        ByteVector bytes = ReadDisk(path);
        WipeClassicTables(bytes);
        Zero(std::span(bytes).subspan(GetU64(bytes, kHeaderHetPosAt), 16));
        WriteDisk(path, bytes);
        BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList({ path }); }));
    }
}

BOOST_AUTO_TEST_CASE(het_and_bet_tables_that_lie_are_refused_or_left_out_and_do_not_crash)
{
    constexpr size_t kExtHeader = 12;
    constexpr size_t kHetTableSize = 0;
    constexpr size_t kHetEntryCount = 4;
    constexpr size_t kHetTotalCount = 8;
    constexpr size_t kHetIndexTableSize = 28;
    constexpr size_t kBetEntryCount = 4;
    constexpr size_t kBetEntrySize = 12;
    constexpr size_t kBetBitCountFlagIndex = 48;
    constexpr size_t kBetBitTotalHash = 56;
    constexpr size_t kBetFlagCount = 72;
    constexpr uint32_t kHetKey = 0xC3AF3770;
    constexpr uint32_t kBetKey = 0xEC83B3A3;

    enum class Outcome
    {
        Refused,
        ClassicTables,
        AnyButACrash,
    };
    struct Lie
    {
        std::string_view what;
        bool inHet;
        std::function<void(std::span<uint8_t>)> apply;
        Outcome outcome;
    };
    const Lie lies[] = {
        { "HET sizes that do not add up", true, [](std::span<uint8_t> t) { SetU32(t, kHetTableSize, GetU32(t, kHetTableSize) + 1); }, Outcome::ClassicTables },
        { "HET total count that wraps the sum", true, [](std::span<uint8_t> t) {
              const uint32_t total = GetU32(t, kHetTotalCount);
              SetU32(t, kHetTotalCount, 0xFFFFFFF0);
              SetU32(t, kHetIndexTableSize, GetU32(t, kHetIndexTableSize) + total + 0x10);
          }, Outcome::Refused },
        { "HET entry count that makes the index larger than the table", true, [](std::span<uint8_t> t) { SetU32(t, kHetEntryCount, 0xFFFFFFFF); }, Outcome::Refused },
        { "HET of no total count", true, [](std::span<uint8_t> t) {
              SetU32(t, kHetIndexTableSize, GetU32(t, kHetIndexTableSize) + GetU32(t, kHetTotalCount));
              SetU32(t, kHetTotalCount, 0);
          }, Outcome::AnyButACrash },
        { "BET name hashes larger than the table", false, [](std::span<uint8_t> t) { SetU32(t, kBetBitTotalHash, 0x77000038); }, Outcome::Refused },
        { "BET with more entries than the file table", false, [](std::span<uint8_t> t) {
              SetU32(t, kBetEntryCount, 0x00100000);
              SetU32(t, kBetEntrySize, 0);
              SetU32(t, kBetBitTotalHash, 0);
          }, Outcome::Refused },
        { "BET flag index wider than a number", false, [](std::span<uint8_t> t) { SetU32(t, kBetBitCountFlagIndex, 33); }, Outcome::Refused },
        { "BET flag count that leaves the indexes past the flags", false, [](std::span<uint8_t> t) { SetU32(t, kBetFlagCount, 1); }, Outcome::AnyButACrash },
        { "BET of a huge flag count", false, [](std::span<uint8_t> t) { SetU32(t, kBetFlagCount, 0x40000000); }, Outcome::ClassicTables },
    };

    const ByteVector text = CompressibleBytes(9000);
    for (const int format : { 3, 4 })
        for (const Lie& lie : lies)
        {
            BOOST_TEST_CONTEXT(fmt::format("format {}: {}", format, lie.what))
            {
                TempFolder folder;
                const fs::path path = folder / "lying.mpq";
                WriteArchiveFile(path, { { "text.bin", text }, { "other.bin", TextBytes("other") } }, format);
                ByteVector bytes = ReadDisk(path);
                const uint64_t hetAt = GetU64(bytes, kHeaderHetPosAt);
                const uint64_t betAt = GetU64(bytes, kHeaderBetPosAt);
                const uint64_t tableAt = (lie.inHet ? hetAt : betAt) + kExtHeader;
                const uint64_t tableEnd = lie.inHet ? betAt : GetU32(bytes, kHeaderHashPosAt);
                const uint32_t key = lie.inHet ? kHetKey : kBetKey;
                const std::span<uint8_t> table = std::span(bytes).subspan(tableAt, tableEnd - tableAt);
                DecryptBytes(table, key);
                lie.apply(table);
                EncryptBytes(table, key);
                WriteDisk(path, bytes);

                const std::optional<Failure> failure = FailureOf([&] {
                    const MpqArchive reader = MpqArchive::OpenForList({ path });
                    BOOST_TEST((ReadEntry(reader, { "text.bin" }) == text));
                });
                if (lie.outcome == Outcome::Refused)
                    BOOST_TEST((failure == Failure::DecodeFailed));
                else if (lie.outcome == Outcome::ClassicTables)
                    BOOST_TEST(!failure.has_value());
                else
                    BOOST_TEST((!failure.has_value() || *failure == Failure::DecodeFailed));
                const std::optional<Failure> editing = FailureOf([&] {
                    MpqArchive archive = MpqArchive::OpenForEdit(path);
                    AddBytes(archive, { "added" }, TextBytes("added"));
                    archive.Finish();
                });
                BOOST_TEST((!editing.has_value() || *editing == Failure::DecodeFailed || *editing == Failure::WriteFailed));
            }
        }
}

BOOST_AUTO_TEST_CASE(a_fake_format_4_header_with_a_wrong_md5_is_skipped)
{
    const TableFixture content;
    TempFolder folder;
    const fs::path built = folder / "built.mpq";
    content.Write(built, 4);
    const ByteVector archive = ReadDisk(built);
    constexpr size_t kPrefix = 0x400;
    ByteVector prefix(kPrefix, 0);
    std::copy_n(archive.begin(), 0x200, prefix.begin() + 0x200);
    prefix[0x200 + 0xD0 - 1] ^= 1;
    const fs::path path = folder / "fake4.bin";
    WriteDisk(path, Concatenated(prefix, archive));
    {
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        BOOST_TEST(reader.Facts().headerOffset == kPrefix);
        content.CheckFiles(reader);
    }

    constexpr size_t kBetEntryCount = 4;
    constexpr uint32_t kBetKey = 0xEC83B3A3;
    ByteVector broken = archive;
    const uint64_t betAt = GetU64(broken, kHeaderBetPosAt);
    const std::span<uint8_t> bet = std::span(broken).subspan(betAt + 12, GetU64(broken, kHeaderBetBytesAt) - 12);
    DecryptBytes(bet, kBetKey);
    SetU32(bet, kBetEntryCount, 0x00100000);
    SetU32(bet, 12, 0);
    SetU32(bet, 56, 0);
    EncryptBytes(bet, kBetKey);
    const fs::path behind = folder / "behind.bin";
    WriteDisk(behind, Concatenated(prefix, broken));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList({ behind }); }));
}

BOOST_AUTO_TEST_CASE(raw_chunks_of_any_size_find_damage)
{
    const ByteVector noise = NoiseBytes(30000);
    const ByteVector text = CompressibleBytes(9000);
    for (const uint32_t chunk : { 1u, 16u, 512u, 0x1000u, 0x4000u, 0x10000u, 1u << 20 })
    {
        BOOST_TEST_CONTEXT(chunk)
        {
            TempFolder folder;
            const fs::path path = folder / "raw.mpq";
            ArchiveLayout layout = Room(4);
            layout.rawChunk = chunk;
            BuildArchive(path, layout, [&](MpqArchive& archive) {
                AddBytes(archive, { "noise" }, noise, "stored");
                AddBytes(archive, { "text" }, text);
                AddBytes(archive, { "empty" }, {});
            });
            {
                const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
                BOOST_TEST(verifier.Facts().rawChunk == chunk);
                for (std::string_view name : { "noise", "text" })
                {
                    const FileVerification verdict = verifier.VerifyFile({ name });
                    BOOST_TEST(verdict.hasRawMd5);
                    BOOST_TEST(!verdict.Failed());
                }
                BOOST_TEST((ReadEntry(verifier, { "noise" }) == noise));
                BOOST_TEST((ReadEntry(verifier, { "text" }) == text));
                BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
            }
            FlipDiskByte(path, DiskOffsetOf(path, std::span(noise).subspan(20000, 64)));
            const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
            const FileVerification verdict = verifier.VerifyFile({ "noise" });
            BOOST_TEST(verdict.hasRawMd5);
            BOOST_TEST(verdict.rawMd5Failed);
            BOOST_TEST(!verifier.VerifyFile({ "text" }).Failed());
            BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)).find("noise") != std::string::npos);
        }
    }
}

BOOST_AUTO_TEST_CASE(damage_in_het_and_bet_is_found_by_their_raw_sums)
{
    const TableFixture content;
    for (const auto& [title, part, headerAt] : { std::tuple{ "HET", mpq::RawPart::Het, kHeaderHetPosAt }, std::tuple{ "BET", mpq::RawPart::Bet, kHeaderBetPosAt } })
    {
        BOOST_TEST_CONTEXT(title)
        {
            TempFolder folder;
            const fs::path path = folder / "raw.mpq";
            ArchiveLayout layout = Room(4);
            layout.rawChunk = 0x1000;
            BuildArchive(path, layout, [&](MpqArchive& archive) { AddBytes(archive, { "text" }, content.text); });
            const ByteVector bytes = ReadDisk(path);
            FlipDiskByte(path, GetU64(bytes, headerAt) + 40);
            const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
            BOOST_TEST(!verifier.VerifyRaw(part));
            BOOST_TEST(verifier.VerifyRaw(mpq::RawPart::Header));
        }
    }
}

BOOST_AUTO_TEST_CASE(compact_and_grow_keep_names_tables_and_raw_chunks)
{
    const TableFixture content;
    for (const int format : { 3, 4 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "names.mpq";
            ArchiveLayout layout = Room(format, 4);
            layout.rawChunk = format == 4 ? 0x1000 : 0;
            BuildArchive(path, layout, [&](MpqArchive& archive) {
                AddBytes(archive, { "noise.bin" }, content.noise, "stored");
                AddBytes(archive, { content.name }, content.text);
                AddBytes(archive, { "gone.bin" }, content.noise);
            });
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                archive.Remove({ "gone.bin" });
                archive.Grow(500);
                archive.Compact([](uint64_t, uint64_t) {});
                archive.Finish();
            }
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            const ArchiveFacts facts = reader.Facts();
            BOOST_TEST(facts.hasHet);
            BOOST_TEST(facts.hasBet);
            BOOST_TEST(facts.rawChunk == layout.rawChunk);
            BOOST_TEST(facts.maxFiles >= 500u);
            content.CheckFiles(reader);
            BOOST_TEST(FindRecord(reader.Records(), "gone.bin") == nullptr);
            BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
        }
    }
}

BOOST_AUTO_TEST_CASE(names_longer_than_a_path_are_stored_and_listed_whole)
{
    const ByteVector bytes = CompressibleBytes(5000);
    for (const int format : { 1, 2, 3, 4 })
        for (const size_t length : { size_t(259), size_t(260), size_t(261), size_t(1000), size_t(70000) })
        {
            BOOST_TEST_CONTEXT(fmt::format("format {} length {}", format, length))
            {
                TempFolder folder;
                const fs::path path = folder / "long.mpq";
                const std::string name = "dir\\" + std::string(length - 4, 'n');
                BuildArchive(path, Room(format), [&](MpqArchive& archive) {
                    AddBytes(archive, { name }, bytes);
                    AddBytes(archive, { "short.txt" }, TextBytes("short"));
                });
                const MpqArchive reader = MpqArchive::OpenForList({ path });
                const std::vector<ArchiveRecord> records = mpq::ListEntries(reader, "");
                BOOST_TEST(FindRecord(records, name) != nullptr);
                BOOST_TEST((ReadEntry(reader, { name }) == bytes));
                GameFileSystem view;
                view.OpenArchive({ path });
                BOOST_TEST(view.Files().size() == 2u);
                BOOST_TEST((view.Read(name) == std::optional(bytes)));
                BOOST_TEST(mpq::VerifyArchive({ path }, NoProgress).errors.empty());
            }
        }
}

BOOST_AUTO_TEST_CASE(entries_up_to_the_limit_make_a_table_that_works)
{
    constexpr uint32_t kLimit = mpq::kMaxEntries;
    BOOST_TEST(mpq::GrownMaxFiles(kLimit) == kLimit);
    BOOST_TEST(mpq::MaxFilesFor(kLimit) == kLimit);
    BOOST_TEST(mpq::GrownMaxFiles(393216) == kLimit);
    BOOST_TEST(mpq::GrownMaxFiles(393215) == 524287u);
    uint32_t previous = 0;
    for (uint32_t entries = 0; entries < kLimit; entries += 8191)
    {
        const uint32_t room = mpq::MaxFilesFor(entries);
        BOOST_TEST(room > entries);
        BOOST_TEST(room <= kLimit);
        BOOST_TEST(room >= previous);
        previous = room;
    }

    for (const int format : { 1, 2, 4 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "large.mpq";
            ArchiveLayout layout = Room(format);
            layout.maxFiles = kLimit;
            BuildArchive(path, layout, [&](MpqArchive& archive) {
                AddBytes(archive, { "a" }, TextBytes("a"));
                archive.Grow(kLimit - 1 - 2);
            });
            MpqArchive reader = MpqArchive::OpenForEdit(path);
            BOOST_TEST(reader.Facts().hashEntries >= kLimit);
            BOOST_TEST((ReadEntry(reader, { "a" }) == TextBytes("a")));
            AddBytes(reader, { "b" }, TextBytes("b"));
            reader.Finish();
            BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ path }), { "b" }) == TextBytes("b")));
        }
    }
}

BOOST_AUTO_TEST_CASE(an_edit_grows_the_table_no_further_than_create)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("a") } });
    MpqArchive archive = MpqArchive::OpenForEdit(path);
    archive.Grow(400000);
    archive.Finish();
    BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().hashEntries == mpq::kMaxEntries);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_listfile)

namespace
{
    using NamedBytes = std::vector<std::pair<std::string, ByteVector>>;

    void BuildWithListfile(const fs::path& path, const NamedBytes& files, std::string_view listfile, int format = 2)
    {
        BuildArchive(path, RoomWithoutListfile(format), [&](MpqArchive& archive) {
            for (const auto& [name, bytes] : files)
                AddBytes(archive, { name }, bytes);
            AddBytes(archive, { "listfile.tmp" }, TextBytes(listfile));
        });
        RawArchive raw(path);
        raw.Rename("listfile.tmp", "(listfile)");
        raw.Save(path);
    }

    const NamedBytes kAbFiles = { { "a.txt", TextBytes("aa") }, { "dir\\b.txt", TextBytes("bb") } };

    void CheckNamed(const fs::path& path, std::string_view expected, uint32_t unnamed)
    {
        const ArchiveSource source{ path };
        const MpqArchive reader = MpqArchive::OpenForList(source);
        std::vector<std::string> names;
        for (const ArchiveRecord& record : mpq::ListEntries(reader, ""))
            if (!mpq::IsServiceName(record.name))
                names.push_back(record.name);
        BOOST_TEST(Joined(names) == expected);
        BOOST_TEST(mpq::ReadArchiveSummary(source).unnamed == unnamed);
        GameFileSystem view;
        view.OpenArchive(source);
        BOOST_TEST(Joined(view.Files()) == expected);
        BOOST_TEST(view.UnnamedRecords().size() == unnamed);
    }
}

BOOST_AUTO_TEST_CASE(every_way_of_ending_a_line_names_the_files)
{
    struct Case
    {
        std::string_view what;
        std::string_view text;
    };
    const Case cases[] = {
        { "CRLF", "a.txt\r\ndir\\b.txt\r\n" },
        { "LF", "a.txt\ndir\\b.txt\n" },
        { "CR", "a.txt\rdir\\b.txt\r" },
        { "no last line end", "a.txt\r\ndir\\b.txt" },
        { "mixed", "a.txt\n\rdir\\b.txt\r\n\n" },
        { "blank lines first", "\r\n\r\n\na.txt\r\n\r\n\r\ndir\\b.txt" },
        { "names that are not there", "nothing.txt\r\na.txt\r\nnor\\this.txt\r\ndir\\b.txt\r\n" },
        { "service names inside", "(listfile)\r\na.txt\r\n(attributes)\r\ndir\\b.txt\r\n(signature)\r\n" },
    };
    for (const Case& one : cases)
    {
        BOOST_TEST_CONTEXT(one.what)
        {
            TempFolder folder;
            const fs::path path = folder / "lines.mpq";
            BuildWithListfile(path, kAbFiles, one.text);
            CheckNamed(path, "a.txt|dir\\b.txt", 0);
        }
    }
}

BOOST_AUTO_TEST_CASE(old_listfiles_separated_by_semicolons_name_the_files)
{
    for (const std::string_view text : { "a.txt;dir\\b.txt", "a.txt;dir\\b.txt;", ";a.txt;;dir\\b.txt;;\r\n", "a.txt;\r\ndir\\b.txt;\r\n" })
    {
        BOOST_TEST_CONTEXT(text)
        {
            TempFolder folder;
            const fs::path path = folder / "semi.mpq";
            BuildWithListfile(path, kAbFiles, text);
            CheckNamed(path, "a.txt|dir\\b.txt", 0);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_real_name_with_a_semicolon_keeps_its_line)
{
    TempFolder folder;
    const fs::path path = folder / "semi.mpq";
    const NamedBytes files = { { "x;y.txt", TextBytes("xy") }, { "x", TextBytes("x") } };
    BuildWithListfile(path, files, "x;y.txt\r\n");
    CheckNamed(path, "x|x;y.txt", 0);
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST((ReadEntry(reader, { "x;y.txt" }) == TextBytes("xy")));
}

BOOST_AUTO_TEST_CASE(editing_writes_a_semicolon_listfile_back_by_lines)
{
    TempFolder folder;
    const fs::path path = folder / "semi.mpq";
    BuildWithListfile(path, kAbFiles, "a.txt;dir\\b.txt");
    {
        MpqArchive archive = MpqArchive::OpenForEdit(path);
        BOOST_TEST(mpq::ListEntries(archive, "").size() == 4u);
        AddBytes(archive, { "c.txt" }, TextBytes("cc"));
        archive.Finish();
    }
    const MpqArchive reader = MpqArchive::OpenForVerify({ path });
    BOOST_TEST((ReadEntry(reader, { "(listfile)" }) == TextBytes("a.txt\r\nc.txt\r\ndir\\b.txt\r\n")));
    CheckNamed(path, "a.txt|c.txt|dir\\b.txt", 0);
}

BOOST_AUTO_TEST_CASE(duplicate_lines_give_one_entry_with_the_first_spelling)
{
    TempFolder folder;
    const fs::path path = folder / "dup.mpq";
    BuildWithListfile(path, kAbFiles, "a.txt\r\na.txt\r\nA.TXT\r\nDIR\\B.TXT\r\ndir\\b.txt\r\nDir/B.txt\r\n");
    CheckNamed(path, "a.txt|DIR\\B.TXT", 0);
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST((ReadEntry(reader, { "dir\\b.txt" }) == TextBytes("bb")));
}

BOOST_AUTO_TEST_CASE(a_line_with_a_pseudo_name_names_nothing)
{
    TempFolder folder;
    const fs::path path = folder / "alias.mpq";
    BuildWithListfile(path, kAbFiles, "File00000000.xxx\r\nFile00000001.txt\r\na.txt\r\n");
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> all = reader.Records();
    BOOST_TEST(FindRecord(all, "a.txt") != nullptr);
    BOOST_TEST(FindRecord(all, "dir\\b.txt") == nullptr);
    BOOST_TEST(mpq::ReadArchiveSummary({ path }).unnamed == 1u);
    const auto alias = std::find_if(all.begin(), all.end(), [](const ArchiveRecord& r) { return !r.hasName; });
    BOOST_REQUIRE(alias != all.end());
    BOOST_TEST((ReadEntry(reader, { alias->name }) == TextBytes("bb")));
}

BOOST_AUTO_TEST_CASE(a_real_file_named_like_a_pseudo_name_is_named_unless_it_has_that_very_number)
{
    TempFolder folder;
    const fs::path path = folder / "alias.mpq";
    const NamedBytes files = { { "first.tmp", TextBytes("own") }, { "second.tmp", TextBytes("other") } };
    BuildWithListfile(path, files, "File00000000.txt\r\nFile00000007.txt\r\n");
    RawArchive raw(path);
    BOOST_REQUIRE(raw.Hash("first.tmp").block == 0u);
    raw.Rename("first.tmp", "File00000000.txt");
    raw.Rename("second.tmp", "File00000007.txt");
    raw.Save(path);
    const std::vector<ArchiveRecord> records = MpqArchive::OpenForList({ path }).Records();
    const ArchiveRecord* own = FindRecord(records, "File00000000.txt");
    const ArchiveRecord* other = FindRecord(records, "File00000007.txt");
    BOOST_REQUIRE(own != nullptr);
    BOOST_REQUIRE(other != nullptr);
    BOOST_TEST(!own->hasName);
    BOOST_TEST(other->hasName);
}

BOOST_AUTO_TEST_CASE(lines_are_taken_as_they_are)
{
    TempFolder folder;
    const fs::path path = folder / "spaces.mpq";
    const NamedBytes files = { { "a.txt", TextBytes("aa") }, { " spaced name .txt", TextBytes("ss") } };
    BuildWithListfile(path, files, " a.txt\r\na.txt \r\n spaced name .txt\r\n");
    CheckNamed(path, " spaced name .txt", 1);
}

BOOST_AUTO_TEST_CASE(a_listfile_of_noise_or_of_nothing_names_nothing)
{
    const ByteVector noise = NoiseBytes(70000, 5);
    for (const std::string_view text : { std::string_view(), std::string_view((const char*)noise.data(), noise.size()), std::string_view("\r\n\r\n\n\n"), std::string_view(";;;;") })
    {
        BOOST_TEST_CONTEXT(text.size())
        {
            TempFolder folder;
            const fs::path path = folder / "noise.mpq";
            BuildWithListfile(path, kAbFiles, text);
            CheckNamed(path, "", 2);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_listfile_with_a_line_far_longer_than_a_path)
{
    TempFolder folder;
    const fs::path path = folder / "long.mpq";
    const std::string text = std::string(1 << 20, 'x') + "\r\na.txt\r\n" + std::string(70000, ';') + "dir\\b.txt";
    BuildWithListfile(path, kAbFiles, text);
    CheckNamed(path, "a.txt|dir\\b.txt", 0);
}

BOOST_AUTO_TEST_CASE(a_listfile_that_cannot_be_read_leaves_the_files_without_names)
{
    TempFolder folder;
    const fs::path path = folder / "broken.mpq";
    BuildWithListfile(path, kAbFiles, std::string(5000, 'x'));
    RawArchive raw(path);
    BlockEntry& block = raw.Block("(listfile)");
    block.packed = 0x7FFFFFFF;
    block.size = 0x7FFFFFF0;
    raw.Save(path);
    CheckNamed(path, "", 2);
}

BOOST_AUTO_TEST_CASE(listfiles_of_several_locales_add_up)
{
    TempFolder folder;
    const fs::path path = folder / "brood.mpq";
    constexpr uint32_t kGerman = 0x407;
    BuildArchive(path, RoomWithoutListfile(), [&](MpqArchive& archive) {
        for (const auto& [name, bytes] : kAbFiles)
            AddBytes(archive, { name }, bytes);
        AddBytes(archive, { "neutral.tmp" }, TextBytes("a.txt\r\n"));
        AddBytes(archive, { "german.tmp" }, TextBytes("dir\\b.txt\r\n"));
    });
    RawArchive raw(path);
    const uint32_t germanBlock = raw.Hash("german.tmp").block;
    raw.Hash("german.tmp").block = kHashDeleted;
    raw.Rename("neutral.tmp", "(listfile)");
    raw.Insert("(listfile)", germanBlock, (uint16_t)kGerman);
    raw.Save(path);
    CheckNamed(path, "a.txt|dir\\b.txt", 0);
}

BOOST_AUTO_TEST_CASE(a_listfile_of_another_locale_alone_is_not_read_by_stormlib)
{
    TempFolder folder;
    const fs::path path = folder / "german.mpq";
    constexpr uint16_t kGerman = 0x407;
    BuildArchive(path, RoomWithoutListfile(), [&](MpqArchive& archive) {
        for (const auto& [name, bytes] : kAbFiles)
            AddBytes(archive, { name }, bytes);
        AddBytes(archive, { "german.tmp" }, TextBytes("a.txt\r\ndir\\b.txt\r\n"));
    });
    RawArchive raw(path);
    const uint32_t block = raw.Hash("german.tmp").block;
    raw.Hash("german.tmp").block = kHashDeleted;
    raw.Insert("(listfile)", block, kGerman);
    raw.Save(path);
    CheckNamed(path, "", 2);
    BOOST_TEST(!MpqArchive::OpenForList({ path }).Facts().hasListfile);
}

BOOST_AUTO_TEST_CASE(the_client_view_reads_the_listfile_itself)
{
    TempFolder folder;
    const fs::path root = folder.Path();
    const fs::path archive = root / "Data" / "common.MPQ";
    fs::create_directories(archive.parent_path());
    const NamedBytes files = { { "a.txt", TextBytes("aa") }, { "dir\\b.txt", TextBytes("bb") }, { "c.txt", TextBytes("cc") }, { "(a).txt", TextBytes("pp") }, { "hidden.txt", TextBytes("hh") } };
    BuildWithListfile(archive, files, "a.txt;dir\\b.txt\r\nc.txt\nA.TXT\r\n(a).txt\r\n(listfile)\r\nnothing.txt\r\n");
    GameFileSystem view;
    BOOST_REQUIRE(view.Open(root));
    BOOST_TEST(Joined(view.Files()) == "(a).txt|a.txt|c.txt|dir\\b.txt");
    for (const FileEntry& file : view.Files())
        BOOST_TEST(file.shadowed == 0, file.name);
    BOOST_TEST((view.Read("hidden.txt") == std::optional(TextBytes("hh"))));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_odd_entries)

namespace
{
    void BuildAb(const fs::path& path, int format = 2)
    {
        BuildArchive(path, Room(format), [&](MpqArchive& archive) {
            AddBytes(archive, { "a.bin" }, CompressibleBytes(9000));
            AddBytes(archive, { "b.bin" }, NoiseBytes(5000), "stored");
        });
    }
}

BOOST_AUTO_TEST_CASE(an_entry_of_an_unknown_locale_and_platform_reads_by_its_key)
{
    TempFolder folder;
    const fs::path path = folder / "odd.mpq";
    constexpr uint16_t kUnknown = 0x7ABC;
    constexpr uint8_t kPlatform = 3;
    const ByteVector unknown = TextBytes("unknown locale");
    const ByteVector platform = TextBytes("with a platform");
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "unknown.txt", kUnknown }, unknown);
        AddBytes(archive, { "platform.txt" }, platform);
    });
    RawArchive raw(path);
    raw.Hash("platform.txt").platform = kPlatform;
    raw.Save(path);

    const MpqArchive reader = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> records = mpq::ListEntries(reader, "");
    const ArchiveRecord* unknownRecord = FindRecord(records, "unknown.txt", kUnknown);
    const ArchiveRecord* platformRecord = FindRecord(records, "platform.txt");
    BOOST_REQUIRE(unknownRecord != nullptr);
    BOOST_REQUIRE(platformRecord != nullptr);
    BOOST_TEST(unknownRecord->locale == kUnknown);
    BOOST_TEST(mpq::LocaleToken(unknownRecord->locale) == "0x7abc");
    BOOST_TEST(platformRecord->locale == 0u);
    BOOST_TEST(platformRecord->platform == kPlatform);

    BOOST_TEST(!reader.OpenFile("unknown.txt").has_value());
    BOOST_TEST(!reader.OpenFile("platform.txt").has_value());
    BOOST_TEST((ReadEntry(reader, unknownRecord->Key()) == unknown));
    BOOST_TEST((ReadEntry(reader, platformRecord->Key()) == platform));
    BOOST_TEST(mpq::EntryMethodToken(reader, *platformRecord) == "uncompressed");

    GameFileSystem view;
    view.OpenArchive({ path });
    BOOST_TEST(view.Files().empty());
    BOOST_TEST(Joined(view.OtherLocaleNames()) != "");
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
    BOOST_TEST(mpq::VerifyArchive({ path }, NoProgress).checked == 3u);
}

BOOST_AUTO_TEST_CASE(a_marker_that_claims_a_size_is_still_a_marker)
{
    TempFolder folder;
    const fs::path path = folder / "marker.mpq";
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "live.txt" }, TextBytes("live"));
        archive.AddMarker({ "gone.txt" });
    });
    RawArchive raw(path);
    raw.Block("gone.txt").size = 1000;
    raw.Block("gone.txt").packed = 1000;
    raw.Save(path);

    const MpqArchive reader = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> records = reader.Records();
    BOOST_TEST(FindRecord(records, "gone.txt")->marker);
    BOOST_TEST(mpq::EntryMethodToken(reader, *FindRecord(records, "gone.txt")) == "-");
    BOOST_TEST(reader.OpenFile("gone.txt")->IsMarker());
    GameFileSystem view;
    view.OpenArchive({ path });
    BOOST_TEST(Joined(view.Files()) == "live.txt");
    BOOST_TEST(Joined(view.DeletedNames()) == "gone.txt");
    BOOST_TEST(!view.Read("gone.txt").has_value());
    BOOST_TEST(mpq::ReadArchiveSummary({ path }).markers == 1u);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "gone.txt: a deletion marker with a size");
}

BOOST_AUTO_TEST_CASE(empty_entries_with_flags_they_do_not_need_read_as_nothing)
{
    TempFolder folder;
    const fs::path path = folder / "empty.mpq";
    constexpr std::string_view kNames[] = { "plain", "compressed", "imploded", "single", "encrypted", "sums" };
    const uint32_t flags[] = { 0, MPQ_FILE_COMPRESS, MPQ_FILE_IMPLODE, MPQ_FILE_COMPRESS | MPQ_FILE_SINGLE_UNIT, MPQ_FILE_ENCRYPTED | MPQ_FILE_KEY_V2, MPQ_FILE_COMPRESS | MPQ_FILE_SECTOR_CRC };
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        for (std::string_view name : kNames)
            AddBytes(archive, { name }, {});
    });
    RawArchive raw(path);
    for (size_t i = 0; i < std::size(kNames); ++i)
    {
        BlockEntry& block = raw.Block(kNames[i]);
        block.flags = MPQ_FILE_EXISTS | flags[i];
        block.size = 0;
        block.packed = 0;
    }
    raw.Save(path);

    const MpqArchive reader = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> records = reader.Records();
    for (std::string_view name : kNames)
    {
        BOOST_TEST_CONTEXT(name)
        {
            std::optional<ArchiveFile> file = reader.OpenVariant({ name });
            BOOST_REQUIRE(file.has_value());
            BOOST_TEST(file->Size() == 0u);
            BOOST_TEST(file->ReadAll().empty());
            uint8_t one = 0;
            BOOST_TEST(file->Read(std::span(&one, 1)) == 0u);
            BOOST_TEST(mpq::EntryMethodToken(reader, *FindRecord(records, name)) != "?");
        }
    }
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
}

BOOST_AUTO_TEST_CASE(an_encrypted_entry_without_a_name_gives_its_bytes_or_a_failure_but_no_garbage)
{
    const ByteVector text = CompressibleBytes(9000);
    const ByteVector wave = PcmWave(2, 4000);
    const ByteVector noise = NoiseBytes(5000);
    struct Case
    {
        std::string_view method;
        const ByteVector* bytes;
        bool readable;
    };
    const Case cases[] = {
        { "zlib-encrypted", &text, true },
        { "zlib-encrypted-v1", &text, true },
        { "stored-encrypted", &wave, true },
        { "stored-encrypted", &noise, false },
        { "zlib-single-encrypted", &text, false },
        { "stored-single-encrypted", &noise, false },
        { "stored-single-encrypted-v1", &noise, false },
    };
    for (const Case& one : cases)
    {
        BOOST_TEST_CONTEXT(fmt::format("{} of {} bytes", one.method, one.bytes->size()))
        {
            TempFolder folder;
            const fs::path path = folder / "unnamed.mpq";
            BuildArchive(path, RoomWithoutListfile(), [&](MpqArchive& archive) { AddBytes(archive, { "secret.bin" }, *one.bytes, one.method); });
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            const std::vector<ArchiveRecord> records = reader.Records();
            const auto entry = std::find_if(records.begin(), records.end(), [&](const ArchiveRecord& r) { return !r.hasName && (r.flags & MPQ_FILE_ENCRYPTED); });
            BOOST_REQUIRE(entry != records.end());
            const std::optional<Failure> failure = FailureOf([&] { BOOST_TEST((ReadEntry(reader, { entry->name }) == *one.bytes)); });
            if (one.readable)
                BOOST_TEST(!failure.has_value());
            else
                BOOST_TEST((failure == Failure::DecodeFailed));
            const std::string method = mpq::EntryMethodToken(reader, *entry);
            BOOST_TEST(!method.empty());
            GameFileSystem view;
            view.OpenArchive({ path });
            BOOST_TEST(view.UnnamedRecords().size() >= 1u);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_name_that_gives_another_key_fails_or_differs_but_does_not_crash)
{
    const ByteVector text = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path path = folder / "key.mpq";
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "secret.bin" }, text, "zlib-encrypted");
        AddBytes(archive, { "single.bin" }, text, "zlib-single-encrypted");
    });
    RawArchive raw(path);
    raw.Rename("secret.bin", "dir\\other.bin");
    raw.Rename("single.bin", "dir\\other2.bin");
    raw.Save(path);
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    for (std::string_view name : { "dir\\other.bin", "dir\\other2.bin" })
        BOOST_TEST(Refused(Failure::DecodeFailed, [&] { ReadEntry(reader, { name }); }), name);
}

BOOST_AUTO_TEST_CASE(sector_tables_that_lie_fail_the_read)
{
    const ByteVector text = CompressibleBytes(9000);
    struct Case
    {
        std::string_view what;
        size_t word;
        uint32_t value;
    };
    const Case cases[] = {
        { "second offset before the first", 1, 0 },
        { "offset larger than a sector away", 1, 0x7FFFFFFF },
        { "first offset beyond the extra limit", 0, 0x7FFFFFFF },
        { "last offset far away", 3, 0xFFFFFF00 },
    };
    for (const Case& one : cases)
    {
        BOOST_TEST_CONTEXT(one.what)
        {
            TempFolder folder;
            const fs::path path = folder / "sectors.mpq";
            BuildArchive(path, Room(), [&](MpqArchive& archive) { AddBytes(archive, { "a.bin" }, text); });
            ByteVector bytes = ReadDisk(path);
            const uint32_t at = RawArchive(path).Block("a.bin").position;
            SetU32(bytes, at + one.word * sizeof(uint32_t), one.value);
            WriteDisk(path, bytes);
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST(Refused(Failure::DecodeFailed, [&] { ReadEntry(reader, { "a.bin" }); }));
            BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)).find("a.bin") != std::string::npos);
        }
    }
}

BOOST_AUTO_TEST_CASE(sizes_in_the_block_table_that_lie_do_not_ask_for_the_memory)
{
    TempFolder folder;
    const fs::path path = folder / "sizes.mpq";
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "sectors.bin" }, CompressibleBytes(9000));
        AddBytes(archive, { "single.bin" }, CompressibleBytes(9000), "zlib-single");
        AddBytes(archive, { "stored.bin" }, NoiseBytes(9000), "stored");
    });
    RawArchive raw(path);
    raw.Block("sectors.bin").size = 0xFFFFFFF0;
    raw.Block("single.bin").size = 0xFFFFFFF0;
    raw.Block("stored.bin").size = 0xFFFFFFF0;
    raw.Save(path);
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { ReadEntry(reader, { "sectors.bin" }); }));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { ReadEntry(reader, { "single.bin" }); }));
    // SFileOpenFileEx takes an uncompressed file larger than the archive for a fake one, as map protectors make them.
    BOOST_TEST(!reader.OpenFile("stored.bin").has_value());
    BOOST_TEST(FindRecord(reader.Records(), "stored.bin") == nullptr);
}

BOOST_AUTO_TEST_CASE(a_block_past_the_end_of_the_file_is_no_entry)
{
    TempFolder folder;
    const fs::path path = folder / "past.mpq";
    BuildAb(path);
    const uint64_t size = fs::file_size(path);
    RawArchive raw(path);
    raw.Block("a.bin").position = (uint32_t)size + 100;
    raw.Save(path);
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST(!reader.OpenFile("a.bin").has_value());
    BOOST_TEST((ReadEntry(reader, { "b.bin" }) == NoiseBytes(5000)));
    BOOST_TEST(FindRecord(reader.Records(), "a.bin") == nullptr);
}

BOOST_AUTO_TEST_CASE(a_block_near_the_end_of_the_file_fails_the_read)
{
    TempFolder folder;
    const fs::path path = folder / "near.mpq";
    BuildAb(path);
    const uint64_t size = fs::file_size(path);
    RawArchive raw(path);
    raw.Block("a.bin").position = (uint32_t)size - 8;
    raw.Block("b.bin").position = (uint32_t)size - 8;
    raw.Save(path);
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { ReadEntry(reader, { "a.bin" }); }));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { ReadEntry(reader, { "b.bin" }); }));
}

BOOST_AUTO_TEST_CASE(deleted_and_free_hash_entries_on_the_way_to_a_name)
{
    TempFolder folder;
    const fs::path path = folder / "probe.mpq";
    BuildAb(path);
    const ByteVector original = CompressibleBytes(9000);
    {
        RawArchive raw(path);
        const size_t start = raw.ProbeStart("a.bin");
        const size_t count = raw.hash.size();
        const size_t now = (size_t)(&raw.Hash("a.bin") - raw.hash.data());
        const HashEntry entry = raw.hash[now];
        raw.hash[now].block = kHashFree;
        size_t next = (start + 1) & (count - 1);
        while (raw.hash[next].block != kHashFree)
            next = (next + 1) & (count - 1);
        raw.hash[next] = entry;
        if (raw.hash[start].block == kHashFree)
        {
            raw.hash[start].block = kHashDeleted;
            raw.hash[start].nameA = 0xFFFFFFFF;
            raw.hash[start].nameB = 0xFFFFFFFF;
        }
        for (size_t at = (start + 1) & (count - 1); at != next; at = (at + 1) & (count - 1))
            if (raw.hash[at].block == kHashFree)
                raw.hash[at].block = kHashDeleted;
        raw.Save(path);
    }
    {
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        BOOST_TEST((ReadEntry(reader, { "a.bin" }) == original));
        BOOST_TEST(FindRecord(mpq::ListEntries(reader, ""), "a.bin") != nullptr);
    }
    {
        RawArchive raw(path);
        const size_t start = raw.ProbeStart("a.bin");
        raw.hash[start].block = kHashFree;
        raw.Save(path);
    }
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST(!reader.OpenFile("a.bin").has_value());
    // SListFileCreateNodeForAllLocales walks the whole hash table where the search by name stops at a free entry, so the entry has its name and cannot be opened by it.
    BOOST_TEST(FindRecord(reader.Records(), "a.bin") != nullptr);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "a.bin: cannot open|(listfile): names not in the archive: 1");
    GameFileSystem view;
    view.OpenArchive({ path });
    BOOST_TEST(Joined(view.Files()) == "a.bin|b.bin");
    const mpq::FileSelection selection = mpq::SelectFiles(view, [](std::string_view) { return true; });
    BOOST_TEST(selection.skipped.otherLocales == 0u);
    TempFolder out;
    const mpq::ExtractReport report = mpq::ExtractFiles(view, selection, out.Path(), NoProgress);
    BOOST_TEST(report.written == 1u);
    BOOST_REQUIRE(report.failures.size() == 1u);
    BOOST_TEST(report.failures[0].name == "a.bin");
}

BOOST_AUTO_TEST_CASE(a_block_index_past_the_table_hides_only_that_entry)
{
    TempFolder folder;
    const fs::path path = folder / "index.mpq";
    BuildAb(path);
    for (const uint32_t index : { 1000u, 0x0FFFFFF0u, 0xFFFFFFF0u })
    {
        BOOST_TEST_CONTEXT(index)
        {
            const fs::path changed = folder / "changed.mpq";
            RawArchive raw(path);
            raw.Hash("a.bin").block = index;
            raw.Save(changed);
            const MpqArchive reader = MpqArchive::OpenForList({ changed });
            BOOST_TEST(!reader.OpenFile("a.bin").has_value());
            BOOST_TEST((ReadEntry(reader, { "b.bin" }) == NoiseBytes(5000)));
            BOOST_TEST(reader.Records().size() >= 3u);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_protector_entry_before_the_real_one_does_not_hide_it)
{
    TempFolder folder;
    const fs::path path = folder / "protector.mpq";
    BuildAb(path);
    RawArchive raw(path);
    const size_t start = raw.ProbeStart("a.bin");
    const HashEntry real = raw.Hash("a.bin");
    if ((size_t)(&raw.Hash("a.bin") - raw.hash.data()) == start)
    {
        raw.hash[start] = real;
        raw.hash[start].block = 0x0FFFFFF0;
        size_t next = (start + 1) & (raw.hash.size() - 1);
        while (raw.hash[next].block != kHashFree)
            next = (next + 1) & (raw.hash.size() - 1);
        raw.hash[next] = real;
    }
    raw.Save(path);
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST((ReadEntry(reader, { "a.bin" }) == CompressibleBytes(9000)));
}

BOOST_AUTO_TEST_CASE(two_names_on_one_block_read_the_same_bytes)
{
    TempFolder folder;
    const fs::path path = folder / "shared.mpq";
    BuildAb(path);
    RawArchive raw(path);
    raw.Insert("again.bin", raw.Hash("a.bin").block);
    raw.Save(path);
    const fs::path names = folder / "names.txt";
    WriteDisk(names, TextBytes("again.bin\r\n"));
    ArchiveSource source{ path };
    source.namesFiles = { names };
    const MpqArchive reader = MpqArchive::OpenForList(source);
    BOOST_TEST((ReadEntry(reader, { "a.bin" }) == CompressibleBytes(9000)));
    BOOST_TEST((ReadEntry(reader, { "again.bin" }) == CompressibleBytes(9000)));
    BOOST_TEST(reader.Records().size() >= 3u);
}

BOOST_AUTO_TEST_CASE(remove_takes_a_name_with_two_hash_entries_on_one_block)
{
    TempFolder folder;
    const fs::path path = folder / "shared.mpq";
    BuildAb(path);
    RawArchive raw(path);
    raw.Insert("a.bin", raw.Hash("a.bin").block);
    raw.Save(path);
    BOOST_TEST(EditWith(path, List(Op("remove", { { "mask", "a.bin" } }))).removed == 1u);
    BOOST_TEST(!MpqArchive::OpenForList({ path }).OpenFile("a.bin").has_value());
}

BOOST_AUTO_TEST_CASE(a_names_file_with_a_byte_order_mark_names_its_first_line)
{
    TempFolder folder;
    const fs::path path = folder / "unlisted.mpq";
    ArchiveLayout layout = Room();
    layout.listfile = false;
    BuildArchive(path, layout, [&](MpqArchive& archive) { AddBytes(archive, { "a.bin" }, TextBytes("a")); });
    const fs::path names = folder / "names.txt";
    WriteDisk(names, TextBytes("\xEF\xBB\xBF"
                               "a.bin\r\n"));
    ArchiveSource source{ path };
    source.namesFiles = { names };
    BOOST_TEST(mpq::ListEntries(MpqArchive::OpenForList(source), "a.bin").size() == 1u);

    WriteDisk(names, TextBytes("\xEF\xBB\xBF"));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(source); }));
}

BOOST_AUTO_TEST_CASE(markers_of_other_locales_are_other_locales_in_any_order)
{
    for (const bool markerFirst : { true, false })
        BOOST_TEST_CONTEXT(markerFirst)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            BuildArchive(path, Room(), [&](MpqArchive& archive) {
                if (markerFirst)
                    archive.AddMarker({ "x.txt", 0x419 });
                AddBytes(archive, { "x.txt", 0x407 }, TextBytes("de"));
                if (!markerFirst)
                    archive.AddMarker({ "x.txt", 0x419 });
            });
            GameFileSystem view;
            view.OpenArchive({ path });
            const mpq::FileSelection selection = mpq::SelectFiles(view, [](std::string_view) { return true; });
            BOOST_TEST(view.Files().empty());
            BOOST_TEST(selection.skipped.markers == 0u);
            BOOST_TEST(selection.skipped.otherLocales == 2u);
        }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_odd_tables)

namespace
{
    ByteVector EncryptedTable(std::span<const uint8_t> plain, std::string_view keyName)
    {
        ByteVector table(plain.begin(), plain.end());
        EncryptBytes(table, HashName(keyName, kHashKey));
        return table;
    }

    ByteVector CompressedTable(std::span<const uint8_t> plain, std::string_view keyName)
    {
        ByteVector table(plain.size() + 0x100);
        int size = (int)table.size();
        ByteVector input(plain.begin(), plain.end());
        BOOST_REQUIRE(SCompCompress(table.data(), &size, input.data(), (int)input.size(), MPQ_COMPRESSION_ZLIB, 0, -1));
        BOOST_REQUIRE((size_t)size < plain.size());
        table.resize(size);
        EncryptBytes(table, HashName(keyName, kHashKey));
        return table;
    }

    template <class Entry>
    std::span<const uint8_t> PlainBytes(const std::vector<Entry>& table)
    {
        return std::span((const uint8_t*)table.data(), table.size() * sizeof(Entry));
    }

    struct TablesFixture
    {
        ByteVector text = CompressibleBytes(9000);
        ByteVector noise = NoiseBytes(5000);

        void Write(const fs::path& path, int format = 2) const
        {
            BuildArchive(path, Room(format, 16), [&](MpqArchive& archive) {
                AddBytes(archive, { "text.bin" }, text);
                AddBytes(archive, { "noise.bin" }, noise, "stored");
            });
        }

        void CheckReads(const fs::path& path, bool readOnly) const
        {
            {
                const MpqArchive reader = MpqArchive::OpenForList({ path });
                BOOST_TEST((ReadEntry(reader, { "text.bin" }) == text));
                BOOST_TEST((ReadEntry(reader, { "noise.bin" }) == noise));
                BOOST_TEST(FindRecord(reader.Records(), "noise.bin") != nullptr);
            }
            BOOST_TEST(mpq::ReadArchiveSummary({ path }).files == 2u);
            MpqArchive editable = MpqArchive::OpenForEdit(path);
            BOOST_TEST(editable.Facts().readOnly == readOnly);
        }
    };

    // Puts the tables behind the data in the given order and with the given bytes, the rest of the header following them.
    void Reassemble(const fs::path& path, RawArchive& raw, std::span<const uint8_t> first, size_t gap, std::span<const uint8_t> second, bool hashFirst, std::span<const uint8_t> tail = {})
    {
        const uint64_t dataEnd = std::min(raw.HashPosition(), raw.BlockPosition());
        ByteVector out(raw.bytes.begin(), raw.bytes.begin() + dataEnd);
        const uint32_t firstAt = (uint32_t)out.size();
        out.insert(out.end(), first.begin(), first.end());
        out.resize(out.size() + gap, 0x6B);
        const uint32_t secondAt = (uint32_t)out.size();
        out.insert(out.end(), second.begin(), second.end());
        SetU32(out, kHeaderHashPosAt, hashFirst ? firstAt : secondAt);
        SetU32(out, kHeaderBlockPosAt, hashFirst ? secondAt : firstAt);
        SetU32(out, kHeaderArchiveSizeAt, (uint32_t)out.size());
        out.insert(out.end(), tail.begin(), tail.end());
        WriteDisk(path, out);
    }
}

BOOST_AUTO_TEST_CASE(a_wrong_archive_size_in_the_header_does_not_matter)
{
    const TablesFixture content;
    for (const int format : { 1, 2 })
        for (const uint32_t size : { 0u, 1u, 0x20u, 0x10000000u, 0xFFFFFFFFu })
        {
            BOOST_TEST_CONTEXT(fmt::format("format {} size {:#x}", format, size))
            {
                TempFolder folder;
                const fs::path path = folder / "size.mpq";
                content.Write(path, format);
                ByteVector bytes = ReadDisk(path);
                SetU32(bytes, kHeaderArchiveSizeAt, size);
                WriteDisk(path, bytes);
                content.CheckReads(path, false);
                const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
                BOOST_TEST(ErrorsOf(report) == "");
                BOOST_TEST((report.signature == SignatureState::None));
                BOOST_TEST((mpq::ReadArchiveSummary({ path }).facts.signature == SignatureKind::None));
            }
        }
}

BOOST_AUTO_TEST_CASE(a_wrong_archive_size_of_format_4_needs_a_new_header_md5_and_makes_it_read_only)
{
    const TablesFixture content;
    TempFolder folder;
    const fs::path path = folder / "size4.mpq";
    content.Write(path, 4);
    ByteVector bytes = ReadDisk(path);
    constexpr size_t kArchiveSize64At = 44;
    constexpr size_t kHeaderMd5At = 0xC0;
    SetU64(bytes, kArchiveSize64At, 0x7FFFFFFF0ull);
    WriteDisk(path, bytes);
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList({ path }); }));

    const std::array<uint8_t, 16> md5 = Md5Of(std::span(bytes).first(kHeaderMd5At));
    std::copy(md5.begin(), md5.end(), bytes.begin() + kHeaderMd5At);
    WriteDisk(path, bytes);
    content.CheckReads(path, true);
}

BOOST_AUTO_TEST_CASE(a_wrong_archive_size_of_format_3_fails_or_reads)
{
    const TablesFixture content;
    for (const uint64_t size : { 0ull, 0x20ull, 0x7FFFFFFF0ull })
    {
        BOOST_TEST_CONTEXT(size)
        {
            TempFolder folder;
            const fs::path path = folder / "size3.mpq";
            content.Write(path, 3);
            ByteVector bytes = ReadDisk(path);
            constexpr size_t kArchiveSize64At = 44;
            SetU64(bytes, kArchiveSize64At, size);
            WriteDisk(path, bytes);
            const std::optional<Failure> failure = FailureOf([&] {
                const MpqArchive reader = MpqArchive::OpenForList({ path });
                BOOST_TEST((ReadEntry(reader, { "noise.bin" }) == content.noise));
            });
            BOOST_TEST((!failure.has_value() || *failure == Failure::DecodeFailed));
        }
    }
}

BOOST_AUTO_TEST_CASE(bytes_behind_the_tables_are_left_alone_and_read_past)
{
    const TablesFixture content;
    for (const size_t tail : { size_t(1), size_t(0x100), size_t(0x104), size_t(0x1000) })
    {
        BOOST_TEST_CONTEXT(tail)
        {
            TempFolder folder;
            const fs::path path = folder / "tail.mpq";
            content.Write(path);
            WriteDisk(path, Concatenated(ReadDisk(path), NoiseBytes(tail, 31)));
            content.CheckReads(path, false);
            BOOST_TEST((mpq::VerifyArchive({ path }, NoProgress).signature == SignatureState::None));
            {
                MpqArchive edited = MpqArchive::OpenForEdit(path);
                AddBytes(edited, { "added" }, TextBytes("added"));
                edited.Finish();
            }
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST((ReadEntry(reader, { "added" }) == TextBytes("added")));
            BOOST_TEST((ReadEntry(reader, { "noise.bin" }) == content.noise));
        }
    }
}

BOOST_AUTO_TEST_CASE(tables_with_a_gap_or_in_the_other_order)
{
    const TablesFixture content;
    for (const int format : { 1, 2 })
    {
        for (const auto& [gap, hashFirst] : { std::pair{ size_t(0x1000), true }, std::pair{ size_t(0), false }, std::pair{ size_t(0x300), false } })
        {
            BOOST_TEST_CONTEXT(fmt::format("format {} gap {} hash first {}", format, gap, hashFirst))
            {
                TempFolder folder;
                const fs::path path = folder / "gap.mpq";
                content.Write(path, format);
                RawArchive raw(path);
                const ByteVector hash = EncryptedTable(PlainBytes(raw.hash), "(hash table)");
                const ByteVector block = EncryptedTable(PlainBytes(raw.blocks), "(block table)");
                Reassemble(path, raw, hashFirst ? hash : block, gap, hashFirst ? block : hash, hashFirst);
                // ConvertMpqHeaderToFormat4 calls format 2 malformed when the block table does not follow the hash table.
                content.CheckReads(path, format == 2 && !hashFirst);
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(tables_compressed_as_format_2_allows)
{
    const TablesFixture content;
    for (const auto& [packHash, packBlock] : { std::pair{ true, false }, std::pair{ false, true }, std::pair{ true, true } })
    {
        BOOST_TEST_CONTEXT(fmt::format("hash {} block {}", packHash, packBlock))
        {
            TempFolder folder;
            const fs::path path = folder / "packed.mpq";
            content.Write(path);
            RawArchive raw(path);
            const ByteVector hash = packHash ? CompressedTable(PlainBytes(raw.hash), "(hash table)") : EncryptedTable(PlainBytes(raw.hash), "(hash table)");
            const ByteVector block = packBlock ? CompressedTable(PlainBytes(raw.blocks), "(block table)") : EncryptedTable(PlainBytes(raw.blocks), "(block table)");
            Reassemble(path, raw, hash, 0, block, true);
            content.CheckReads(path, false);
            BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
        }
    }
}

namespace
{
    constexpr size_t kHeaderArchiveSize64At = 44;
    constexpr size_t kHeaderHetPosAt = 60;
    constexpr size_t kHeaderHashBytesAt = 68;
    constexpr size_t kHeaderBlockBytesAt = 76;
    constexpr size_t kHeaderMd5BlockAt = 112;
    constexpr size_t kHeaderMd5HashAt = 128;
    constexpr size_t kHeaderMd5At = 192;

    void SetMd5(ByteVector& bytes, size_t offset, std::span<const uint8_t> of)
    {
        const std::array<uint8_t, 16> md5 = Md5Of(of);
        std::copy(md5.begin(), md5.end(), bytes.begin() + offset);
    }

    // The tables as Data\Cache of a client keeps them. Formats 2 and 3 tell the packed sizes by the positions, and format 4 by its header.
    void PackTables(const fs::path& path, int format)
    {
        RawArchive raw(path);
        const ByteVector hash = CompressedTable(PlainBytes(raw.hash), "(hash table)");
        const ByteVector block = CompressedTable(PlainBytes(raw.blocks), "(block table)");
        Reassemble(path, raw, hash, 0, block, true);
        if (format < 3)
            return;
        ByteVector bytes = ReadDisk(path);
        SetU64(bytes, kHeaderArchiveSize64At, bytes.size());
        if (format == 4)
        {
            SetU64(bytes, kHeaderHashBytesAt, hash.size());
            SetU64(bytes, kHeaderBlockBytesAt, block.size());
            SetMd5(bytes, kHeaderMd5BlockAt, block);
            SetMd5(bytes, kHeaderMd5HashAt, hash);
            SetMd5(bytes, kHeaderMd5At, std::span(bytes).first(kHeaderMd5At));
        }
        WriteDisk(path, bytes);
    }

    constexpr uint32_t kManyFiles = 40;

    std::string ManyFileName(uint32_t index)
    {
        return fmt::format("dir\\file{:02}.txt", index);
    }

    ByteVector ManyFileBytes(uint32_t index)
    {
        return TextBytes(fmt::format("the bytes of file {}", index));
    }

    void WriteManyFiles(const fs::path& path, const ArchiveLayout& layout)
    {
        BuildArchive(path, layout, [](MpqArchive& archive) {
            for (uint32_t i = 0; i < kManyFiles; ++i)
                AddBytes(archive, { ManyFileName(i) }, ManyFileBytes(i));
        });
    }

    void CheckManyFiles(const fs::path& path)
    {
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        for (uint32_t i = 0; i < kManyFiles; ++i)
            BOOST_TEST((ReadEntry(reader, { ManyFileName(i) }) == ManyFileBytes(i)));
        BOOST_TEST(mpq::ListEntries(reader, "dir\\*").size() == kManyFiles);
    }
}

BOOST_AUTO_TEST_CASE(packed_tables_leave_nothing_out)
{
    for (const int format : { 2, 3, 4 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "packed.mpq";
            WriteManyFiles(path, Room(format, 64));
            PackTables(path, format);
            CheckManyFiles(path);

            const ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
            BOOST_TEST(summary.files == kManyFiles);
            BOOST_TEST(summary.unnamed == 0u);
            BOOST_TEST(!summary.facts.malformed);
            BOOST_TEST(!summary.facts.readOnly);
            BOOST_TEST(summary.facts.tableBytesPastEnd == 0u);
            BOOST_TEST(summary.facts.attributeColumns == mpq::DefaultAttributeColumns());

            const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
            BOOST_TEST(ErrorsOf(report) == "");
            BOOST_TEST(report.unnamed == 0u);
            BOOST_TEST(report.checked >= kManyFiles);

            {
                MpqArchive edited = MpqArchive::OpenForEdit(path);
                AddBytes(edited, { "added.txt" }, TextBytes("added"));
                edited.Finish();
            }
            CheckManyFiles(path);
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST((ReadEntry(reader, { "added.txt" }) == TextBytes("added")));
            BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
        }
    }
}

BOOST_AUTO_TEST_CASE(an_archive_with_a_het_table_that_does_not_load_saves_without_it)
{
    TempFolder folder;
    const fs::path path = folder / "het.mpq";
    ArchiveLayout layout = Room(4, 64);
    layout.rawChunk = 0x1000;
    WriteManyFiles(path, layout);
    FlipDiskByte(path, GetU64(ReadDisk(path), kHeaderHetPosAt));
    {
        MpqArchive edited = MpqArchive::OpenForEdit(path);
        AddBytes(edited, { "added.txt" }, TextBytes("added"));
        edited.Finish();
    }
    CheckManyFiles(path);
    BOOST_TEST(!MpqArchive::OpenForList({ path }).Facts().hasHet);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
}

BOOST_AUTO_TEST_CASE(a_packed_patch_of_a_chain_keeps_its_names_and_applies)
{
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path patch = folder / "patch.mpq";
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector after = MidVersion(before);
    WriteBase(base, before);
    BuildArchive(patch, Room(2, 64), [&](MpqArchive& archive) {
        AddRealPatch(archive, kPatched, before, after);
        for (uint32_t i = 0; i < kManyFiles; ++i)
            AddBytes(archive, { ManyFileName(i) }, ManyFileBytes(i));
    });
    PackTables(patch, 2);
    const ArchiveSource source = Chain(base, { patch });
    CheckPatchedFile(source, after);
    const MpqArchive reader = MpqArchive::OpenForList(source);
    BOOST_TEST(mpq::ListEntries(reader, "dir\\file*").size() == kManyFiles);
    BOOST_TEST((ReadEntry(reader, { ManyFileName(kManyFiles - 1) }) == ManyFileBytes(kManyFiles - 1)));
}

BOOST_AUTO_TEST_CASE(tables_cut_by_the_file_are_damage_counted_in_bytes)
{
    const TablesFixture content;
    for (const int format : { 1, 2 })
    {
        for (const uint64_t cut : { uint64_t(1), uint64_t(15), uint64_t(16), uint64_t(17) })
        {
            BOOST_TEST_CONTEXT(fmt::format("format {} cut {}", format, cut))
            {
                TempFolder folder;
                const fs::path path = folder / "cut.mpq";
                content.Write(path, format);
                fs::resize_file(path, fs::file_size(path) - cut);

                const ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
                BOOST_TEST(summary.facts.tableBytesPastEnd == cut);
                BOOST_TEST(mpq::IsDamaged(summary.facts));
                BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)).find("(tables)") != std::string::npos);
                GameFileSystem view;
                view.OpenArchive({ path });
                const ArchiveFacts& facts = summary.facts;
                BOOST_TEST(mpq::SelectFiles(view, [](std::string_view) { return true; }).skipped.lost == facts.missingNames + facts.orphanBlocks + facts.entriesPastEnd + 1u);
                BOOST_TEST(Refused(Failure::WriteFailed, [&] { mpq::TargetForEdit(path); }));
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(a_table_as_long_as_the_file_allows_is_not_cut)
{
    const TablesFixture content;
    TempFolder folder;
    const fs::path path = folder / "whole.mpq";
    content.Write(path);
    BOOST_TEST(mpq::ReadArchiveSummary({ path }).facts.tableBytesPastEnd == 0u);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
}

BOOST_AUTO_TEST_CASE(an_unknown_format_word_is_damage_off_a_map)
{
    const TablesFixture content;
    TempFolder folder;
    const fs::path path = folder / "word.mpq";
    content.Write(path);
    ByteVector bytes = ReadDisk(path);
    SetU16(bytes, kHeaderFormatAt, 0xFF);
    WriteDisk(path, bytes);

    const ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
    BOOST_TEST(summary.facts.format == 1);
    BOOST_TEST(summary.facts.formatWord == 0xFFu);
    BOOST_TEST(summary.facts.unknownFormatWord == 1u);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)).find("(header): a format word") != std::string::npos);
    GameFileSystem view;
    view.OpenArchive({ path });
    BOOST_TEST(mpq::SelectFiles(view, [](std::string_view) { return true; }).skipped.lost == 1u);

    for (const std::string_view extension : { "map.w3x", "map.scx" })
    {
        BOOST_TEST_CONTEXT(extension)
        {
            const fs::path map = folder / extension;
            WriteArchiveFile(map, { { "kept", TextBytes("kept") } }, 1);
            ByteVector mapBytes = ReadDisk(map);
            SetU16(mapBytes, kHeaderFormatAt, 0x77);
            WriteDisk(map, mapBytes);
            const ArchiveSummary mapSummary = mpq::ReadArchiveSummary({ map });
            BOOST_TEST(mapSummary.facts.map);
            BOOST_TEST(mapSummary.facts.format == 1);
            BOOST_TEST(mapSummary.facts.unknownFormatWord == 0u);
            const VerifyReport report = mpq::VerifyArchive({ map }, NoProgress);
            BOOST_TEST(ErrorsOf(report).find("(header)") == std::string::npos);
            BOOST_TEST(Has(report.note, "format word 119"));
        }
    }
}

BOOST_AUTO_TEST_CASE(entries_without_a_name_are_checked_by_their_aliases)
{
    const ByteVector noise = NoiseBytes(9000);
    TempFolder folder;
    const fs::path path = folder / "aliases.mpq";
    BuildArchive(path, RoomWithoutListfile(), [&](MpqArchive& archive) {
        AddBytes(archive, { "text.bin" }, CompressibleBytes(9000));
        AddBytes(archive, { "noise.bin" }, noise, "stored");
    });
    {
        const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
        BOOST_TEST(ErrorsOf(report) == "");
        BOOST_TEST(report.unnamed == 2u);
        BOOST_TEST(report.checked == 2u);
        BOOST_TEST(Has(report.note, "no (listfile)"));
    }
    FlipDiskByte(path, DiskOffsetOf(path, std::span(noise).first(64)) + 32);
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST(report.errors.size() == 1u);
    BOOST_TEST(Has(ErrorsOf(report), "File0000000"));
    BOOST_TEST(Has(ErrorsOf(report), "mismatch"));
}

BOOST_AUTO_TEST_CASE(a_listfile_that_leaves_entries_out_is_damage)
{
    TempFolder folder;
    const fs::path path = folder / "short.mpq";
    BuildArchive(path, RoomWithoutListfile(), [&](MpqArchive& archive) {
        AddBytes(archive, { "listed.txt" }, TextBytes("listed"));
        AddBytes(archive, { "left out.txt" }, TextBytes("left out"));
        AddBytes(archive, { "list.tmp" }, TextBytes("listed.txt\r\n"));
    });
    RawArchive raw(path);
    raw.Rename("list.tmp", "(listfile)");
    raw.Save(path);
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST(report.unnamed == 1u);
    BOOST_TEST(Has(ErrorsOf(report), "(listfile): 1 entry has no name in it"));
    BOOST_TEST(report.checked >= 2u);
}

BOOST_AUTO_TEST_CASE(an_encrypted_entry_whose_key_is_not_found_goes_unchecked)
{
    TempFolder folder;
    const fs::path path = folder / "key.mpq";
    BuildArchive(path, RoomWithoutListfile(), [&](MpqArchive& archive) {
        AddBytes(archive, { "secret.bin" }, CompressibleBytes(5000), "zlib-single-encrypted");
        AddBytes(archive, { "open.bin" }, CompressibleBytes(5000));
    });
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST(ErrorsOf(report) == "");
    BOOST_TEST(report.keysUnknown == 1u);
    BOOST_TEST(report.unchecked == 2u);
    BOOST_TEST(report.checked == 1u);
    BOOST_TEST(report.unnamed == 2u);

    const fs::path names = folder / "names.txt";
    WriteText(names, "secret.bin\r\nopen.bin\r\n");
    ArchiveSource source{ path };
    source.namesFiles = { names };
    const VerifyReport named = mpq::VerifyArchive(source, NoProgress);
    BOOST_TEST(named.keysUnknown == 0u);
    BOOST_TEST(named.checked == 2u);
}

BOOST_AUTO_TEST_CASE(a_long_names_file_takes_no_time_on_a_long_hash_table)
{
    TempFolder folder;
    const fs::path path = folder / "long.mpq";
    ArchiveLayout layout = RoomWithoutListfile();
    layout.maxFiles = mpq::kMaxEntries;
    WriteManyFiles(path, layout);
    std::string text;
    for (uint32_t i = 0; i < 300000; ++i)
        fmt::format_to(std::back_inserter(text), "Interface\\Not There\\name {}.blp\r\n", i);
    for (uint32_t i = 0; i < kManyFiles; ++i)
        fmt::format_to(std::back_inserter(text), "{}\r\n", ManyFileName(i));
    const fs::path names = folder / "names.txt";
    WriteText(names, text);
    ArchiveSource source{ path };
    source.namesFiles = { names };
    const auto start = std::chrono::steady_clock::now();
    const MpqArchive reader = MpqArchive::OpenForList(source);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    BOOST_TEST(seconds < 10.0);
    BOOST_TEST(mpq::ListEntries(reader, "dir\\*").size() == kManyFiles);
}

BOOST_AUTO_TEST_CASE(what_was_asked_before_does_not_change_the_counts)
{
    TempFolder folder;
    const fs::path path = folder / "counts.mpq";
    WriteManyFiles(path, RoomWithoutListfile(2, 64));
    for (const uint32_t openFlags : { 0u, (uint32_t)MPQ_OPEN_NO_LISTFILE })
    {
        BOOST_TEST_CONTEXT(openFlags)
        {
            const ArchiveSource source = SourceWith(path, openFlags);
            const auto unnamedOf = [](const std::vector<ArchiveRecord>& records) { return (uint32_t)std::count_if(records.begin(), records.end(), [](const ArchiveRecord& r) { return !r.hasName; }); };
            uint32_t beforeFacts = 0;
            {
                const MpqArchive first = MpqArchive::OpenForList(source);
                beforeFacts = unnamedOf(first.Records());
                BOOST_TEST(first.Census().unnamed == beforeFacts);
            }
            const MpqArchive second = MpqArchive::OpenForList(source);
            second.Facts();
            BOOST_TEST(unnamedOf(second.Records()) == beforeFacts);
            BOOST_TEST(second.Census().unnamed == beforeFacts);
            BOOST_TEST(mpq::ReadArchiveSummary(source).unnamed == beforeFacts);
            BOOST_TEST(mpq::VerifyArchive(source, NoProgress).unnamed == beforeFacts);
            BOOST_TEST(beforeFacts == kManyFiles);
        }
    }
}

BOOST_AUTO_TEST_CASE(named_records_are_the_named_ones_of_all_records)
{
    TempFolder folder;
    const fs::path path = folder / "records.mpq";
    constexpr uint32_t kGerman = 0x407;
    BuildArchive(path, Room(2, 64), [&](MpqArchive& archive) {
        for (uint32_t i = 0; i < kManyFiles; ++i)
            AddBytes(archive, { ManyFileName(i) }, ManyFileBytes(i));
        AddBytes(archive, { ManyFileName(0), kGerman }, TextBytes("german"));
        archive.AddMarker({ "gone.txt" });
    });
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    std::vector<ArchiveRecord> all = reader.Records();
    std::erase_if(all, [](const ArchiveRecord& r) { return !r.hasName; });
    const std::vector<ArchiveRecord> named = reader.NamedRecords();
    BOOST_REQUIRE(named.size() == all.size());
    for (size_t i = 0; i < all.size(); ++i)
    {
        BOOST_TEST(named[i].name == all[i].name);
        BOOST_TEST(named[i].locale == all[i].locale);
        BOOST_TEST(named[i].size == all[i].size);
        BOOST_TEST(named[i].packedSize == all[i].packedSize);
        BOOST_TEST(named[i].flags == all[i].flags);
        BOOST_TEST(named[i].time == all[i].time);
        BOOST_TEST(named[i].marker == all[i].marker);
    }
}

BOOST_AUTO_TEST_CASE(an_archive_of_few_entries_on_formats_3_and_4_can_be_edited)
{
    for (const int format : { 3, 4 })
    {
        for (const bool listfile : { true, false })
        {
            for (const uint32_t columns : { 0u, mpq::DefaultAttributeColumns() })
            {
                BOOST_TEST_CONTEXT(fmt::format("format {} listfile {} columns {}", format, listfile, columns))
                {
                    TempFolder folder;
                    const fs::path path = folder / "few.mpq";
                    ArchiveLayout layout;
                    layout.format = format;
                    layout.listfile = listfile;
                    layout.attributeColumns = columns;
                    MpqArchive::Create(path, layout).Finish();
                    const ArchiveSummary empty = mpq::ReadArchiveSummary({ path });
                    BOOST_TEST(!empty.facts.readOnly);
                    BOOST_TEST(empty.files == 0u);
                    {
                        MpqArchive edited = MpqArchive::OpenForEdit(path);
                        BOOST_TEST(!edited.Facts().readOnly);
                        edited.Grow(1);
                        AddBytes(edited, { "x.bin" }, TextBytes("small"));
                        edited.Finish();
                    }
                    {
                        const MpqArchive reader = MpqArchive::OpenForList({ path });
                        BOOST_TEST((ReadEntry(reader, { "x.bin" }) == TextBytes("small")));
                    }
                    BOOST_TEST(mpq::VerifyArchive({ path }, NoProgress).errors.empty());
                    {
                        MpqArchive edited = MpqArchive::OpenForEdit(path);
                        edited.Grow(1);
                        edited.AddMarker({ "gone.bin" });
                        edited.Finish();
                    }
                    {
                        MpqArchive edited = MpqArchive::OpenForEdit(path);
                        edited.Grow(1);
                        edited.Sign();
                        edited.Finish();
                    }
                    if (listfile)
                    {
                        MpqArchive edited = MpqArchive::OpenForEdit(path);
                        edited.Compact([](uint64_t, uint64_t) {});
                        edited.Finish();
                        MpqArchive grown = MpqArchive::OpenForEdit(path);
                        grown.SetMaxFiles(64);
                        grown.Finish();
                    }
                    const MpqArchive reader = MpqArchive::OpenForList({ path });
                    BOOST_TEST((ReadEntry(reader, { "x.bin" }) == TextBytes("small")));
                }
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(a_patch_file_of_an_archive_is_checked_by_the_md5_of_its_bytes)
{
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector after = MidVersion(before);
    const ByteVector patch = BsdiffPatch(before, after);
    TempFolder folder;
    const fs::path written = folder / "written.mpq";
    BuildArchive(written, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, before, after); });
    {
        const VerifyReport report = mpq::VerifyArchive({ written }, NoProgress);
        BOOST_TEST(ErrorsOf(report) == "");
        BOOST_TEST(report.checked == 2u);
        BOOST_TEST(report.unchecked == 1u);
    }
    const fs::path crafted = folder / "crafted.mpq";
    CraftPatchEntry(crafted, kPatched, patch, (uint32_t)after.size());
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ crafted }, NoProgress)) == "");
    FlipDiskByte(crafted, DiskOffsetOf(crafted, std::span(patch).first(0x20)) + 0x40);
    BOOST_TEST(Has(ErrorsOf(mpq::VerifyArchive({ crafted }, NoProgress)), "dir\\a.bin: MD5 mismatch"));
}

BOOST_AUTO_TEST_CASE(a_verify_with_nothing_to_check_against_says_so)
{
    TempFolder folder;
    const fs::path path = folder / "plain.mpq";
    ArchiveLayout layout = Room();
    layout.attributeColumns = 0;
    BuildArchive(path, layout, [](MpqArchive& archive) { AddBytes(archive, { "x.bin" }, TextBytes("x")); });
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST(ErrorsOf(report) == "");
    BOOST_TEST(report.checked == 0u);
    BOOST_TEST(report.unchecked != 0u);
    BOOST_TEST(Has(report.note, "nothing to check"));
}

BOOST_AUTO_TEST_CASE(a_compressed_table_that_does_not_unpack_is_decode_failed)
{
    const TablesFixture content;
    TempFolder folder;
    const fs::path path = folder / "badpack.mpq";
    content.Write(path);
    RawArchive raw(path);
    ByteVector hash = CompressedTable(PlainBytes(raw.hash), "(hash table)");
    DecryptBytes(hash, HashName("(hash table)", kHashKey));
    std::fill(hash.begin() + 1, hash.end(), (uint8_t)0x55);
    EncryptBytes(hash, HashName("(hash table)", kHashKey));
    const ByteVector block = EncryptedTable(PlainBytes(raw.blocks), "(block table)");
    Reassemble(path, raw, hash, 0, block, true);
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList({ path }); }));
}

BOOST_AUTO_TEST_CASE(tables_cut_by_the_end_of_the_file_read_what_there_is)
{
    const TablesFixture content;
    TempFolder folder;
    const fs::path path = folder / "cut.mpq";
    content.Write(path);
    RawArchive raw(path);
    const ByteVector hash = EncryptedTable(PlainBytes(raw.hash), "(hash table)");
    const ByteVector block = EncryptedTable(PlainBytes(raw.blocks), "(block table)");
    Reassemble(path, raw, block, 0, hash, false);
    const uint64_t whole = fs::file_size(path);
    const uint32_t hashBytes = (uint32_t)hash.size();
    for (const uint64_t keep : { whole - 16, whole - hashBytes / 2, whole - hashBytes + 16, whole - hashBytes })
    {
        BOOST_TEST_CONTEXT(keep)
        {
            const fs::path cut = folder / "cut-copy.mpq";
            fs::copy_file(path, cut, fs::copy_options::overwrite_existing);
            fs::resize_file(cut, keep);
            const std::optional<Failure> failure = FailureOf([&] {
                const MpqArchive reader = MpqArchive::OpenForList({ cut });
                BOOST_TEST(reader.Facts().readOnly);
                for (const ArchiveRecord& record : reader.Records())
                    FailureOf([&] { ReadEntry(reader, record.Key()); });
            });
            BOOST_TEST((!failure.has_value() || *failure == Failure::DecodeFailed));
        }
    }
}

BOOST_AUTO_TEST_CASE(table_sizes_that_lie_read_what_there_is)
{
    const TablesFixture content;
    struct Lie
    {
        std::string_view what;
        size_t at;
        uint32_t value;
    };
    const Lie lies[] = {
        { "hash table of a million entries", kHeaderHashCountAt, 0x00100000 },
        { "hash table of no entries", kHeaderHashCountAt, 0 },
        { "hash table size not a power of two", kHeaderHashCountAt, 17 },
        { "block table of a million entries", kHeaderBlockCountAt, 0x00100000 },
        { "block table of no entries", kHeaderBlockCountAt, 0 },
        { "tables at the end of the file", kHeaderHashPosAt, 0 },
    };
    for (const int format : { 1, 2 })
        for (const Lie& lie : lies)
        {
            BOOST_TEST_CONTEXT(fmt::format("format {}: {}", format, lie.what))
            {
                TempFolder folder;
                const fs::path path = folder / "lies.mpq";
                content.Write(path, format);
                ByteVector bytes = ReadDisk(path);
                SetU32(bytes, lie.at, lie.value);
                WriteDisk(path, bytes);
                const std::optional<Failure> failure = FailureOf([&] {
                    const MpqArchive reader = MpqArchive::OpenForList({ path });
                    for (const ArchiveRecord& record : reader.Records())
                        FailureOf([&] { ReadEntry(reader, record.Key()); });
                });
                BOOST_TEST((!failure.has_value() || *failure == Failure::DecodeFailed));
            }
        }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_odd_attributes)

namespace
{
    // (attributes) as a plain entry of the bytes a test wants: the table has two files, this entry and that of (listfile).
    void BuildWithAttributes(const fs::path& path, std::span<const uint8_t> attributes)
    {
        ArchiveLayout layout = Room();
        layout.attributeColumns = 0;
        BuildArchive(path, layout, [&](MpqArchive& archive) {
            AddBytes(archive, { "a.txt" }, TextBytes("aaaa"));
            AddBytes(archive, { "attributes.tmp" }, attributes);
        });
        RawArchive raw(path);
        raw.Rename("attributes.tmp", "(attributes)");
        raw.Save(path);
    }

    ByteVector AttributesHeader(uint32_t columns)
    {
        ByteVector bytes;
        PutLe(bytes, 100, 4);
        PutLe(bytes, columns, 4);
        return bytes;
    }

    void CheckAttributesIgnored(const fs::path& path)
    {
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        BOOST_TEST((ReadEntry(reader, { "a.txt" }) == TextBytes("aaaa")));
        BOOST_TEST(reader.Facts().attributeColumns == 0u);
        BOOST_TEST(!MpqArchive::OpenForVerify({ path }).VerifyFile({ "a.txt" }).Failed());
    }
}

BOOST_AUTO_TEST_CASE(attributes_of_a_wrong_shape_are_ignored)
{
    const std::vector<ByteVector> shapes = {
        {},
        { 1, 2, 3 },
        AttributesHeader(MPQ_ATTRIBUTE_CRC32),
        Concatenated(AttributesHeader(0xFFFF0000), NoiseBytes(8)),
        [] { ByteVector b; PutLe(b, 99, 4); PutLe(b, MPQ_ATTRIBUTE_CRC32, 4); return b; }(),
        NoiseBytes(1000),
    };
    for (size_t i = 0; i < shapes.size(); ++i)
    {
        BOOST_TEST_CONTEXT(i)
        {
            TempFolder folder;
            const fs::path path = folder / "attr.mpq";
            BuildWithAttributes(path, shapes[i]);
            CheckAttributesIgnored(path);
        }
    }
}

BOOST_AUTO_TEST_CASE(attributes_with_one_entry_less_or_with_a_word_for_each_patch_bit_load)
{
    TempFolder folder;
    const fs::path probe = folder / "probe.mpq";
    BuildWithAttributes(probe, AttributesHeader(0));
    const uint32_t entries = (uint32_t)RawArchive(probe).blocks.size();
    BOOST_REQUIRE(entries >= 3u);

    const auto withColumns = [&](uint32_t columns, uint32_t crcEntries, size_t tail) {
        ByteVector bytes = AttributesHeader(columns);
        for (uint32_t i = 0; i < crcEntries; ++i)
            PutLe(bytes, 0, 4);
        bytes.resize(bytes.size() + tail, 0);
        return bytes;
    };
    struct Shape
    {
        std::string_view what;
        uint32_t columns;
        ByteVector bytes;
    };
    const Shape shapes[] = {
        { "one entry less", MPQ_ATTRIBUTE_CRC32, withColumns(MPQ_ATTRIBUTE_CRC32, entries - 1, 0) },
        { "patch bit column missing", MPQ_ATTRIBUTE_CRC32 | MPQ_ATTRIBUTE_PATCH_BIT, withColumns(MPQ_ATTRIBUTE_CRC32 | MPQ_ATTRIBUTE_PATCH_BIT, entries, 0) },
        { "a word for each patch bit", MPQ_ATTRIBUTE_CRC32 | MPQ_ATTRIBUTE_PATCH_BIT, withColumns(MPQ_ATTRIBUTE_CRC32 | MPQ_ATTRIBUTE_PATCH_BIT, entries, entries * 4) },
    };
    for (const Shape& shape : shapes)
    {
        BOOST_TEST_CONTEXT(shape.what)
        {
            const fs::path path = folder / "attr.mpq";
            fs::remove(path);
            BuildWithAttributes(path, shape.bytes);
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST(reader.Facts().attributeColumns == shape.columns);
            BOOST_TEST((ReadEntry(reader, { "a.txt" }) == TextBytes("aaaa")));
            BOOST_TEST(!FindRecord(reader.Records(), "a.txt")->patch);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_patch_bit_in_the_attributes_flags_an_ordinary_entry_and_its_read_fails)
{
    TempFolder folder;
    const fs::path probe = folder / "probe.mpq";
    BuildWithAttributes(probe, AttributesHeader(0));
    RawArchive raw(probe);
    const uint32_t entries = (uint32_t)raw.blocks.size();
    const uint32_t block = raw.Hash("a.txt").block;
    BOOST_REQUIRE((entries + 6) / 8 == (entries + 7) / 8);
    ByteVector bytes = AttributesHeader(MPQ_ATTRIBUTE_PATCH_BIT);
    bytes.resize(bytes.size() + (entries + 7) / 8, 0);
    bytes[8 + block / 8] = (uint8_t)(0x80 >> (block % 8));

    const fs::path path = folder / "bit.mpq";
    BuildWithAttributes(path, bytes);
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST(FindRecord(reader.Records(), "a.txt")->patch);
    BOOST_TEST(reader.OpenVariant({ "a.txt" })->IsPatch());
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { reader.OpenVariant({ "a.txt" })->ReadAll(); }));
    BOOST_TEST(MpqArchive::OpenForVerify({ path }).VerifyFile({ "a.txt" }).readFailed);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_signatures)

namespace
{
    constexpr size_t kWeakSignatureBytes = 72;
    void BuildWithSignatureFile(const fs::path& path, std::span<const uint8_t> signature, int format = 2)
    {
        BuildArchive(path, Room(format), [&](MpqArchive& archive) {
            AddBytes(archive, { "a.txt" }, TextBytes("aaaa"));
            AddBytes(archive, { "signature.tmp" }, signature, "stored");
        });
        RawArchive raw(path);
        raw.Rename("signature.tmp", "(signature)");
        raw.Save(path);
    }

}

BOOST_AUTO_TEST_CASE(a_strong_signature_that_does_not_match_is_invalid_not_a_crash)
{
    for (const int format : { 1, 2, 3, 4 })
        for (const uint8_t fill : { (uint8_t)0x00, (uint8_t)0x01, (uint8_t)0x7F, (uint8_t)0xFF })
        {
            BOOST_TEST_CONTEXT(fmt::format("format {} fill {:#x}", format, fill))
            {
                TempFolder folder;
                const fs::path path = folder / "strong.mpq";
                WriteArchiveFile(path, { { "a.txt", TextBytes("aaaa") } }, format);
                WriteDisk(path, Concatenated(ReadDisk(path), StrongSignatureTail(fill)));
                BOOST_TEST((MpqArchive::OpenForList({ path }).Facts().signature == SignatureKind::Strong));
                BOOST_TEST((MpqArchive::OpenForVerify({ path }).VerifySignature() == SignatureState::StrongInvalid));
                const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
                BOOST_TEST((report.signature == SignatureState::StrongInvalid));
                BOOST_TEST(ErrorsOf(report).find("(signature)") != std::string::npos);
                BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ path }), { "a.txt" }) == TextBytes("aaaa")));
            }
        }
}

BOOST_AUTO_TEST_CASE(a_tail_that_is_not_a_strong_signature)
{
    TempFolder folder;
    const fs::path built = folder / "built.mpq";
    WriteArchiveFile(built, { { "a.txt", TextBytes("aaaa") } });
    const ByteVector archive = ReadDisk(built);
    ByteVector shortTail = StrongSignatureTail(1);
    shortTail.resize(shortTail.size() - 1);
    ByteVector otherSign = StrongSignatureTail(1);
    otherSign[0] = 'X';
    for (const ByteVector& tail : { shortTail, otherSign })
    {
        const fs::path path = folder / "tail.mpq";
        WriteDisk(path, Concatenated(archive, tail));
        BOOST_TEST((MpqArchive::OpenForList({ path }).Facts().signature == SignatureKind::None));
        BOOST_TEST((mpq::VerifyArchive({ path }, NoProgress).signature == SignatureState::None));
    }
}

BOOST_AUTO_TEST_CASE(editing_behind_a_strong_signature_leaves_no_valid_looking_one)
{
    TempFolder folder;
    const fs::path path = folder / "strong.mpq";
    WriteArchiveFile(path, { { "a.txt", TextBytes("aaaa") } });
    WriteDisk(path, Concatenated(ReadDisk(path), StrongSignatureTail(1)));
    {
        MpqArchive edited = MpqArchive::OpenForEdit(path);
        AddBytes(edited, { "b.txt" }, CompressibleBytes(9000));
        edited.Finish();
    }
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST((ReadEntry(reader, { "a.txt" }) == TextBytes("aaaa")));
    BOOST_TEST((ReadEntry(reader, { "b.txt" }) == CompressibleBytes(9000)));
    BOOST_TEST((reader.Facts().signature == SignatureKind::None));
    BOOST_TEST((mpq::VerifyArchive({ path }, NoProgress).signature == SignatureState::None));
}

BOOST_AUTO_TEST_CASE(a_weak_signature_goes_before_a_strong_one)
{
    TempFolder folder;
    const fs::path path = folder / "both.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "a.txt" }, TextBytes("aaaa"));
        archive.Sign();
    });
    WriteDisk(path, Concatenated(ReadDisk(path), StrongSignatureTail(1)));
    BOOST_TEST((MpqArchive::OpenForList({ path }).Facts().signature == SignatureKind::Weak));
    BOOST_TEST((mpq::VerifyArchive({ path }, NoProgress).signature == SignatureState::WeakValid));
}

BOOST_AUTO_TEST_CASE(stormlib_takes_a_signature_file_of_zeros_for_a_good_one)
{
    TempFolder folder;
    const fs::path path = folder / "zeros.mpq";
    BuildWithSignatureFile(path, ByteVector(kWeakSignatureBytes, 0));
    BOOST_TEST((MpqArchive::OpenForList({ path }).Facts().signature == SignatureKind::Weak));
    BOOST_TEST((mpq::VerifyArchive({ path }, NoProgress).signature == SignatureState::WeakValid));
}

BOOST_AUTO_TEST_CASE(a_signature_file_of_another_size_is_no_signature)
{
    for (const size_t size : { size_t(1), size_t(64), size_t(71), size_t(73), size_t(5000) })
    {
        BOOST_TEST_CONTEXT(size)
        {
            TempFolder folder;
            const fs::path path = folder / "other.mpq";
            BuildWithSignatureFile(path, NoiseBytes(size, 3));
            BOOST_TEST((MpqArchive::OpenForList({ path }).Facts().signature == SignatureKind::None));
            BOOST_TEST((mpq::VerifyArchive({ path }, NoProgress).signature == SignatureState::None));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_signature_file_of_noise_is_invalid)
{
    for (const int format : { 1, 2 })
    {
        TempFolder folder;
        const fs::path path = folder / "noise.mpq";
        BuildWithSignatureFile(path, NoiseBytes(kWeakSignatureBytes, 9), format);
        BOOST_TEST((mpq::VerifyArchive({ path }, NoProgress).signature == SignatureState::WeakInvalid));
    }
}

BOOST_AUTO_TEST_CASE(the_rare_flag_of_a_signature_file_stays_through_a_new_signature)
{
    TempFolder folder;
    const fs::path path = folder / "flag.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "a.txt" }, TextBytes("aaaa"));
        archive.Sign();
    });
    {
        RawArchive raw(path);
        raw.Block("(signature)").flags |= MPQ_FILE_SIGNATURE;
        raw.Save(path);
    }
    {
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        BOOST_TEST((reader.Facts().signature == SignatureKind::Weak));
        BOOST_TEST(FindRecord(reader.Records(), "(signature)") != nullptr);
        BOOST_TEST((FindRecord(reader.Records(), "(signature)")->flags & MPQ_FILE_SIGNATURE) != 0u);
    }
    const VerifyReport damaged = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST((damaged.signature == SignatureState::WeakInvalid));
    {
        MpqArchive edited = MpqArchive::OpenForEdit(path);
        AddBytes(edited, { "b.txt" }, TextBytes("bbbb"));
        edited.Finish();
    }
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST((report.signature == SignatureState::WeakValid));
    BOOST_TEST(ErrorsOf(report) == "");
}

BOOST_AUTO_TEST_CASE(a_failed_save_of_a_signed_archive_is_a_failure_not_a_crash)
{
    class WriteBlock
    {
    public:
        explicit WriteBlock(const fs::path& path)
        {
            m_file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (m_file == INVALID_HANDLE_VALUE || !LockFileEx(m_file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD, &m_range))
                throw std::runtime_error("cannot lock the archive");
        }
        ~WriteBlock()
        {
            UnlockFileEx(m_file, 0, MAXDWORD, MAXDWORD, &m_range);
            CloseHandle(m_file);
        }

    private:
        HANDLE m_file = INVALID_HANDLE_VALUE;
        OVERLAPPED m_range{};
    };

    TempFolder folder;
    const fs::path path = folder / "signed.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "a.txt" }, TextBytes("aaaa"));
        archive.Sign();
    });
    {
        MpqArchive archive = MpqArchive::OpenForEdit(path);
        AddBytes(archive, { "b.txt" }, CompressibleBytes(9000));
        const WriteBlock block(path);
        BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.Finish(); }));
        BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.Compact([](uint64_t, uint64_t) {}); }));
        archive.Facts();
        archive.VerifySignature();
    }
    {
        MpqArchive archive = MpqArchive::OpenForEdit(path);
        AddBytes(archive, { "c.txt" }, CompressibleBytes(9000));
        {
            const WriteBlock block(path);
            BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.Finish(); }));
        }
        archive.Finish();
    }
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST((report.signature == SignatureState::WeakValid));
    BOOST_TEST(ErrorsOf(report) == "");
    BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ path }), { "c.txt" }) == CompressibleBytes(9000)));
}

BOOST_AUTO_TEST_CASE(a_wrong_archive_size_makes_a_signature_invalid_not_a_failure)
{
    TempFolder folder;
    const fs::path path = folder / "size.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "a.txt" }, TextBytes("aaaa"));
        archive.Sign();
    });
    ByteVector bytes = ReadDisk(path);
    SetU32(bytes, kHeaderArchiveSizeAt, 0x7FFFFFF0);
    WriteDisk(path, bytes);
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST((report.signature == SignatureState::WeakInvalid));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_random_damage)

namespace
{
    constexpr int kRounds = 150;

    uint32_t NextRandom(uint64_t& state)
    {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return (uint32_t)(state >> 32);
    }

    ByteVector DamagedCopy(const ByteVector& good, uint64_t& state, size_t headerBytes)
    {
        ByteVector bytes = good;
        const uint32_t kind = NextRandom(state) % 4;
        const uint32_t flips = 1 + NextRandom(state) % 8;
        const size_t tablesAt = bytes.size() - std::min<size_t>(bytes.size() / 2, 0x800);
        for (uint32_t flip = 0; flip < flips; ++flip)
        {
            size_t at = 0;
            switch (kind)
            {
                case 0: at = NextRandom(state) % headerBytes; break;
                case 1: at = tablesAt + NextRandom(state) % (bytes.size() - tablesAt); break;
                default: at = NextRandom(state) % bytes.size(); break;
            }
            bytes[at] = kind == 3 ? (uint8_t)0xFF : (uint8_t)NextRandom(state);
        }
        if (NextRandom(state) % 8 == 0)
            bytes.resize(NextRandom(state) % bytes.size());
        return bytes;
    }

    void ExerciseReading(const ArchiveSource& source)
    {
        FailureOf([&] {
            BOOST_TEST_CHECKPOINT("open for list");
            const MpqArchive reader = MpqArchive::OpenForList(source);
            BOOST_TEST_CHECKPOINT("facts");
            reader.Facts();
            BOOST_TEST_CHECKPOINT("records");
            for (const ArchiveRecord& record : mpq::ListEntriesWithUnnamed(reader, ""))
            {
                BOOST_TEST_CHECKPOINT("method of " << record.name);
                mpq::EntryMethodToken(reader, record);
                FailureOf([&] {
                    BOOST_TEST_CHECKPOINT("read " << record.name);
                    std::optional<ArchiveFile> file = reader.OpenVariant(record.Key());
                    if (file && !file->IsMarker() && file->Size() < (1u << 24))
                        file->ReadAll();
                });
            }
        });
        FailureOf([&] {
            BOOST_TEST_CHECKPOINT("view");
            GameFileSystem view;
            view.OpenArchive(source);
            view.Files();
        });
        BOOST_TEST_CHECKPOINT("summary");
        FailureOf([&] { mpq::ReadArchiveSummary(source); });
        BOOST_TEST_CHECKPOINT("verify");
        FailureOf([&] { mpq::VerifyArchive(source, NoProgress); });
    }

    void ExerciseEditing(const fs::path& path)
    {
        FailureOf([&] {
            BOOST_TEST_CHECKPOINT("open for edit");
            MpqArchive archive = MpqArchive::OpenForEdit(path);
            BOOST_TEST_CHECKPOINT("add");
            FailureOf([&] { AddBytes(archive, { "added.txt" }, TextBytes("added")); });
            std::vector<ArchiveRecord> records;
            FailureOf([&] { records = archive.Records(); });
            int change = 0;
            for (const ArchiveRecord& record : records)
            {
                BOOST_TEST_CHECKPOINT("change " << record.name);
                if (!record.hasName || mpq::IsServiceName(record.name))
                    continue;
                const EntryKey key = record.Key();
                FailureOf([&] {
                    switch (change++ % 3)
                    {
                        case 0: archive.Rename(key, record.name + ".renamed"); break;
                        case 1: archive.Remove(key); break;
                        default: archive.AddMarker(key); break;
                    }
                });
            }
            BOOST_TEST_CHECKPOINT("grow");
            FailureOf([&] { archive.Grow(64); });
            BOOST_TEST_CHECKPOINT("attributes");
            FailureOf([&] { archive.SetAttributes(MPQ_ATTRIBUTE_ALL); });
            BOOST_TEST_CHECKPOINT("sign");
            FailureOf([&] { archive.Sign(); });
            BOOST_TEST_CHECKPOINT("compact");
            FailureOf([&] { archive.Compact([](uint64_t, uint64_t) {}); });
            BOOST_TEST_CHECKPOINT("finish");
            archive.Finish();
        });
    }

    ByteVector GoodArchive(const TempFolder& folder, int format, std::string_view name)
    {
        const fs::path path = folder / name;
        ArchiveLayout layout = Room(format, 16);
        layout.rawChunk = format == 4 ? 0x1000 : 0;
        BuildArchive(path, layout, [&](MpqArchive& archive) {
            AddBytes(archive, { "zlib.bin" }, CompressibleBytes(6000));
            AddBytes(archive, { "stored.bin" }, NoiseBytes(3000), "stored");
            AddBytes(archive, { "secret.bin" }, CompressibleBytes(5000), "zlib-encrypted");
            AddBytes(archive, { "single.bin" }, CompressibleBytes(5000), format == 1 ? "zlib-single" : "lzma-single");
            AddBytes(archive, { "bzip.bin" }, CompressibleBytes(5000), "bzip2");
            AddBytes(archive, { "pk.bin" }, CompressibleBytes(5000), "pkware");
            AddBytes(archive, { "implode.bin" }, CompressibleBytes(5000), "implode");
            AddBytes(archive, { "sparse.bin" }, CompressibleBytes(5000), "sparse+zlib");
            AddBytes(archive, { "empty.bin" }, {});
            archive.AddMarker({ "gone.bin" });
            archive.Sign();
        });
        return ReadDisk(path);
    }
}

BOOST_AUTO_TEST_CASE(damaged_archives_never_crash_reading)
{
    for (const int format : { 1, 2, 3, 4 })
    {
        BOOST_TEST_CHECKPOINT("format " << format);
        TempFolder folder;
        const ByteVector good = GoodArchive(folder, format, "good.mpq");
        uint64_t state = 0x1234567890ABCDEFull + format;
        const fs::path path = folder / "damaged.mpq";
        for (int round = 0; round < kRounds; ++round)
        {
            BOOST_TEST_CHECKPOINT("format " << format << " round " << round);

            WriteDisk(path, DamagedCopy(good, state, format == 1 ? 0x20 : format == 2 ? 0x2C : format == 3 ? 0x44 : 0xD0));
            ExerciseReading({ path });
        }
    }
}

BOOST_AUTO_TEST_CASE(damaged_archives_never_crash_editing)
{
    for (const int format : { 1, 2, 3, 4 })
    {
        BOOST_TEST_CHECKPOINT("format " << format);
        TempFolder folder;
        const ByteVector good = GoodArchive(folder, format, "good.mpq");
        uint64_t state = 0xFEDCBA0987654321ull + format;
        const fs::path path = folder / "damaged.mpq";
        for (int round = 0; round < kRounds / 2; ++round)
        {
            BOOST_TEST_CHECKPOINT("format " << format << " round " << round);
            WriteDisk(path, DamagedCopy(good, state, format == 1 ? 0x20 : format == 2 ? 0x2C : format == 3 ? 0x44 : 0xD0));
            ExerciseEditing(path);
        }
    }
}

BOOST_AUTO_TEST_CASE(damaged_containers_never_crash_reading)
{
    TempFolder folder;
    const ByteVector flat = GoodArchive(folder, 2, "flat.mpq");
    uint64_t state = 0x0F1E2D3C4B5A6978ull;
    for (int round = 0; round < kRounds / 4; ++round)
    {
        BOOST_TEST_CHECKPOINT("round " << round);
        const fs::path part = folder / "damaged.part";
        WriteDisk(part, DamagedCopy(PartContainer(flat, 0x1000), state, 0x34 + 0x14 * 8));
        ExerciseReading(SourceWith(part, STREAM_PROVIDER_PARTIAL));

        const fs::path set = folder / "damaged.set";
        WriteDisk(fs::path(set) += ".0", DamagedCopy(flat, state, 0x2C));
        ExerciseReading(SourceWith(set, STREAM_PROVIDER_BLOCK4));

        ByteVector encrypted = flat;
        CryptMpqeChunks(encrypted, kKnownAuthCodes[0]);
        const fs::path mpqe = folder / "damaged.mpqe";
        WriteDisk(mpqe, DamagedCopy(encrypted, state, 0x40));
        ExerciseReading(SourceWith(mpqe, STREAM_PROVIDER_MPQE));
    }
}

BOOST_AUTO_TEST_CASE(damaged_patches_never_crash_reading)
{
    const ByteVector before = CompressibleBytes(9000);
    const ByteVector mid = MidVersion(before);
    const ByteVector good = BsdiffPatch(before, mid);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    WriteBase(base, before);
    const fs::path patches = folder / "patches.mpq";
    uint64_t state = 0x1122334455667788ull;
    for (int round = 0; round < kRounds; ++round)
    {
        BOOST_TEST_CHECKPOINT("round " << round);
        ByteVector patch = good;
        const size_t limit = round % 2 == 0 ? std::min<size_t>(patch.size(), 0x100) : patch.size();
        const uint32_t flips = 1 + NextRandom(state) % 6;
        for (uint32_t flip = 0; flip < flips; ++flip)
            patch[NextRandom(state) % limit] = (uint8_t)NextRandom(state);
        fs::remove(patches);
        CraftPatchEntry(patches, kPatched, patch, (uint32_t)mid.size());
        ExerciseReading(Chain(base, { patches }));
    }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_compacting_damage)

namespace
{
    void BuildForCompacting(const fs::path& path)
    {
        BuildArchive(path, Room(), [&](MpqArchive& archive) {
            AddBytes(archive, { "sums.bin" }, CompressibleBytes(9000));
            AddBytes(archive, { "kept.bin" }, NoiseBytes(3000), "stored");
        });
    }

    bool CompactRefuses(const fs::path& path)
    {
        MpqArchive archive = MpqArchive::OpenForEdit(path);
        return Refused(Failure::WriteFailed, [&] { archive.Compact([](uint64_t, uint64_t) {}); });
    }
}

BOOST_AUTO_TEST_CASE(a_stored_file_with_the_sector_sum_flag_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "stored.mpq";
    BuildForCompacting(path);
    RawArchive raw(path);
    raw.Block("kept.bin").flags |= MPQ_FILE_SECTOR_CRC;
    raw.Save(path);
    BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ path }), { "kept.bin" }) == NoiseBytes(3000)));
    BOOST_TEST(CompactRefuses(path));
}

BOOST_AUTO_TEST_CASE(a_compression_flag_of_no_meaning_leaves_a_stored_file_and_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "mask.mpq";
    BuildForCompacting(path);
    RawArchive raw(path);
    BlockEntry& block = raw.Block("sums.bin");
    block.flags = (block.flags & ~MPQ_FILE_COMPRESS_MASK) | 0xD400;
    raw.Save(path);
    BOOST_TEST(CompactRefuses(path));
}

BOOST_AUTO_TEST_CASE(a_sum_block_larger_than_its_sums_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "sums.mpq";
    BuildForCompacting(path);
    ByteVector bytes = ReadDisk(path);
    const uint32_t at = RawArchive(path).Block("sums.bin").position;
    constexpr uint32_t kSectors = 3;
    SetU32(bytes, at + (kSectors + 1) * sizeof(uint32_t), GetU32(bytes, at + kSectors * sizeof(uint32_t)) + 0x1000);
    WriteDisk(path, bytes);
    BOOST_TEST(CompactRefuses(path));
}

BOOST_AUTO_TEST_CASE(a_patch_of_no_data_is_refused)
{
    const ByteVector before = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path path = folder / "patch.mpq";
    BuildArchive(path, Room(), [&](MpqArchive& archive) { AddRealPatch(archive, kPatched, before, MidVersion(before)); });
    ByteVector bytes = ReadDisk(path);
    const uint32_t at = RawArchive(path).Block(kPatched).position;
    constexpr size_t kPatchInfoDataSize = 8;
    SetU32(bytes, at + kPatchInfoDataSize, 0);
    WriteDisk(path, bytes);
    BOOST_TEST(CompactRefuses(path));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_stormlib_facts)

BOOST_AUTO_TEST_CASE(an_open_file_blocks_what_rebuilds_the_tables)
{
    TempFolder folder;
    const fs::path path = folder / "open.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("a") } });
    MpqArchive archive = MpqArchive::OpenForEdit(path);
    {
        const std::optional<ArchiveFile> file = archive.OpenVariant({ "a" });
        BOOST_REQUIRE(file.has_value());
        BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.Compact([](uint64_t, uint64_t) {}); }));
        BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.Grow(100); }));
        BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.SetMaxFiles(100); }));
    }
    archive.Grow(100);
    archive.SetMaxFiles(1000);
    archive.Compact([](uint64_t, uint64_t) {});
    archive.Finish();
    BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ path }), { "a" }) == TextBytes("a")));
}

BOOST_AUTO_TEST_CASE(asking_for_the_facts_saves_an_archive_with_unsaved_changes)
{
    TempFolder folder;
    const fs::path path = folder / "unsaved.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("a") } });
    const uint64_t before = fs::file_size(path);
    MpqArchive archive = MpqArchive::OpenForEdit(path);
    AddBytes(archive, { "b" }, NoiseBytes(50000));
    archive.Facts();
    BOOST_TEST(fs::file_size(path) > before + 40000);
    archive.Finish();
}

BOOST_AUTO_TEST_CASE(a_handle_for_verifying_has_no_names)
{
    TempFolder folder;
    const fs::path path = folder / "names.mpq";
    WriteArchiveFile(path, { { "dir\\a.txt", TextBytes("a") } });
    const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
    BOOST_TEST(FindRecord(verifier.Records(), "dir\\a.txt") == nullptr);
    BOOST_TEST((ReadEntry(verifier, { "dir\\a.txt" }) == TextBytes("a")));
    BOOST_TEST(FindRecord(MpqArchive::OpenForList({ path }).Records(), "dir\\a.txt") != nullptr);
}

BOOST_AUTO_TEST_CASE(creating_does_not_make_the_folder_and_refuses_a_file_that_is_there)
{
    TempFolder folder;
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { MpqArchive::Create(folder / "no folder" / "a.mpq", Room()); }));
    BOOST_TEST(!fs::exists(folder / "no folder"));
    const fs::path other = folder / "other.bin";
    WriteDisk(other, NoiseBytes(1000));
    BOOST_TEST(Refused(Failure::BadUsage, [&] { MpqArchive::Create(other, Room()); }));
    BOOST_TEST((ReadDisk(other) == NoiseBytes(1000)));
}

BOOST_AUTO_TEST_CASE(a_read_handle_gives_no_changes_on_closing)
{
    TempFolder folder;
    const fs::path path = folder / "same.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("a") } });
    const ByteVector before = ReadDisk(path);
    {
        const fs::path names = folder / "names.txt";
        WriteDisk(names, TextBytes("a\r\nb\r\n"));
        ArchiveSource source{ path };
        source.namesFiles = { names };
        const MpqArchive reader = MpqArchive::OpenForList(source);
        reader.Facts();
        reader.Records();
        ReadEntry(reader, { "a" });
    }
    BOOST_TEST((ReadDisk(path) == before));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_lost_entries)

namespace
{
    constexpr size_t kBigFile = 20000;

    void BuildThree(const fs::path& path, int format = 2)
    {
        BuildArchive(path, Room(format), [&](MpqArchive& archive) {
            AddBytes(archive, { "a.txt" }, CompressibleBytes(4500));
            AddBytes(archive, { "b.bin" }, NoiseBytes(kBigFile));
            AddBytes(archive, { "c.bin" }, TextBytes("ccc"));
        });
    }

    mpq::json CompactOps()
    {
        return List(Op("compact"));
    }

    mpq::json AddOps(const fs::path& file)
    {
        return List(Op("add", { { "file", mpq::PathToUtf8(file) }, { "name", "new.txt" } }));
    }

    uint32_t LostInSelection(const fs::path& path)
    {
        GameFileSystem view;
        view.OpenArchive({ path });
        return mpq::SelectFiles(view, [](std::string_view) { return true; }).skipped.lost;
    }

    void CheckEditsRefused(const fs::path& path, const fs::path& folder)
    {
        const ByteVector before = ReadDisk(path);
        BOOST_TEST(Refused(Failure::WriteFailed, [&] { mpq::TargetForEdit(path); }));
        const fs::path names = folder / "names.txt";
        WriteDisk(names, TextBytes("a.txt\r\n"));
        BOOST_TEST(Refused(Failure::WriteFailed, [&] { mpq::MergeNamesInArchive(path, names, NoProgress); }));
        const mpq::EditTarget allowing = mpq::TargetAllowingUnnamed(path);
        BOOST_TEST(!allowing.warnings.empty());
        BOOST_TEST(Refused(Failure::WriteFailed, [&] { mpq::CheckOperations(allowing, mpq::ParseOperations(CompactOps())); }));
        BOOST_TEST((ReadDisk(path) == before));
    }
}

BOOST_AUTO_TEST_CASE(a_whole_archive_has_nothing_lost)
{
    for (const int format : { 1, 2, 3, 4 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "whole.mpq";
            BuildThree(path, format);
            const ArchiveFacts facts = mpq::ReadArchiveSummary({ path }).facts;
            BOOST_TEST(!mpq::IsDamaged(facts));
            BOOST_TEST(mpq::DamageText(facts).empty());
            BOOST_TEST(LostInSelection(path) == 0u);
            BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");

            const fs::path file = folder / "new.txt";
            WriteDisk(file, TextBytes("new"));
            mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(AddOps(file))), NoProgress);
            mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(mpq::json::array({ mpq::json{ { "op", "remove" }, { "mask", "b.bin" } } }))), NoProgress);
            BOOST_TEST(!mpq::IsDamaged(mpq::ReadArchiveSummary({ path }).facts));
            mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(CompactOps())), NoProgress);
            BOOST_TEST(!mpq::IsDamaged(mpq::ReadArchiveSummary({ path }).facts));
            BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
        }
    }
}

BOOST_AUTO_TEST_CASE(one_bit_of_the_encrypted_block_table_is_seen_everywhere)
{
    TempFolder folder;
    const fs::path path = folder / "bit.mpq";
    BuildThree(path);
    ByteVector bytes = ReadDisk(path);
    bytes[GetU32(bytes, kHeaderBlockPosAt) + 2] ^= 1;
    WriteDisk(path, bytes);

    const ArchiveFacts facts = mpq::ReadArchiveSummary({ path }).facts;
    BOOST_TEST(mpq::IsDamaged(facts));
    BOOST_TEST(!mpq::DamageText(facts).empty());
    BOOST_TEST(!mpq::VerifyArchive({ path }, NoProgress).errors.empty());
    BOOST_TEST(LostInSelection(path) != 0u);
    CheckEditsRefused(path, folder.Path());
}

BOOST_AUTO_TEST_CASE(a_block_no_hash_entry_leads_to_is_an_orphan)
{
    TempFolder folder;
    const fs::path path = folder / "orphan.mpq";
    BuildThree(path);
    {
        RawArchive raw(path);
        raw.Hash("b.bin").block = kHashDeleted;
        raw.Save(path);
    }
    const ArchiveFacts facts = mpq::ReadArchiveSummary({ path }).facts;
    BOOST_TEST(facts.orphanBlocks == 1u);
    BOOST_TEST(facts.missingNames == 1u);
    BOOST_TEST(facts.entriesPastEnd == 0u);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "(listfile): names not in the archive: 1|(block table): blocks no hash entry leads to: 1");
    BOOST_TEST(LostInSelection(path) == 2u);
    CheckEditsRefused(path, folder.Path());
}

BOOST_AUTO_TEST_CASE(allowing_unnamed_entries_goes_on_with_a_warning_and_drops_what_was_lost)
{
    TempFolder folder;
    const fs::path path = folder / "orphan.mpq";
    BuildThree(path);
    {
        RawArchive raw(path);
        raw.Hash("b.bin").block = kHashDeleted;
        raw.Save(path);
    }
    const fs::path file = folder / "new.txt";
    WriteDisk(file, TextBytes("new"));
    const mpq::EditReport report = mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetAllowingUnnamed(path), mpq::ParseOperations(AddOps(file))), NoProgress);
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(report.warnings.size() == 1u);
    BOOST_TEST(mpq::ReadArchiveSummary({ path }).files == 3u);
    BOOST_TEST(!mpq::IsDamaged(mpq::ReadArchiveSummary({ path }).facts));
}

BOOST_AUTO_TEST_CASE(entries_past_the_end_of_the_file_are_counted)
{
    TempFolder folder;
    const fs::path start = folder / "start.mpq";
    BuildThree(start);
    {
        RawArchive raw(start);
        raw.Block("b.bin").position = (uint32_t)raw.bytes.size() + 1000;
        raw.Save(start);
    }
    const ArchiveFacts startFacts = mpq::ReadArchiveSummary({ start }).facts;
    BOOST_TEST(startFacts.entriesPastEnd == 1u);
    BOOST_TEST(startFacts.orphanBlocks == 0u);
    BOOST_TEST(startFacts.missingNames == 1u);
    BOOST_TEST(Has(ErrorsOf(mpq::VerifyArchive({ start }, NoProgress)), "(block table): entries past the end of the file: 1"));
    CheckEditsRefused(start, folder.Path());

    const fs::path packed = folder / "packed.mpq";
    BuildThree(packed);
    {
        RawArchive raw(packed);
        raw.Block("b.bin").packed = (uint32_t)raw.bytes.size();
        raw.Save(packed);
    }
    const ArchiveFacts packedFacts = mpq::ReadArchiveSummary({ packed }).facts;
    BOOST_TEST(packedFacts.entriesPastEnd == 1u);
    BOOST_TEST(packedFacts.orphanBlocks == 0u);
    BOOST_TEST(packedFacts.missingNames == 0u);
    CheckEditsRefused(packed, folder.Path());
}

BOOST_AUTO_TEST_CASE(a_file_stormlib_takes_for_a_fake_is_missing)
{
    for (const int format : { 2, 3 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "fake.mpq";
            BuildThree(path, format);
            {
                RawArchive raw(path);
                BlockEntry& block = raw.Block("b.bin");
                block.flags &= ~MPQ_FILE_COMPRESS_MASK;
                block.size = (uint32_t)raw.bytes.size() + 1;
                raw.Save(path);
            }
            const ArchiveFacts facts = mpq::ReadArchiveSummary({ path }).facts;
            BOOST_TEST(facts.missingNames == 1u);
            BOOST_TEST(Has(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)), "(listfile): names not in the archive: 1"));
            CheckEditsRefused(path, folder.Path());
        }
    }
}

BOOST_AUTO_TEST_CASE(a_file_that_became_a_marker_is_an_error)
{
    TempFolder folder;
    const fs::path path = folder / "marker.mpq";
    BuildThree(path);
    {
        RawArchive raw(path);
        raw.Block("b.bin").flags |= MPQ_FILE_DELETE_MARKER;
        raw.Save(path);
    }
    BOOST_TEST(Has(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)), "b.bin: a deletion marker with a size"));
}

BOOST_AUTO_TEST_CASE(names_of_the_listfile_that_are_not_there_are_counted)
{
    TempFolder folder;
    const fs::path path = folder / "names.mpq";
    BuildArchive(path, RoomWithoutListfile(), [&](MpqArchive& archive) {
        AddBytes(archive, { "a.txt" }, TextBytes("aa"));
        AddBytes(archive, { "listfile.tmp" }, TextBytes("a.txt\r\nnothing.txt\r\nnor.txt;a.txt;this.txt\r\n"));
    });
    RawArchive raw(path);
    raw.Rename("listfile.tmp", "(listfile)");
    raw.Save(path);
    const ArchiveFacts facts = mpq::ReadArchiveSummary({ path }).facts;
    BOOST_TEST(facts.missingNames == 3u);
    BOOST_TEST(facts.orphanBlocks == 0u);
    BOOST_TEST(Has(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)), "(listfile): names not in the archive: 3"));
    CheckEditsRefused(path, folder.Path());
}

BOOST_AUTO_TEST_CASE(a_name_with_a_slash_that_was_hashed_with_a_backslash_is_named)
{
    TempFolder folder;
    const fs::path path = folder / "slash.mpq";
    BuildArchive(path, RoomWithoutListfile(), [&](MpqArchive& archive) {
        AddBytes(archive, { "a\\b.txt" }, TextBytes("bb"));
        AddBytes(archive, { "listfile.tmp" }, TextBytes("a/b.txt\r\n"));
    });
    {
        RawArchive raw(path);
        raw.Rename("listfile.tmp", "(listfile)");
        raw.Save(path);
    }
    {
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        BOOST_TEST(FindRecord(mpq::ListEntries(reader, ""), "a\\b.txt") != nullptr);
        BOOST_TEST((reader.OpenFile("a/b.txt")->ReadAll() == TextBytes("bb")));
    }
    const ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
    BOOST_TEST(summary.unnamed == 0u);
    BOOST_TEST(summary.facts.missingNames == 0u);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");

    const fs::path file = folder / "new.txt";
    WriteDisk(file, TextBytes("new"));
    BOOST_TEST(mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(AddOps(file))), NoProgress).added == 1u);
    const MpqArchive edited = MpqArchive::OpenForList({ path });
    BOOST_TEST((ReadEntry(edited, { "a\\b.txt" }) == TextBytes("bb")));
    const ByteVector listed = ReadEntry(edited, { "(listfile)" });
    BOOST_TEST(Has(std::string_view((const char*)listed.data(), listed.size()), "a\\b.txt"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_sectors)

namespace
{
    constexpr uint32_t kRealSector = 4096;
    constexpr uint16_t kShiftOf16384 = 5;

    void DeclareSectorsOf16384(const fs::path& path)
    {
        ByteVector bytes = ReadDisk(path);
        SetU16(bytes, kHeaderSectorAt, kShiftOf16384);
        WriteDisk(path, bytes);
    }

    std::string LongName(int index)
    {
        return fmt::format("Interface\\Long\\Folder\\Of\\Many\\Files\\file{:04}.txt", index);
    }

    // Enough names and entries for (listfile) and (attributes) to take more than a sector themselves.
    struct OtherSectorsFixture
    {
        static constexpr int kSmall = 200;
        ByteVector packed = CompressibleBytes(9000);
        ByteVector noise = NoiseBytes(30000);

        void Write(const fs::path& path) const
        {
            ArchiveLayout layout = Room(2, kSmall + 8);
            layout.sectorSize = kRealSector;
            BuildArchive(path, layout, [&](MpqArchive& archive) {
                AddBytes(archive, { "packed.bin" }, packed);
                AddBytes(archive, { "noise.bin" }, noise);
                for (int i = 0; i < kSmall; ++i)
                    AddBytes(archive, { LongName(i) }, TextBytes(LongName(i)));
            });
            DeclareSectorsOf16384(path);
        }
    };

    uint32_t SuccessfulReads(const MpqArchive& reader, const OtherSectorsFixture& content)
    {
        uint32_t good = 0;
        good += ReadEntry(reader, { "packed.bin" }) == content.packed;
        good += ReadEntry(reader, { "noise.bin" }) == content.noise;
        good += ReadEntry(reader, { LongName(7) }) == TextBytes(LongName(7));
        return good;
    }

    void CheckRefusesEditing(const fs::path& path, const fs::path& folder)
    {
        const ByteVector before = ReadDisk(path);
        BOOST_TEST(Refused(Failure::BadUsage, [&] { mpq::TargetForEdit(path); }));
        BOOST_TEST(Refused(Failure::BadUsage, [&] { mpq::TargetAllowingUnnamed(path); }));
        BOOST_TEST(Refused(Failure::BadUsage, [&] { MpqArchive::OpenForEdit(path); }));
        BOOST_TEST(Refused(Failure::BadUsage, [&] { MpqArchive::OpenForNames(path); }));
        const fs::path names = folder / "names.txt";
        WriteDisk(names, TextBytes("a.txt\r\n"));
        BOOST_TEST(Refused(Failure::BadUsage, [&] { mpq::MergeNamesInArchive(path, names, NoProgress); }));
        BOOST_TEST((ReadDisk(path) == before));
    }
}

BOOST_AUTO_TEST_CASE(files_in_smaller_sectors_than_the_header_says_read_as_they_are)
{
    const OtherSectorsFixture content;
    TempFolder folder;
    const fs::path path = folder / "other.mpq";
    content.Write(path);

    const ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
    BOOST_TEST(summary.facts.sectorSize == 16384u);
    BOOST_TEST(summary.facts.otherSectorSize == kRealSector);
    BOOST_TEST(summary.facts.filesInOtherSectors >= 2u);
    BOOST_TEST(summary.facts.readOnly);
    BOOST_TEST(summary.unnamed == 0u);
    BOOST_TEST(summary.files == (uint32_t)OtherSectorsFixture::kSmall + 2);
    BOOST_TEST(!mpq::IsDamaged(summary.facts));
    BOOST_TEST(summary.facts.attributeColumns == mpq::DefaultAttributeColumns());

    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST(SuccessfulReads(reader, content) == 3u);
    BOOST_TEST(mpq::MethodToken(reader.DetectMethod({ "packed.bin" }).value()) == "zlib");
    BOOST_TEST(mpq::MethodToken(reader.DetectMethod({ "noise.bin" }).value()) == "uncompressed");

    const MpqArchive plainReader = MpqArchive::OpenForRead({ path });
    BOOST_TEST(SuccessfulReads(plainReader, content) == 3u);

    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST(ErrorsOf(report) == "");
    BOOST_TEST(report.checked >= (uint32_t)OtherSectorsFixture::kSmall + 2);
}

BOOST_AUTO_TEST_CASE(reading_a_part_of_such_a_file_gives_the_right_bytes)
{
    const OtherSectorsFixture content;
    TempFolder folder;
    const fs::path path = folder / "other.mpq";
    content.Write(path);
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    std::optional<ArchiveFile> file = reader.OpenFile("noise.bin");
    ByteVector first(5000);
    file->ReadInto(first);
    ByteVector second(10000);
    file->ReadInto(second);
    BOOST_TEST(std::equal(first.begin(), first.end(), content.noise.begin()));
    BOOST_TEST(std::equal(second.begin(), second.end(), content.noise.begin() + first.size()));
}

BOOST_AUTO_TEST_CASE(such_an_archive_is_not_a_target_and_is_a_source)
{
    const OtherSectorsFixture content;
    TempFolder folder;
    const fs::path path = folder / "other.mpq";
    content.Write(path);
    CheckRefusesEditing(path, folder.Path());

    const fs::path target = folder / "target.mpq";
    ArchiveLayout layout = Room(2, OtherSectorsFixture::kSmall + 8);
    const mpq::json copy = mpq::json::array({ mpq::json{ { "op", "copy" }, { "from", mpq::PathToUtf8(path) } } });
    const mpq::EditReport report = mpq::CreateArchive(target, layout, mpq::CheckOperations(mpq::TargetForCreate(target, layout), mpq::ParseOperations(copy)), NoProgress);
    BOOST_TEST(report.added == (uint32_t)OtherSectorsFixture::kSmall + 2);
    BOOST_TEST(report.converted == 0u);
    const MpqArchive reader = MpqArchive::OpenForList({ target });
    BOOST_TEST(SuccessfulReads(reader, content) == 3u);
    BOOST_TEST(reader.Facts().filesInOtherSectors == 0u);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ target }, NoProgress)) == "");
}

BOOST_AUTO_TEST_CASE(files_in_the_declared_sectors_next_to_them_read_too)
{
    const ByteVector kept = CompressibleBytes(50000);
    TempFolder folder;
    const fs::path other = folder / "declared.mpq";
    ArchiveLayout declared = Room();
    declared.sectorSize = 16384;
    BuildArchive(other, declared, [&](MpqArchive& archive) { AddBytes(archive, { "big16.bin" }, kept); });
    RawArchive source(other);
    const BlockEntry sourceBlock = source.Block("big16.bin");
    const std::span<const uint8_t> entryBytes = std::span<const uint8_t>(source.bytes).subspan(sourceBlock.position, sourceBlock.packed);

    const OtherSectorsFixture content;
    const fs::path path = folder / "mixed.mpq";
    ArchiveLayout layout = Room(2, 8);
    layout.sectorSize = kRealSector;
    BuildArchive(path, layout, [&](MpqArchive& archive) {
        AddBytes(archive, { "packed.bin" }, content.packed);
        AddBytes(archive, { "big16.bin" }, kept);
    });
    {
        RawArchive raw(path);
        BlockEntry& block = raw.Block("big16.bin");
        BOOST_REQUIRE(sourceBlock.packed <= block.packed);
        std::copy(entryBytes.begin(), entryBytes.end(), raw.bytes.begin() + block.position);
        block.packed = sourceBlock.packed;
        raw.Save(path);
    }
    DeclareSectorsOf16384(path);

    const ArchiveFacts facts = mpq::ReadArchiveSummary({ path }).facts;
    BOOST_TEST(facts.otherSectorSize == kRealSector);
    BOOST_TEST(facts.filesInOtherSectors >= 1u);
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST((ReadEntry(reader, { "packed.bin" }) == content.packed));
    BOOST_TEST((ReadEntry(reader, { "big16.bin" }) == kept));
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
}

BOOST_AUTO_TEST_CASE(extra_words_in_a_sector_table_do_not_look_like_smaller_sectors)
{
    const ByteVector bytes = CompressibleBytes(6000);
    TempFolder folder;
    const fs::path path = folder / "extra.mpq";
    ArchiveLayout layout = Room();
    layout.attributeColumns = 0;
    BuildArchive(path, layout, [&](MpqArchive& archive) {
        AddBytes(archive, { "x.bin" }, bytes, "zlib-nocrc");
        AddBytes(archive, { "pad.bin" }, NoiseBytes(64), "stored");
    });
    RawArchive raw(path);
    BlockEntry& block = raw.Block("x.bin");
    const uint32_t tableAt = block.position;
    const uint32_t word0 = GetU32(raw.bytes, tableAt);
    const uint32_t word1 = GetU32(raw.bytes, tableAt + 4);
    const uint32_t word2 = GetU32(raw.bytes, tableAt + 8);
    BOOST_REQUIRE(word0 == 12u);
    const ByteVector sectors(raw.bytes.begin() + tableAt + word0, raw.bytes.begin() + tableAt + word2);
    // Three sectors of 2048 would have this table, whose length a protector can give two sectors of 4096 with a word to spare.
    SetU32(raw.bytes, tableAt, 16);
    SetU32(raw.bytes, tableAt + 4, word1 + 4);
    SetU32(raw.bytes, tableAt + 8, word2 + 4);
    SetU32(raw.bytes, tableAt + 12, word2 + 4);
    std::copy(sectors.begin(), sectors.end(), raw.bytes.begin() + tableAt + 16);
    block.packed = word2 + 4;
    raw.Save(path);

    const MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST(reader.Facts().filesInOtherSectors == 0u);
    BOOST_TEST((ReadEntry(reader, { "x.bin" }) == bytes));
}

BOOST_AUTO_TEST_CASE(a_sector_that_comes_short_is_a_failure_and_not_zeros)
{
    for (const std::string_view method : { "zlib", "zlib-nocrc", "zlib-single", "zlib-encrypted-v1", "pkware", "bzip2" })
    {
        BOOST_TEST_CONTEXT(method)
        {
            TempFolder folder;
            const fs::path path = folder / "short.mpq";
            ArchiveLayout layout = Room();
            layout.attributeColumns = 0;
            BuildArchive(path, layout, [&](MpqArchive& archive) { AddBytes(archive, { "x.bin" }, CompressibleBytes(6000), method); });
            RawArchive raw(path);
            raw.Block("x.bin").size = 8000;
            raw.Save(path);

            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST(Refused(Failure::DecodeFailed, [&] { reader.OpenFile("x.bin")->ReadAll(); }));
            BOOST_TEST(Has(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)), "x.bin: cannot read"));
            GameFileSystem view;
            view.OpenArchive({ path });
            const mpq::ExtractReport extract = mpq::ExtractFiles(view, mpq::SelectFiles(view, [](std::string_view) { return true; }), folder / "out", NoProgress);
            BOOST_TEST(extract.written == 0u);
            BOOST_TEST(extract.failures.size() == 1u);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_sector_of_no_bytes_is_a_failure_and_not_zeros)
{
    const ByteVector bytes = CompressibleBytes(9000);
    TempFolder folder;
    const fs::path path = folder / "empty.mpq";
    ArchiveLayout layout = Room();
    layout.attributeColumns = 0;
    BuildArchive(path, layout, [&](MpqArchive& archive) { AddBytes(archive, { "x.bin" }, bytes, "zlib-nocrc"); });
    RawArchive raw(path);
    const uint32_t tableAt = raw.Block("x.bin").position;
    SetU32(raw.bytes, tableAt + 8, GetU32(raw.bytes, tableAt + 4));
    raw.Save(path);
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList({ path }).OpenFile("x.bin")->ReadAll(); }));
}

BOOST_AUTO_TEST_CASE(sectors_that_really_end_in_zeros_read_back)
{
    ByteVector bytes = CompressibleBytes(kRealSector * 3);
    for (uint32_t sector = 1; sector <= 3; ++sector)
        std::fill_n(bytes.end() - sector * kRealSector + kRealSector - 100, 100, (uint8_t)0);
    for (const std::string_view method : { "zlib", "zlib-single", "zlib-encrypted", "zlib-single-encrypted", "pkware" })
    {
        BOOST_TEST_CONTEXT(method)
        {
            TempFolder folder;
            const fs::path path = folder / "zeros.mpq";
            BuildArchive(path, Room(), [&](MpqArchive& archive) { AddBytes(archive, { "x.bin" }, bytes, method); });
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST((ReadEntry(reader, { "x.bin" }) == bytes));
            std::optional<ArchiveFile> file = reader.OpenFile("x.bin");
            ByteVector part(kRealSector + 1);
            file->ReadInto(part);
            BOOST_TEST(std::equal(part.begin(), part.end(), bytes.begin()));
        }
    }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_old_maps)

namespace
{
    constexpr std::string_view kMapMarker = "marker of the second file";

    void BuildMap(const fs::path& path, int format)
    {
        BuildArchive(path, Room(format), [&](MpqArchive& archive) {
            AddBytes(archive, { "a.txt" }, CompressibleBytes(9000));
            AddBytes(archive, { "b.txt" }, TextBytes(kMapMarker));
        });
    }
}

BOOST_AUTO_TEST_CASE(info_tells_what_a_map_really_is)
{
    for (const std::string_view extension : { ".w3x", ".w3m", ".scx", ".scm", ".W3X" })
    {
        for (const int format : { 1, 2 })
        {
            BOOST_TEST_CONTEXT(extension << " format " << format)
            {
                TempFolder folder;
                const fs::path built = folder / "built.mpq";
                BuildMap(built, format);
                const fs::path map = folder / fmt::format("m{}", extension);
                fs::rename(built, map);
                const ArchiveSummary summary = mpq::ReadArchiveSummary({ map });
                BOOST_TEST(summary.facts.format == format);
                BOOST_TEST(summary.facts.map);
                BOOST_TEST(summary.facts.attributeColumns == mpq::DefaultAttributeColumns());
                BOOST_TEST(!summary.facts.readOnly);
                BOOST_TEST(summary.files == 2u);
                BOOST_TEST(mpq::ArchiveInfoJson(summary)["map"].get<bool>());
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(a_plain_name_is_no_map)
{
    TempFolder folder;
    const fs::path path = folder / "plain.mpq";
    BuildMap(path, 2);
    const ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
    BOOST_TEST(!summary.facts.map);
    BOOST_TEST(!mpq::ArchiveInfoJson(summary)["map"].get<bool>());
    BOOST_TEST(mpq::VerifyArchive({ path }, NoProgress).note.empty());
}

BOOST_AUTO_TEST_CASE(verify_checks_the_sums_of_a_map_by_its_name)
{
    TempFolder folder;
    const fs::path built = folder / "built.mpq";
    BuildMap(built, 2);
    const fs::path map = folder / "m.w3x";
    fs::rename(built, map);
    const VerifyReport clean = mpq::VerifyArchive({ map }, NoProgress);
    BOOST_TEST(ErrorsOf(clean) == "");
    BOOST_TEST(clean.checked >= 2u);
    BOOST_TEST(clean.note.empty());

    FlipDiskByte(map, DiskOffsetOf(map, TextBytes(kMapMarker)));
    const VerifyReport damaged = mpq::VerifyArchive({ map }, NoProgress);
    BOOST_TEST(Has(ErrorsOf(damaged), "b.txt"));
}

BOOST_AUTO_TEST_CASE(a_map_by_its_header_is_read_as_a_map_and_verify_says_so)
{
    constexpr uint32_t kHm3wSignature = 0x57334D48;
    TempFolder folder;
    const fs::path built = folder / "built.mpq";
    BuildMap(built, 2);
    ByteVector head;
    PutLe(head, kHm3wSignature, 4);
    head.resize(512, 0);
    const fs::path path = folder / "header.mpq";
    WriteDisk(path, Concatenated(head, ReadDisk(built)));

    const ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
    BOOST_TEST(summary.facts.map);
    BOOST_TEST(summary.facts.format == 2);
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST(!report.note.empty());
    BOOST_TEST(report.checked == 0u);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_uncompressed)

BOOST_AUTO_TEST_CASE(implode_takes_a_file_whose_sectors_were_not_imploded)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    ByteVector mixed = NoiseBytes(4096);
    const ByteVector compressible = CompressibleBytes(8000);
    mixed.insert(mixed.end(), compressible.begin(), compressible.end());
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "a.bin" }, CompressibleBytes(9000), "uncompressed");
        AddBytes(archive, { "mixed.bin" }, mixed, "zlib");
    });
    {
        RawArchive raw(path);
        BlockEntry& block = raw.Block("a.bin");
        block.flags = (block.flags & ~MPQ_FILE_COMPRESS) | MPQ_FILE_IMPLODE;
        raw.Save(path);
    }
    BOOST_REQUIRE((ReadEntry(MpqArchive::OpenForList({ path }), { "a.bin" }) == CompressibleBytes(9000)));
    BOOST_TEST(EditWith(path, List(Op("set-method", { { "mask", "*.bin" }, { "method", "implode" } }))).recompressed == 2u);
    BOOST_TEST(EditWith(path, List(Op("set-method", { { "mask", "*.bin" }, { "method", "implode" } }))).recompressed == 0u);
    BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ path }), { "a.bin" }) == CompressibleBytes(9000)));
    BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ path }), { "mixed.bin" }) == mixed));
}

BOOST_AUTO_TEST_CASE(a_file_that_did_not_compress_has_its_own_token)
{
    const ByteVector noise = NoiseBytes(20000);
    struct Case
    {
        std::string_view method;
        std::string_view token;
    };
    constexpr Case cases[] = {
        { "lzma", "uncompressed" },
        { "zlib-nocrc", "uncompressed-nocrc" },
        { "zlib-single", "uncompressed-single" },
        { "zlib-encrypted", "uncompressed-encrypted" },
        { "bzip2-single-encrypted-v1", "uncompressed-single-encrypted-v1" },
    };
    for (const Case& one : cases)
    {
        BOOST_TEST_CONTEXT(one.method)
        {
            TempFolder folder;
            const fs::path path = folder / "noise.mpq";
            BuildArchive(path, Room(), [&](MpqArchive& archive) { AddBytes(archive, { "x.bin" }, noise, one.method); });
            BOOST_TEST(MethodOf(path, "x.bin") == one.token);
            BOOST_TEST(mpq::ClientReads(mpq::ParseMethod(one.token)));
            BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ path }), { "x.bin" }) == noise));
        }
    }
}

BOOST_AUTO_TEST_CASE(an_empty_file_and_a_file_that_compressed_keep_their_tokens)
{
    TempFolder folder;
    const fs::path path = folder / "tokens.mpq";
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "empty.bin" }, {}, "lzma");
        AddBytes(archive, { "text.bin" }, CompressibleBytes(9000), "lzma");
    });
    BOOST_TEST(MethodOf(path, "empty.bin") == "zlib");
    BOOST_TEST(MethodOf(path, "text.bin") == "lzma");
}

BOOST_AUTO_TEST_CASE(set_method_leaves_it_alone_only_for_a_method_that_compresses)
{
    const ByteVector noise = NoiseBytes(20000);
    TempFolder folder;
    const fs::path path = folder / "noise.mpq";
    BuildArchive(path, Room(), [&](MpqArchive& archive) { AddBytes(archive, { "x.bin" }, noise, "lzma"); });
    const ByteVector before = ReadDisk(path);

    BOOST_TEST(EditWith(path, List(Op("set-method", { { "mask", "x.bin" }, { "method", "lzma" } }))).recompressed == 0u);
    BOOST_TEST(EditWith(path, List(Op("set-method", { { "mask", "x.bin" }, { "method", "bzip2" } }))).recompressed == 0u);
    BOOST_TEST(MethodOf(path, "x.bin") == "uncompressed");
    BOOST_TEST(ReadDisk(path).size() == before.size());

    BOOST_TEST(EditWith(path, List(Op("set-method", { { "mask", "x.bin" }, { "method", "lzma-encrypted" } }))).recompressed == 1u);
    BOOST_TEST(MethodOf(path, "x.bin") == "uncompressed-encrypted");

    BOOST_TEST(EditWith(path, List(Op("set-method", { { "mask", "x.bin" }, { "method", "stored" } }))).recompressed == 1u);
    BOOST_TEST(MethodOf(path, "x.bin") == "stored");
    BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ path }), { "x.bin" }) == noise));
}

BOOST_AUTO_TEST_CASE(copy_writes_it_with_zlib_and_does_not_count_a_conversion)
{
    const ByteVector noise = NoiseBytes(20000);
    TempFolder folder;
    const fs::path source = folder / "source.mpq";
    BuildArchive(source, Room(), [&](MpqArchive& archive) { AddBytes(archive, { "x.bin" }, noise, "lzma"); });
    const fs::path target = folder / "target.mpq";
    const ArchiveLayout layout = Room();
    const mpq::json ops = List(Op("copy", { { "from", mpq::PathToUtf8(source) } }));
    const mpq::EditReport report = mpq::CreateArchive(target, layout, mpq::CheckOperations(mpq::TargetForCreate(target, layout), mpq::ParseOperations(ops)), NoProgress);
    BOOST_TEST(report.converted == 0u);
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(MethodOf(target, "x.bin") == "uncompressed");
    BOOST_TEST((ReadEntry(MpqArchive::OpenForList({ target }), { "x.bin" }) == noise));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_table_sizes)

BOOST_AUTO_TEST_CASE(create_and_set_max_files_make_one_table)
{
    struct Case
    {
        uint32_t count;
        uint32_t table;
    };
    constexpr Case cases[] = { { 4, 4 }, { 5, 8 }, { 1023, 1024 }, { 1024, 1024 }, { 1025, 2048 }, { mpq::kMaxEntries, mpq::kMaxEntries } };
    for (const Case& one : cases)
    {
        BOOST_TEST_CONTEXT(one.count)
        {
            TempFolder folder;
            const fs::path created = folder / "created.mpq";
            ArchiveLayout layout = Room();
            layout.maxFiles = one.count;
            BuildArchive(created, layout, [](MpqArchive&) {});
            BOOST_TEST(MpqArchive::OpenForList({ created }).Facts().hashEntries == one.table);

            const fs::path resized = folder / "resized.mpq";
            ArchiveLayout small = Room();
            small.maxFiles = 3;
            BuildArchive(resized, small, [](MpqArchive&) {});
            {
                MpqArchive archive = MpqArchive::OpenForEdit(resized);
                archive.SetMaxFiles(one.count);
                archive.Finish();
            }
            BOOST_TEST(MpqArchive::OpenForList({ resized }).Facts().hashEntries == one.table);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_table_of_the_smallest_sizes_still_has_the_service_files)
{
    TempFolder folder;
    const fs::path path = folder / "small.mpq";
    ArchiveLayout layout = Room();
    layout.maxFiles = 1;
    BuildArchive(path, layout, [](MpqArchive&) {});
    const ArchiveFacts facts = MpqArchive::OpenForList({ path }).Facts();
    BOOST_TEST(facts.hasListfile);
    BOOST_TEST(facts.hasAttributes);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_format_1_limit)

BOOST_AUTO_TEST_CASE(a_file_of_2_gib_is_refused_on_format_1_before_it_is_read)
{
    TempFolder folder;
    const fs::path path = folder / "f1.mpq";
    ArchiveLayout layout = Room(1);
    MpqArchive archive = MpqArchive::Create(path, layout);
    const mpq::FileContent limit{ (uint32_t)mpq::kMaxFormat1File, [](std::span<uint8_t>) -> size_t { throw std::logic_error("must not be read"); } };
    BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.AddFile({ "big" }, limit, mpq::ParseMethod("stored"), 0); }));
    archive.Finish();
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_platform_entries)

namespace
{
    constexpr uint8_t kPlatformValue = 7;

    void BuildWithPlatform(const fs::path& path, const ByteVector& plain, const ByteVector& withPlatform)
    {
        BuildArchive(path, Room(), [&](MpqArchive& archive) {
            AddBytes(archive, { "plain.txt" }, plain);
            AddBytes(archive, { "platform.txt" }, withPlatform);
        });
        RawArchive raw(path);
        raw.Hash("platform.txt").platform = kPlatformValue;
        raw.Save(path);
    }

    const ArchiveRecord& RequireRecord(const std::vector<ArchiveRecord>& records, std::string_view name)
    {
        const ArchiveRecord* const found = FindRecord(records, name);
        BOOST_REQUIRE(found != nullptr);
        return *found;
    }
}

BOOST_AUTO_TEST_CASE(platform_and_bytes_survive_the_edits_that_do_not_touch_the_entry)
{
    const ByteVector plain = CompressibleBytes(5000);
    const ByteVector withPlatform = CompressibleBytes(7000);
    const mpq::json ops[] = {
        { { "op", "remove" }, { "mask", "plain.txt" } },
        { { "op", "rename" }, { "old", "plain.txt" }, { "new", "other.txt" } },
        { { "op", "set-method" }, { "mask", "plain.txt" }, { "method", "bzip2" } },
    };
    for (const mpq::json& op : ops)
    {
        BOOST_TEST_CONTEXT(op.dump())
        {
            TempFolder folder;
            const fs::path path = folder / "platform.mpq";
            BuildWithPlatform(path, plain, withPlatform);
            EditWith(path, List(op));
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            const std::vector<ArchiveRecord> records = reader.Records();
            const ArchiveRecord& record = RequireRecord(records, "platform.txt");
            BOOST_TEST(record.platform == kPlatformValue);
            BOOST_TEST((ReadEntry(reader, record.Key()) == withPlatform));
        }
    }
}

BOOST_AUTO_TEST_CASE(platform_and_bytes_survive_the_edits_of_the_entry_itself)
{
    const ByteVector plain = CompressibleBytes(5000);
    const ByteVector withPlatform = CompressibleBytes(7000);
    {
        TempFolder folder;
        const fs::path path = folder / "platform.mpq";
        BuildWithPlatform(path, plain, withPlatform);
        EditWith(path, List(Op("rename", { { "old", "platform.txt" }, { "new", "moved.txt" } })));
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        const std::vector<ArchiveRecord> records = reader.Records();
        const ArchiveRecord& record = RequireRecord(records, "moved.txt");
        BOOST_TEST(record.platform == kPlatformValue);
        BOOST_TEST((ReadEntry(reader, record.Key()) == withPlatform));
    }
    {
        TempFolder folder;
        const fs::path path = folder / "platform.mpq";
        BuildWithPlatform(path, plain, withPlatform);
        EditWith(path, List(Op("set-method", { { "mask", "platform.txt" }, { "method", "bzip2" } })));
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        const std::vector<ArchiveRecord> records = reader.Records();
        const ArchiveRecord& record = RequireRecord(records, "platform.txt");
        BOOST_TEST(record.platform == kPlatformValue);
        BOOST_TEST((ReadEntry(reader, record.Key()) == withPlatform));
        BOOST_TEST(mpq::MethodToken(reader.DetectMethod(record.Key()).value()) == "bzip2");
    }
    {
        TempFolder folder;
        const fs::path path = folder / "platform.mpq";
        BuildWithPlatform(path, plain, withPlatform);
        EditWith(path, List(Op("remove", { { "mask", "platform.txt" } })));
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        BOOST_TEST(FindRecord(reader.Records(), "platform.txt") == nullptr);
        BOOST_TEST((ReadEntry(reader, { "plain.txt" }) == plain));
    }
}

BOOST_AUTO_TEST_CASE(copy_carries_the_platform_and_the_bytes)
{
    const ByteVector plain = CompressibleBytes(5000);
    const ByteVector withPlatform = CompressibleBytes(7000);
    TempFolder folder;
    const fs::path source = folder / "source.mpq";
    BuildWithPlatform(source, plain, withPlatform);
    const fs::path target = folder / "target.mpq";
    const ArchiveLayout layout = Room();
    const mpq::json ops = mpq::json::array({ mpq::json{ { "op", "copy" }, { "from", mpq::PathToUtf8(source) } } });
    const mpq::EditReport report = mpq::CreateArchive(target, layout, mpq::CheckOperations(mpq::TargetForCreate(target, layout), mpq::ParseOperations(ops)), NoProgress);
    BOOST_TEST(report.added == 2u);
    const MpqArchive reader = MpqArchive::OpenForList({ target });
    const std::vector<ArchiveRecord> records = reader.Records();
    const ArchiveRecord& record = RequireRecord(records, "platform.txt");
    BOOST_TEST(record.platform == kPlatformValue);
    BOOST_TEST((ReadEntry(reader, record.Key()) == withPlatform));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(niche_forged_sizes)

namespace
{
    void BuildForged(const fs::path& path, uint32_t size, std::string_view method)
    {
        BuildArchive(path, Room(), [&](MpqArchive& archive) { AddBytes(archive, { "x.bin" }, NoiseBytes(3000), method); });
        RawArchive raw(path);
        raw.Block("x.bin").size = size;
        raw.Save(path);
    }

    std::optional<Failure> CopyFailure(const fs::path& source, const fs::path& target, std::string_view method)
    {
        mpq::json op = { { "op", "copy" }, { "from", mpq::PathToUtf8(source) } };
        if (!method.empty())
            op["method"] = method;
        const ArchiveLayout layout = Room();
        return FailureOf([&] { mpq::CheckOperations(mpq::TargetForCreate(target, layout), mpq::ParseOperations(mpq::json::array({ op }))); });
    }
}

BOOST_AUTO_TEST_CASE(a_forged_size_meets_the_limits_of_a_single_unit_before_any_writing)
{
    TempFolder folder;
    const fs::path atLimit = folder / "limit.mpq";
    BuildForged(atLimit, (uint32_t)mpq::kMaxSingleUnitFile, "zlib");
    BOOST_TEST((CopyFailure(atLimit, folder / "t1.mpq", "zlib-single") == Failure::BadUsage));
    BOOST_TEST(!fs::exists(folder / "t1.mpq"));

    const fs::path underLimit = folder / "under.mpq";
    BuildForged(underLimit, (uint32_t)mpq::kMaxSingleUnitFile - 1, "zlib");
    BOOST_TEST((CopyFailure(underLimit, folder / "t2.mpq", "zlib-single") != Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_forged_size_does_not_pass_the_limit_of_format_1)
{
    TempFolder folder;
    const fs::path source = folder / "limit.mpq";
    BuildForged(source, (uint32_t)mpq::kMaxFormat1File, "zlib");
    const fs::path target = folder / "t.mpq";
    ArchiveLayout layout = Room(1);
    const mpq::json ops = mpq::json::array({ mpq::json{ { "op", "copy" }, { "from", mpq::PathToUtf8(source) }, { "method", "zlib" } } });
    BOOST_TEST((FailureOf([&] { mpq::CheckOperations(mpq::TargetForCreate(target, layout), mpq::ParseOperations(ops)); }) == Failure::BadUsage));
    BOOST_TEST(!fs::exists(target));
}

BOOST_AUTO_TEST_SUITE_END()
