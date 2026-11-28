#pragma once

#include "MpqCore/Dbc.h"
#include "MpqCore/LoadOrder.h"

#include <optional>
#include <string>
#include <vector>

namespace mpq
{
    enum class ColType : uint8_t
    {
        Int,
        UInt,
        Float,
        String,
        Packed,      // four bytes in one slot, member names joined with '/'
        LocString,   // 16 locale string slots + flags mask
        Byte,        // one byte in a byte-packed record (record size not a multiple of 4)
    };

    inline uint32_t ColumnWidth(ColType t) { return t == ColType::Byte ? 1 : 4; }

    struct SchemaColumn
    {
        std::string name;
        ColType type;
    };

    // Record layout, one entry per 4-byte slot (LocString entries cover 17).
    struct DbcSchema
    {
        std::string table;
        std::string structName;
        std::vector<SchemaColumn> columns;
        ClientRelease release = ClientRelease::Wotlk;   // the client whose record layout this is
    };

    const std::vector<const DbcSchema*>& AllSchemas(ClientRelease release);
    const DbcSchema* FindSchema(ClientRelease release, std::string_view tableNameOrPath);
    uint32_t SchemaCellSize(const DbcSchema& schema);

    std::string SqlIdentifier(std::string_view raw);

    std::string_view CurrentColumnName(std::string_view table, std::string_view former);

    struct LayoutColumn
    {
        std::string name;
        ColType type;
        uint32_t fileColumn;
        uint32_t span;
        uint32_t memoryOffset;
    };

    // Wow.exe 3.3.5a keeps a record differently from the file: <Table>Rec::Read leaves one char* for a localized string,
    // members are naturally aligned, and some tables get a trailing generated id. Wow-64.exe 5.4.8 keeps it as the file has it.
    struct DbcLayout
    {
        const DbcSchema* schema = nullptr;
        std::vector<LayoutColumn> columns;
        bool matched = false;
        std::string note;
        uint32_t memorySize = 0;
        std::optional<uint32_t> generatedIdOffset;
    };

    DbcLayout SchemaLayout(const DbcSchema& schema);
    DbcLayout ResolveLayout(DbcFile& file, const DbcSchema* schema);
    std::string FormatLayoutCell(const DbcFile& file, const DbcLayout& layout, uint32_t row, size_t column);

    // The layout as SQL sees it: packed bytes split into columns, names made identifiers, duplicates suffixed.
    struct FlatColumn
    {
        std::string name;
        ColType type;
        uint32_t fileColumn;
        uint32_t memoryOffset;
        int packedByte = -1;
    };

    std::vector<FlatColumn> FlattenLayout(const DbcFile& file, const DbcLayout& layout);
    std::vector<FlatColumn> FlattenSchema(const DbcSchema& schema);
    std::string FormatFlatCell(const DbcFile& file, const FlatColumn& column, uint32_t row);
    std::string_view FlatCellString(const DbcFile& file, const FlatColumn& column, uint32_t row);
    std::string FlatTableCsv(const DbcFile& file, const DbcLayout& layout);
    std::string DbcToCsv(std::span<const uint8_t> dbc, const DbcSchema& schema);
    std::vector<uint8_t> CsvToDbc(std::string_view csv, const DbcSchema& schema);

    template <class Sink>
    auto VisitFlatCell(const DbcFile& file, const FlatColumn& c, uint32_t row, Sink&& sink)
    {
        const uint32_t w = ColumnWidth(c.type);
        if (c.packedByte >= 0)
            return sink((file.GetUInt(row, c.fileColumn, w) >> (8 * c.packedByte)) & 0xFF);
        switch (c.type)
        {
        case ColType::LocString:
        case ColType::String:
            return sink(FlatCellString(file, c, row));
        case ColType::Float:
            return sink(file.GetFloat(row, c.fileColumn, w));
        case ColType::UInt:
        case ColType::Byte:
            return sink(file.GetUInt(row, c.fileColumn, w));
        default:
            return sink(file.GetInt(row, c.fileColumn, w));
        }
    }
}
