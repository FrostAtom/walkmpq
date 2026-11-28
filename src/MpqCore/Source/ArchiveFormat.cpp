#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/Strings.h"

#include <StormLib.h>

#include <array>
#include <charconv>
#include <chrono>
#include <cstring>

namespace mpq
{
    namespace
    {
        constexpr uint32_t kMaxSectorSize = 1u << 20;

        constexpr uint8_t kLossyBits = MPQ_COMPRESSION_ADPCM_MONO | MPQ_COMPRESSION_ADPCM_STEREO;
        // SFileWriteFile refuses these bits on a single unit file.
        constexpr uint8_t kNotOnSingleUnitBits = kLossyBits | MPQ_COMPRESSION_HUFFMANN;
        // SCompCompress knows no such bit and leaves the sector buffer unset; SFileWriteFile does not look at its result.
        constexpr uint8_t kUnknownMaskBit = 0x04;
        // SCompDecompress2, which formats 2 to 4 read with, takes nothing else; zero leaves the sector uncompressed.
        constexpr std::array<uint8_t, 10> kFormat2Masks = { 0x00, 0x02, 0x08, 0x10, 0x12, 0x20, 0x22, 0x30, 0x41, 0x81 };
        // Wow.exe 12340 Decompress @ 0x4585F0.
        constexpr std::array<uint8_t, 8> kClientMasks = { 0x00, 0x02, 0x12, 0x08, 0x10, 0x20, 0x22, 0x30 };

        // CheckMapType reads these as format 1 whatever their headers say, and by the extension SFileOpenArchive masks flags out of SFileCreateFile, which a working copy named .tmp escapes.
        constexpr MapKind kMapKinds[] = {
            { ".w3m", true },
            { ".w3x", true },
            { ".scm", false },
            { ".scx", false },
        };

        constexpr size_t kPatchTypeOffset = 0x40;
        constexpr std::string_view kPatchType = "BSD0";

        struct MethodBase
        {
            std::string_view token;
            FileMethod method;
        };

        constexpr MethodBase kMethodBases[] = {
            { "stored", { 0, 0, 0 } },
            { "uncompressed", { MPQ_FILE_COMPRESS, 0x00, 0x00 } },
            { "zlib", { MPQ_FILE_COMPRESS, 0x02, 0x02 } },
            { "lzma", { MPQ_FILE_COMPRESS, 0x12, 0x12 } },
            { "bzip2", { MPQ_FILE_COMPRESS, 0x10, 0x10 } },
            { "pkware", { MPQ_FILE_COMPRESS, 0x08, 0x08 } },
            { "huffman", { MPQ_FILE_COMPRESS, 0x01, 0x01 } },
            { "sparse", { MPQ_FILE_COMPRESS, 0x20, 0x20 } },
            { "sparse+zlib", { MPQ_FILE_COMPRESS, 0x22, 0x22 } },
            { "sparse+bzip2", { MPQ_FILE_COMPRESS, 0x30, 0x30 } },
            { "implode", { MPQ_FILE_IMPLODE, 0, 0 } },
            { "wave-high", { MPQ_FILE_COMPRESS, 0x08, 0x08 } },
            { "wave", { MPQ_FILE_COMPRESS, 0x08, 0x81 } },
            { "wave-mono", { MPQ_FILE_COMPRESS, 0x08, 0x41 } },
        };

        struct NamedValue
        {
            std::string_view token;
            uint32_t value;
        };

        constexpr NamedValue kLocales[] = {
            { "neutral", 0 },
            { "zhTW", 0x404 },
            { "deDE", 0x407 },
            { "enUS", 0x409 },
            { "esES", 0x40A },
            { "frFR", 0x40C },
            { "itIT", 0x410 },
            { "jaJP", 0x411 },
            { "koKR", 0x412 },
            { "plPL", 0x415 },
            { "ptPT", 0x416 },
            { "ruRU", 0x419 },
            { "enGB", 0x809 },
        };

        constexpr NamedValue kAttributeColumns[] = {
            { "crc32", MPQ_ATTRIBUTE_CRC32 },
            { "filetime", MPQ_ATTRIBUTE_FILETIME },
            { "md5", MPQ_ATTRIBUTE_MD5 },
            { "patch-bit", MPQ_ATTRIBUTE_PATCH_BIT },
        };

