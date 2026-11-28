#pragma once

#include "MpqCore/GameFileSystem.h"
#include "MpqCore/Json.h"
#include "MpqCore/MpqArchive.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mpq
{
    using ReportProgress = std::function<void(std::string_view stage, uint64_t done, uint64_t total)>;
    using NamePredicate = std::function<bool(std::string_view name)>;

    struct ArchiveSummary
    {
        ArchiveFacts facts;
        uint32_t files = 0;
        uint32_t markers = 0;
        uint32_t unnamed = 0;
        uint64_t fileSize = 0;
    };

    ArchiveSummary ReadArchiveSummary(const ArchiveSource& source);
    bool IsDamaged(const ArchiveFacts& facts);
    std::string DamageText(const ArchiveFacts& facts);
    json ArchiveInfoJson(const ArchiveSummary& summary);

    std::vector<ArchiveRecord> ListEntries(const MpqArchive& archive, std::string_view filter);
    std::vector<ArchiveRecord> ListEntriesWithUnnamed(const MpqArchive& archive, std::string_view filter);
    std::string EntryMethodToken(const MpqArchive& archive, const ArchiveRecord& record);

    struct VerifyFailure
    {
        std::string name;
        uint32_t locale = 0;
        std::string reason;
    };

    struct VerifyReport
    {
        uint32_t checked = 0;
        uint32_t unchecked = 0;
        uint32_t unnamed = 0;
        uint32_t notDownloaded = 0;
        uint32_t keysUnknown = 0;
        std::vector<VerifyFailure> errors;
        SignatureState signature = SignatureState::None;
        std::string note;
    };

    VerifyReport VerifyArchive(const ArchiveSource& source, const ReportProgress& progress);

    struct SkippedEntries
    {
        uint32_t markers = 0;
        uint32_t unnamed = 0;
        uint32_t otherLocales = 0;
        uint32_t lost = 0;
    };

    json SkippedEntriesJson(const SkippedEntries& skipped);

    struct FileSelection
    {
        std::vector<FileEntry> files;
        SkippedEntries skipped;
    };

    FileSelection SelectFiles(const GameFileSystem& view, const NamePredicate& wanted);
    FileSelection SelectFilesWithUnnamed(const GameFileSystem& view, const NamePredicate& wanted);

    struct ExtractFailure
    {
        std::string name;
        std::string reason;
    };

    struct ExtractReport
    {
        uint32_t written = 0;
        uint64_t bytes = 0;
        std::vector<ExtractFailure> failures;
        SkippedEntries skipped;
    };

    std::string ExplainNotFound(const GameFileSystem& view, const std::string& name, std::string_view localeOption);

    using ChunkSink = std::function<void(std::span<const uint8_t> chunk)>;

    std::optional<std::string> ExtractPathProblem(std::string_view name);
    uint32_t StreamFile(ArchiveFile& file, const ChunkSink& write);
    uint32_t StreamToDisk(ArchiveFile& file, const std::filesystem::path& target);
    ExtractReport ExtractFiles(const GameFileSystem& view, const FileSelection& selection, const std::filesystem::path& folder, const ReportProgress& progress);
}
