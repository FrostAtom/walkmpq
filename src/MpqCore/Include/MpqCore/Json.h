#pragma once

#include "MpqCore/DbcDatabase.h"
#include "MpqCore/DbcSchema.h"

#include <string>

#include <nlohmann/json.hpp>

namespace mpq
{
    using json = nlohmann::ordered_json;

    json SqlCellJson(const std::string& text, CellKind kind);

    json SqlRowJson(const SqlResult& result, size_t row);

    json FlatCellJson(const DbcFile& file, const FlatColumn& column, uint32_t row);

    // Game strings are not always valid UTF-8; dump() would throw on them.
    std::string DumpJson(const json& value);

    inline size_t JsonBytesWithSeparator(const json& value) { return DumpJson(value).size() + 1; }
}
