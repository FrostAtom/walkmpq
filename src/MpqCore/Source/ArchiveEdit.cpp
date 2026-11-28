#include "MpqCore/ArchiveEdit.h"
#include "MpqCore/GameFileSystem.h"
#include "MpqCore/Strings.h"

#include <array>
#include <fstream>
#include <memory>
#include <tuple>

#include <boost/unordered/unordered_flat_map.hpp>
#include <boost/unordered/unordered_flat_set.hpp>

namespace fs = std::filesystem;

namespace mpq
{
    namespace
    {
        constexpr size_t kMaxNameBytes = 259;
        constexpr std::string_view kNameForbiddenBeyondWindows = ";\x7F";

        constexpr std::wstring_view kTempSuffix = L".tmp";
        constexpr std::wstring_view kCompactTempSuffix = L".tmp.tmp";
        constexpr std::wstring_view kLockSuffix = L".lock";

        constexpr std::string_view kPatchMethod = "zlib";

        std::string WindowsFailure(std::string_view what, const fs::path& path, DWORD error)
        {
            return fmt::format("{} {}: {}", what, PathToUtf8(path), ErrorText(error));
        }

        fs::path WithSuffix(const fs::path& path, std::wstring_view suffix)
        {
            return fs::path(path.native() + std::wstring(suffix));
        }

        std::string EntryCount(uint32_t count)
        {
            return count == 1 ? "1 entry" : fmt::format("{} entries", count);
        }

        // SFileOpenFileEx takes File########.xxx for a block number, whatever the extension says, and a save writes the block table anew: only the whole name can tell that the number still means that entry.
        bool IsAliasOf(std::string_view alias, std::string_view recordName)
        {
            return IsAliasName(alias) && EqualsI(alias, recordName);
        }

        constexpr std::string_view kLookAtAliasesAgain = "look at entries --unnamed again";

        std::string AliasHint(std::string_view name)
        {
            return IsAliasName(name) ? fmt::format("; if that is the alias of an entry without a name, {}", kLookAtAliasesAgain) : std::string();
        }

        ArchiveError NothingFound(std::string_view what, std::string_view name)
        {
            return ArchiveError(Failure::NotFound, fmt::format("{}: {}{}", what, name, AliasHint(name)));
        }

        bool IsExactName(std::string_view mask)
        {
            return !mask.empty() && mask.find_first_of("*?;") == std::string_view::npos && !mask.ends_with('\\') && !mask.ends_with('/') && !IsAliasName(mask);
        }

        // Saving cuts the file at the end of its tables, and the private key of a strong signature is Blizzard's.
        void WarnAboutLostTail(const ArchiveFacts& before, const ArchiveFacts& after, std::vector<std::string>& warnings)
        {
            if (after.trailingBytes < before.trailingBytes)
                warnings.push_back(fmt::format("saving dropped {} bytes that followed the end of the archive", before.trailingBytes - after.trailingBytes));
            if (before.signature == SignatureKind::Strong && after.signature != SignatureKind::Strong)
                warnings.push_back("saving dropped the strong signature, and it cannot be made again");
        }

        std::string CannotReadEntry(std::string_view name, const fs::path& archive)
        {
            return fmt::format("cannot read {} in {}", name, PathToUtf8(archive));
        }

        // SFileCreateFile takes over the entry of that name and SFileFinishFile with missing data drops it, so the whole file is read first.
        std::optional<std::string> ReadProblem(const MpqArchive& source, const fs::path& sourcePath, const EntryKey& key)
        {
            std::optional<ArchiveFile> file = source.OpenVariant(key);
            if (!file)
                return CannotReadEntry(key.name, sourcePath);
            try
            {
                StreamFile(*file, [](std::span<const uint8_t>) {});
                return std::nullopt;
            }
            catch (const ArchiveError& error)
            {
                return error.what();
            }
        }

        [[noreturn]] void RefuseFolder(const fs::path& path)
        {
            throw ArchiveError(Failure::BadUsage, fmt::format("a folder is not an archive: {}", PathToUtf8(path)));
        }

        void RequireArchiveFile(const fs::path& path)
        {
            std::error_code ec;
            const fs::file_status status = fs::status(path, ec);
            if (status.type() == fs::file_type::not_found)
                throw ArchiveError(Failure::NotFound, fmt::format("no archive: {}", PathToUtf8(path)));
            if (fs::is_directory(status))
                RefuseFolder(path);
        }

        // A program that holds the file for writing refuses StormLib's read-only open as well, which would look like a file that is not an archive.
        void RequireStormCanOpen(const fs::path& path)
        {
            HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE)
            {
                CloseHandle(file);
                return;
            }
            const DWORD error = GetLastError();
            if (error == ERROR_SHARING_VIOLATION)
                throw ArchiveError(Failure::WriteFailed, WindowsFailure("the archive is in use", path, error));
        }

        std::string DamageOf(const ArchiveFacts& facts, const fs::path& path)
        {
            return fmt::format("{} is damaged ({})", PathToUtf8(path), DamageText(facts));
        }

        std::string SavingDropsDamage(const ArchiveFacts& facts, const fs::path& path)
        {
            return fmt::format("{}: saving it drops these for good", DamageOf(facts, path));
        }

        void RequireUndamaged(const ArchiveFacts& facts, const fs::path& path)
        {
            if (IsDamaged(facts))
                throw ArchiveError(Failure::WriteFailed, SavingDropsDamage(facts, path));
        }

        EditTarget ReadTarget(const fs::path& path)
        {
            RequireArchiveFile(path);
            RequireStormCanOpen(path);
            EditTarget target;
            target.path = path;
            target.summary = ReadArchiveSummary({ path });
            RefuseFilesInOtherSectors(target.summary.facts, path);
            RefuseBlockMap(target.summary.facts, path);
            target.records = MpqArchive::OpenForList({ path }).Records();
            target.entries = (uint32_t)target.records.size();
            return target;
        }

        struct FoundFile
        {
            fs::path path;
            std::string name;
        };

