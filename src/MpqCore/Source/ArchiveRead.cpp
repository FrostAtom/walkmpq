#include "MpqCore/ArchiveRead.h"
#include "MpqCore/Strings.h"

#include <fstream>

#include <process.h>

namespace fs = std::filesystem;

namespace mpq
{
    namespace
    {
        constexpr size_t kExtractChunk = 1 << 20;

        struct FileCheck
        {
            bool FileVerification::*failed;
            std::string_view reason;
        };

        constexpr FileCheck kFileChecks[] = {
            { &FileVerification::openFailed, "cannot open" },
            { &FileVerification::readFailed, "cannot read" },
            { &FileVerification::sectorCrcFailed, "sector checksum mismatch" },
            { &FileVerification::crcFailed, "CRC32 mismatch" },
            { &FileVerification::md5Failed, "MD5 mismatch" },
            { &FileVerification::rawMd5Failed, "raw MD5 mismatch" },
        };

        struct RawPartName
        {
            RawPart part;
            std::string_view name;
        };

        constexpr RawPartName kRawParts[] = {
            { RawPart::Header, "MPQ header" },
            { RawPart::Het, "HET table" },
            { RawPart::Bet, "BET table" },
            { RawPart::HashTable, "hash table" },
            { RawPart::BlockTable, "block table" },
            { RawPart::HiBlockTable, "hi-block table" },
        };

        struct DamageKind
        {
            uint32_t ArchiveFacts::*count;
            std::string_view table;
            std::string_view what;
        };

        constexpr DamageKind kLostEntryKinds[] = {
            { &ArchiveFacts::missingNames, "(listfile)", "names not in the archive" },
            { &ArchiveFacts::orphanBlocks, "(block table)", "blocks no hash entry leads to" },
            { &ArchiveFacts::entriesPastEnd, "(block table)", "entries past the end of the file" },
        };

        constexpr DamageKind kOtherDamageKinds[] = {
            { &ArchiveFacts::tableBytesPastEnd, "(tables)", "bytes of the hash and block tables past the end of the file" },
            { &ArchiveFacts::unknownFormatWord, "(header)", "a format word that StormLib reads as a damaged format 1" },
            { &ArchiveFacts::missingBlocks, "(block map)", "blocks not downloaded" },
        };

        template <class Visit>
        void ForEachDamageOf(const ArchiveFacts& facts, Visit&& visit)
        {
            const auto visitPresent = [&](const DamageKind& kind) {
                if (facts.*kind.count != 0)
                    visit(kind, fmt::format("{}: {}", kind.what, facts.*kind.count));
            };
            std::for_each(std::begin(kLostEntryKinds), std::end(kLostEntryKinds), visitPresent);
            std::for_each(std::begin(kOtherDamageKinds), std::end(kOtherDamageKinds), visitPresent);
        }

        // CheckMapType compares what follows the last dot of the name with its extensions of maps, and the name of the default stream stands between. A file system with no streams leaves the file a map.
        fs::path PathSeenAsPlainMpq(const fs::path& path)
        {
            if (!MapKindOf(path))
                return path;
            fs::path stream = path;
            stream += L"::$DATA";
            std::error_code ec;
            return fs::exists(stream, ec) ? stream : path;
        }

        ArchiveSource SeenAsPlainMpq(const ArchiveSource& source)
        {
            ArchiveSource plain = source;
            plain.path = PathSeenAsPlainMpq(source.path);
            if (plain.path == source.path)
                return source;
            try
            {
                MpqArchive::OpenForList(plain);
                return plain;
            }
            catch (const ArchiveError&)
            {
                return source;
            }
        }

        constexpr std::string_view kWindowsForbidden = "<>:\"|?*";
        constexpr std::string_view kPlainDevices[] = { "CON", "PRN", "AUX", "NUL" };
        constexpr std::string_view kNumberedDevices[] = { "COM", "LPT" };
        // RtlIsDosDeviceName_U takes the superscript digits as well.
        constexpr std::string_view kDeviceNumbers[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "\xC2\xB9", "\xC2\xB2", "\xC2\xB3" };

