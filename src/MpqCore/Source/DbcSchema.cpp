#include "MpqCore/DbcSchema.h"
#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/Csv.h"
#include "MpqCore/Strings.h"

#include <charconv>

#include "DbcSchemaHelpers.inl"
#include "DbcSchemaWotlk.inl"
#include "DbcSchemaMop.inl"
#include "DbcFormerNames.inl"

namespace mpq
{
    namespace
    {
        constexpr uint32_t kLocSlots = 16;
        constexpr uint32_t kLocSpan = kLocSlots + 1;

        // <Table>Rec::s_generatedID: the file has no id column, the client numbers the rows into a member after the last column.
        const boost::unordered_flat_set<std::string_view, HashI, EqualToI> kGeneratedIdTables = {
            "CharBaseInfo", "CharacterFacialHairStyles", "Cfg_Configs", "GameTables", "ItemClass", "ItemSubClass", "ItemSubClassMask",
            "PaperDollItemFrame", "TerrainType", "WorldChunkSounds", "WorldStateZoneSounds", "gtBarberShopCostBase", "gtChanceToMeleeCrit",
            "gtChanceToMeleeCritBase", "gtChanceToSpellCrit", "gtChanceToSpellCritBase", "gtCombatRatings", "gtNPCManaCostScaler",
            "gtOCTRegenHP", "gtOCTRegenMP", "gtRegenHPPerSpt", "gtRegenMPPerSpt",
        };

        std::string_view FirstLocString(const DbcFile& file, uint32_t row, uint32_t firstColumn)
        {
            const uint32_t unit = file.CellSize() == 1 ? 4 : 1;
            std::string_view s;
            for (uint32_t k = 0; k < kLocSlots && s.empty(); ++k)
                s = file.GetString(row, firstColumn + k * unit, 4);
            return s;
        }

        ColType FromGuess(DbcColumnType t)
        {
            switch (t)
            {
            case DbcColumnType::String: return ColType::String;
            case DbcColumnType::Float:  return ColType::Float;
            default:                    return ColType::Int;
            }
        }

        ColType GuessedColumnType(const DbcFile& file, uint32_t column)
        {
            return file.CellSize() == 1 ? ColType::Byte : FromGuess(file.ColumnTypes()[column]);
        }

        uint32_t MemoryAlignment(ColType t)
        {
            return t == ColType::Byte || t == ColType::Packed ? 1 : 4;
        }

        uint32_t AlignUp(uint32_t value, uint32_t alignment)
        {
            return (value + alignment - 1) / alignment * alignment;
        }

        using PackedNames = boost::container::small_vector<std::string, 4>;

        PackedNames PackedMembers(const std::string& name)
        {
            PackedNames members;
            boost::algorithm::split(members, name, boost::algorithm::is_any_of("/"));
            return members;
        }

        template <class Column>
        void SuffixRepeatedNames(std::vector<Column>& columns)
        {
            boost::unordered_flat_set<std::string> seen;
            for (size_t i = 0; i < columns.size(); ++i)
                if (!seen.insert(ToLower(columns[i].name)).second)
                    columns[i].name += fmt::format("_{}", i);
        }

        std::vector<FlatColumn> FlatColumns(const std::vector<LayoutColumn>& columns)
        {
            std::vector<FlatColumn> cols;
            for (const auto& lc : columns)
            {
                if (lc.type != ColType::Packed)
                {
                    cols.push_back({ SqlIdentifier(lc.name), lc.type, lc.fileColumn, lc.memoryOffset });
                    continue;
                }
                const PackedNames members = PackedMembers(lc.name);
                for (int b = 0; b < (int)std::min<size_t>(members.size(), 4); ++b)
                    cols.push_back({ SqlIdentifier(members[b]), ColType::Int, lc.fileColumn, lc.memoryOffset + b, b });
            }
            SuffixRepeatedNames(cols);
            return cols;
        }

        constexpr uint32_t kSlotBytes = 4;
        constexpr uint32_t kPackedBytes = 4;
        constexpr char kCsvSeparator = ';';
        constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";

        struct RecordField
        {
            std::string name;
            ColType type;
            uint32_t offset;
        };

