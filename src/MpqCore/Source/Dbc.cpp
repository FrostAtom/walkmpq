#include "MpqCore/Dbc.h"
#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/Csv.h"
#include "MpqCore/Strings.h"

#include <algorithm>
#include <cmath>

#include <boost/unordered/unordered_flat_map.hpp>

namespace mpq
{
    namespace
    {
        bool Fail(std::string* error, const char* msg)
        {
            if (error)
                *error = msg;
            return false;
        }

        bool LooksLikeFloat(uint32_t bits)
        {
            float f;
            std::memcpy(&f, &bits, 4);
            return std::isfinite(f) && std::fabs(f) >= 1e-6f && std::fabs(f) <= 1e12f;
        }

        // WDB2 goes on with table hash, build and timestamp; past build 12880 with min id, max id, locale and copy table size, and
        // with a max id an index of ids and one of string lengths, an entry per id from min to max (WowClientDB2__Load @ 0x14037E0E0).
        std::optional<uint64_t> RecordsOffset(const DbcHeader& header, std::span<const uint8_t> bytes)
        {
            if (header.magic == kWdbcMagic)
                return sizeof(DbcHeader);
            constexpr size_t kBuildAt = 24, kMinIdAt = 32, kMaxIdAt = 36;
            constexpr uint64_t kShortHeader = 32, kLongHeader = 48;
            constexpr uint32_t kLastShortBuild = 12880;
            if (bytes.size() < kShortHeader)
                return std::nullopt;
            if (ReadValue<uint32_t>(bytes, kBuildAt) <= kLastShortBuild)
                return kShortHeader;
            if (bytes.size() < kLongHeader)
                return std::nullopt;
            const uint32_t minId = ReadValue<uint32_t>(bytes, kMinIdAt), maxId = ReadValue<uint32_t>(bytes, kMaxIdAt);
            if (maxId == 0)
                return kLongHeader;
            if (maxId < minId)
                return std::nullopt;
            return kLongHeader + ((uint64_t)maxId - minId + 1) * (sizeof(uint32_t) + sizeof(uint16_t));
        }
    }

    std::optional<DbcHeader> ParseDbcHeader(std::span<const uint8_t> bytes)
    {
        if (bytes.size() < sizeof(DbcHeader))
            return std::nullopt;
        DbcHeader h{};
        std::memcpy(&h, bytes.data(), sizeof(h));
        return h.magic == kWdbcMagic || h.magic == kWdb2Magic ? std::optional(h) : std::nullopt;
    }

    bool DbcFile::Load(std::vector<uint8_t> bytes, std::string* error)
    {
        if (bytes.size() < sizeof(DbcHeader))
            return Fail(error, "file too small");
        const std::optional<DbcHeader> header = ParseDbcHeader(bytes);
        if (!header)
            return Fail(error, "not a WDBC or WDB2 file");
        DbcHeader h = *header;
        if (h.fieldCount == 0 || h.recordSize == 0)
            return Fail(error, "unsupported record layout");
        const std::optional<uint64_t> recordsAt = RecordsOffset(h, bytes);
        if (!recordsAt)
            return Fail(error, "truncated or damaged WDB2 header");

        // CharStartOutfit declares byte-sized fields; the client reads the record as a struct of 4-byte slots anyway.
        // Records that are not a multiple of 4 bytes (CharBaseInfo, PowerDisplay) are exposed byte per column.
        m_cellSize = h.recordSize % 4 == 0 ? 4 : 1;
        h.fieldCount = h.recordSize / m_cellSize;

        const uint64_t recordsBytes = (uint64_t)h.recordCount * h.recordSize;
        if (*recordsAt + recordsBytes + h.stringSize > bytes.size())
            return Fail(error, "truncated file");

        m_recordCount = h.recordCount;
        m_fieldCount = h.fieldCount;
        m_recordSize = h.recordSize;
        m_stringSize = h.stringSize;

        const size_t stringsAt = (size_t)(*recordsAt + recordsBytes);
        bytes.resize(stringsAt + h.stringSize);
        if (h.stringSize == 0 || bytes.back() != 0)
            bytes.push_back(0);
        m_bytes = std::move(bytes);
        m_records = m_bytes.data() + *recordsAt;
        m_strings = (const char*)m_bytes.data() + stringsAt;
        m_stringsCapacity = m_bytes.size() - stringsAt;
        m_columnTypes.clear();
        return true;
    }

    void DbcFile::UseByteCells()
    {
        m_cellSize = 1;
        m_fieldCount = m_recordSize;
        m_columnTypes.clear();
    }

