#include "MpqCore/AdbCache.h"
#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/Strings.h"

#include <algorithm>
#include <filesystem>

namespace mpq
{
    namespace
    {
        // WowClientDB2__WriteHotfixCache @ 0x14037C180.
        struct AdbHeader
        {
            uint32_t magic;
            uint32_t rows;
            uint32_t fields;   // an array counts once; not compared
            uint32_t recordSize;
            uint32_t stringSize;
            uint32_t tableHash;
            uint32_t build;
            uint32_t timestamp;
            uint32_t unused8;
            uint32_t unused9;
            uint32_t locales;   // a bit per locale index
            uint32_t unused11;
        };
        static_assert(sizeof(AdbHeader) == 48);

        constexpr uint32_t kAdbMagic = 0x32484357;   // "WCH2"
        constexpr uint32_t kAdbBuild = 18273;
        constexpr uint64_t kTableRecordSizeAt = 12;
        constexpr uint64_t kTableHashAt = 20;

        // Cache\ADB\Hotfix.tbl: "XFTH", version 1, timestamp, build; then a record per hotfix.
        constexpr uint32_t kHotfixMagic = 0x48544658;
        constexpr uint32_t kHotfixVersion = 1;
        constexpr uint64_t kHotfixVersionAt = 4;
        constexpr uint64_t kHotfixTimestampAt = 8;
        constexpr uint64_t kHotfixBuildAt = 12;
        constexpr uint64_t kHotfixHeaderSize = 16;
        constexpr uint32_t kNoHotfixTable = 0xFFFFFFFF;

        struct LocaleBit
        {
            std::string_view locale;
            uint32_t bit;
        };

        // SetLocaleByName: g_clientLocaleNames @ 0x141073F80 -> g_clientLocaleToIndex @ 0x141074080; a name not there is enUS.
        constexpr LocaleBit kLocaleBits[] = {
            { "enUS", 0 }, { "enGB", 0 }, { "koKR", 1 }, { "frFR", 2 }, { "deDE", 3 }, { "zhCN", 4 }, { "enCN", 4 }, { "zhTW", 5 }, { "enTW", 5 },
            { "esES", 6 }, { "esMX", 7 }, { "ruRU", 8 }, { "ptBR", 10 }, { "ptPT", 10 }, { "itIT", 11 },
        };

        uint32_t LocaleBitOf(std::string_view locale)
        {
            const auto found = std::find_if(std::begin(kLocaleBits), std::end(kLocaleBits), [&](const LocaleBit& known) { return EqualsI(known.locale, locale); });
            return found == std::end(kLocaleBits) ? 0 : found->bit;
        }

        // DBClient__LoadAll @ 0x14033F6A0 takes the timestamp of a Hotfix.tbl of version 1 and build 18414; without one it keeps
        // 0xFFFFFFFF, and WowClientDB2__Load @ 0x14037E0E0 keeps an .adb only with that timestamp or when it is 0.
        uint32_t HotfixTimestamp(const std::filesystem::path& folder)
        {
            const std::optional<std::vector<uint8_t>> bytes = ReadDiskFile(folder / "Hotfix.tbl");
            if (!bytes || bytes->size() < kHotfixHeaderSize || ReadValue<uint32_t>(*bytes, 0) != kHotfixMagic ||
                ReadValue<uint32_t>(*bytes, kHotfixVersionAt) != kHotfixVersion || ReadValue<uint32_t>(*bytes, kHotfixBuildAt) != kMopBuild)
                return kNoHotfixTable;
            return ReadValue<uint32_t>(*bytes, kHotfixTimestampAt);
        }
    }

    std::optional<AdbCache> ReadAdbCache(const GameFileSystem& fs, std::string_view tablePath, std::span<const uint8_t> tableHead)
    {
        const uint32_t localeBit = LocaleBitOf(fs.Locale());
        if (fs.Release() != ClientRelease::Mop || tableHead.size() < kAdbTableHead || ReadValue<uint32_t>(tableHead, 0) != kWdb2Magic)
            return std::nullopt;
        const std::filesystem::path folder = fs.Root() / "Cache" / "ADB";
        const std::string stem(StripExtension(Leaf(tablePath)));
        const std::optional<std::vector<uint8_t>> bytes = ReadDiskFile(folder / PathFromUtf8(fs.Locale()) / PathFromUtf8(stem + ".adb"));
        if (!bytes || bytes->size() < sizeof(AdbHeader))
            return std::nullopt;
        const AdbHeader header = ReadValue<AdbHeader>(*bytes, 0);
        const uint32_t timestamp = HotfixTimestamp(folder);
        const uint64_t recordsSize = (uint64_t)header.rows * header.recordSize;
        if (header.magic != kAdbMagic || header.rows == 0 || header.recordSize != ReadValue<uint32_t>(tableHead, kTableRecordSizeAt) ||
            header.tableHash != ReadValue<uint32_t>(tableHead, kTableHashAt) || header.build != kAdbBuild || (timestamp != 0 && header.timestamp != timestamp) ||
            (header.locales >> localeBit & 1) == 0 || bytes->size() != sizeof(AdbHeader) + recordsSize + header.stringSize)
            return std::nullopt;
        const auto records = bytes->begin() + sizeof(AdbHeader);
        const auto strings = records + (ptrdiff_t)recordsSize;
        return AdbCache{ fmt::format("Cache\\ADB\\{}\\{}.adb", fs.Locale(), stem), header.rows, { records, strings }, { strings, bytes->end() } };
    }

    void MergeAdbCache(const AdbCache& adb, DbcFile& file, std::span<const FlatColumn> columns)
    {
        std::vector<uint32_t> stringCells;
        for (const FlatColumn& column : columns)
            if (column.type == ColType::String)
                stringCells.push_back(column.fileColumn * file.CellSize());
        file.Merge(adb.records, adb.strings, stringCells);
    }

    std::string WithAdbSource(std::string_view source, const std::optional<AdbCache>& adb)
    {
        return adb ? fmt::format("{} + {} ({} {})", source, adb->file, adb->rows, adb->rows == 1 ? "row" : "rows") : std::string(source);
    }
}