        // A device name stays a device under any folder, also with an extension and spaces before it.
        bool IsDeviceSegment(std::string_view segment)
        {
            std::string_view stem = segment.substr(0, segment.find('.'));
            while (stem.ends_with(' '))
                stem.remove_suffix(1);
            const auto same = [&](std::string_view device) { return EqualsI(stem, device); };
            if (std::any_of(std::begin(kPlainDevices), std::end(kPlainDevices), same))
                return true;
            constexpr size_t kPrefix = 3;
            return std::any_of(std::begin(kNumberedDevices), std::end(kNumberedDevices), [&](std::string_view device) { return StartsWithI(stem, device); }) &&
                   std::find(std::begin(kDeviceNumbers), std::end(kDeviceNumbers), stem.substr(kPrefix)) != std::end(kDeviceNumbers);
        }

        std::optional<std::string> SegmentProblem(std::string_view segment)
        {
            if (segment.empty())
                return "it has an empty path segment";
            if (segment == "." || segment == "..")
                return fmt::format("the path segment {} leaves its place in the folder", segment);
            if (segment.back() == '.' || segment.back() == ' ')
                return fmt::format("the path segment '{}' ends with a dot or a space", segment);
            if (IsDeviceSegment(segment))
                return fmt::format("the path segment '{}' is a device name", segment);
            return std::nullopt;
        }

        void SortByName(std::vector<FileEntry>& files)
        {
            std::sort(files.begin(), files.end(), [](const FileEntry& a, const FileEntry& b) { return NameLess(a.name, b.name); });
        }

        uint32_t CountWanted(const std::vector<std::string>& names, const NamePredicate& wanted)
        {
            return (uint32_t)std::count_if(names.begin(), names.end(), wanted);
        }

        std::string CollisionKey(std::string_view name)
        {
            return StoredName(una::cases::to_casefold_utf8(name));
        }

        // Protectors of maps forge the format word and tables larger than the file, and the game reads such a map all the same.
        void AcceptProtectionOfMap(ArchiveFacts& facts)
        {
            facts.unknownFormatWord = 0;
            facts.tableBytesPastEnd = 0;
        }

        void FilterAndSort(std::vector<ArchiveRecord>& records, std::string_view filter)
        {
            std::erase_if(records, [&](const ArchiveRecord& record) { return !NameMatches(filter, record.name); });
            std::sort(records.begin(), records.end(), [](const ArchiveRecord& a, const ArchiveRecord& b) {
                if (NameLess(a.name, b.name))
                    return true;
                return !NameLess(b.name, a.name) && a.Key().locale < b.Key().locale;
            });
        }
    }

    uint32_t StreamFile(ArchiveFile& file, const ChunkSink& write)
    {
        const uint32_t size = file.Size();
        std::vector<uint8_t> buffer(std::min<size_t>(size, kExtractChunk));
        for (uint32_t left = size; left != 0;)
        {
            const std::span<uint8_t> chunk = std::span(buffer).first(std::min<size_t>(left, buffer.size()));
            file.ReadInto(chunk);
            write(chunk);
            left -= (uint32_t)chunk.size();
        }
        return size;
    }

    uint32_t StreamToDisk(ArchiveFile& file, const fs::path& target)
    {
        std::error_code ec;
        const fs::path extended = ExtendedPath(target);
        fs::create_directories(extended.parent_path(), ec);
        const fs::path temp = extended.parent_path() / fmt::format("walkmpq-{}.tmp", _getpid());
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        const auto writeFailure = [&] { return ArchiveError(Failure::WriteFailed, fmt::format("cannot write {}", PathToUtf8(target))); };
        if (!out)
            throw writeFailure();
        try
        {
            const uint32_t size = StreamFile(file, [&](std::span<const uint8_t> chunk) {
                if (!out.write((const char*)chunk.data(), (std::streamsize)chunk.size()))
                    throw writeFailure();
            });
            out.close();
            if (out.fail())
                throw writeFailure();
            fs::rename(temp, extended, ec);
            if (ec)
                throw writeFailure();
            return size;
        }
        catch (...)
        {
            out.close();
            fs::remove(temp, ec);
            throw;
        }
    }

