#include "MpqCore/GameFileSystem.h"
#include "MpqCore/Strings.h"

#include <execution>
#include <numeric>

namespace fs = std::filesystem;

namespace mpq
{
    namespace
    {
        std::optional<ArchiveFile> OpenLiveFile(const MpqArchive& archive, std::string_view name)
        {
            std::optional<ArchiveFile> file = archive.OpenFile(name);
            if (file && file->IsMarker())
                return std::nullopt;
            return file;
        }

        std::string DeletedMessage(std::string_view name, std::string_view archive)
        {
            return fmt::format("not found: {} is deleted by {}, the client does not see it", name, archive);
        }

        std::string ChainNotFoundMessage(std::string_view name, const std::vector<ChainEntry>& chain)
        {
            const auto marker = std::find_if(chain.begin(), chain.end(), [](const ChainEntry& entry) { return entry.marker; });
            if (marker == chain.end())
                return fmt::format("not found: {}: {} has only a patch of it, and no archive of the chain has the file", name, chain.front().archive);
            std::string message = DeletedMessage(name, marker->archive);
            const auto copy = std::find_if(marker, chain.end(), [](const ChainEntry& entry) { return !entry.marker && !entry.patch; });
            if (copy != chain.end())
                fmt::format_to(std::back_inserter(message), "; a copy remains in {}", copy->archive);
            return message;
        }

        struct Version
        {
            int archive;
            bool marker;
            bool patch;
        };

        // DeltaData_OpenSrcFile @ 0x14006B920 looks for the version a patch applies to only below the patch's archive, and
        // ProbeArchiveForFile @ 0x14006DBF0 passes over an archive whose version has another MD5; a delete marker ends the search.
        // The versions from the top one down to the whole file, or to what ended the search.
        std::vector<Version> VersionsFrom(const std::vector<OpenedArchive>& archives, int top, std::string_view name)
        {
            std::vector<Version> versions;
            std::optional<Md5> wanted;
            for (int i = top; i < (int)archives.size(); ++i)
            {
                std::optional<ArchiveFile> file = archives[i].handle ? archives[i].handle->OpenFile(name) : std::nullopt;
                if (!file)
                    continue;
                if (file->IsMarker())
                {
                    versions.push_back({ i, true, false });
                    break;
                }
                const std::optional<PatchMd5> patch = file->PatchHashes();
                const std::optional<Md5> made = patch ? std::optional(patch->after) : file->StoredMd5();
                if (wanted && made && *made != *wanted)
                    continue;
                versions.push_back({ i, false, file->IsPatch() });
                if (!file->IsPatch())
                    break;
                wanted = patch ? std::optional(patch->before) : std::nullopt;
            }
            return versions;
        }

        bool EndsWithWholeFile(const std::vector<Version>& versions)
        {
            return !versions.empty() && !versions.back().marker && !versions.back().patch;
        }

        struct TopEntry
        {
            int archive = -1;
            bool deleted = false;
        };

        // A patch on top stands for the file only when the versions below it reach a whole file.
        TopEntry FindTopEntry(const std::vector<OpenedArchive>& archives, std::string_view name, bool patchesApply)
        {
            for (int i = 0; i < (int)archives.size(); ++i)
            {
                const std::optional<ArchiveFile> file = archives[i].handle ? archives[i].handle->OpenFile(name) : std::nullopt;
                if (!file)
                    continue;
                if (!patchesApply || !file->IsPatch())
                    return { i, file->IsMarker() };
                const std::vector<Version> versions = VersionsFrom(archives, i, name);
                if (EndsWithWholeFile(versions))
                    return { i, false };
                return versions.back().marker ? TopEntry{ versions.back().archive, true } : TopEntry{};
            }
            return {};
        }

        std::optional<std::vector<uint8_t>> ReadOpened(ArchiveFile& file, uint32_t bytes)
        {
            try
            {
                return file.ReadExact(bytes);
            }
            catch (const ArchiveError&)
            {
                return std::nullopt;
            }
        }

        struct ArchiveListing
        {
            std::vector<FileEntry> files;
            std::vector<std::string> deleted;
        };

