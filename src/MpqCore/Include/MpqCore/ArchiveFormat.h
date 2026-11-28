#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mpq
{
    enum class Failure
    {
        BadUsage = 1,
        NotFound = 2,
        WriteFailed = 3,
        DecodeFailed = 4,
    };

    class ArchiveError : public std::runtime_error
    {
    public:
        ArchiveError(Failure failure, const std::string& message) : std::runtime_error(message), m_failure(failure) {}

        Failure Reason() const { return m_failure; }

    private:
        Failure m_failure;
    };

    [[noreturn]] inline void RejectDecode(const std::string& reason)
    {
        throw ArchiveError(Failure::DecodeFailed, reason);
    }

    [[noreturn]] void RejectPastTheEnd(std::string_view what);
    void RequireVersion(uint32_t version, uint32_t loaded);

    constexpr uint32_t FourCC(const char (&text)[5])
    {
        return (uint32_t)text[0] << 24 | (uint32_t)text[1] << 16 | (uint32_t)text[2] << 8 | (uint32_t)text[3];
    }

    std::string ErrorText(uint32_t error);

    inline constexpr uint16_t kHighestFormatWord = 3;
    inline constexpr uint32_t kMaxEntries = 524288;
    inline constexpr uint64_t kMaxFileBytes = 1ull << 32;
    inline constexpr uint64_t kMaxSingleUnitFile = 0x80000000u;
    inline constexpr uint64_t kMaxFormat1File = 0x80000000u;
    // SFileOpenArchive refuses wSectorSize 0, which is a sector of 512 bytes, as ERROR_BAD_FORMAT.
    inline constexpr uint32_t kMinSectorSize = 1024;
    // A step that does not shorten its input leaves its bit out of the mask: ADPCM on up to 48 bytes comes out as 0x40, 0x80 or 0x01, which formats 2 to 4 cannot read.
    inline constexpr uint64_t kSmallestLossySector = 128;

    struct FileMethod
    {
        uint32_t fileFlags = 0;
        uint8_t firstSector = 0;
        uint8_t nextSectors = 0;

        bool operator==(const FileMethod&) const = default;
    };

    FileMethod ParseMethod(std::string_view token);
    std::string MethodToken(const FileMethod& method);
    std::string MethodBaseTokens();
    uint8_t AdpcmBits(uint8_t mask);
    bool IsLossyMask(uint8_t mask);
    bool IsLossy(const FileMethod& method);
    bool IsSparse(const FileMethod& method);
    bool IsSingleUnit(const FileMethod& method);
    uint8_t MaskOfSector(const FileMethod& method, bool firstSector);
    uint8_t WrittenMask(uint8_t mask, uint64_t sectorBytes);
    bool WritesAdpcm(const FileMethod& method, uint64_t size, uint32_t sectorSize);
    void RequireWaveFor(const FileMethod& method, std::span<const uint8_t> head);
    bool DidNotCompress(const FileMethod& method);
    bool ClientReads(const FileMethod& method);
    FileMethod WithZlib(const FileMethod& method);
    bool FormatSupports(const FileMethod& method, int format);
    void RequireMethodOnFormat(const FileMethod& method, int format);
    std::optional<std::string> SizeProblem(uint64_t size, const FileMethod& method, int format);
    std::string NamedProblem(std::string_view name, std::string_view problem);

    uint32_t ParseLocale(std::string_view token);
    std::string LocaleToken(uint32_t locale);
    std::string LocaleTokens();
    std::optional<std::string> LocaleProblem(uint32_t locale, int format);
    void RequireLocaleOnFormat(uint32_t locale, int format);

    bool IsServiceName(std::string_view name);
    bool IsAliasName(std::string_view name);
    std::string StoredName(std::string_view name);

    uint32_t ParseAttributeColumns(std::string_view tokens);
    std::string AttributeColumnsToken(uint32_t columns);
    uint32_t DefaultAttributeColumns();
    bool HasTimeColumn(uint32_t columns);

    bool IsOpenFlagToken(std::string_view token);
    uint32_t ParseOpenFlags(std::span<const std::string> tokens);
    bool OpenFlagsAllowEditing(uint32_t openFlags);

    std::string TooManyEntries(uint64_t entries);
    std::string MaxFilesOutOfRange(uint64_t lowest, uint64_t count);

    // The client's archives keep a quarter of their hash tables free, service files included.
    constexpr uint32_t GrownMaxFiles(uint32_t blocks)
    {
        const uint32_t grown = (blocks * 4 + 2) / 3;
        return grown < kMaxEntries ? grown : kMaxEntries;
    }

    constexpr uint32_t MaxFilesFor(uint32_t entries)
    {
        constexpr uint32_t kServiceFiles = 2;
        return GrownMaxFiles(entries + kServiceFiles);
    }

    struct ArchiveSource
    {
        std::filesystem::path path;
        uint32_t openFlags = 0;
        std::vector<std::filesystem::path> namesFiles;
        std::vector<std::filesystem::path> patches;
        uint32_t locale = 0;
    };

    struct ArchiveLayout
    {
        int format = 2;
        uint32_t sectorSize = 4096;
        uint32_t maxFiles = MaxFilesFor(0);
        uint32_t rawChunk = 0;
        uint32_t attributeColumns = DefaultAttributeColumns();
        bool listfile = true;
    };

    void RequireValidLayout(const ArchiveLayout& layout);

    struct MapKind
    {
        std::string_view extension;
        bool keepsMarkers;
    };

    const MapKind* MapKindOf(const std::filesystem::path& path);

    // IsIncrementalPatchFile takes BSD0 only and looks at the first SFileWriteFile, which has to hold this many bytes.
    inline constexpr size_t kPatchHeadBytes = 100;
    bool LooksLikePatch(std::span<const uint8_t> head);
    void RequirePatchHead(std::string_view name, std::span<const uint8_t> head);
    bool CanStorePatch(const FileMethod& method);

    enum class SignatureKind
    {
        None,
        Weak,
        Strong,
    };

    enum class SignatureState
    {
        None,
        WeakValid,
        WeakInvalid,
        StrongValid,
        StrongInvalid,
    };

    inline std::string_view SignatureKindToken(SignatureKind kind)
    {
        constexpr std::string_view kTokens[] = { "none", "weak", "strong" };
        return kTokens[(size_t)kind];
    }

    inline std::string_view SignatureStateToken(SignatureState state)
    {
        constexpr std::string_view kTokens[] = { "none", "weak-valid", "weak-invalid", "strong-valid", "strong-invalid" };
        return kTokens[(size_t)state];
    }

    std::string FileTimeToken(uint64_t fileTime);

    template <class T>
    T ReadValue(std::span<const uint8_t> bytes, uint64_t position)
    {
        if (position + sizeof(T) > bytes.size())
            RejectDecode("the file is cut short");
        T value;
        std::memcpy(&value, bytes.data() + position, sizeof(T));
        return value;
    }
}