        std::vector<RecordField> RecordFields(const DbcSchema& schema)
        {
            const uint32_t cellSize = SchemaCellSize(schema);
            std::vector<RecordField> fields;
            for (const LayoutColumn& column : SchemaLayout(schema).columns)
            {
                const uint32_t offset = column.fileColumn * cellSize;
                const std::string name = SqlIdentifier(column.name);
                if (column.type == ColType::LocString)
                {
                    for (uint32_t slot = 0; slot < kLocSlots; ++slot)
                        fields.push_back({ fmt::format("{}_{}", name, slot), ColType::String, offset + slot * kSlotBytes });
                    fields.push_back({ name + "_flags", ColType::UInt, offset + kLocSlots * kSlotBytes });
                }
                else if (column.type == ColType::Packed)
                {
                    const PackedNames members = PackedMembers(column.name);
                    for (uint32_t b = 0; b < kPackedBytes; ++b)
                        fields.push_back({ b < members.size() ? SqlIdentifier(members[b]) : fmt::format("{}_{}", name, b), ColType::Byte, offset + b });
                }
                else
                    fields.push_back({ name, column.type, offset });
            }
            SuffixRepeatedNames(fields);
            return fields;
        }

        uint32_t RecordSize(const std::vector<RecordField>& fields)
        {
            uint32_t size = 0;
            for (const RecordField& field : fields)
                size = std::max(size, field.offset + ColumnWidth(field.type));
            return size;
        }

        uint32_t HeaderFieldCount(const DbcSchema& schema)
        {
            uint32_t count = 0;
            for (const SchemaColumn& column : schema.columns)
                count += column.type == ColType::LocString ? kLocSpan : 1;
            return count;
        }

        std::string_view StringAt(std::span<const uint8_t> block, uint32_t offset)
        {
            if (offset == 0 && block.empty())
                return {};
            if (offset >= block.size())
                RejectDecode(fmt::format("a string offset {} points past the string block of {} bytes", offset, block.size()));
            const auto* begin = (const char*)block.data() + offset;
            const size_t length = std::find(begin, (const char*)block.data() + block.size(), '\0') - begin;
            if (offset + length == block.size())
                RejectDecode(fmt::format("the string at {} runs past the string block", offset));
            return std::string_view(begin, length);
        }

        std::vector<std::vector<std::string>> ReadCsv(std::string_view text)
        {
            if (text.starts_with(kUtf8Bom))
                text.remove_prefix(kUtf8Bom.size());
            std::vector<std::vector<std::string>> rows;
            std::vector<std::string> row;
            std::string cell;
            bool quoted = false;
            for (size_t i = 0; i < text.size(); ++i)
            {
                const char c = text[i];
                if (quoted)
                {
                    if (c != '"')
                        cell += c;
                    else if (i + 1 < text.size() && text[i + 1] == '"')
                        cell += text[++i];
                    else
                        quoted = false;
                }
                else if (c == '"')
                    quoted = true;
                else if (c == kCsvSeparator)
                    row.push_back(std::exchange(cell, {}));
                else if (c == '\n')
                {
                    row.push_back(std::exchange(cell, {}));
                    rows.push_back(std::exchange(row, {}));
                }
                else if (c != '\r' || i + 1 >= text.size() || text[i + 1] != '\n')
                    cell += c;
            }
            if (quoted)
                RejectDecode("a quoted cell of the CSV does not end");
            if (!cell.empty() || !row.empty())
            {
                row.push_back(std::move(cell));
                rows.push_back(std::move(row));
            }
            return rows;
        }

        template <class T>
        T ParseCell(const std::string& cell, size_t row, const RecordField& field)
        {
            T value{};
            const char* end = cell.data() + cell.size();
            const auto [parsedTo, error] = std::from_chars(cell.data(), end, value);
            if (error != std::errc() || parsedTo != end)
                RejectDecode(fmt::format("row {}, {}: '{}' does not fit the column", row, field.name, cell));
            return value;
        }

        class StringBlock
        {
        public:
            StringBlock() : m_bytes(1, '\0') {}

            uint32_t Add(const std::string& text)
            {
                if (text.empty())
                    return 0;
                const auto [found, added] = m_offsets.try_emplace(text, (uint32_t)m_bytes.size());
                if (added)
                    m_bytes.insert(m_bytes.end(), text.c_str(), text.c_str() + text.size() + 1);
                return found->second;
            }

