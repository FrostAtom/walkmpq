#pragma once

#include "MpqCore/LoadOrder.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace mpq
{
    enum class CacheKind : uint8_t
    {
        Int,
        Float,
        Text,
    };

    struct CacheColumn
    {
        std::string name;
        CacheKind kind;
    };

    using CacheValue = std::variant<int64_t, float, std::string>;
    using CacheRow = std::vector<CacheValue>;

    // A table a cache fills: its own, or one of rows its records repeat (the objectives of a 5.4.8 quest), keyed by the entry.
    struct CacheTable
    {
        std::string_view name;
        std::span<const CacheColumn> columns;
    };

    struct CacheRows
    {
        uint32_t build;
        std::vector<std::vector<CacheRow>> tables;   // the rows of each of CacheTables(cache)
    };

    struct CacheLayout;

    // Cache\WDB\<locale>\*.wdb, kept by the client's DBCache<T>: the query responses it has seen, one record per key,
    // each the body of the response after its entry.
    struct WdbCache
    {
        std::string_view table;
        std::string_view file;
        std::string_view structName;
        uint32_t magic;
        std::optional<uint32_t> build;   // DBCache_*__Load of Wow-64.exe 5.4.8 drops a cache another build wrote
        uint32_t recordSize;
        uint32_t version;
        uint32_t keyBytes;
        const CacheLayout& (*layout)();
    };

    constexpr std::string_view kItemCacheTable = "ItemCache";

    std::span<const WdbCache> WdbCaches(ClientRelease release);
    const WdbCache* FindWdbCache(ClientRelease release, std::string_view table);
    std::vector<CacheTable> CacheTables(const WdbCache& cache);
    CacheRows ReadWdbCache(const WdbCache& cache, std::span<const uint8_t> bytes);
}