    ArchiveSummary ReadArchiveSummary(const ArchiveSource& source)
    {
        const ArchiveSource seen = SeenAsPlainMpq(source);
        const MpqArchive archive = MpqArchive::OpenForList(seen);
        ArchiveSummary summary;
        summary.facts = archive.Facts();
        summary.facts.map = summary.facts.map || seen.path != source.path;
        if (summary.facts.map)
            AcceptProtectionOfMap(summary.facts);
        // StormLib marks every reader read-only, so the summary asks what an edit would meet: FlatStream_Open also refuses writes to a file with a trailing block bitmap, which the stream size leaves out.
        std::error_code ec;
        const bool protectedFile = (fs::status(source.path, ec).permissions() & fs::perms::owner_write) == fs::perms::none;
        const bool streamIsNotTheFile = fs::file_size(source.path, ec) != archive.StreamSize();
        summary.facts.readOnly = summary.facts.malformed || protectedFile || streamIsNotTheFile || summary.facts.filesInOtherSectors != 0 || !OpenFlagsAllowEditing(source.openFlags);
        const RecordCensus census = archive.Census();
        summary.files = census.files;
        summary.markers = census.markers;
        summary.unnamed = census.unnamed;
        summary.fileSize = archive.StreamSize();
        return summary;
    }

    json ArchiveInfoJson(const ArchiveSummary& summary)
    {
        const ArchiveFacts& facts = summary.facts;
        return json{
            { "format", facts.format },
            { "format_word", facts.formatWord },
            { "sector", facts.sectorSize },
            { "other_sector", facts.otherSectorSize },
            { "files_in_other_sector", facts.filesInOtherSectors },
            { "hash_entries", facts.hashEntries },
            { "block_entries", facts.blockEntries },
            { "max_files", facts.maxFiles },
            { "files", summary.files },
            { "markers", summary.markers },
            { "unnamed", summary.unnamed },
            { "file_size", summary.fileSize },
            { "header_offset", facts.headerOffset },
            { "user_data_offset", facts.userDataOffset },
            { "user_data_size", facts.userDataSize },
            { "raw_chunk", facts.rawChunk },
            { "het", facts.hasHet },
            { "bet", facts.hasBet },
            { "attributes", AttributeColumnsToken(facts.attributeColumns) },
            { "listfile", facts.hasListfile },
            { "signature", SignatureKindToken(facts.signature) },
            { "read_only", facts.readOnly },
            { "map", facts.map },
            { "missing_names", facts.missingNames },
            { "orphan_blocks", facts.orphanBlocks },
            { "entries_past_end", facts.entriesPastEnd },
            { "table_bytes_past_end", facts.tableBytesPastEnd },
            { "blocks", facts.blocks },
            { "missing_blocks", facts.missingBlocks },
        };
    }

    std::vector<ArchiveRecord> ListEntriesWithUnnamed(const MpqArchive& archive, std::string_view filter)
    {
        std::vector<ArchiveRecord> records = archive.Records();
        FilterAndSort(records, filter);
        return records;
    }

    std::vector<ArchiveRecord> ListEntries(const MpqArchive& archive, std::string_view filter)
    {
        std::vector<ArchiveRecord> records = archive.NamedRecords();
        FilterAndSort(records, filter);
        return records;
    }

    std::string EntryMethodToken(const MpqArchive& archive, const ArchiveRecord& record)
    {
        if (record.marker)
            return "-";
        const std::optional<FileMethod> method = archive.DetectMethod(record.Key());
        return method ? MethodToken(*method) : "?";
    }