            const std::vector<char>& Bytes() const { return m_bytes; }

        private:
            std::vector<char> m_bytes;
            boost::unordered_flat_map<std::string, uint32_t> m_offsets;
        };

        template <class T>
        void Store(std::vector<uint8_t>& out, size_t position, T value)
        {
            std::memcpy(out.data() + position, &value, sizeof(T));
        }
    }

    std::string_view CurrentColumnName(std::string_view table, std::string_view former)
    {
        for (const FormerColumn& c : kFormerColumns)
            if (EqualsI(c.table, table) && EqualsI(c.former, former))
                return c.current;
        return {};
    }

    std::string SqlIdentifier(std::string_view raw)
    {
        std::string out;
        for (char c : raw)
        {
            if (c == ']')
                continue;
            out += std::isalnum((unsigned char)c) || c == '_' ? c : '_';
        }
        boost::algorithm::trim_right_if(out, boost::algorithm::is_any_of("_"));
        if (out.empty() || std::isdigit((unsigned char)out[0]))
            out = "f_" + out;
        return out;
    }

    const std::vector<const DbcSchema*>& AllSchemas(ClientRelease release)
    {
        const auto sorted = [](std::initializer_list<const std::vector<DbcSchema>*> lists) {
            std::vector<const DbcSchema*> out;
            for (const auto* list : lists)
                for (const DbcSchema& s : *list)
                    out.push_back(&s);
            std::stable_sort(out.begin(), out.end(), [](const DbcSchema* a, const DbcSchema* b) { return _stricmp(a->table.c_str(), b->table.c_str()) < 0; });
            return out;
        };
        static const std::vector<const DbcSchema*> wotlk = sorted({ &kWotlkSchemas });
        static const std::vector<const DbcSchema*> mop = sorted({ &kMopSchemas });
        return release == ClientRelease::Mop ? mop : wotlk;
    }

    const DbcSchema* FindSchema(ClientRelease release, std::string_view tableNameOrPath)
    {
        using ByTable = boost::unordered_flat_map<std::string_view, const DbcSchema*, HashI, EqualToI>;
        const auto index = [](ClientRelease of) {
            ByTable out;
            for (const DbcSchema* s : AllSchemas(of))
                out.try_emplace(s->table, s);
            return out;
        };
        static const ByTable wotlk = index(ClientRelease::Wotlk);
        static const ByTable mop = index(ClientRelease::Mop);
        const ByTable& byTable = release == ClientRelease::Mop ? mop : wotlk;
        const auto it = byTable.find(StripExtension(Leaf(tableNameOrPath)));
        return it == byTable.end() ? nullptr : it->second;
    }

    uint32_t SchemaCellSize(const DbcSchema& schema)
    {
        const bool bytes = std::any_of(schema.columns.begin(), schema.columns.end(), [](const SchemaColumn& c) { return c.type == ColType::Byte; });
        return bytes ? 1 : 4;
    }

    DbcLayout SchemaLayout(const DbcSchema& schema)
    {
        DbcLayout out;
        out.schema = &schema;
        const uint32_t cellSize = SchemaCellSize(schema);
        const uint32_t unit = cellSize == 1 ? 4 : 1;
        const bool asInFile = schema.release != ClientRelease::Wotlk;
        uint32_t fileColumn = 0, memory = 0, alignment = 1;
        for (const SchemaColumn& c : schema.columns)
        {
            const uint32_t span = c.type == ColType::LocString ? kLocSpan * unit : c.type == ColType::Byte ? 1 : unit;
            const uint32_t align = asInFile ? 1 : MemoryAlignment(c.type);
            memory = AlignUp(memory, align);
            alignment = std::max(alignment, align);
            out.columns.push_back({ c.name, c.type, fileColumn, span, memory });
            fileColumn += span;
            memory += asInFile ? span * cellSize : ColumnWidth(c.type);
        }
        if (!asInFile && kGeneratedIdTables.contains(schema.table))
        {
            out.generatedIdOffset = AlignUp(memory, 4);
            memory = *out.generatedIdOffset + 4;
            alignment = 4;
        }
        out.memorySize = AlignUp(memory, alignment);
        return out;
    }