        constexpr NamedValue kOpenFlagNames[] = {
            { "force-v1", MPQ_OPEN_FORCE_MPQ_V1 },
            { "no-header-search", MPQ_OPEN_NO_HEADER_SEARCH },
            { "check-crc", MPQ_OPEN_CHECK_SECTOR_CRC },
            { "stream-part", STREAM_PROVIDER_PARTIAL },
            { "stream-mpqe", STREAM_PROVIDER_MPQE },
            { "stream-block4", STREAM_PROVIDER_BLOCK4 },
        };

        struct ErrorReason
        {
            DWORD error;
            std::string_view reason;
        };

        constexpr ErrorReason kErrorReasons[] = {
            { ERROR_FILE_NOT_FOUND, "the file is not found" },
            { ERROR_PATH_NOT_FOUND, "the path is not found" },
            { ERROR_ACCESS_DENIED, "access is denied" },
            { ERROR_NOT_ENOUGH_MEMORY, "out of memory" },
            { ERROR_BAD_FORMAT, "this is not an MPQ archive" },
            { ERROR_WRITE_PROTECT, "the disk is write protected" },
            { ERROR_SHARING_VIOLATION, "another program holds the file" },
            { ERROR_LOCK_VIOLATION, "another program holds a part of the file" },
            { ERROR_HANDLE_EOF, "the file ends too early" },
            { ERROR_HANDLE_DISK_FULL, "the disk is full" },
            { ERROR_NOT_SUPPORTED, "the archive does not support this" },
            { ERROR_INVALID_PARAMETER, "StormLib does not take this" },
            { ERROR_DISK_FULL, "the disk or the file table of the archive is full" },
            { ERROR_ALREADY_EXISTS, "it already exists" },
            { ERROR_CAN_NOT_COMPLETE, "StormLib cannot do this on this archive" },
            { ERROR_FILE_CORRUPT, "the archive is damaged" },
            { ERROR_AVI_FILE, "this is an AVI file, not an MPQ archive" },
            { ERROR_UNKNOWN_FILE_KEY, "the key of an encrypted file is unknown" },
            { ERROR_CHECKSUM_ERROR, "a sector checksum does not match" },
            { ERROR_INTERNAL_FILE, "StormLib does not allow this on a service file" },
            { ERROR_BASE_FILE_MISSING, "the base of a patch file is missing" },
            { ERROR_MARKED_FOR_DELETE, "the file is marked as deleted" },
            { ERROR_FILE_INCOMPLETE, "a part of the file is missing" },
            { ERROR_UNKNOWN_FILE_NAMES, "the names of some entries are unknown" },
            { ERROR_CANT_FIND_PATCH_PREFIX, "the patch prefix is not found" },
            { ERROR_FAKE_MPQ_HEADER, "the MPQ header is fake" },
            { ERROR_FILE_DELETED, "the file is marked as deleted" },
        };

        template <class Row, size_t Count>
        std::string TokensOf(const Row (&rows)[Count])
        {
            std::string tokens;
            for (const Row& row : rows)
                tokens += (tokens.empty() ? "" : " ") + std::string(row.token);
            return tokens;
        }

        template <size_t Count>
        const NamedValue* FindExact(const NamedValue (&rows)[Count], std::string_view token)
        {
            const auto named = std::find_if(std::begin(rows), std::end(rows), [&](const NamedValue& row) { return row.token == token; });
            return named == std::end(rows) ? nullptr : named;
        }

        std::optional<uint32_t> ParseHex(std::string_view text, size_t maxDigits)
        {
            if (text.size() < 3 || text.size() > 2 + maxDigits || text[0] != '0' || (text[1] != 'x' && text[1] != 'X'))
                return std::nullopt;
            uint32_t value = 0;
            const auto [end, error] = std::from_chars(text.data() + 2, text.data() + text.size(), value, 16);
            if (error != std::errc() || end != text.data() + text.size())
                return std::nullopt;
            return value;
        }

        bool IsCompressed(const FileMethod& method)
        {
            return (method.fileFlags & MPQ_FILE_COMPRESS) != 0;
        }

        bool HasMask(std::span<const uint8_t> masks, uint8_t mask)
        {
            return std::find(masks.begin(), masks.end(), mask) != masks.end();
        }

        struct WaveFormat
        {
            uint16_t audioFormat;
            uint16_t channels;
            uint16_t bitsPerSample;
        };

