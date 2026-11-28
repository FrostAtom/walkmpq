#pragma once

#include "MpqCore/ArchiveOperations.h"
#include "MpqCore/ArchiveRead.h"
#include "MpqCore/Json.h"
#include "MpqCore/MpqArchive.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace mpq
{
    std::optional<std::string> NameProblem(std::string_view name);

    struct EditTarget
    {
        std::filesystem::path path;
        ArchiveSummary summary;
        std::vector<ArchiveRecord> records;
        uint32_t entries = 0;
        std::vector<std::string> warnings;
    };

    EditTarget TargetForEdit(const std::filesystem::path& path);
    EditTarget TargetAllowingUnnamed(const std::filesystem::path& path);
    EditTarget TargetForCreate(const std::filesystem::path& path, const ArchiveLayout& layout);

    struct PlannedFile
    {
        std::filesystem::path source;
        std::string name;
        uint32_t locale = 0;
        FileMethod method;
        uint32_t size = 0;
        uint64_t time = 0;
    };

    struct PlannedAdd
    {
        std::vector<PlannedFile> files;
    };

    struct PlannedPatch
    {
        AddPatchOperation operation;
        uint32_t size = 0;
    };

    struct PlannedCopyEntry
    {
        ArchiveRecord record;
        FileMethod method;
        uint64_t time = 0;
        bool converted = false;
    };

    struct PlannedCopy
    {
        ArchiveSource source;
        std::vector<PlannedCopyEntry> entries;
        std::vector<std::string> unreadable;
        uint32_t skippedUnnamed = 0;
        uint32_t skippedPatch = 0;
        bool skipUnreadable = false;
    };

    using PlannedStep = std::variant<PlannedAdd, PlannedPatch, PlannedCopy, RemoveOperation, RenameOperation, MarkDeletedOperation, SetMethodOperation, SetLocaleOperation, SetAttributesOperation,
                                     SetMaxFilesOperation, SignOperation, CompactOperation>;

    struct CheckedOperations
    {
        std::vector<PlannedStep> steps;
        std::vector<std::string> warnings;
        uint32_t newEntries = 0;
    };

    CheckedOperations CheckOperations(const EditTarget& target, std::span<const Operation> operations);

    struct EditReport
    {
        uint32_t added = 0;
        uint32_t replaced = 0;
        uint32_t removed = 0;
        uint32_t renamed = 0;
        uint32_t recompressed = 0;
        uint32_t converted = 0;
        uint32_t skippedUnnamed = 0;
        uint32_t skippedPatch = 0;
        uint32_t skippedUnreadable = 0;
        uint32_t files = 0;
        uint32_t markers = 0;
        uint64_t bytes = 0;
        std::vector<std::string> warnings;
    };

    EditReport CreateArchive(const std::filesystem::path& path, ArchiveLayout layout, const CheckedOperations& checked, const ReportProgress& progress);
    EditReport EditArchive(const std::filesystem::path& path, const CheckedOperations& checked, const ReportProgress& progress);
    json EditReportJson(const EditReport& report);

    struct NamesReport
    {
        NamesMerge merge;
        std::vector<std::string> warnings;
    };

    NamesReport MergeNamesInArchive(const std::filesystem::path& path, const std::filesystem::path& namesFile, const ReportProgress& progress);
    json NamesReportJson(const NamesReport& report);
}