    DbcLayout ResolveLayout(DbcFile& file, const DbcSchema* schema)
    {
        if (!schema)
            return {};
        DbcLayout out = SchemaLayout(*schema);
        if (SchemaCellSize(*schema) == 1)
            file.UseByteCells();
        if (file.CellSize() != SchemaCellSize(*schema))
            out.columns.clear();

        const uint32_t fileCols = file.FieldCount();
        uint32_t schemaCols = 0;
        for (const auto& c : out.columns)
            schemaCols += c.span;
        out.matched = !out.columns.empty() && schemaCols == fileCols;
        if (out.matched)
            return out;

        out.note = fmt::format("{} has {} fields, the file has {} columns", schema->structName, schemaCols, fileCols);
        std::erase_if(out.columns, [&](const LayoutColumn& c) { return c.fileColumn + c.span > fileCols; });
        for (uint32_t cursor = schemaCols; cursor < fileCols; ++cursor)
            out.columns.push_back({ fmt::format("field_{}", cursor), GuessedColumnType(file, cursor), cursor, 1, cursor * file.CellSize() });
        return out;
    }

    std::string FormatLayoutCell(const DbcFile& file, const DbcLayout& layout, uint32_t row, size_t column)
    {
        if (column >= layout.columns.size())
            return {};
        const LayoutColumn& c = layout.columns[column];
        const uint32_t w = ColumnWidth(c.type);
        switch (c.type)
        {
        case ColType::LocString:
            return std::string(FirstLocString(file, row, c.fileColumn));
        case ColType::String:
            return std::string(file.GetString(row, c.fileColumn, w));
        case ColType::Float:
            return FormatFloat(file.GetFloat(row, c.fileColumn, w));
        case ColType::Packed:
        {
            const uint32_t v = file.GetUInt(row, c.fileColumn, w);
            return fmt::format("{}/{}/{}/{}", v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, v >> 24);
        }
        case ColType::UInt:
        case ColType::Byte:
            return fmt::to_string(file.GetUInt(row, c.fileColumn, w));
        default:
            return fmt::to_string(file.GetInt(row, c.fileColumn, w));
        }
    }

    std::vector<FlatColumn> FlattenLayout(const DbcFile& dbc, const DbcLayout& layout)
    {
        if (layout.schema)
            return FlatColumns(layout.columns);
        std::vector<FlatColumn> cols;
        for (uint32_t c = 0; c < dbc.FieldCount(); ++c)
            cols.push_back({ fmt::format("field_{}", c), GuessedColumnType(dbc, c), c, c * dbc.CellSize() });
        return cols;
    }

    std::vector<FlatColumn> FlattenSchema(const DbcSchema& schema)
    {
        return FlatColumns(SchemaLayout(schema).columns);
    }

    std::string_view FlatCellString(const DbcFile& file, const FlatColumn& c, uint32_t row)
    {
        return c.type == ColType::LocString ? FirstLocString(file, row, c.fileColumn) : file.GetString(row, c.fileColumn, ColumnWidth(c.type));
    }

    std::string FormatFlatCell(const DbcFile& file, const FlatColumn& c, uint32_t row)
    {
        struct ToText
        {
            std::string operator()(uint32_t v) const { return fmt::to_string(v); }
            std::string operator()(int32_t v) const { return fmt::to_string(v); }
            std::string operator()(float v) const { return FormatFloat(v); }
            std::string operator()(std::string_view v) const { return std::string(v); }
        };
        return VisitFlatCell(file, c, row, ToText{});
    }

    std::string FlatTableCsv(const DbcFile& file, const DbcLayout& layout)
    {
        const std::vector<FlatColumn> cols = FlattenLayout(file, layout);
        CsvWriter csv;
        for (const auto& c : cols)
            csv.Cell(c.name);
        csv.EndRow();
        for (uint32_t r = 0; r < file.RecordCount(); ++r)
        {
            for (const auto& c : cols)
                csv.Cell(FormatFlatCell(file, c, r));
            csv.EndRow();
        }
        return csv.Take();
    }

