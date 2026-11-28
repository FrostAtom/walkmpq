// Builders for the schema tables: Cols(names, types) gives types in order, the names past them are Int;
// Array(stem, n) gives stem[0] .. stem[n-1]; Join concatenates. CT::Byte is one byte of a byte-packed record.
namespace mpq
{
    using CT = ColType;

    namespace
    {
        std::vector<SchemaColumn> Cols(std::initializer_list<const char*> names, std::initializer_list<ColType> types = {})
        {
            std::vector<SchemaColumn> out;
            auto t = types.begin();
            for (const char* n : names)
                out.push_back({ n, t != types.end() ? *t++ : ColType::Int });
            return out;
        }

        std::vector<SchemaColumn> Array(const char* stem, int count, ColType type = ColType::Int)
        {
            std::vector<SchemaColumn> out;
            for (int i = 0; i < count; ++i)
                out.push_back({ std::string(stem) + "[" + std::to_string(i) + "]", type });
            return out;
        }

        std::vector<SchemaColumn> Join(std::initializer_list<std::vector<SchemaColumn>> parts)
        {
            std::vector<SchemaColumn> out;
            for (const auto& p : parts)
                out.insert(out.end(), p.begin(), p.end());
            return out;
        }
    }
}
