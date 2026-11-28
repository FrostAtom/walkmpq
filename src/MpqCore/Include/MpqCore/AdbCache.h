#pragma once

#include "MpqCore/Dbc.h"
#include "MpqCore/DbcSchema.h"
#include "MpqCore/GameFileSystem.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mpq
{
    // Cache\ADB\<locale>\<table>.adb of Wow-64.exe 5.4.8: rows the server sent as hotfixes of a .db2, in its record layout, with
    // a string block of their own.
    struct AdbCache
    {
        std::string file;   // under the client root
        uint32_t rows = 0;
        std::vector<uint8_t> records;
        std::vector<uint8_t> strings;
    };

    // The head of a .db2 up to its table hash, which an .adb has to carry.
    inline constexpr uint32_t kAdbTableHead = 24;

    // The .adb that WowClientDB2__Load @ 0x14037E0E0 merges into the table at `tablePath`, whose file begins with `tableHead`,
    // when it has rows. The client drops a file that fails its checks, and a 3.3.5a client or an archive opened alone has none.
    std::optional<AdbCache> ReadAdbCache(const GameFileSystem& fs, std::string_view tablePath, std::span<const uint8_t> tableHead);

    // The String columns of `columns` tell which cells of the .adb's rows point into its string block.
    void MergeAdbCache(const AdbCache& adb, DbcFile& file, std::span<const FlatColumn> columns);

    // "<source> + Cache\ADB\enUS\Item-sparse.adb (4 rows)" when an .adb was merged.
    std::string WithAdbSource(std::string_view source, const std::optional<AdbCache>& adb);
}