        // The header of a PCM WAV as SFileAddFileEx checks it: other files are corrupted by ADPCM.
        std::optional<WaveFormat> ParseWaveHeader(std::span<const uint8_t> head)
        {
            constexpr size_t kWaveHeaderBytes = 36;
            if (head.size() <= kWaveHeaderBytes || std::memcmp(head.data(), "RIFF", 4) != 0 || std::memcmp(head.data() + 8, "WAVEfmt ", 8) != 0)
                return std::nullopt;
            const auto u16 = [&](size_t offset) { return (uint16_t)(head[offset] | head[offset + 1] << 8); };
            return WaveFormat{ u16(20), u16(22), u16(34) };
        }

        bool StripSuffix(std::string_view& text, std::string_view suffix)
        {
            if (!text.ends_with(suffix))
                return false;
            text.remove_suffix(suffix.size());
            return true;
        }
    }

    void RejectPastTheEnd(std::string_view what)
    {
        RejectDecode(fmt::format("{} points past the end of the file", what));
    }

    void RequireVersion(uint32_t version, uint32_t loaded)
    {
        if (version != loaded)
            RejectDecode(fmt::format("version {}, the client loads only {}", version, loaded));
    }

    std::string ErrorText(uint32_t error)
    {
        const auto known = std::find_if(std::begin(kErrorReasons), std::end(kErrorReasons), [&](const ErrorReason& e) { return e.error == error; });
        return known == std::end(kErrorReasons) ? fmt::format("error {}", error) : fmt::format("{} (error {})", known->reason, error);
    }

    FileMethod ParseMethod(std::string_view token)
    {
        const std::string lower = ToLower(std::string(token));
        std::string_view base = lower;
        const bool noCrc = StripSuffix(base, "-nocrc");
        const bool encryptedV1 = StripSuffix(base, "-encrypted-v1");
        const bool encrypted = !encryptedV1 && StripSuffix(base, "-encrypted");
        const bool single = StripSuffix(base, "-single");

        FileMethod method;
        const auto named = std::find_if(std::begin(kMethodBases), std::end(kMethodBases), [&](const MethodBase& b) { return b.token == base; });
        if (named != std::end(kMethodBases))
            method = named->method;
        else if (const std::optional<uint32_t> mask = ParseHex(base, 2); mask && (*mask & kUnknownMaskBit) == 0)
            method = { MPQ_FILE_COMPRESS, (uint8_t)*mask, (uint8_t)*mask };
        else
            throw ArchiveError(Failure::BadUsage, fmt::format("unknown method: {}", token));

        if (single && ((method.firstSector | method.nextSectors) & kNotOnSingleUnitBits))
            throw ArchiveError(Failure::BadUsage, fmt::format("method {} cannot be stored as a single unit", token));
        if (single)
            method.fileFlags |= MPQ_FILE_SINGLE_UNIT;
        if (encrypted || encryptedV1)
            method.fileFlags |= MPQ_FILE_ENCRYPTED;
        if (encrypted)
            method.fileFlags |= MPQ_FILE_KEY_V2;
        if ((method.fileFlags & MPQ_FILE_COMPRESS_MASK) && !single && !noCrc)
            method.fileFlags |= MPQ_FILE_SECTOR_CRC;
        return method;
    }

    std::string MethodToken(const FileMethod& method)
    {
        const uint32_t algorithm = method.fileFlags & MPQ_FILE_COMPRESS_MASK;
        const FileMethod bare{ algorithm, method.firstSector, method.nextSectors };
        const auto named = std::find_if(std::begin(kMethodBases), std::end(kMethodBases), [&](const MethodBase& b) { return b.method == bare; });
        std::string token = named != std::end(kMethodBases) ? std::string(named->token) : fmt::format("0x{:02x}", method.firstSector);
        if (method.fileFlags & MPQ_FILE_SINGLE_UNIT)
            token += "-single";
        if (method.fileFlags & MPQ_FILE_ENCRYPTED)
            token += method.fileFlags & MPQ_FILE_KEY_V2 ? "-encrypted" : "-encrypted-v1";
        if (algorithm && !(method.fileFlags & (MPQ_FILE_SINGLE_UNIT | MPQ_FILE_SECTOR_CRC)))
            token += "-nocrc";
        return token;
    }

    std::string MethodBaseTokens()
    {
        return TokensOf(kMethodBases);
    }

    uint8_t AdpcmBits(uint8_t mask)
    {
        return mask & kLossyBits;
    }

    bool IsLossyMask(uint8_t mask)
    {
        return AdpcmBits(mask) != 0;
    }

    bool IsLossy(const FileMethod& method)
    {
        return IsCompressed(method) && IsLossyMask((uint8_t)(method.firstSector | method.nextSectors));
    }