        // SFileAddListFile would merge the names into StormLib's file table: seconds on a full client, and a copy of every name.
        ArchiveListing ListArchive(const MpqArchive& archive, int archiveIndex, bool patchesApply)
        {
            ArchiveListing listing;
            std::optional<ArchiveFile> listfile = archive.OpenFile("(listfile)");
            const std::optional<std::vector<uint8_t>> text = listfile ? ReadOpened(*listfile, listfile->Size()) : std::nullopt;
            if (!text)
                return listing;
            ForEachPart(std::string_view((const char*)text->data(), text->size()), "\r\n;", [&](std::string_view part) {
                std::string name(part);
                if (IsServiceName(name))
                    return;
                const std::optional<ArchiveFile> file = archive.OpenFile(name);
                if (!file)
                    return;
                if (file->IsMarker())
                    listing.deleted.push_back(std::move(name));
                else
                    listing.files.push_back({ std::move(name), patchesApply && file->IsPatch() ? file->PatchedSize() : file->Size(), archiveIndex });
            });
            return listing;
        }
    }

    GameFileSystem::~GameFileSystem()
    {
        Close();
    }

    std::string GameFileSystem::NormalizeName(std::string name)
    {
        for (char& c : name)
            c = c == '/' ? '\\' : AsciiLower(c);
        return name;
    }

    bool GameFileSystem::IsOpen() const
    {
        return std::any_of(m_archives.begin(), m_archives.end(), [](const OpenedArchive& a) { return a.handle.has_value(); });
    }

    bool GameFileSystem::Open(const fs::path& root, std::string locale, ProgressInfo* progress)
    {
        Close();

        m_root = root;
        m_release = DetectRelease(root);
        m_locale = ResolveLocale(root, locale);

        std::vector<ArchiveEntry> order = BuildLoadOrder(root, m_release, m_locale);
        if (progress)
        {
            progress->total = (int)std::count_if(order.begin(), order.end(), [](const ArchiveEntry& e) { return e.exists; });
            progress->current = 0;
            progress->stage = "Opening archives";
        }

        for (auto& e : order)
        {
            OpenedArchive a;
            a.entry = e;
            if (e.exists)
            {
                try
                {
                    a.handle = PatchesApply() ? MpqArchive::OpenForPatchedRead({ e.path }) : MpqArchive::OpenForRead({ e.path });
                    a.fileCount = a.handle->FileCount();
                }
                catch (const ArchiveError& error)
                {
                    a.error = error.what();
                }
                if (progress)
                    ++progress->current;
            }
            m_archives.push_back(std::move(a));
        }
        return IsOpen();
    }

    void GameFileSystem::OpenArchive(const ArchiveSource& source)
    {
        Close();

        OpenedArchive opened;
        opened.handle = MpqArchive::OpenForList(source);
        opened.entry.path = source.path;
        opened.entry.relative = PathToUtf8(source.path.filename());
        opened.entry.exists = true;
        opened.fileCount = opened.handle->FileCount();
        m_unnamedCount = opened.handle->Census().unnamed;
        const std::vector<ArchiveRecord> records = opened.handle->NamedRecords();

        // GetHashEntryLocale takes the first variant of the locale it is given, otherwise the last neutral one.
        boost::unordered_flat_map<std::string, const ArchiveRecord*> variantsToOpen;
        for (const ArchiveRecord& record : records)
        {
            const uint32_t locale = record.Key().locale;
            if (locale != 0 && locale != source.locale)
                continue;
            const auto [variant, first] = variantsToOpen.try_emplace(NormalizeName(record.name), &record);
            if (!first && variant->second->Key().locale == 0)
                variant->second = &record;
        }

        boost::unordered_flat_map<std::string, std::optional<uint32_t>> chosenLocales;
        for (const ArchiveRecord& record : records)
        {
            if (IsServiceName(record.name))
                continue;
            const std::string name = NormalizeName(record.name);
            const auto [chosen, first] = chosenLocales.try_emplace(name);
            if (first)
            {
                const std::optional<ArchiveFile> file = opened.handle->OpenFile(record.name);
                const auto variant = variantsToOpen.find(name);
                const ArchiveRecord* const unopened = !file && variant != variantsToOpen.end() ? variant->second : nullptr;
                const bool marker = file ? file->IsMarker() : unopened && unopened->marker;
                if (file)
                    chosen->second = file->Locale();
                else if (unopened)
                    chosen->second = unopened->Key().locale;
                if ((file || unopened) && !marker)
                    m_files.push_back({ record.name, file ? file->Size() : unopened->size, 0 });
                else if (marker)
                    m_deleted.push_back(record.name);
            }
            if (chosen->second != record.Key().locale)
                m_otherLocales.push_back(record.name);
        }

        std::error_code ec;
        m_root = fs::absolute(source.path, ec).parent_path();
        m_archives.push_back(std::move(opened));
        m_indexed = true;
        SortIndex();
    }