        std::vector<FoundFile> WalkFolder(const fs::path& root, std::span<const fs::path> skipped)
        {
            std::vector<FoundFile> found;
            std::vector<std::pair<fs::path, std::string>> pending{ { root, std::string() } };
            while (!pending.empty())
            {
                const auto [folder, prefix] = std::move(pending.back());
                pending.pop_back();
                std::error_code ec;
                fs::directory_iterator entry(folder, ec);
                for (; !ec && entry != fs::directory_iterator(); entry.increment(ec))
                {
                    std::error_code statusError;
                    const fs::file_type type = entry->symlink_status(statusError).type();
                    std::string name = prefix + PathToUtf8(entry->path().filename());
                    if (type == fs::file_type::directory)
                        pending.emplace_back(entry->path(), std::move(name) + '\\');
                    else if (type == fs::file_type::regular && std::find(skipped.begin(), skipped.end(), entry->path()) == skipped.end())
                        found.push_back({ entry->path(), std::move(name) });
                }
                if (ec)
                    throw ArchiveError(Failure::WriteFailed, fmt::format("cannot read folder {}: {}", PathToUtf8(folder), ec.message()));
            }
            return found;
        }

        bool IsSelected(const std::optional<std::string>& mask, const std::optional<std::string>& except, std::string_view name)
        {
            return (!mask || MaskMatches(*mask, name)) && (!except || !MaskMatches(*except, name));
        }

        std::string EntryIdentity(const EntryKey& key)
        {
            std::string identity = GameFileSystem::NormalizeName(std::string(key.name));
            identity += '\0';
            identity += fmt::to_string(key.locale);
            return identity;
        }

        std::string ExactFileName(const AddOperation& op)
        {
            const std::string leaf = PathToUtf8(op.file.filename());
            if (!op.name)
                return leaf;
            return op.name->ends_with('\\') ? *op.name + leaf : *op.name;
        }

        std::string FolderPrefix(const AddOperation& op)
        {
            const std::string name = op.name.value_or("");
            return name.empty() || name.ends_with('\\') ? name : name + '\\';
        }

        uint64_t DiskTime(const fs::path& path)
        {
            std::error_code ec;
            const fs::file_time_type time = fs::last_write_time(ExtendedPath(path), ec);
            if (ec)
                throw ArchiveError(Failure::WriteFailed, fmt::format("cannot read the date of {}: {}", PathToUtf8(path), ec.message()));
            // file_clock of the Microsoft STL counts FILETIME ticks.
            return (uint64_t)time.time_since_epoch().count();
        }

        uint64_t DiskSize(const fs::path& path)
        {
            std::error_code ec;
            const uint64_t size = fs::file_size(ExtendedPath(path), ec);
            if (ec)
                throw ArchiveError(Failure::WriteFailed, fmt::format("cannot read the size of {}: {}", PathToUtf8(path), ec.message()));
            return size;
        }

        void RequireNoProblems(const std::vector<std::string>& problems)
        {
            if (!problems.empty())
                throw ArchiveError(Failure::BadUsage, boost::algorithm::join(problems, "; "));
        }

        struct MethodChoice
        {
            FileMethod wanted;
            FileMethod stored;
        };

        class OperationChecker
        {
        public:
            OperationChecker(const EditTarget& target, CheckedOperations& checked)
                : m_target(target), m_checked(checked), m_format(target.summary.facts.format), m_columns(target.summary.facts.attributeColumns), m_map(MapKindOf(target.path))
            {
                for (const ArchiveRecord& record : target.records)
                    m_known.insert(EntryIdentity(record.Key()));
                const std::array<std::wstring_view, 4> suffixes = { L"", kTempSuffix, kCompactTempSuffix, kLockSuffix };
                std::transform(suffixes.begin(), suffixes.end(), m_workFiles.begin(), [&](std::wstring_view suffix) { return Canonical(WithSuffix(target.path, suffix)); });
            }

            PlannedStep operator()(const AddOperation& op)
            {
                RequireMethod(op.method);
                RequireLocaleOnFormat(op.locale, m_format);
                PlannedAdd plan;
                for (FoundFile& found : FindFiles(op))
                {
                    if (!IsSelected(op.mask, op.except, found.name))
                        continue;
                    const std::optional<std::string> nameProblem = NameProblem(found.name);
                    const uint64_t size = DiskSize(found.path);
                    const std::optional<std::string> sizeProblem = SizeProblem(size, op.method, m_format);
                    if (nameProblem || sizeProblem)
                    {
                        AddProblem(found.name, nameProblem ? *nameProblem : *sizeProblem);
                        continue;
                    }
                    NoteEntry({ found.name, op.locale });
                    plan.files.push_back({ found.path, std::move(found.name), op.locale, op.method, (uint32_t)size, op.keepTime ? DiskTime(found.path) : 0 });
                }
                RequireNoProblems(m_problems);
                std::sort(plan.files.begin(), plan.files.end(), [](const PlannedFile& a, const PlannedFile& b) { return a.name < b.name; });
                if (!plan.files.empty())
                {
                    WarnAboutMethod(op.method);
                    WarnAboutLocale(op.locale);
                    WarnAboutKeepTime(op.keepTime);
                }
                return plan;
            }

            PlannedStep operator()(const AddPatchOperation& op)
            {
                RequireLocaleOnFormat(op.locale, m_format);
                RequireNewName(op.name);
                std::error_code ec;
                const fs::file_status status = fs::status(ExtendedPath(op.file), ec);
                if (status.type() == fs::file_type::not_found)
                    throw ArchiveError(Failure::NotFound, fmt::format("no file: {}", PathToUtf8(op.file)));
                if (!fs::is_regular_file(status))
                    throw ArchiveError(Failure::BadUsage, fmt::format("not a file: {}", PathToUtf8(op.file)));
                const uint64_t size = DiskSize(op.file);
                const std::optional<std::string> sizeProblem = SizeProblem(size, ParseMethod(kPatchMethod), m_format);
                if (sizeProblem)
                    throw ArchiveError(Failure::BadUsage, NamedProblem(op.name, *sizeProblem));
                NoteEntry({ op.name, op.locale });
                WarnAboutLocale(op.locale);
                return PlannedPatch{ op, (uint32_t)size };
            }

            PlannedStep operator()(const CopyOperation& op)
            {
                return PlanCopy(op, [&](const MpqArchive& source, const ArchiveRecord& record) {
                    const std::optional<FileMethod> detected = source.DetectMethod(record.Key());
                    if (!detected)
                        throw ArchiveError(Failure::WriteFailed, ReadProblem(source, op.from.path, record.Key()).value_or(CannotReadEntry(record.name, op.from.path)));
                    const FileMethod wanted = DidNotCompress(*detected) ? WithZlib(*detected) : *detected;
                    const bool keeps = !IsLossy(wanted) && FormatSupports(wanted, m_format);
                    return MethodChoice{ wanted, keeps ? wanted : WithZlib(wanted) };
                });
            }