    bool IsSparse(const FileMethod& method)
    {
        return IsCompressed(method) && ((method.firstSector | method.nextSectors) & MPQ_COMPRESSION_SPARSE) != 0;
    }

    std::string TooManyEntries(uint64_t entries)
    {
        return fmt::format("an archive holds at most {} entries, not {}", kMaxEntries, entries);
    }

    std::string MaxFilesOutOfRange(uint64_t lowest, uint64_t count)
    {
        return fmt::format("max files must be from {} to {}, not {}", lowest, kMaxEntries, count);
    }

    bool IsSingleUnit(const FileMethod& method)
    {
        return (method.fileFlags & MPQ_FILE_SINGLE_UNIT) != 0;
    }

    uint8_t MaskOfSector(const FileMethod& method, bool firstSector)
    {
        return firstSector ? method.firstSector : method.nextSectors;
    }

    uint8_t WrittenMask(uint8_t mask, uint64_t sectorBytes)
    {
        return IsLossyMask(mask) && sectorBytes < kSmallestLossySector ? 0 : mask;
    }

    bool WritesAdpcm(const FileMethod& method, uint64_t size, uint32_t sectorSize)
    {
        if (!IsLossy(method))
            return false;
        const uint64_t first = std::min<uint64_t>(size, sectorSize);
        const uint64_t second = std::min<uint64_t>(size - first, sectorSize);
        return IsLossyMask(WrittenMask(method.firstSector, first)) || (second != 0 && IsLossyMask(WrittenMask(method.nextSectors, second)));
    }

    void RequireWaveFor(const FileMethod& method, std::span<const uint8_t> head)
    {
        constexpr uint16_t kPcm = 1;
        constexpr uint16_t kAdpcmBits = 16;
        if (!IsLossy(method))
            return;
        const std::optional<WaveFormat> wave = ParseWaveHeader(head);
        const bool stereo = (method.nextSectors & MPQ_COMPRESSION_ADPCM_STEREO) != 0;
        if (!wave || wave->audioFormat != kPcm || wave->bitsPerSample < kAdpcmBits || (stereo ? wave->channels < 2 : wave->channels != 1))
            throw ArchiveError(Failure::BadUsage, fmt::format("method {} needs a 16-bit {} PCM WAV file", MethodToken(method), stereo ? "stereo" : "mono"));
    }

    bool DidNotCompress(const FileMethod& method)
    {
        return IsCompressed(method) && method.firstSector == 0 && method.nextSectors == 0;
    }

    bool ClientReads(const FileMethod& method)
    {
        // Wow.exe 12340 at 0x460BF1 wants a sector table for an encrypted file with sectors, and StormLib writes one only for a compressed or imploded file.
        if (!(method.fileFlags & MPQ_FILE_COMPRESS_MASK))
            return !(method.fileFlags & MPQ_FILE_ENCRYPTED) || IsSingleUnit(method);
        return !IsCompressed(method) || (HasMask(kClientMasks, method.firstSector) && HasMask(kClientMasks, method.nextSectors));
    }

    FileMethod WithZlib(const FileMethod& method)
    {
        return { (method.fileFlags & ~MPQ_FILE_IMPLODE) | MPQ_FILE_COMPRESS, MPQ_COMPRESSION_ZLIB, MPQ_COMPRESSION_ZLIB };
    }

    bool FormatSupports(const FileMethod& method, int format)
    {
        if (!IsCompressed(method))
            return true;
        if (format != 1)
            return HasMask(kFormat2Masks, method.firstSector) && HasMask(kFormat2Masks, method.nextSectors);
        // Format 1 reads any mix of the bits, except sparse under ADPCM, whose result it refuses, and LZMA, which is not a mix of bits.
        const auto readableOnFormat1 = [](uint8_t mask) { return mask != MPQ_COMPRESSION_LZMA && !(IsLossyMask(mask) && (mask & MPQ_COMPRESSION_SPARSE)); };
        return readableOnFormat1(method.firstSector) && readableOnFormat1(method.nextSectors);
    }

    void RequireMethodOnFormat(const FileMethod& method, int format)
    {
        if (!FormatSupports(method, format))
            throw ArchiveError(Failure::BadUsage, fmt::format("method {} is not available on format {}", MethodToken(method), format));
    }

    uint32_t ParseLocale(std::string_view token)
    {
        const auto named = std::find_if(std::begin(kLocales), std::end(kLocales), [&](const NamedValue& l) { return EqualsI(l.token, token); });
        if (named != std::end(kLocales))
            return named->value;
        if (const std::optional<uint32_t> locale = ParseHex(token, 4))
            return *locale;
        throw ArchiveError(Failure::BadUsage, fmt::format("unknown locale: {}", token));
    }

