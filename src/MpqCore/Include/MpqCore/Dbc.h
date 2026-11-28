#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mpq
{
    enum class DbcColumnType : uint8_t
    {
        Int,
        Float,
        String,
    };

    constexpr uint32_t kWdbcMagic = 0x43424457;
    constexpr uint32_t kWdb2Magic = 0x32424457;

    // The head that WDBC and WDB2 share.
    struct DbcHeader
    {
        uint32_t magic;
        uint32_t recordCount;
        uint32_t fieldCount;
        uint32_t recordSize;
        uint32_t stringSize;
    };

    std::optional<DbcHeader> ParseDbcHeader(std::span<const uint8_t> bytes);

    // WDBC (.dbc) or WDB2 (5.4.8 .db2): header, recordCount * recordSize bytes, string block. Cells are 4-byte slots (1 byte
    // when the record size is not a multiple of 4).
    class DbcFile
    {
    public:
        bool Load(std::vector<uint8_t> bytes, std::string* error = nullptr);

        // For records whose dwords sit at unaligned offsets although the record size is a multiple of 4, e.g. SpellItemEnchantmentCondition.
        void UseByteCells();

        // Rows over the file's own, as Wow-64.exe 5.4.8 merges hotfixes into a .db2 (WowClientDB2__Load @ 0x14037E0E0): a row whose
        // first dword is the id of a row takes that row's place, the others are added. `strings` joins the string block, and the
        // non-zero offsets at `stringCells` (bytes into a record) move with it. Column types guessed before stay those of the file's rows.
        void Merge(std::span<const uint8_t> records, std::span<const uint8_t> strings, std::span<const uint32_t> stringCells);

        uint32_t RecordCount() const { return m_recordCount; }
        uint32_t FieldCount() const { return m_fieldCount; }
        uint32_t RecordSize() const { return m_recordSize; }
        uint32_t StringBlockSize() const { return m_stringSize; }
        uint32_t CellSize() const { return m_cellSize; }

        // `width` = bytes to read at cell `col` (0 = the cell size). Byte-packed records (cell size 1) hold dwords at
        // arbitrary byte offsets; a schema reads them with width 4.
        uint32_t GetUInt(uint32_t row, uint32_t col, uint32_t width = 0) const;
        int32_t  GetInt(uint32_t row, uint32_t col, uint32_t width = 0) const { return (int32_t)GetUInt(row, col, width); }
        float    GetFloat(uint32_t row, uint32_t col, uint32_t width = 0) const;
        std::string_view GetString(uint32_t row, uint32_t col, uint32_t width = 0) const;
        bool IsStringOffset(uint32_t value) const;

        const std::vector<DbcColumnType>& ColumnTypes() const;
        std::string FormatCell(uint32_t row, uint32_t col) const;
        std::string ToCsv(char separator = ';') const;

    private:
        uint32_t m_recordCount = 0;
        uint32_t m_fieldCount = 0;
        uint32_t m_recordSize = 0;
        uint32_t m_stringSize = 0;
        uint32_t m_cellSize = 4;
        std::vector<uint8_t> m_bytes;
        const uint8_t* m_records = nullptr;
        const char* m_strings = nullptr;
        size_t m_stringsCapacity = 0;
        mutable std::vector<DbcColumnType> m_columnTypes;
    };
}