            PlannedStep operator()(const CopyWithMethodOperation& op)
            {
                RequireMethod(op.method);
                return PlanCopy(op, [&](const MpqArchive&, const ArchiveRecord&) { return MethodChoice{ op.method, op.method }; });
            }

            PlannedStep operator()(const RemoveOperation& op) { return op; }

            PlannedStep operator()(const RenameOperation& op)
            {
                const bool oldIsFolder = op.oldName.ends_with('\\');
                const bool newIsFolder = op.newName.ends_with('\\');
                if (oldIsFolder != newIsFolder)
                    throw ArchiveError(Failure::BadUsage, fmt::format("a folder is renamed with \\ at the end of both names: {} to {}", op.oldName, op.newName));
                if (oldIsFolder && StartsWithI(op.newName, op.oldName))
                    throw ArchiveError(Failure::BadUsage, fmt::format("a folder cannot move into itself: {} to {}", op.oldName, op.newName));
                RequireNewName(std::string_view(op.newName).substr(0, op.newName.size() - (newIsFolder ? 1 : 0)));
                return op;
            }

            PlannedStep operator()(const MarkDeletedOperation& op)
            {
                RequireLocaleOnFormat(op.locale, m_format);
                RequireNewName(op.name);
                if (m_map && !m_map->keepsMarkers)
                    throw ArchiveError(Failure::BadUsage, fmt::format("{} cannot hold deletion markers", PathToUtf8(m_target.path)));
                NoteEntry({ op.name, op.locale });
                WarnAboutLocale(op.locale);
                return op;
            }

            PlannedStep operator()(const SetMethodOperation& op)
            {
                RequireMethod(op.method);
                WarnAboutMethod(op.method);
                return op;
            }

            PlannedStep operator()(const SetLocaleOperation& op)
            {
                RequireLocaleOnFormat(op.to, m_format);
                WarnAboutLocale(op.to);
                return op;
            }

            PlannedStep operator()(const SetAttributesOperation& op)
            {
                m_columns = op.columns;
                return op;
            }

            PlannedStep operator()(const SetMaxFilesOperation& op)
            {
                if (op.count > kMaxEntries)
                    throw ArchiveError(Failure::BadUsage, MaxFilesOutOfRange((uint64_t)m_target.entries + m_checked.newEntries, op.count));
                return op;
            }

            PlannedStep operator()(const SignOperation& op) { return op; }

            PlannedStep operator()(const CompactOperation& op)
            {
                RequireUndamaged(m_target.summary.facts, m_target.path);
                return op;
            }

            void RequireRoom() const
            {
                const uint64_t entries = (uint64_t)m_target.entries + m_checked.newEntries;
                if (entries > kMaxEntries)
                    throw ArchiveError(Failure::BadUsage, TooManyEntries(entries));
            }

        private:
            static fs::path Canonical(const fs::path& path)
            {
                std::error_code ec;
                const fs::path extended = ExtendedPath(path);
                const fs::path canonical = fs::weakly_canonical(extended, ec);
                return ExtendedPath(ec ? extended.lexically_normal() : canonical);
            }

            void RequireMethod(const FileMethod& method) const
            {
                RequireMethodOnFormat(method, m_format);
                if (m_map && IsSingleUnit(method))
                    throw ArchiveError(Failure::BadUsage, fmt::format("{} cannot hold method {}", PathToUtf8(m_target.path), MethodToken(method)));
            }

            static void RequireNewName(std::string_view name)
            {
                if (const std::optional<std::string> problem = NameProblem(name))
                    throw ArchiveError(Failure::BadUsage, NamedProblem(name, *problem));
            }

            void AddProblem(std::string_view name, std::string_view problem)
            {
                m_problems.push_back(NamedProblem(name, problem));
            }

            void Warn(std::string text)
            {
                std::vector<std::string>& warnings = m_checked.warnings;
                if (std::find(warnings.begin(), warnings.end(), text) == warnings.end())
                    warnings.push_back(std::move(text));
            }

            void WarnAboutMethod(const FileMethod& method)
            {
                if (!ClientReads(method))
                    Warn(fmt::format("the client does not read method {}", MethodToken(method)));
            }

            void WarnAboutLocale(uint32_t locale)
            {
                if (locale != 0)
                    Warn(fmt::format("the client does not see entries of locale {}", LocaleToken(locale)));
            }

            void WarnAboutKeepTime(bool keepTime)
            {
                if (keepTime && !HasTimeColumn(m_columns))
                    Warn("(attributes) has no filetime column, so the date of a file is not kept");
            }

            void NoteEntry(const EntryKey& key)
            {
                if (m_known.insert(EntryIdentity(key)).second)
                    ++m_checked.newEntries;
            }

            std::vector<FoundFile> FindFiles(const AddOperation& op) const
            {
                std::error_code ec;
                const fs::file_status status = fs::status(ExtendedPath(op.file), ec);
                if (status.type() == fs::file_type::not_found)
                    throw ArchiveError(Failure::NotFound, fmt::format("no file or folder: {}", PathToUtf8(op.file)));
                if (fs::is_regular_file(status))
                {
                    if (op.mask || op.except)
                        throw ArchiveError(Failure::BadUsage, "mask and except apply to a folder, not to one file");
                    return { { op.file, ExactFileName(op) } };
                }
                if (!fs::is_directory(status))
                    throw ArchiveError(Failure::BadUsage, fmt::format("not a file or folder: {}", PathToUtf8(op.file)));
                std::vector<FoundFile> found = WalkFolder(Canonical(op.file), m_workFiles);
                if (found.empty())
                    throw ArchiveError(Failure::NotFound, fmt::format("no files in {}", PathToUtf8(op.file)));
                const std::string prefix = FolderPrefix(op);
                for (FoundFile& file : found)
                    file.name.insert(0, prefix);
                return found;
            }

            void RequireCopySource(const fs::path& path) const
            {
                if (std::find(m_workFiles.begin(), m_workFiles.end(), Canonical(path)) != m_workFiles.end())
                    throw ArchiveError(Failure::BadUsage, fmt::format("an archive cannot be copied into itself: {}", PathToUtf8(path)));
            }