    std::string LocaleToken(uint32_t locale)
    {
        const auto named = std::find_if(std::begin(kLocales), std::end(kLocales), [&](const NamedValue& l) { return l.value == locale; });
        return named != std::end(kLocales) ? std::string(named->token) : fmt::format("0x{:04x}", locale);
    }

    std::string LocaleTokens()
    {
        return TokensOf(kLocales);
    }

    std::optional<std::string> SizeProblem(uint64_t size, const FileMethod& method, int format)
    {
        if (size >= kMaxFileBytes)
            return "a file must be smaller than 4 GiB";
        if (format == 1 && size >= kMaxFormat1File)
            return "a file on format 1 must be smaller than 2 GiB";
        if (IsSingleUnit(method) && size >= kMaxSingleUnitFile)
            return fmt::format("a file stored with {} must be smaller than 2 GiB", MethodToken(method));
        return std::nullopt;
    }

    std::string NamedProblem(std::string_view name, std::string_view problem)
    {
        return name.empty() ? std::string(problem) : fmt::format("{}: {}", name, problem);
    }

    // SFileAddFile_Init writes format 3 and 4 entries as neutral whatever it is given, because HET and BET have no locale.
    std::optional<std::string> LocaleProblem(uint32_t locale, int format)
    {
        if (locale != 0 && format >= 3)
            return fmt::format("format {} has no locales", format);
        return std::nullopt;
    }

    void RequireLocaleOnFormat(uint32_t locale, int format)
    {
        if (const std::optional<std::string> problem = LocaleProblem(locale, format))
            throw ArchiveError(Failure::BadUsage, *problem);
    }

    bool IsServiceName(std::string_view name)
    {
        return EqualsI(name, LISTFILE_NAME) || EqualsI(name, ATTRIBUTES_NAME) || EqualsI(name, SIGNATURE_NAME);
    }

    bool IsAliasName(std::string_view name)
    {
        constexpr size_t kDotAt = 12;
        return name.size() > kDotAt && StartsWithI(name, "File") && name[kDotAt] == '.' &&
               std::all_of(name.begin() + 4, name.begin() + kDotAt, [](char c) { return c >= '0' && c <= '9'; });
    }

    // StormLib's name hash treats '/' and '\' as different characters; the client's own paths use '\'.
    std::string StoredName(std::string_view name)
    {
        std::string stored(name);
        std::replace(stored.begin(), stored.end(), '/', '\\');
        return stored;
    }

    uint32_t ParseAttributeColumns(std::string_view tokens)
    {
        if (tokens == "none")
            return 0;
        uint32_t columns = 0;
        std::string_view rest = tokens;
        do
        {
            const size_t comma = rest.find(',');
            const std::string_view token = rest.substr(0, comma);
            const NamedValue* const named = FindExact(kAttributeColumns, token);
            if (!named)
                throw ArchiveError(Failure::BadUsage, fmt::format("unknown attributes column: {}", token));
            columns |= named->value;
            rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
            if (comma != std::string_view::npos && rest.empty())
                throw ArchiveError(Failure::BadUsage, fmt::format("unknown attributes column: {}", tokens));
        } while (!rest.empty());
        return columns;
    }

    std::string AttributeColumnsToken(uint32_t columns)
    {
        std::string tokens;
        for (const NamedValue& column : kAttributeColumns)
            if (columns & column.value)
                tokens += (tokens.empty() ? "" : ",") + std::string(column.token);
        return tokens.empty() ? "none" : tokens;
    }

    uint32_t DefaultAttributeColumns()
    {
        return MPQ_ATTRIBUTE_CRC32 | MPQ_ATTRIBUTE_FILETIME | MPQ_ATTRIBUTE_MD5;
    }

    bool HasTimeColumn(uint32_t columns)
    {
        return (columns & MPQ_ATTRIBUTE_FILETIME) != 0;
    }

    bool IsOpenFlagToken(std::string_view token)
    {
        return FindExact(kOpenFlagNames, token) != nullptr;
    }

