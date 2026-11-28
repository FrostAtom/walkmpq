#pragma once

#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/Json.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include <fmt/format.h>

namespace mpq
{
    struct AddOperation
    {
        std::filesystem::path file;
        std::optional<std::string> name;
        std::optional<std::string> mask;
        std::optional<std::string> except;
        FileMethod method;
        uint32_t locale = 0;
        bool keepTime = false;
    };

    struct AddPatchOperation
    {
        std::filesystem::path file;
        std::string name;
        uint32_t locale = 0;
    };

    struct CopyOperation
    {
        ArchiveSource from;
        std::optional<std::string> mask;
        std::optional<std::string> except;
        std::optional<uint32_t> locale;
        bool keepTime = false;
        bool skipUnreadable = false;
    };

    struct CopyWithMethodOperation : CopyOperation
    {
        FileMethod method;
    };

    struct RemoveOperation
    {
        std::string mask;
        std::optional<uint32_t> locale;
    };

    struct RenameOperation
    {
        std::string oldName;
        std::string newName;
        std::optional<uint32_t> locale;
    };

    struct MarkDeletedOperation
    {
        std::string name;
        uint32_t locale = 0;
    };

    struct SetMethodOperation
    {
        std::string mask;
        FileMethod method;
        std::optional<uint32_t> locale;
    };

    struct SetLocaleOperation
    {
        std::string name;
        uint32_t from = 0;
        uint32_t to = 0;
    };

    struct SetAttributesOperation
    {
        uint32_t columns = 0;
    };

    struct SetMaxFilesOperation
    {
        uint32_t count = 0;
    };

    struct SignOperation
    {
    };

    struct CompactOperation
    {
    };

    using Operation = std::variant<AddOperation, AddPatchOperation, CopyOperation, CopyWithMethodOperation, RemoveOperation, RenameOperation, MarkDeletedOperation, SetMethodOperation, SetLocaleOperation,
                                   SetAttributesOperation, SetMaxFilesOperation, SignOperation, CompactOperation>;

    Operation ParseOperation(const json& value);
    std::vector<Operation> ParseOperations(const json& list);
    std::vector<Operation> ReadOperationsFile(const std::filesystem::path& file);
    void ResolvePaths(std::span<Operation> operations, const std::filesystem::path& base);
    void RequireAbsolutePaths(std::span<const Operation> operations);

    template <class Action>
    void ForOperation(size_t index, Action&& action)
    {
        try
        {
            action();
        }
        catch (const ArchiveError& error)
        {
            const bool sourceUnreadable = error.Reason() == Failure::DecodeFailed;
            throw ArchiveError(sourceUnreadable ? Failure::WriteFailed : error.Reason(), fmt::format("operation {}: {}", index + 1, error.what()));
        }
    }
}