            template <class Choose>
            PlannedCopy PlanCopy(const CopyOperation& op, Choose&& choose)
            {
                RequireCopySource(op.from.path);
                const MpqArchive source = MpqArchive::OpenForList(op.from);
                if (const ArchiveFacts facts = source.Facts(); IsDamaged(facts))
                    Warn(fmt::format("{}: what it lost stays out of the copy", DamageOf(facts, op.from.path)));
                std::vector<ArchiveRecord> records = source.Records();
                std::sort(records.begin(), records.end(), [](const ArchiveRecord& a, const ArchiveRecord& b) {
                    return std::tie(a.name, a.locale, a.platform) < std::tie(b.name, b.locale, b.platform);
                });

                PlannedCopy plan;
                plan.source = op.from;
                plan.skipUnreadable = op.skipUnreadable;
                bool anyNamed = false;
                for (ArchiveRecord& record : records)
                {
                    if (!record.hasName)
                    {
                        ++plan.skippedUnnamed;
                        continue;
                    }
                    if (IsServiceName(record.name))
                        continue;
                    anyNamed = true;
                    const EntryKey key = record.Key();
                    if ((op.locale && key.locale != *op.locale) || !IsSelected(op.mask, op.except, record.name))
                        continue;
                    // Through SFileOpenPatchArchive a patch file reads as the file it patches.
                    record.patch = record.patch && op.from.patches.empty();
                    const std::string finalName = StoredName(record.name);
                    if (const std::optional<std::string> problem = NameProblem(finalName))
                    {
                        AddProblem(record.name, *problem);
                        continue;
                    }
                    if (const std::optional<std::string> problem = LocaleProblem(key.locale, m_format))
                    {
                        AddProblem(record.name, *problem);
                        continue;
                    }
                    if (record.marker && m_map && !m_map->keepsMarkers)
                    {
                        AddProblem(record.name, "this archive cannot hold deletion markers");
                        continue;
                    }
                    std::optional<PlannedCopyEntry> entry;
                    if (record.marker)
                        entry = PlannedCopyEntry{ record, {}, 0 };
                    else if (op.skipUnreadable)
                        entry = PlanFileIfReadable(source, record, choose, plan);
                    else
                        entry = PlanCopiedFile(source, record, choose, plan);
                    if (!entry)
                        continue;
                    entry->time = op.keepTime ? record.time : 0;
                    NoteEntry(key);
                    WarnAboutLocale(key.locale);
                    plan.entries.push_back(std::move(*entry));
                }
                if (!anyNamed)
                    throw ArchiveError(Failure::NotFound, fmt::format("no entries with names in {}", PathToUtf8(op.from.path)));
                RequireNoProblems(m_problems);
                if (!plan.entries.empty())
                    WarnAboutKeepTime(op.keepTime);
                return plan;
            }

            template <class Choose>
            std::optional<PlannedCopyEntry> PlanFileIfReadable(const MpqArchive& source, const ArchiveRecord& record, Choose&& choose, PlannedCopy& plan)
            {
                try
                {
                    return PlanCopiedFile(source, record, choose, plan);
                }
                catch (const ArchiveError& error)
                {
                    plan.unreadable.emplace_back(error.what());
                    return std::nullopt;
                }
            }

            template <class Choose>
            std::optional<PlannedCopyEntry> PlanCopiedFile(const MpqArchive& source, const ArchiveRecord& record, Choose&& choose, PlannedCopy& plan)
            {
                uint32_t size = record.size;
                if (record.patch)
                {
                    std::optional<ArchiveFile> file = source.OpenVariant(record.Key());
                    if (!file)
                        throw ArchiveError(Failure::WriteFailed, CannotReadEntry(record.name, plan.source.path));
                    size = file->Size();
                    if (!LooksLikePatch(file->ReadExact(std::min<uint32_t>(size, kPatchHeadBytes))))
                    {
                        ++plan.skippedPatch;
                        Warn(fmt::format("patch file {} is not copied: StormLib writes only patches of type BSD0", record.name));
                        return std::nullopt;
                    }
                }
                MethodChoice method = choose(source, record);
                if (record.patch && !CanStorePatch(method.stored))
                    method.stored = ParseMethod(kPatchMethod);
                if (m_map && IsSingleUnit(method.stored))
                {
                    AddProblem(record.name, fmt::format("this archive cannot hold method {}", MethodToken(method.stored)));
                    return std::nullopt;
                }
                if (const std::optional<std::string> sizeProblem = SizeProblem(size, method.stored, m_format))
                {
                    AddProblem(record.name, *sizeProblem);
                    return std::nullopt;
                }
                WarnAboutMethod(method.stored);
                return PlannedCopyEntry{ record, method.stored, 0, !(method.stored == method.wanted) };
            }

            const EditTarget& m_target;
            CheckedOperations& m_checked;
            int m_format;
            uint32_t m_columns;
            const MapKind* m_map;
            boost::unordered_flat_set<std::string> m_known;
            std::array<fs::path, 4> m_workFiles;
            std::vector<std::string> m_problems;
        };

        std::string LockFailure(const fs::path& lock, DWORD error)
        {
            if (error == ERROR_SHARING_VIOLATION)
                return fmt::format("another run works on this archive, it holds {}", PathToUtf8(lock));
            std::error_code ec;
            if (fs::is_directory(lock, ec))
                return fmt::format("{} is a folder, and an edit needs that name for its lock file", PathToUtf8(lock));
            return WindowsFailure("cannot create", lock, error);
        }

        // MoveFileExW gives the file the spelling it is told, and an archive keeps the one it has on the disk.
        fs::path NameOnDisk(const fs::path& path)
        {
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
                return path;
            WIN32_FIND_DATAW found;
            HANDLE search = FindFirstFileW(path.c_str(), &found);
            if (search == INVALID_HANDLE_VALUE)
                return path;
            FindClose(search);
            return path.parent_path() / found.cFileName;
        }

