#include "MpqCore/ArchiveOperations.h"
#include "MpqCore/Strings.h"

#include <algorithm>
#include <type_traits>

namespace fs = std::filesystem;

namespace mpq
{
    namespace
    {
        class OperationFields
        {
        public:
            explicit OperationFields(const json& value) : m_value(value) {}

            std::string Text(const std::string& field) { return TextOf(field, Required(field)); }

            std::optional<std::string> OptionalText(const std::string& field)
            {
                const json* value = Take(field);
                return value ? std::optional(TextOf(field, *value)) : std::nullopt;
            }

            std::string Name(const std::string& field) { return StoredName(Text(field)); }

            std::optional<std::string> OptionalName(const std::string& field)
            {
                std::optional<std::string> name = OptionalText(field);
                return name ? std::optional(StoredName(*name)) : std::nullopt;
            }

            fs::path Path(const std::string& field)
            {
                const std::string text = Text(field);
                if (text.empty())
                    throw ArchiveError(Failure::BadUsage, fmt::format("field {} must not be empty", field));
                return PathFromUtf8(text);
            }

            FileMethod Method(const std::string& field) { return ParseMethod(Text(field)); }

            uint32_t Locale(const std::string& field) { return ParseLocale(Text(field)); }

            uint32_t LocaleOrNeutral(const std::string& field) { return OptionalLocale(field).value_or(0); }

            std::optional<uint32_t> OptionalLocale(const std::string& field)
            {
                const std::optional<std::string> token = OptionalText(field);
                return token ? std::optional(ParseLocale(*token)) : std::nullopt;
            }

            bool FlagOrOff(const std::string& field)
            {
                const json* value = Take(field);
                if (value && !value->is_boolean())
                    throw ArchiveError(Failure::BadUsage, fmt::format("field {} must be true or false", field));
                return value && value->get<bool>();
            }

            uint32_t Count(const std::string& field)
            {
                const json& value = Required(field);
                if (!value.is_number_integer() || value.get<int64_t>() < 0 || value.get<int64_t>() > UINT32_MAX)
                    throw ArchiveError(Failure::BadUsage, fmt::format("field {} must be a number from 0 to {}", field, UINT32_MAX));
                return (uint32_t)value.get<int64_t>();
            }

            std::vector<std::string> TextList(const std::string& field)
            {
                std::vector<std::string> list;
                const json* value = Take(field);
                if (!value)
                    return list;
                if (!value->is_array())
                    throw ArchiveError(Failure::BadUsage, fmt::format("field {} must be an array of strings", field));
                for (const json& item : *value)
                    list.push_back(TextOf(field, item));
                return list;
            }

            void RequireNothingElse(std::string_view op) const
            {
                for (auto field = m_value.begin(); field != m_value.end(); ++field)
                    if (std::find(m_taken.begin(), m_taken.end(), field.key()) == m_taken.end())
                        throw ArchiveError(Failure::BadUsage, fmt::format("operation {} has no field {}", op, field.key()));
            }

        private:
            static std::string TextOf(std::string_view field, const json& value)
            {
                if (!value.is_string())
                    throw ArchiveError(Failure::BadUsage, fmt::format("field {} must be a string", field));
                return value.get<std::string>();
            }

            const json* Take(const std::string& field)
            {
                m_taken.push_back(field);
                const auto found = m_value.find(field);
                return found == m_value.end() ? nullptr : &*found;
            }

            const json& Required(const std::string& field)
            {
                const json* value = Take(field);
                if (!value)
                    throw ArchiveError(Failure::BadUsage, fmt::format("field {} is required", field));
                return *value;
            }

            const json& m_value;
            std::vector<std::string> m_taken;
        };

        Operation ParseAdd(OperationFields& fields)
        {
            AddOperation op;
            op.file = fields.Path("file");
            op.name = fields.OptionalName("name");
            op.mask = fields.OptionalText("mask");
            op.except = fields.OptionalText("except");
            const std::optional<std::string> method = fields.OptionalText("method");
            op.method = ParseMethod(method.value_or("zlib"));
            op.locale = fields.LocaleOrNeutral("locale");
            op.keepTime = fields.FlagOrOff("keep_time");
            return op;
        }

        Operation ParseAddPatch(OperationFields& fields)
        {
            AddPatchOperation op;
            op.file = fields.Path("file");
            op.name = fields.Name("name");
            op.locale = fields.LocaleOrNeutral("locale");
            return op;
        }

        Operation ParseCopy(OperationFields& fields)
        {
            CopyOperation op;
            op.from.path = fields.Path("from");
            for (const std::string& names : fields.TextList("names_files"))
                op.from.namesFiles.push_back(PathFromUtf8(names));
            for (const std::string& patch : fields.TextList("patches"))
                op.from.patches.push_back(PathFromUtf8(patch));
            op.from.openFlags = ParseOpenFlags(fields.TextList("open_flags"));
            op.mask = fields.OptionalText("mask");
            op.except = fields.OptionalText("except");
            op.locale = fields.OptionalLocale("locale");
            op.keepTime = fields.FlagOrOff("keep_time");
            op.skipUnreadable = fields.FlagOrOff("skip_unreadable");
            const std::optional<std::string> method = fields.OptionalText("method");
            if (!method)
                return op;
            return CopyWithMethodOperation{ std::move(op), ParseMethod(*method) };
        }

