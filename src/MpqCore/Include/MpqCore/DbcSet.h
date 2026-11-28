#pragma once

#include "MpqCore/DbcSchema.h"
#include "MpqCore/GameFileSystem.h"
#include "MpqCore/Strings.h"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <boost/unordered/unordered_flat_map.hpp>

namespace mpq
{
    // DBFilesClient\<name>.dbc, or .db2 when the client has only that one; a name with an extension or a folder stays as it is.
    std::string TablePath(const GameFileSystem& fs, std::string_view name);

    class DbcSet
    {
    public:
        struct Table
        {
            std::string name;
            DbcFile file;
            DbcLayout layout;
            std::vector<FlatColumn> columns;
            boost::unordered_flat_map<std::string, int, HashI, EqualToI> byName;
            boost::unordered_flat_map<int32_t, uint32_t> byId;   // first column -> row
            mutable boost::unordered_flat_map<int, boost::unordered_flat_map<int32_t, std::vector<uint32_t>>> rowsByColumnValue;

            int Column(std::string_view name) const;

            int32_t Int(uint32_t row, int column) const;
            int32_t Int(uint32_t row, std::string_view col) const { return Int(row, Column(col)); }
            uint32_t UInt(uint32_t row, int column) const { return (uint32_t)Int(row, column); }
            uint32_t UInt(uint32_t row, std::string_view col) const { return (uint32_t)Int(row, col); }
            float Float(uint32_t row, std::string_view col) const;
            std::string Text(uint32_t row, int column) const;
            std::string Text(uint32_t row, std::string_view col) const { return Text(row, Column(col)); }
            std::string_view StringCell(uint32_t row, int column) const;
            std::optional<uint32_t> Row(int32_t id) const;
            std::span<const uint32_t> RowsWhere(int column, int32_t value) const;
        };

        explicit DbcSet(const GameFileSystem& fs) : m_fs(fs) {}

        // A .db2 of a 5.4.8 client comes with the rows of its .adb merged, as the client has it (AdbCache.h).
        const Table* Get(std::string_view name, std::string* error = nullptr);

    private:
        const GameFileSystem& m_fs;
        boost::unordered_flat_map<std::string, std::unique_ptr<Table>, HashI, EqualToI> m_tables;
        boost::unordered_flat_map<std::string, std::string, HashI, EqualToI> m_failures;
    };
}