        class WorkingCopy
        {
        public:
            explicit WorkingCopy(const fs::path& target)
                : m_target(NameOnDisk(target)), m_temp(WithSuffix(target, kTempSuffix)), m_compactTemp(WithSuffix(target, kCompactTempSuffix))
            {
                const fs::path lock = WithSuffix(target, kLockSuffix);
                HANDLE handle = CreateFileW(lock.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
                if (handle == INVALID_HANDLE_VALUE)
                {
                    const DWORD error = GetLastError();
                    throw ArchiveError(Failure::WriteFailed, LockFailure(lock, error));
                }
                m_lock.reset(handle);
                RequireWritableTarget();
                std::error_code ec;
                for (const fs::path* leftover : { &m_temp, &m_compactTemp })
                    if (fs::remove(*leftover, ec); ec)
                        throw ArchiveError(Failure::WriteFailed, fmt::format("cannot remove {}: {}", PathToUtf8(*leftover), ec.message()));
            }

            ~WorkingCopy()
            {
                std::error_code ec;
                fs::remove(m_temp, ec);
                fs::remove(m_compactTemp, ec);
            }

            WorkingCopy(const WorkingCopy&) = delete;
            WorkingCopy& operator=(const WorkingCopy&) = delete;

            const fs::path& Temp() const { return m_temp; }

            template <class Action>
            auto AboutTheArchive(Action&& action) const
            {
                try
                {
                    return action();
                }
                catch (const ArchiveError& error)
                {
                    std::string message = error.what();
                    for (const fs::path* workFile : { &m_compactTemp, &m_temp })
                        boost::algorithm::replace_all(message, PathToUtf8(*workFile), PathToUtf8(m_target));
                    throw ArchiveError(error.Reason(), message);
                }
            }

            void CopyTarget(const ReportProgress& progress) const
            {
                progress("copy archive", 0, 1);
                if (!CopyFileW(m_target.c_str(), m_temp.c_str(), FALSE))
                    throw ArchiveError(Failure::WriteFailed, WindowsFailure("cannot copy", m_target, GetLastError()));
                progress("copy archive", 1, 1);
            }

            void ReplaceTarget(const ReportProgress& progress) const
            {
                progress("replace", 0, 1);
                HANDLE file = CreateFileW(m_temp.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file == INVALID_HANDLE_VALUE)
                    throw ArchiveError(Failure::WriteFailed, WindowsFailure("cannot open", m_temp, GetLastError()));
                const bool flushed = FlushFileBuffers(file);
                const DWORD flushError = GetLastError();
                CloseHandle(file);
                if (!flushed)
                    throw ArchiveError(Failure::WriteFailed, WindowsFailure("cannot flush", m_temp, flushError));
                if (!MoveFileExW(m_temp.c_str(), m_target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                    throw ArchiveError(Failure::WriteFailed, WindowsFailure("cannot replace", m_target, GetLastError()));
                progress("replace", 1, 1);
            }

        private:
            void RequireWritableTarget() const
            {
                HANDLE file = CreateFileW(m_target.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file != INVALID_HANDLE_VALUE)
                {
                    CloseHandle(file);
                    return;
                }
                const DWORD error = GetLastError();
                if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
                    throw ArchiveError(Failure::WriteFailed, WindowsFailure("the archive is in use or read-only", m_target, error));
            }

            struct HandleCloser
            {
                void operator()(HANDLE handle) const { CloseHandle(handle); }
            };

            fs::path m_target;
            fs::path m_temp;
            fs::path m_compactTemp;
            std::unique_ptr<void, HandleCloser> m_lock;
        };

        // fs::remove leaves a folder that is not empty, so what somebody else has put there stays with its folder.
        class NewFolders
        {
        public:
            explicit NewFolders(const fs::path& file) : m_folder(file.parent_path())
            {
                std::error_code ec;
                for (fs::path folder = m_folder; folder.has_relative_path() && fs::status(folder, ec).type() == fs::file_type::not_found; folder = folder.parent_path())
                    m_made.push_back(folder);
            }

            ~NewFolders()
            {
                std::error_code ec;
                for (const fs::path& folder : m_made)
                    fs::remove(folder, ec);
            }

            NewFolders(const NewFolders&) = delete;
            NewFolders& operator=(const NewFolders&) = delete;

            void Make() const
            {
                if (m_folder.empty())
                    return;
                std::error_code ec;
                fs::create_directories(m_folder, ec);
                if (ec)
                    throw ArchiveError(Failure::WriteFailed, fmt::format("cannot create the folder {}: {}", PathToUtf8(m_folder), ec.message()));
            }

            void Keep() { m_made.clear(); }

        private:
            fs::path m_folder;
            std::vector<fs::path> m_made;
        };

        FileContent DiskContent(const fs::path& file, uint32_t size)
        {
            auto stream = std::make_shared<std::ifstream>(ExtendedPath(file), std::ios::binary);
            if (!*stream)
                throw ArchiveError(Failure::WriteFailed, fmt::format("cannot read {}", PathToUtf8(file)));
            return { size, [stream](std::span<uint8_t> into) {
                        stream->read((char*)into.data(), (std::streamsize)into.size());
                        return (size_t)stream->gcount();
                    } };
        }

        class StepRunner
        {
        public:
            StepRunner(MpqArchive& archive, const fs::path& archivePath, EditReport& report, const ReportProgress& progress) : m_archive(archive), m_archivePath(archivePath), m_report(report), m_progress(progress) {}

            void operator()(const PlannedAdd& step)
            {
                GrowFor(step.files, [](const PlannedFile& file) { return EntryKey{ file.name, file.locale }; });
                ForEachWithProgress("add", step.files, [&](const PlannedFile& file) {
                    const EntryKey key{ file.name, file.locale };
                    const bool existed = m_archive.HasNamedEntry(key);
                    m_archive.AddFile(key, DiskContent(file.source, file.size), file.method, file.time);
                    Count(existed);
                });
            }

            void operator()(const PlannedPatch& step)
            {
                const EntryKey key{ step.operation.name, step.operation.locale };
                const bool existed = m_archive.HasNamedEntry(key);
                if (!existed)
                    m_archive.Grow(1);
                m_archive.AddPatchFile(key, DiskContent(step.operation.file, step.size), ParseMethod(kPatchMethod), 0);
                Count(existed);
            }

            void operator()(const PlannedCopy& step)
            {
                const MpqArchive source = MpqArchive::OpenForList(step.source);
                GrowFor(step.entries, [](const PlannedCopyEntry& entry) { return entry.record.Key(); });
                std::for_each(step.unreadable.begin(), step.unreadable.end(), [&](const std::string& problem) { NoteUnreadable(problem); });
                ForEachWithProgress("copy", step.entries, [&](const PlannedCopyEntry& entry) {
                    const EntryKey key = entry.record.Key();
                    if (step.skipUnreadable && !entry.record.marker)
                        if (const std::optional<std::string> problem = ReadProblem(source, step.source.path, key))
                        {
                            NoteUnreadable(*problem);
                            return;
                        }
                    const bool existed = m_archive.HasNamedEntry(key);
                    if (entry.record.marker)
                        m_archive.AddMarker(key);
                    else
                        CopyEntry(source, step.source.path, entry);
                    Count(existed);
                    m_report.converted += entry.converted ? 1 : 0;
                });
                m_report.skippedUnnamed += step.skippedUnnamed;
                m_report.skippedPatch += step.skippedPatch;
            }

            void operator()(const RemoveOperation& op)
            {
                ForEachWithProgress("remove", RequireMatches(op.mask, op.locale), [&](const ArchiveRecord& record) {
                    if (!record.hasName)
                    {
                        m_archive.RemoveUnnamed(record.Key());
                        ++m_report.removed;
                    }
                    else if (m_archive.HasNamedEntry(record.Key()))
                        m_report.removed += m_archive.Remove(record.Key());
                });
            }

            void operator()(const RenameOperation& op)
            {
                struct Move
                {
                    ArchiveRecord record;
                    std::string newName;
                };
                const bool folder = op.oldName.ends_with('\\');
                LearnExactName(op.oldName);
                std::vector<Move> moves;
                for (const ArchiveRecord& record : m_archive.Records())
                {
                    if (op.locale && record.Key().locale != *op.locale)
                        continue;
                    if (!record.hasName)
                    {
                        if (IsAliasOf(op.oldName, record.name))
                            moves.push_back({ record, op.newName });
                        continue;
                    }
                    if (IsServiceName(record.name))
                        continue;
                    const std::string name = StoredName(record.name);
                    if (folder ? StartsWithI(name, op.oldName) : EqualsI(name, op.oldName))
                        moves.push_back({ record, op.newName + name.substr(folder ? op.oldName.size() : name.size()) });
                }
                if (moves.empty())
                    throw NothingFound("nothing to rename", op.oldName);
                std::vector<ArchiveRecord> moved;
                std::transform(moves.begin(), moves.end(), std::back_inserter(moved), [](const Move& move) { return move.record; });
                RequireOneEntryPerName(moved);

                LearnExactName(op.newName);
                boost::unordered_flat_set<std::string> taken;
                for (const ArchiveRecord& record : m_archive.Records())
                    if (record.hasName && !IsServiceName(record.name))
                        taken.insert(EntryIdentity(record.Key()));

                std::vector<std::string> problems;
                for (const Move& move : moves)
                {
                    if (const std::optional<std::string> problem = NameProblem(move.newName))
                        problems.push_back(NamedProblem(move.newName, *problem));
                    else if (taken.contains(EntryIdentity({ move.newName, move.record.Key().locale })))
                        problems.push_back(NamedProblem(move.newName, "the name is taken"));
                }
                RequireNoProblems(problems);

                ForEachWithProgress("rename", moves, [&](const Move& move) {
                    if (move.record.hasName)
                        m_archive.Rename(move.record.Key(), move.newName);
                    else
                        GiveName(move.record, move.newName);
                    ++m_report.renamed;
                });
            }

            void operator()(const MarkDeletedOperation& op)
            {
                const EntryKey key{ op.name, op.locale };
                const bool existed = m_archive.HasNamedEntry(key);
                if (!existed)
                    m_archive.Grow(1);
                m_archive.AddMarker(key);
                Count(existed);
            }

            void operator()(const SetMethodOperation& op)
            {
                const std::vector<ArchiveRecord> matched = RequireMatches(op.mask, op.locale);
                RequireOneEntryPerName(matched);
                ForEachWithProgress("set-method", matched, [&](const ArchiveRecord& record) {
                    if (!record.hasName)
                        throw ArchiveError(Failure::BadUsage, fmt::format("{} has no name to write it under: give it one with rename first", record.name));
                    if (!record.marker)
                        Recompress(record.Key(), op.method);
                });
            }

            void operator()(const SetLocaleOperation& op)
            {
                const std::vector<ArchiveRecord> records = m_archive.Records();
                const auto unnamed = std::find_if(records.begin(), records.end(), [&](const ArchiveRecord& record) { return !record.hasName && record.Key().locale == op.from && IsAliasOf(op.name, record.name); });
                if (unnamed != records.end())
                    m_archive.SetUnnamedLocale(unnamed->Key(), op.to);
                else if (IsAliasName(op.name) && !m_archive.HasNamedEntry({ op.name, op.from }))
                    throw NothingFound("not found", op.name);
                else
                    m_archive.SetFileLocale(op.name, op.from, op.to);
            }

            void operator()(const SetAttributesOperation& op) { m_archive.SetAttributes(op.columns); }

            void operator()(const SetMaxFilesOperation& op) { m_archive.SetMaxFiles(op.count); }

            void operator()(const SignOperation&) { m_archive.Sign(); }

            void operator()(const CompactOperation&)
            {
                m_archive.Compact([&](uint64_t done, uint64_t total) { m_progress("compact", done, total); });
            }

        private:
            void Count(bool replaced)
            {
                ++(replaced ? m_report.replaced : m_report.added);
            }

            template <class Items, class Action>
            void ForEachWithProgress(std::string_view stage, const Items& items, Action&& action) const
            {
                uint64_t done = 0;
                for (const auto& item : items)
                {
                    m_progress(stage, done++, items.size());
                    action(item);
                }
            }

            template <class Items, class KeyOf>
            void GrowFor(const Items& items, KeyOf&& keyOf)
            {
                const auto absent = [&](const auto& item) { return !m_archive.HasNamedEntry(keyOf(item)); };
                const uint32_t newEntries = (uint32_t)std::count_if(items.begin(), items.end(), absent);
                if (newEntries != 0)
                    m_archive.Grow(newEntries);
            }

            void NoteUnreadable(std::string_view problem)
            {
                ++m_report.skippedUnreadable;
                m_report.warnings.push_back(fmt::format("skipped: {}", problem));
            }

            void CopyEntry(const MpqArchive& source, const fs::path& sourcePath, const PlannedCopyEntry& entry)
            {
                const EntryKey key = entry.record.Key();
                std::optional<ArchiveFile> file = source.OpenVariant(key);
                if (!file)
                    throw ArchiveError(Failure::WriteFailed, CannotReadEntry(key.name, sourcePath));
                const FileContent content{ file->Size(), [&file](std::span<uint8_t> into) { return file->Read(into); } };
                if (entry.record.patch)
                    m_archive.AddPatchFile(key, content, entry.method, entry.time);
                else
                    m_archive.AddFile(key, content, entry.method, entry.time);
            }

            // StormLib finds an entry by the hash of its name, listed or not, which is how cat reads it.
            void LearnExactName(std::string_view mask) const
            {
                if (IsExactName(mask))
                    m_archive.LearnName(mask);
            }

            std::vector<ArchiveRecord> RequireMatches(std::string_view mask, const std::optional<uint32_t>& locale) const
            {
                LearnExactName(mask);
                std::vector<ArchiveRecord> matched = m_archive.Records();
                std::erase_if(matched, [&](const ArchiveRecord& record) {
                    const bool named = record.hasName ? !IsServiceName(record.name) && MaskMatches(mask, record.name) : IsAliasOf(mask, record.name);
                    return !named || (locale && record.Key().locale != *locale);
                });
                if (matched.empty())
                    throw NothingFound("nothing matches", mask);
                return matched;
            }

            // StormLib hashes a name with '/' apart from the one with '\'.
            static void RequireOneEntryPerName(const std::vector<ArchiveRecord>& records)
            {
                boost::unordered_flat_map<std::string, std::string_view> seen;
                for (const ArchiveRecord& record : records)
                {
                    if (!record.hasName)
                        continue;
                    const auto [first, inserted] = seen.try_emplace(EntryIdentity(record.Key()), record.name);
                    if (inserted)
                        continue;
                    const std::string_view name = record.name.find('/') != std::string::npos ? std::string_view(record.name) : first->second;
                    throw ArchiveError(Failure::BadUsage, fmt::format("{} has two entries of locale {}: keep one with extract, remove {}, which takes both, and add it back", name, LocaleToken(record.Key().locale), name));
                }
            }

            // A reader of the entry that is being replaced would follow the new offset of its block, so the bytes leave the file before the write.
            void Recompress(const EntryKey& key, const FileMethod& method)
            {
                const WholeEntry entry = ReadWhole(key);
                RequireWaveFor(method, entry.bytes);
                const MethodMatch match = m_archive.MatchMethod(key, entry.bytes, method);
                if (match.same)
                    return;
                if (match.holdsAdpcm && WritesAdpcm(method, entry.bytes.size(), m_archive.SectorSize()))
                    throw ArchiveError(Failure::BadUsage, fmt::format("{} has been through ADPCM already, and method {} would lose more of the sound: give it a lossless method", key.name, MethodToken(method)));
                WriteWhole(key, entry, method);
                ++m_report.recompressed;
            }

            // SFileRenameFile looks for an entry by the hash of its name, and the key of an encrypted entry comes from that name, so an entry without a name is written anew.
            void GiveName(const ArchiveRecord& record, std::string_view newName)
            {
                const EntryKey alias = record.Key();
                const EntryKey named{ newName, alias.locale };
                if (record.marker)
                {
                    m_archive.RemoveUnnamed(alias);
                    m_archive.AddMarker(named);
                    return;
                }
                const WholeEntry entry = ReadWhole(alias);
                const std::optional<FileMethod> current = m_archive.DetectMethod(alias);
                if (!current)
                    throw ArchiveError(Failure::WriteFailed, CannotReadEntry(alias.name, m_archivePath));
                FileMethod method = IsLossy(*current) ? WithZlib(*current) : *current;
                if (entry.patch && !CanStorePatch(method))
                    method = ParseMethod(kPatchMethod);
                m_archive.RemoveUnnamed(alias);
                WriteWhole(named, entry, method);
            }

            struct WholeEntry
            {
                std::vector<uint8_t> bytes;
                uint64_t time = 0;
                bool patch = false;
            };

            WholeEntry ReadWhole(const EntryKey& key) const
            {
                std::optional<ArchiveFile> file = m_archive.OpenVariant(key);
                if (!file)
                    throw ArchiveError(Failure::WriteFailed, CannotReadEntry(key.name, m_archivePath));
                std::vector<uint8_t> bytes = file->ReadAll();
                return { std::move(bytes), file->Time(), file->IsPatch() };
            }

            void WriteWhole(const EntryKey& key, const WholeEntry& entry, const FileMethod& method)
            {
                if (entry.patch)
                    m_archive.AddPatchFile(key, MemoryContent(entry.bytes), method, entry.time);
                else
                    m_archive.AddFile(key, MemoryContent(entry.bytes), method, entry.time);
            }

            MpqArchive& m_archive;
            const fs::path& m_archivePath;
            EditReport& m_report;
            const ReportProgress& m_progress;
        };

        void FillTotals(EditReport& report, const ArchiveSummary& summary)
        {
            report.files = summary.files;
            report.markers = summary.markers;
            report.bytes = summary.fileSize;
        }

        EditReport RunSteps(MpqArchive archive, const WorkingCopy& work, const CheckedOperations& checked, const ArchiveFacts& before, const ReportProgress& progress)
        {
            EditReport report;
            report.warnings = checked.warnings;
            StepRunner runner(archive, work.Temp(), report, progress);
            for (size_t i = 0; i < checked.steps.size(); ++i)
                ForOperation(i, [&] { std::visit(runner, checked.steps[i]); });
            progress("save", 0, 1);
            archive.Finish();
            const ArchiveSummary saved = ReadArchiveSummary({ work.Temp() });
            FillTotals(report, saved);
            WarnAboutLostTail(before, saved.facts, report.warnings);
            work.ReplaceTarget(progress);
            return report;
        }
    }

    std::optional<std::string> NameProblem(std::string_view name)
    {
        if (name.empty())
            return "the name is empty";
        if (name.size() > kMaxNameBytes)
            return fmt::format("the name is longer than {} bytes", kMaxNameBytes);
        if (IsServiceName(name))
            return "this name belongs to a service file";
        if (IsAliasName(name))
            return "the name looks like an alias of StormLib";
        if (name.find_first_of(kNameForbiddenBeyondWindows) != std::string_view::npos)
            return "the name has a character that masks or the client take apart";
        if (una::is_valid_utf8(name))
            return ExtractPathProblem(name);
        // A foreign archive holds any bytes and copy carries them as they are: the rule is about their ASCII part.
        std::string ascii(name);
        std::replace_if(ascii.begin(), ascii.end(), [](char c) { return (unsigned char)c >= 0x80; }, '_');
        return ExtractPathProblem(ascii);
    }

    EditTarget TargetForEdit(const fs::path& path)
    {
        EditTarget target = ReadTarget(path);
        RequireUndamaged(target.summary.facts, path);
        constexpr std::string_view kWaysOut = "give the names with merge-names, or edit it as it is with --allow-unnamed (allow_unnamed in MCP)";
        const uint32_t unnamed = target.summary.unnamed;
        if (unnamed != 0)
            throw ArchiveError(Failure::WriteFailed, fmt::format("{} of {} {} no name: {}", EntryCount(unnamed), PathToUtf8(path), unnamed == 1 ? "has" : "have", kWaysOut));
        if (!target.summary.facts.hasListfile)
            throw ArchiveError(Failure::WriteFailed, fmt::format("{} has no (listfile): {}", PathToUtf8(path), kWaysOut));
        return target;
    }

    EditTarget TargetAllowingUnnamed(const fs::path& path)
    {
        EditTarget target = ReadTarget(path);
        if (IsDamaged(target.summary.facts))
            target.warnings.push_back(SavingDropsDamage(target.summary.facts, path));
        if (!target.summary.facts.hasListfile)
            target.warnings.push_back(fmt::format("{} has no (listfile): a new name stays out of any list, and only its exact name finds the entry", PathToUtf8(path)));
        else if (target.summary.unnamed != 0)
            target.warnings.push_back(fmt::format("the updated (listfile) hides {} without a name from the client", EntryCount(target.summary.unnamed)));
        if (target.summary.unnamed != 0)
            target.warnings.push_back(fmt::format("saving renumbers the aliases File######## of entries without a name: {}", kLookAtAliasesAgain));
        return target;
    }

    EditTarget TargetForCreate(const fs::path& path, const ArchiveLayout& layout)
    {
        RequireValidLayout(layout);
        std::error_code ec;
        if (fs::is_directory(path, ec))
            RefuseFolder(path);
        EditTarget target;
        target.path = path;
        target.summary.facts.format = layout.format;
        target.summary.facts.sectorSize = layout.sectorSize;
        target.summary.facts.attributeColumns = layout.attributeColumns;
        target.entries = (layout.listfile ? 1 : 0) + (layout.attributeColumns ? 1 : 0);
        return target;
    }

    CheckedOperations CheckOperations(const EditTarget& target, std::span<const Operation> operations)
    {
        CheckedOperations checked;
        checked.warnings = target.warnings;
        checked.steps.reserve(operations.size());
        OperationChecker checker(target, checked);
        for (size_t i = 0; i < operations.size(); ++i)
            ForOperation(i, [&] {
                checked.steps.push_back(std::visit(checker, operations[i]));
                checker.RequireRoom();
            });
        return checked;
    }

    EditReport CreateArchive(const fs::path& path, ArchiveLayout layout, const CheckedOperations& checked, const ReportProgress& progress)
    {
        NewFolders folders(path);
        folders.Make();
        const WorkingCopy work(path);
        layout.maxFiles = std::max(layout.maxFiles, MaxFilesFor(checked.newEntries));
        EditReport report = work.AboutTheArchive([&] { return RunSteps(MpqArchive::Create(work.Temp(), layout), work, checked, ArchiveFacts{}, progress); });
        folders.Keep();
        return report;
    }

    EditReport EditArchive(const fs::path& path, const CheckedOperations& checked, const ReportProgress& progress)
    {
        RequireArchiveFile(path);
        const WorkingCopy work(path);
        if (checked.steps.empty())
        {
            EditReport report;
            report.warnings = checked.warnings;
            FillTotals(report, ReadArchiveSummary({ path }));
            return report;
        }
        return work.AboutTheArchive([&] {
            work.CopyTarget(progress);
            MpqArchive archive = MpqArchive::OpenForEdit(work.Temp());
            const ArchiveFacts before = archive.Facts();
            return RunSteps(std::move(archive), work, checked, before, progress);
        });
    }

    json EditReportJson(const EditReport& report)
    {
        return json{
            { "added", report.added },
            { "replaced", report.replaced },
            { "removed", report.removed },
            { "renamed", report.renamed },
            { "recompressed", report.recompressed },
            { "converted", report.converted },
            { "skipped_unnamed", report.skippedUnnamed },
            { "skipped_patch", report.skippedPatch },
            { "skipped_unreadable", report.skippedUnreadable },
            { "files", report.files },
            { "markers", report.markers },
            { "bytes", report.bytes },
            { "warnings", report.warnings },
        };
    }

    NamesReport MergeNamesInArchive(const fs::path& path, const fs::path& namesFile, const ReportProgress& progress)
    {
        RequireArchiveFile(path);
        RequireNamesFile(namesFile);
        RequireStormCanOpen(path);
        const ArchiveFacts facts = ReadArchiveSummary({ path }).facts;
        RefuseFilesInOtherSectors(facts, path);
        RefuseBlockMap(facts, path);
        RequireUndamaged(facts, path);
        const WorkingCopy work(path);
        return work.AboutTheArchive([&] {
            work.CopyTarget(progress);
            MpqArchive archive = MpqArchive::OpenForNames(work.Temp());
            NamesReport report;
            report.merge = archive.MergeNames(namesFile);
            if (!report.merge.changed)
            {
                report.warnings.push_back(fmt::format("{} gave no entry a name, so the archive stays as it was", PathToUtf8(namesFile)));
                return report;
            }
            if (report.merge.leftUnnamed != 0)
                report.warnings.push_back(fmt::format("the client stops seeing {} still without a name", EntryCount(report.merge.leftUnnamed)));
            progress("save", 0, 1);
            archive.Finish();
            WarnAboutLostTail(facts, ReadArchiveSummary({ work.Temp() }).facts, report.warnings);
            work.ReplaceTarget(progress);
            return report;
        });
    }

    json NamesReportJson(const NamesReport& report)
    {
        return json{
            { "accepted", report.merge.accepted },
            { "dropped", report.merge.dropped },
            { "left_unnamed", report.merge.leftUnnamed },
            { "changed", report.merge.changed },
            { "warnings", report.warnings },
        };
    }
}