    void DbcFile::Merge(std::span<const uint8_t> records, std::span<const uint8_t> strings, std::span<const uint32_t> stringCells)
    {
        boost::unordered_flat_map<uint32_t, uint32_t> rowOfId;
        rowOfId.reserve(m_recordCount);
        for (uint32_t row = 0; row < m_recordCount; ++row)
            rowOfId.try_emplace(GetUInt(row, 0, 4), row);
        std::vector<uint8_t> merged(m_records, m_records + (size_t)m_recordCount * m_recordSize);
        for (size_t at = 0; at + m_recordSize <= records.size(); at += m_recordSize)
        {
            uint32_t id = 0;
            std::memcpy(&id, records.data() + at, std::min<uint32_t>(m_recordSize, sizeof(id)));
            const auto [slot, added] = rowOfId.try_emplace(id, (uint32_t)(merged.size() / m_recordSize));
            if (added)
                merged.resize(merged.size() + m_recordSize);
            uint8_t* record = merged.data() + (size_t)slot->second * m_recordSize;
            std::memcpy(record, records.data() + at, m_recordSize);
            for (const uint32_t cell : stringCells)
            {
                uint32_t offset;
                std::memcpy(&offset, record + cell, sizeof(offset));
                if (offset != 0)
                    offset += m_stringSize;
                std::memcpy(record + cell, &offset, sizeof(offset));
            }
        }

        m_recordCount = (uint32_t)(merged.size() / m_recordSize);
        const size_t stringsAt = merged.size();
        merged.insert(merged.end(), m_strings, m_strings + m_stringSize);
        merged.insert(merged.end(), strings.begin(), strings.end());
        m_stringSize += (uint32_t)strings.size();
        if (m_stringSize == 0 || merged.back() != 0)
            merged.push_back(0);
        m_bytes = std::move(merged);
        m_records = m_bytes.data();
        m_strings = (const char*)m_bytes.data() + stringsAt;
        m_stringsCapacity = m_bytes.size() - stringsAt;
    }

    uint32_t DbcFile::GetUInt(uint32_t row, uint32_t col, uint32_t width) const
    {
        if (row >= m_recordCount || col >= m_fieldCount)
            return 0;
        const size_t offset = (size_t)col * m_cellSize;
        if (width == 0)
            width = m_cellSize;
        width = (uint32_t)std::min<size_t>(std::min<uint32_t>(width, 4), m_recordSize - offset);
        uint32_t v = 0;
        std::memcpy(&v, m_records + (size_t)row * m_recordSize + offset, width);
        return v;
    }

    float DbcFile::GetFloat(uint32_t row, uint32_t col, uint32_t width) const
    {
        uint32_t v = GetUInt(row, col, width);
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }

    bool DbcFile::IsStringOffset(uint32_t value) const
    {
        return value == 0 || (value < m_stringSize && m_strings[value - 1] == '\0');
    }

    std::string_view DbcFile::GetString(uint32_t row, uint32_t col, uint32_t width) const
    {
        uint32_t off = GetUInt(row, col, width);
        if (!IsStringOffset(off) || off >= m_stringsCapacity)
            return {};
        return std::string_view(m_strings + off);
    }

    const std::vector<DbcColumnType>& DbcFile::ColumnTypes() const
    {
        if (!m_columnTypes.empty())
            return m_columnTypes;
        m_columnTypes.assign(m_fieldCount, DbcColumnType::Int);
        for (uint32_t col = 0; col < m_fieldCount; ++col)
        {
            bool allString = m_stringSize > 1, allFloat = true;
            uint32_t nonZero = 0;
            for (uint32_t row = 0; row < m_recordCount && (allString || allFloat); ++row)
            {
                uint32_t v = GetUInt(row, col);
                if (v == 0)
                    continue;
                ++nonZero;
                allString = allString && IsStringOffset(v);
                allFloat = allFloat && LooksLikeFloat(v);
            }
            if (nonZero == 0)
                continue;
            if (allString)
                m_columnTypes[col] = DbcColumnType::String;
            else if (allFloat)
                m_columnTypes[col] = DbcColumnType::Float;
        }
        return m_columnTypes;
    }

    std::string DbcFile::FormatCell(uint32_t row, uint32_t col) const
    {
        const auto& types = ColumnTypes();
        switch (col < types.size() ? types[col] : DbcColumnType::Int)
        {
        case DbcColumnType::String:
            return std::string(GetString(row, col));
        case DbcColumnType::Float:
            return FormatFloat(GetFloat(row, col));
        default:
            return fmt::to_string(GetInt(row, col));
        }
    }

    std::string DbcFile::ToCsv(char separator) const
    {
        CsvWriter csv(separator);
        for (uint32_t c = 0; c < m_fieldCount; ++c)
            csv.Cell(fmt::format("field_{}", c));
        csv.EndRow();
        for (uint32_t r = 0; r < m_recordCount; ++r)
        {
            for (uint32_t c = 0; c < m_fieldCount; ++c)
                csv.Cell(FormatCell(r, c));
            csv.EndRow();
        }
        return csv.Take();
    }
}