    uint32_t ParseOpenFlags(std::span<const std::string> tokens)
    {
        uint32_t flags = 0;
        for (const std::string& token : tokens)
        {
            const NamedValue* const named = FindExact(kOpenFlagNames, token);
            if (!named)
                throw ArchiveError(Failure::BadUsage, fmt::format("unknown open flag: {}", token));
            // The stream providers are numbers in one field, not bits.
            if ((flags & STREAM_PROVIDER_MASK) && (named->value & STREAM_PROVIDER_MASK) && (flags & STREAM_PROVIDER_MASK) != named->value)
                throw ArchiveError(Failure::BadUsage, "only one stream provider can be named");
            flags |= named->value;
        }
        return flags;
    }

    bool OpenFlagsAllowEditing(uint32_t openFlags)
    {
        return (openFlags & (STREAM_PROVIDER_MASK | MPQ_OPEN_FORCE_MPQ_V1)) == 0;
    }

    void RequireValidLayout(const ArchiveLayout& layout)
    {
        const auto isPowerOfTwo = [](uint32_t value) { return value != 0 && (value & (value - 1)) == 0; };
        if (layout.format < 1 || layout.format > 4)
            throw ArchiveError(Failure::BadUsage, fmt::format("format must be 1, 2, 3 or 4, not {}", layout.format));
        if (!isPowerOfTwo(layout.sectorSize) || layout.sectorSize < kMinSectorSize || layout.sectorSize > kMaxSectorSize)
            throw ArchiveError(Failure::BadUsage, fmt::format("sector must be a power of two from {} to {}, not {}", kMinSectorSize, kMaxSectorSize, layout.sectorSize));
        if (layout.maxFiles == 0 || layout.maxFiles > kMaxEntries)
            throw ArchiveError(Failure::BadUsage, MaxFilesOutOfRange(1, layout.maxFiles));
        if (layout.rawChunk != 0 && (layout.format != 4 || !isPowerOfTwo(layout.rawChunk)))
            throw ArchiveError(Failure::BadUsage, fmt::format("raw chunk size needs format 4 and a power of two, not {}", layout.rawChunk));
        if (layout.attributeColumns & ~(DWORD)MPQ_ATTRIBUTE_ALL)
            throw ArchiveError(Failure::BadUsage, fmt::format("unknown attributes columns: {:#x}", layout.attributeColumns));
    }

    const MapKind* MapKindOf(const std::filesystem::path& path)
    {
        const std::string extension = PathToUtf8(path.extension());
        const auto kind = std::find_if(std::begin(kMapKinds), std::end(kMapKinds), [&](const MapKind& k) { return EqualsI(k.extension, extension); });
        return kind == std::end(kMapKinds) ? nullptr : kind;
    }

    bool LooksLikePatch(std::span<const uint8_t> head)
    {
        return head.size() >= kPatchHeadBytes && std::string_view((const char*)head.data() + kPatchTypeOffset, kPatchType.size()) == kPatchType;
    }

    void RequirePatchHead(std::string_view name, std::span<const uint8_t> head)
    {
        if (!LooksLikePatch(head))
            throw ArchiveError(Failure::BadUsage, fmt::format("{} is not an incremental patch: no {} at {:#x}", name, kPatchType, kPatchTypeOffset));
    }

    bool CanStorePatch(const FileMethod& method)
    {
        // SFileOpenFileEx and SFileFindFirstFile drop an uncompressed file larger than the archive as a fake one, and a patch has the size of the patched file.
        const bool uncompressed = !(method.fileFlags & MPQ_FILE_COMPRESS_MASK);
        // The V2 key mixes in the file size, which is the size of the patch when written and the patched size when read. A single unit does not read back encrypted behind its patch info.
        const bool wrongKey = (method.fileFlags & MPQ_FILE_KEY_V2) || ((method.fileFlags & MPQ_FILE_ENCRYPTED) && IsSingleUnit(method));
        return !IsLossy(method) && !uncompressed && !wrongKey;
    }

    std::string FileTimeToken(uint64_t fileTime)
    {
        constexpr uint64_t kTicksPerSecond = 10'000'000;
        constexpr std::chrono::seconds kUnixEpochInFileTime{ 11'644'473'600 };
        const std::chrono::sys_seconds moment{ std::chrono::seconds((int64_t)(fileTime / kTicksPerSecond)) - kUnixEpochInFileTime };
        const std::chrono::sys_days day = std::chrono::floor<std::chrono::days>(moment);
        const std::chrono::year_month_day date{ day };
        const std::chrono::hh_mm_ss clock{ moment - day };
        return fmt::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}Z", (int)date.year(), (unsigned)date.month(), (unsigned)date.day(), clock.hours().count(), clock.minutes().count(), clock.seconds().count());
    }
}