    // Listing them reads the first sector of each, for the extension of its alias.
    const std::vector<ArchiveRecord>& GameFileSystem::UnnamedRecords() const
    {
        if (m_unnamed.empty() && m_unnamedCount != 0)
        {
            m_unnamed = m_archives.front().handle->Records();
            std::erase_if(m_unnamed, [](const ArchiveRecord& record) { return record.hasName; });
        }
        return m_unnamed;
    }

    void GameFileSystem::Close()
    {
        m_archives.clear();
        m_files.clear();
        m_deleted.clear();
        m_otherLocales.clear();
        m_unnamed.clear();
        m_unnamedCount = 0;
        m_byName.clear();
        m_indexed = false;
        m_root.clear();
        m_locale.clear();
        m_release = ClientRelease::Wotlk;
    }

    // Only Wow-64.exe 5.4.8 has the Delta layer (DeltaData_PatchIntoAppliedBuffer @ 0x1400662B0) over its archive stack.
    bool GameFileSystem::PatchesApply() const
    {
        return m_release == ClientRelease::Mop;
    }

    void GameFileSystem::SortIndex() const
    {
        std::sort(m_files.begin(), m_files.end(), [](const FileEntry& a, const FileEntry& b) { return NameLess(a.name, b.name); });
        std::sort(m_deleted.begin(), m_deleted.end(), NameLess);
        m_byName.clear();
        for (int i = 0; i < (int)m_files.size(); ++i)
            m_byName.emplace(NormalizeName(m_files[i].name), i);
    }

    void GameFileSystem::BuildIndex(ProgressInfo* progress) const
    {
        if (m_indexed)
            return;
        m_indexed = true;

        if (progress)
        {
            progress->stage = "Reading listfiles";
            progress->current = 0;
            progress->total = (int)m_archives.size();
        }

        // StormLib archive handles share nothing.
        std::vector<int> archives(m_archives.size());
        std::iota(archives.begin(), archives.end(), 0);
        std::vector<ArchiveListing> listed(m_archives.size());
        std::for_each(std::execution::par, archives.begin(), archives.end(), [&](int ai) {
            if (m_archives[ai].handle)
                listed[ai] = ListArchive(*m_archives[ai].handle, ai, PatchesApply());
            if (progress)
                ++progress->current;
        });

        size_t listedFiles = 0;
        for (const auto& listing : listed)
            listedFiles += listing.files.size();
        m_files.reserve(listedFiles);
        m_byName.reserve(listedFiles);
        constexpr int kDeleted = -1;
        for (auto& listing : listed)
        {
            for (std::string& name : listing.deleted)
                if (m_byName.try_emplace(NormalizeName(name), kDeleted).second)
                    m_deleted.push_back(std::move(name));
            for (FileEntry& f : listing.files)
            {
                auto [it, inserted] = m_byName.try_emplace(NormalizeName(f.name), (int)m_files.size());
                if (inserted)
                    m_files.push_back(std::move(f));
                else if (it->second != kDeleted && m_files[it->second].archive != f.archive)
                    ++m_files[it->second].shadowed;
            }
        }

        SortIndex();

        if (progress)
            progress->stage = "Done";
    }

    const std::vector<FileEntry>& GameFileSystem::Files() const
    {
        BuildIndex();
        return m_files;
    }

    const std::vector<std::string>& GameFileSystem::DeletedNames() const
    {
        BuildIndex();
        return m_deleted;
    }

    int GameFileSystem::FindArchive(const std::string& name) const
    {
        const TopEntry top = FindTopEntry(m_archives, name, PatchesApply());
        return top.deleted ? -1 : top.archive;
    }

    int GameFileSystem::FindDeletion(const std::string& name) const
    {
        const TopEntry top = FindTopEntry(m_archives, name, PatchesApply());
        if (top.deleted)
            return top.archive;
        // OpenPatchedFile answers ERROR_FILE_DELETED for a marker on top of a chain, and a chain is one archive of this view.
        const std::vector<ChainEntry> chain = top.archive < 0 ? ChainEntries(name) : std::vector<ChainEntry>();
        return !chain.empty() && chain.front().marker ? 0 : -1;
    }