    std::string DbcToCsv(std::span<const uint8_t> dbc, const DbcSchema& schema)
    {
        const std::optional<DbcHeader> header = ParseDbcHeader(dbc);
        if (!header || header->magic != kWdbcMagic)
            RejectDecode("not a WDBC file");
        const std::vector<RecordField> fields = RecordFields(schema);
        if (const uint32_t size = RecordSize(fields); size != header->recordSize)
            RejectDecode(fmt::format("{} has records of {} bytes, the file {}", schema.structName, size, header->recordSize));
        const uint64_t strings = sizeof(DbcHeader) + (uint64_t)header->recordCount * header->recordSize;
        if (strings + header->stringSize > dbc.size())
            RejectDecode("the file is cut short");
        const std::span<const uint8_t> block = dbc.subspan(strings, header->stringSize);

        CsvWriter csv(kCsvSeparator);
        for (const RecordField& field : fields)
            csv.Cell(field.name);
        csv.EndRow();
        for (uint32_t row = 0; row < header->recordCount; ++row)
        {
            const uint64_t record = sizeof(DbcHeader) + (uint64_t)row * header->recordSize;
            for (const RecordField& field : fields)
            {
                const uint64_t at = record + field.offset;
                switch (field.type)
                {
                case ColType::Byte: csv.Cell(fmt::to_string(dbc[at])); break;
                case ColType::UInt: csv.Cell(fmt::to_string(ReadValue<uint32_t>(dbc, at))); break;
                case ColType::Float: csv.Cell(FormatFloat(ReadValue<float>(dbc, at))); break;
                case ColType::String: csv.Cell(StringAt(block, ReadValue<uint32_t>(dbc, at))); break;
                default: csv.Cell(fmt::to_string(ReadValue<int32_t>(dbc, at))); break;
                }
            }
            csv.EndRow();
        }
        return csv.Take();
    }

    std::vector<uint8_t> CsvToDbc(std::string_view csv, const DbcSchema& schema)
    {
        const std::vector<RecordField> fields = RecordFields(schema);
        const std::vector<std::vector<std::string>> rows = ReadCsv(csv);
        if (rows.empty())
            RejectDecode("the CSV has no header");
        const std::vector<std::string>& names = rows.front();
        for (size_t i = 0; i < std::max(names.size(), fields.size()); ++i)
            if (i >= names.size() || i >= fields.size() || !EqualsI(names[i], fields[i].name))
                RejectDecode(fmt::format("column {} of the header is '{}', {} has '{}'", i + 1, i < names.size() ? names[i] : "", schema.structName, i < fields.size() ? fields[i].name : ""));

        const uint32_t recordSize = RecordSize(fields);
        const uint32_t recordCount = (uint32_t)rows.size() - 1;
        std::vector<uint8_t> out(sizeof(DbcHeader) + (size_t)recordCount * recordSize);
        StringBlock strings;
        for (uint32_t row = 0; row < recordCount; ++row)
        {
            const std::vector<std::string>& cells = rows[row + 1];
            if (cells.size() != fields.size())
                RejectDecode(fmt::format("row {} has {} cells, the header {}", row + 1, cells.size(), fields.size()));
            const size_t record = sizeof(DbcHeader) + (size_t)row * recordSize;
            for (size_t i = 0; i < fields.size(); ++i)
            {
                const RecordField& field = fields[i];
                const size_t at = record + field.offset;
                switch (field.type)
                {
                case ColType::Byte: Store(out, at, ParseCell<uint8_t>(cells[i], row + 1, field)); break;
                case ColType::UInt: Store(out, at, ParseCell<uint32_t>(cells[i], row + 1, field)); break;
                case ColType::Float: Store(out, at, ParseCell<float>(cells[i], row + 1, field)); break;
                case ColType::String: Store(out, at, strings.Add(cells[i])); break;
                default: Store(out, at, ParseCell<int32_t>(cells[i], row + 1, field)); break;
                }
            }
        }
        const DbcHeader header{ kWdbcMagic, recordCount, HeaderFieldCount(schema), recordSize, (uint32_t)strings.Bytes().size() };
        Store(out, 0, header);
        out.insert(out.end(), strings.Bytes().begin(), strings.Bytes().end());
        return out;
    }
}