    VerifyReport VerifyArchive(const ArchiveSource& source, const ReportProgress& progress)
    {
        const ArchiveSource seen = SeenAsPlainMpq(source);
        ArchiveSource unpatched = seen;
        unpatched.patches.clear();
        const std::vector<ArchiveRecord> records = MpqArchive::OpenForList(unpatched).Records();
        const MpqArchive verifier = MpqArchive::OpenForVerify(seen);

        const BlockMap blocks = verifier.Blocks();
        VerifyReport report;
        constexpr std::string_view kStage = "Verifying";
        uint64_t done = 0;
        progress(kStage, done, records.size());
        for (const ArchiveRecord& record : records)
        {
            if (!record.hasName)
                ++report.unnamed;
            if (record.marker && record.size != 0)
                report.errors.push_back({ record.name, record.Key().locale, "a deletion marker with a size" });
            else if (!record.marker && !verifier.IsDownloaded(record.Key(), blocks))
                ++report.notDownloaded;
            else if (!record.marker)
            {
                const FileVerification verdict = verifier.VerifyFile(record.Key());
                std::vector<std::string> reasons;
                for (const FileCheck& check : kFileChecks)
                    if (verdict.*check.failed)
                        reasons.emplace_back(check.reason);
                if (!reasons.empty())
                    report.errors.push_back({ record.name, record.Key().locale, boost::algorithm::join(reasons, ", ") });
                if (verdict.keyUnknown)
                    ++report.keysUnknown;
                if (record.size != 0 && verdict.Checked())
                    ++report.checked;
                else
                    ++report.unchecked;
            }
            progress(kStage, ++done, records.size());
        }

        ArchiveFacts facts = verifier.Facts();
        std::vector<std::string> notes;
        if (facts.map)
            notes.push_back("the sums were not checked: StormLib reads this file as a map, without (attributes)");
        if (MapKindOf(source.path) && facts.formatWord > kHighestFormatWord)
            notes.push_back(fmt::format("the format word {} is what a protector leaves in a map, which StormLib and the game read as format 1 whatever it says", facts.formatWord));
        if (MapKindOf(source.path))
            AcceptProtectionOfMap(facts);
        ForEachDamageOf(facts, [&](const DamageKind& kind, std::string text) { report.errors.push_back({ std::string(kind.table), 0, std::move(text) }); });

        // The client finds a file of an archive with no (listfile) by the hash of its name, and it goes by the (listfile) when there is one.
        if (report.unnamed != 0 && facts.hasListfile && !verifier.IsDownloaded(EntryKey{ "(listfile)" }, blocks))
            notes.push_back("(listfile) is not downloaded, which leaves the entries without names");
        else if (report.unnamed != 0 && facts.hasListfile)
            report.errors.push_back({ "(listfile)", 0, fmt::format("{} {} no name in it, and the client does not see them", report.unnamed, report.unnamed == 1 ? "entry has" : "entries have") });
        else if (report.unnamed != 0)
            notes.push_back("the archive has no (listfile): its entries have no names, and the client looks them up by hash");
        if (report.checked == 0 && report.unchecked != 0)
            notes.push_back("the archive has nothing to check its files against: they were only read");
        report.note = boost::algorithm::join(notes, "; ");

        if (facts.format == 4)
            for (const RawPartName& raw : kRawParts)
                if (!verifier.VerifyRaw(raw.part) && verifier.IsDownloaded(raw.part, blocks))
                    report.errors.push_back({ std::string(raw.name), 0, "raw MD5 mismatch" });

        report.signature = verifier.VerifySignature();
        if (report.signature == SignatureState::WeakInvalid || report.signature == SignatureState::StrongInvalid)
            report.errors.push_back({ "(signature)", 0, "the signature does not match the archive" });
        return report;
    }

    json SkippedEntriesJson(const SkippedEntries& skipped)
    {
        return json{
            { "skipped_markers", skipped.markers },
            { "skipped_unnamed", skipped.unnamed },
            { "skipped_other_locales", skipped.otherLocales },
            { "skipped_lost", skipped.lost },
        };
    }

    FileSelection SelectFiles(const GameFileSystem& view, const NamePredicate& wanted)
    {
        FileSelection selection;
        for (const FileEntry& file : view.Files())
            if (wanted(file.name))
                selection.files.push_back(file);
        selection.skipped.markers = CountWanted(view.DeletedNames(), wanted);
        selection.skipped.otherLocales = CountWanted(view.OtherLocaleNames(), wanted);
        selection.skipped.unnamed = view.UnnamedCount();
        for (const OpenedArchive& archive : view.Archives())
        {
            if (!archive.handle)
                continue;
            const ArchiveFacts facts = archive.handle->Facts();
            for (const DamageKind& kind : kLostEntryKinds)
                selection.skipped.lost += facts.*kind.count;
            for (const DamageKind& kind : kOtherDamageKinds)
                selection.skipped.lost += facts.*kind.count != 0;
        }
        return selection;
    }

    bool IsDamaged(const ArchiveFacts& facts)
    {
        return !DamageText(facts).empty();
    }

    std::string DamageText(const ArchiveFacts& facts)
    {
        std::vector<std::string> parts;
        ForEachDamageOf(facts, [&](const DamageKind&, std::string text) { parts.push_back(std::move(text)); });
        return boost::algorithm::join(parts, ", ");
    }