    ArchiveIndices GameFileSystem::FindAllArchives(const std::string& name) const
    {
        ArchiveIndices out;
        for (int i = 0; i < (int)m_archives.size(); ++i)
            if (m_archives[i].handle && OpenLiveFile(*m_archives[i].handle, name))
                out.push_back(i);
        return out;
    }

    // The client's view: the versions under a patch on top. One archive: the archives of its patch chain.
    std::vector<ChainEntry> GameFileSystem::ChainEntries(const std::string& name) const
    {
        if (!PatchesApply())
            return m_archives.size() == 1 && m_archives.front().handle ? m_archives.front().handle->ChainEntries(name) : std::vector<ChainEntry>();
        std::vector<ChainEntry> chain;
        for (int i = 0; i < (int)m_archives.size(); ++i)
        {
            const std::optional<ArchiveFile> file = m_archives[i].handle ? m_archives[i].handle->OpenFile(name) : std::nullopt;
            if (!file)
                continue;
            if (file->IsPatch())
                for (const Version& version : VersionsFrom(m_archives, i, name))
                    chain.push_back({ m_archives[version.archive].entry.relative, m_archives[version.archive].entry.priority, version.marker, version.patch });
            break;
        }
        return chain;
    }

    std::string GameFileSystem::NotFoundMessage(const std::string& name) const
    {
        if (const std::vector<ChainEntry> chain = ChainEntries(name); !chain.empty())
            return ChainNotFoundMessage(name, chain);
        const int deletedBy = FindDeletion(name);
        if (deletedBy < 0)
            return "not found: " + name;
        std::string message = DeletedMessage(name, m_archives[deletedBy].entry.relative);
        const ArchiveIndices copies = FindAllArchives(name);
        if (!copies.empty())
            fmt::format_to(std::back_inserter(message), "; a copy remains in {} (archive index {})", m_archives[copies.front()].entry.relative, copies.front());
        return message;
    }

    std::optional<std::vector<uint8_t>> GameFileSystem::Read(const std::string& name) const
    {
        int ai = FindArchive(name);
        return ai < 0 ? std::nullopt : ReadFrom(ai, name);
    }

    // A patch reads as the file it makes from the versions below it (DeltaData_PatchIntoAppliedBuffer @ 0x1400662B0 applies them
    // from the bottom up); without a whole file under it, it does not read.
    std::optional<ArchiveFile> GameFileSystem::OpenFrom(int archive, const std::string& name) const
    {
        if (archive < 0 || archive >= (int)m_archives.size() || !m_archives[archive].handle)
            return std::nullopt;
        std::optional<ArchiveFile> file = OpenLiveFile(*m_archives[archive].handle, name);
        if (!file || !PatchesApply() || !file->IsPatch())
            return file;
        const std::vector<Version> versions = VersionsFrom(m_archives, archive, name);
        if (!EndsWithWholeFile(versions))
            return std::nullopt;
        std::optional<ArchiveFile> whole = m_archives[versions.back().archive].handle->OpenFile(name);
        std::vector<ArchiveFile> patches;
        for (auto version = versions.rbegin() + 1; version != versions.rend(); ++version)
            patches.push_back(std::move(*m_archives[version->archive].handle->OpenFile(name)));
        whole->ApplyPatches(std::move(patches));
        return whole;
    }

    std::optional<std::vector<uint8_t>> GameFileSystem::ReadFrom(int archive, const std::string& name) const
    {
        std::optional<ArchiveFile> file = OpenFrom(archive, name);
        return file ? ReadOpened(*file, file->Size()) : std::nullopt;
    }

    std::optional<std::vector<uint8_t>> GameFileSystem::ReadHead(int archive, const std::string& name, uint32_t bytes) const
    {
        std::optional<ArchiveFile> file = OpenFrom(archive, name);
        return file ? ReadOpened(*file, std::min(file->Size(), bytes)) : std::nullopt;
    }

    std::optional<uint32_t> GameFileSystem::FileSize(int archive, const std::string& name) const
    {
        const std::optional<ArchiveFile> file = OpenFrom(archive, name);
        return file ? std::optional(file->Size()) : std::nullopt;
    }

    int GameFileSystem::FindEntry(const std::string& name) const
    {
        BuildIndex();
        auto it = m_byName.find(NormalizeName(name));
        return it == m_byName.end() ? -1 : it->second;
    }
}
