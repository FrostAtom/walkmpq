#include "MpqCore/DbcSet.h"
#include "MpqCore/AdbCache.h"
#include "MpqCore/Strings.h"

namespace mpq
{
    std::string TablePath(const GameFileSystem& fs, std::string_view name)
    {
        std::string path = DbcPath(std::string(name));
        if (IsTableFileName(name) || name.find_first_of("\\/") != std::string_view::npos || fs.Exists(path))
            return path;
        std::string db2 = fmt::format("{}{}.db2", kDbcDir, name);
        return fs.Exists(db2) ? db2 : path;
    }

    int DbcSet::Table::Column(std::string_view name) const
    {
        auto it = byName.find(name);
        return it == byName.end() ? -1 : it->second;
    }

    int32_t DbcSet::Table::Int(uint32_t row, int column) const
    {
        if (column < 0)
            return 0;
        const FlatColumn& fc = columns[column];
        const uint32_t w = ColumnWidth(fc.type);
        if (fc.packedByte >= 0)
            return (file.GetUInt(row, fc.fileColumn, w) >> (8 * fc.packedByte)) & 0xFF;
        if (fc.type == ColType::Float)
        {
            const float f = file.GetFloat(row, fc.fileColumn, w);
            return f >= -2147483648.0f && f < 2147483648.0f ? (int32_t)f : 0;
        }
        return file.GetInt(row, fc.fileColumn, w);
    }

    float DbcSet::Table::Float(uint32_t row, std::string_view col) const
    {
        int c = Column(col);
        if (c < 0)
            return 0.0f;
        const FlatColumn& fc = columns[c];
        const uint32_t w = ColumnWidth(fc.type);
        return fc.type == ColType::Float ? file.GetFloat(row, fc.fileColumn, w) : (float)file.GetInt(row, fc.fileColumn, w);
    }

    std::string DbcSet::Table::Text(uint32_t row, int column) const
    {
        return column < 0 ? std::string() : FormatFlatCell(file, columns[column], row);
    }

    std::string_view DbcSet::Table::StringCell(uint32_t row, int column) const
    {
        return column < 0 ? std::string_view() : FlatCellString(file, columns[column], row);
    }

    std::optional<uint32_t> DbcSet::Table::Row(int32_t id) const
    {
        auto it = byId.find(id);
        if (it == byId.end())
            return std::nullopt;
        return it->second;
    }

    std::span<const uint32_t> DbcSet::Table::RowsWhere(int column, int32_t value) const
    {
        if (column < 0)
            return {};
        auto [index, firstQuery] = rowsByColumnValue.try_emplace(column);
        if (firstQuery)
            for (uint32_t r = 0; r < file.RecordCount(); ++r)
                index->second[Int(r, column)].push_back(r);
        auto it = index->second.find(value);
        if (it == index->second.end())
            return {};
        return it->second;
    }

    const DbcSet::Table* DbcSet::Get(std::string_view name, std::string* error)
    {
        const std::string_view key = StripExtension(Leaf(name));
        if (auto it = m_tables.find(key); it != m_tables.end())
            return it->second.get();
        if (auto it = m_failures.find(key); it != m_failures.end())
        {
            if (error)
                *error = it->second;
            return nullptr;
        }

        auto fail = [&](std::string reason) -> const Table* {
            if (error)
                *error = reason;
            m_failures.emplace(std::string(key), std::move(reason));
            return nullptr;
        };

        const std::string path = TablePath(m_fs, key);
        std::optional<ArchiveFile> opened = m_fs.OpenFrom(m_fs.FindArchive(path), path);
        if (!opened)
        {
            if (m_fs.FindArchive(path) >= 0 || m_fs.FindDeletion(path) >= 0 || !m_fs.ChainEntries(path).empty())
                return fail(m_fs.NotFoundMessage(path));
            std::vector<std::string> tables;
            for (const DbcSchema* schema : AllSchemas(m_fs.Release()))
                tables.push_back(schema->table);
            return fail("no such DBC: " + std::string(key) + DidYouMean(ClosestNames(key, tables)));
        }
        std::vector<uint8_t> bytes;
        try
        {
            bytes = opened->ReadAll();
        }
        catch (const ArchiveError& error)
        {
            return fail(error.what());
        }
        auto t = std::make_unique<Table>();
        const DbcSchema* schema = FindSchema(m_fs.Release(), key);
        t->name = schema ? schema->table : std::string(key);
        const std::optional<AdbCache> adb = ReadAdbCache(m_fs, path, bytes);
        std::string err;
        if (!t->file.Load(std::move(bytes), &err))
            return fail(path + ": " + err);
        t->layout = ResolveLayout(t->file, schema);
        t->columns = FlattenLayout(t->file, t->layout);
        if (adb)
            MergeAdbCache(*adb, t->file, t->columns);
        t->byName.reserve(t->columns.size());
        for (size_t i = 0; i < t->columns.size(); ++i)
            t->byName.emplace(t->columns[i].name, (int)i);
        t->byId.reserve(t->file.RecordCount());
        for (uint32_t r = 0; r < t->file.RecordCount(); ++r)
            t->byId.try_emplace(t->Int(r, 0), r);
        return m_tables.emplace(std::string(key), std::move(t)).first->second.get();
    }
}