        Operation ParseRemove(OperationFields& fields)
        {
            RemoveOperation op;
            op.mask = fields.Text("mask");
            op.locale = fields.OptionalLocale("locale");
            return op;
        }

        Operation ParseRename(OperationFields& fields)
        {
            RenameOperation op;
            op.oldName = fields.Name("old");
            op.newName = fields.Name("new");
            op.locale = fields.OptionalLocale("locale");
            return op;
        }

        Operation ParseMarkDeleted(OperationFields& fields)
        {
            MarkDeletedOperation op;
            op.name = fields.Name("name");
            op.locale = fields.LocaleOrNeutral("locale");
            return op;
        }

        Operation ParseSetMethod(OperationFields& fields)
        {
            SetMethodOperation op;
            op.mask = fields.Text("mask");
            op.method = fields.Method("method");
            op.locale = fields.OptionalLocale("locale");
            return op;
        }

        Operation ParseSetLocale(OperationFields& fields)
        {
            SetLocaleOperation op;
            op.name = fields.Name("name");
            op.from = fields.Locale("from");
            op.to = fields.Locale("to");
            return op;
        }

        Operation ParseSetAttributes(OperationFields& fields)
        {
            return SetAttributesOperation{ ParseAttributeColumns(fields.Text("columns")) };
        }

        Operation ParseSetMaxFiles(OperationFields& fields)
        {
            return SetMaxFilesOperation{ fields.Count("count") };
        }

        Operation ParseSign(OperationFields&)
        {
            return SignOperation{};
        }

        Operation ParseCompact(OperationFields&)
        {
            return CompactOperation{};
        }

        struct OperationParser
        {
            std::string_view op;
            Operation (*parse)(OperationFields&);
        };

        constexpr OperationParser kOperationParsers[] = {
            { "add", ParseAdd },
            { "add-patch", ParseAddPatch },
            { "copy", ParseCopy },
            { "remove", ParseRemove },
            { "rename", ParseRename },
            { "mark-deleted", ParseMarkDeleted },
            { "set-method", ParseSetMethod },
            { "set-locale", ParseSetLocale },
            { "set-attributes", ParseSetAttributes },
            { "set-max-files", ParseSetMaxFiles },
            { "sign", ParseSign },
            { "compact", ParseCompact },
        };

        template <class Op, class Visit>
        void ForEachPath(Op& operation, Visit&& visit)
        {
            std::visit(
                [&](auto& specific) {
                    using Specific = std::remove_cvref_t<decltype(specific)>;
                    if constexpr (std::is_same_v<Specific, AddOperation> || std::is_same_v<Specific, AddPatchOperation>)
                        visit(specific.file);
                    else if constexpr (std::is_base_of_v<CopyOperation, Specific>)
                    {
                        visit(specific.from.path);
                        for (auto& names : specific.from.namesFiles)
                            visit(names);
                        for (auto& patch : specific.from.patches)
                            visit(patch);
                    }
                },
                operation);
        }
    }

    Operation ParseOperation(const json& value)
    {
        if (!value.is_object())
            throw ArchiveError(Failure::BadUsage, "an operation must be a JSON object");
        OperationFields fields(value);
        const std::string op = fields.Text("op");
        const auto parser = std::find_if(std::begin(kOperationParsers), std::end(kOperationParsers), [&](const OperationParser& p) { return p.op == op; });
        if (parser == std::end(kOperationParsers))
            throw ArchiveError(Failure::BadUsage, fmt::format("unknown operation: {}", op));
        Operation parsed = parser->parse(fields);
        fields.RequireNothingElse(op);
        return parsed;
    }

    std::vector<Operation> ParseOperations(const json& list)
    {
        if (!list.is_array())
            throw ArchiveError(Failure::BadUsage, "the operations must be a JSON array");
        std::vector<Operation> operations;
        operations.reserve(list.size());
        for (size_t i = 0; i < list.size(); ++i)
            ForOperation(i, [&] { operations.push_back(ParseOperation(list[i])); });
        return operations;
    }

    std::vector<Operation> ReadOperationsFile(const fs::path& file)
    {
        const std::optional<std::vector<uint8_t>> bytes = ReadDiskFile(file);
        if (!bytes)
            throw ArchiveError(Failure::NotFound, fmt::format("no operations file: {}", PathToUtf8(file)));
        json list;
        try
        {
            list = json::parse(*bytes);
        }
        catch (const json::exception& error)
        {
            throw ArchiveError(Failure::BadUsage, fmt::format("{}: {}", PathToUtf8(file), error.what()));
        }
        std::vector<Operation> operations = ParseOperations(list);
        std::error_code ec;
        ResolvePaths(operations, fs::absolute(file, ec).parent_path());
        return operations;
    }

    void ResolvePaths(std::span<Operation> operations, const fs::path& base)
    {
        for (Operation& operation : operations)
            ForEachPath(operation, [&](fs::path& path) { path = base / path; });
    }

    void RequireAbsolutePaths(std::span<const Operation> operations)
    {
        for (size_t i = 0; i < operations.size(); ++i)
            ForEachPath(operations[i], [&](const fs::path& path) {
                if (!path.is_absolute())
                    throw ArchiveError(Failure::BadUsage, fmt::format("operation {}: the path must be absolute: {}", i + 1, PathToUtf8(path)));
            });
    }
}
