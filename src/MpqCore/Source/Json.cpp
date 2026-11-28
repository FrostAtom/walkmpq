#include "MpqCore/Json.h"
#include "MpqCore/Strings.h"

namespace mpq
{
    json SqlCellJson(const std::string& text, CellKind kind)
    {
        switch (kind)
        {
        case CellKind::Null:
            return nullptr;
        case CellKind::Integer:
        {
            char* end = nullptr;
            const long long v = std::strtoll(text.c_str(), &end, 10);
            return end && *end == 0 ? json(v) : json(text);
        }
        case CellKind::Float:
        {
            char* end = nullptr;
            const double v = std::strtod(text.c_str(), &end);
            return end && *end == 0 && std::isfinite(v) ? json(v) : json(text);
        }
        default:
            return text;
        }
    }

    json SqlRowJson(const SqlResult& result, size_t row)
    {
        json out = json::object();
        for (size_t c = 0; c < result.rows[row].size(); ++c)
        {
            std::string key = result.columns[c];
            if (out.contains(key))
                key += fmt::format("_{}", c);
            out[key] = SqlCellJson(result.rows[row][c], result.kinds[row][c]);
        }
        return out;
    }

    json FlatCellJson(const DbcFile& file, const FlatColumn& column, uint32_t row)
    {
        struct ToJson
        {
            json operator()(uint32_t v) const { return v; }
            json operator()(int32_t v) const { return v; }
            json operator()(float v) const { return std::isfinite(v) ? json(WidenFloat(v)) : json(FormatFloat(v)); }
            json operator()(std::string_view v) const { return std::string(v); }
        };
        return VisitFlatCell(file, column, row, ToJson{});
    }

    std::string DumpJson(const json& value)
    {
        return value.dump(-1, ' ', false, json::error_handler_t::replace);
    }
}
