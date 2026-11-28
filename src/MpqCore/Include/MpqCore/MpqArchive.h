#pragma once

#include "MpqCore/ArchiveFormat.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mpq
{
    struct EntryKey
    {
        std::string_view name;
        uint32_t locale = 0;
    };

    struct ArchiveRecord
    {
        std::string name;
        uint32_t locale = 0;
        uint32_t platform = 0;
        uint32_t size = 0;
        uint32_t packedSize = 0;
        uint32_t flags = 0;
        uint64_t time = 0;
        bool hasName = false;
        bool marker = false;
        bool patch = false;

        EntryKey Key() const { return { name, locale | platform << 16 }; }
    };

    struct ChainEntry
    {
        std::string archive;
        int position = 0;
        bool marker = false;
        bool patch = false;
    };

    struct ArchiveFacts
    {
        int format = 0;
        uint32_t sectorSize = 0;
        uint32_t otherSectorSize = 0;
        uint32_t filesInOtherSectors = 0;
        uint32_t hashEntries = 0;
        uint32_t blockEntries = 0;
        uint32_t maxFiles = 0;
        uint32_t fileCount = 0;
        uint64_t headerOffset = 0;
        uint64_t userDataOffset = 0;
        uint32_t userDataSize = 0;
        uint64_t trailingBytes = 0;
        uint32_t rawChunk = 0;
        bool hasHet = false;
        bool hasBet = false;
        uint32_t attributeColumns = 0;
        bool hasListfile = false;
        bool hasAttributes = false;
        SignatureKind signature = SignatureKind::None;
        bool readOnly = false;
        bool malformed = false;
        bool map = false;
        uint16_t formatWord = 0;
        uint32_t blocks = 0;
        uint32_t missingNames = 0;
        uint32_t orphanBlocks = 0;
        uint32_t entriesPastEnd = 0;
        uint32_t tableBytesPastEnd = 0;
        uint32_t unknownFormatWord = 0;
        uint32_t missingBlocks = 0;
    };

    struct RecordCensus
    {
        uint32_t files = 0;
        uint32_t markers = 0;
        uint32_t unnamed = 0;
    };

    struct BlockMap
    {
        uint32_t blockSize = 0;
        uint32_t blocks = 0;
        uint32_t missing = 0;
        std::vector<uint8_t> bits;

        bool Holds(uint32_t block) const;
        bool HoldsRange(uint64_t position, uint64_t bytes) const;
    };

    void RefuseFilesInOtherSectors(const ArchiveFacts& facts, const std::filesystem::path& path);
    void RefuseBlockMap(const ArchiveFacts& facts, const std::filesystem::path& path);
    void RejectExisting(const std::filesystem::path& path);
    void RequireNamesFile(const std::filesystem::path& file);

    struct FileVerification
    {
        bool openFailed = false;
        bool readFailed = false;
        bool sectorCrcFailed = false;
        bool crcFailed = false;
        bool md5Failed = false;
        bool rawMd5Failed = false;
        bool hasSectorCrc = false;
        bool hasCrc = false;
        bool hasMd5 = false;
        bool hasRawMd5 = false;
        bool lossy = false;
        bool keyUnknown = false;

        bool Failed() const { return openFailed || readFailed || sectorCrcFailed || crcFailed || md5Failed || rawMd5Failed; }
        bool Checked() const { return hasCrc || hasMd5 || hasRawMd5; }
    };

    enum class RawPart
    {
        Header,
        Het,
        Bet,
        HashTable,
        BlockTable,
        HiBlockTable,
    };

    struct MethodMatch
    {
        bool same = false;
        bool holdsAdpcm = false;
    };

    struct NamesMerge
    {
        uint32_t accepted = 0;
        uint32_t dropped = 0;
        uint32_t leftUnnamed = 0;
        bool changed = false;
    };

    using ChunkReader = std::function<size_t(std::span<uint8_t>)>;

    struct FileContent
    {
        uint32_t size = 0;
        ChunkReader read;
    };

    FileContent MemoryContent(std::span<const uint8_t> bytes);

    using CompactProgress = std::function<void(uint64_t done, uint64_t total)>;

    using Md5 = std::array<uint8_t, 16>;

    struct PatchMd5
    {
        Md5 before;
        Md5 after;
    };

    // SFileCompactArchive and SFileSetMaxFileCount refuse while a file is open.
    class ArchiveFile
    {
    public:
        ArchiveFile(ArchiveFile&& other) noexcept;
        ArchiveFile& operator=(ArchiveFile&& other) noexcept;
        ArchiveFile(const ArchiveFile&) = delete;
        ArchiveFile& operator=(const ArchiveFile&) = delete;
        ~ArchiveFile();

        uint32_t Size() const;
        // Of a patch read alone, Size() is that of the patch; this is the size of the file it makes.
        uint32_t PatchedSize() const;
        uint32_t Flags() const;
        uint32_t Locale() const;
        uint64_t Time() const;
        bool IsMarker() const;
        bool IsPatch() const;

        // The MD5 of the file's data that (attributes) keeps, when the archive keeps one.
        std::optional<Md5> StoredMd5() const;
        // From the head of an incremental patch: the version it applies to and the one it makes.
        std::optional<PatchMd5> PatchHashes();
        // Read from now on as the file with these patches applied, the oldest first; the file must not have been read yet.
        void ApplyPatches(std::vector<ArchiveFile> patches);

        size_t Read(std::span<uint8_t> into);
        void ReadInto(std::span<uint8_t> into);
        std::vector<uint8_t> ReadExact(uint32_t bytes);
        std::vector<uint8_t> ReadAll() { return ReadExact(Size()); }

    private:
        friend class MpqArchive;
        ArchiveFile(void* file, std::string name);

        void RequireReadable();
        void RequireWholeSectors(uint64_t position, std::span<const uint8_t> got);

        void* m_file;
        std::string m_name;
        bool m_patchesChecked = false;
        std::optional<uint32_t> m_wholeSector;
    };

    class MpqArchive
    {
    public:
        static MpqArchive OpenForRead(const ArchiveSource& source);
        static MpqArchive OpenForPatchedRead(const ArchiveSource& source);
        static MpqArchive OpenForList(const ArchiveSource& source);
        static MpqArchive OpenForVerify(const ArchiveSource& source);
        static MpqArchive OpenForEdit(const std::filesystem::path& path);
        static MpqArchive OpenForNames(const std::filesystem::path& path);
        static MpqArchive Create(const std::filesystem::path& path, const ArchiveLayout& layout);

        MpqArchive(MpqArchive&& other) noexcept;
        MpqArchive& operator=(MpqArchive&& other) noexcept;
        MpqArchive(const MpqArchive&) = delete;
        MpqArchive& operator=(const MpqArchive&) = delete;
        ~MpqArchive();

        int Format() const;
        uint32_t SectorSize() const;
        uint32_t FileCount() const;
        uint64_t StreamSize() const;
        ArchiveFacts Facts() const;
        BlockMap Blocks() const;
        bool IsDownloaded(const EntryKey& key, const BlockMap& blocks) const;
        bool IsDownloaded(RawPart part, const BlockMap& blocks) const;
        std::vector<ArchiveRecord> Records() const;
        std::vector<ArchiveRecord> NamedRecords() const;
        RecordCensus Census() const;

        // StormLib prefers the locale of the source, then the neutral entry, and opens File########.xxx as a block number.
        std::optional<ArchiveFile> OpenFile(std::string_view name) const;
        std::optional<ArchiveFile> OpenVariant(const EntryKey& key) const;
        std::vector<ChainEntry> ChainEntries(std::string_view name) const;
        bool HasNamedEntry(const EntryKey& key) const;
        std::optional<FileMethod> DetectMethod(const EntryKey& key) const;
        MethodMatch MatchMethod(const EntryKey& key, std::span<const uint8_t> bytes, const FileMethod& method) const;

        FileVerification VerifyFile(const EntryKey& key) const;
        bool VerifyRaw(RawPart part) const;
        SignatureState VerifySignature() const;

        void AddFile(const EntryKey& key, const FileContent& content, const FileMethod& method, uint64_t fileTime);
        void AddPatchFile(const EntryKey& key, const FileContent& content, const FileMethod& method, uint64_t fileTime);
        void AddMarker(const EntryKey& key);
        uint32_t Remove(const EntryKey& key);
        void Rename(const EntryKey& key, std::string_view newName);
        void SetFileLocale(std::string_view name, uint32_t from, uint32_t to);

        void LearnName(std::string_view name);
        void RemoveUnnamed(const EntryKey& alias);
        void SetUnnamedLocale(const EntryKey& alias, uint32_t to);

        void Grow(uint32_t newEntries);
        void SetMaxFiles(uint32_t count);
        void SetAttributes(uint32_t columns);
        void Sign();
        void Compact(const CompactProgress& progress);
        NamesMerge MergeNames(const std::filesystem::path& namesFile);

        void Finish();

    private:
        MpqArchive(void* handle, std::filesystem::path path, uint32_t locale);

        std::optional<ArchiveFile> OpenEntry(const EntryKey& key) const;
        std::optional<std::vector<uint8_t>> SectorMasks(const EntryKey& key) const;
        void RequireEditableLayout() const;
        void RequireNamedRecord(const EntryKey& key) const;
        void RequireNewEntry(const EntryKey& key, const FileContent& content, const FileMethod& method) const;
        void FlushOrThrow();
        void AddBody(const EntryKey& key, const FileContent& content, const FileMethod& method, uint64_t fileTime, std::span<const uint8_t> head);

        void* m_handle;
        std::filesystem::path m_path;
        uint32_t m_locale;
    };
}