    FileSelection SelectFilesWithUnnamed(const GameFileSystem& view, const NamePredicate& wanted)
    {
        FileSelection selection = SelectFiles(view, wanted);
        selection.skipped.unnamed = 0;
        for (const ArchiveRecord& record : view.UnnamedRecords())
        {
            if (!wanted(record.name))
                continue;
            if (record.marker)
                ++selection.skipped.markers;
            else
                selection.files.push_back({ record.name, record.size, 0 });
        }
        SortByName(selection.files);
        return selection;
    }

    std::string ExplainNotFound(const GameFileSystem& view, const std::string& name, std::string_view localeOption)
    {
        std::string message = view.NotFoundMessage(name);
        const bool oneArchive = view.Locale().empty() && !view.Archives().empty();
        if (!oneArchive || view.FindDeletion(name) >= 0)
            return message;
        std::vector<std::string> locales;
        const std::string wanted = GameFileSystem::NormalizeName(name);
        for (const ArchiveRecord& record : view.Archives().front().handle->NamedRecords())
            if (!record.marker && record.Key().locale != 0 && GameFileSystem::NormalizeName(record.name) == wanted)
                locales.push_back(LocaleToken(record.Key().locale));
        if (!locales.empty())
            fmt::format_to(std::back_inserter(message), "; it is there in {}, choose with {}", boost::algorithm::join(locales, ", "), localeOption);
        return message;
    }

    std::optional<std::string> ExtractPathProblem(std::string_view name)
    {
        if (!una::is_valid_utf8(name))
            return "the name is not UTF-8";
        const auto forbidden = std::find_if(name.begin(), name.end(), [](char c) { return (unsigned char)c < 0x20 || kWindowsForbidden.find(c) != std::string_view::npos; });
        if (forbidden != name.end())
            return fmt::format("the name has the character {:#04x}, which Windows does not allow", (unsigned)(unsigned char)*forbidden);
        for (std::string_view rest = name;;)
        {
            const size_t slash = rest.find_first_of("\\/");
            if (std::optional<std::string> problem = SegmentProblem(rest.substr(0, slash)))
                return problem;
            if (slash == std::string_view::npos)
                return std::nullopt;
            rest.remove_prefix(slash + 1);
        }
    }

    ExtractReport ExtractFiles(const GameFileSystem& view, const FileSelection& selection, const fs::path& folder, const ReportProgress& progress)
    {
        ExtractReport report;
        report.skipped = selection.skipped;

        std::vector<const FileEntry*> ordered;
        ordered.reserve(selection.files.size());
        for (const FileEntry& file : selection.files)
            ordered.push_back(&file);
        std::sort(ordered.begin(), ordered.end(), [](const FileEntry* a, const FileEntry* b) { return NameLess(a->name, b->name); });

        constexpr std::string_view kStage = "Extracting";
        uint64_t done = 0;
        progress(kStage, done, ordered.size());
        boost::unordered_flat_map<std::string, std::string_view> written;
        for (const FileEntry* file : ordered)
        {
            try
            {
                if (std::optional<std::string> problem = ExtractPathProblem(file->name))
                    throw ArchiveError(Failure::WriteFailed, *problem);
                std::string key = CollisionKey(file->name);
                if (const auto first = written.find(key); first != written.end())
                    throw ArchiveError(Failure::WriteFailed, fmt::format("the name differs only by case from {}", first->second));
                std::optional<ArchiveFile> opened = view.OpenFrom(file->archive, file->name);
                if (!opened)
                    throw ArchiveError(Failure::DecodeFailed, fmt::format("cannot open {}", file->name));
                const fs::path target = folder / PathFromUtf8(file->name);
                try
                {
                    report.bytes += StreamToDisk(*opened, target);
                }
                catch (const ArchiveError& error)
                {
                    std::error_code ec;
                    if (error.Reason() == Failure::DecodeFailed)
                        fs::remove(ExtendedPath(target), ec);
                    throw;
                }
                ++report.written;
                written.emplace(std::move(key), file->name);
            }
            catch (const ArchiveError& error)
            {
                report.failures.push_back({ file->name, error.what() });
            }
            progress(kStage, ++done, ordered.size());
        }
        return report;
    }
}
