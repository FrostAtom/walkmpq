#include "MpqCore/LoadOrder.h"
#include "MpqCore/Strings.h"

#include <charconv>

namespace fs = std::filesystem;

namespace mpq
{
    namespace
    {
        enum BaseType { Regular = 1, Expansion = 2, Alternate = 3, Streaming = 4 };
        enum LayoutFlag { SplitLayout = 1, RetailLayout = 2 };

        struct BaseArchive
        {
            const char* name;
            int type;
            int layouts;
        };

        // Wow.exe 3.3.5a archive table @ 0xAB6168, in table order (priority 63 downwards).
        constexpr BaseArchive kBaseTable[] = {
            { "alternate.MPQ",                   Alternate, SplitLayout | RetailLayout },
            { "interface.MPQ",                   Regular,   SplitLayout },
            { "misc.MPQ",                        Regular,   SplitLayout },
            { "model.MPQ",                       Regular,   SplitLayout },
            { "texture.MPQ",                     Regular,   SplitLayout },
            { "terrain.MPQ",                     Regular,   SplitLayout },
            { "wmo.MPQ",                         Regular,   SplitLayout },
            { "sound.MPQ",                       Regular,   SplitLayout },
            { "fonts.MPQ",                       Regular,   SplitLayout },
            { "dbc.MPQ",                         Regular,   SplitLayout },
            { "speech.MPQ",                      Regular,   SplitLayout },
            { "expansionloc.MPQ",                Expansion, SplitLayout },
            { "lichkingloc.MPQ",                 Expansion, SplitLayout },
            { "expansionspeech.MPQ",             Expansion, SplitLayout },
            { "lichkingspeech.MPQ",              Expansion, SplitLayout },
            { "expansion.MPQ",                   Expansion, SplitLayout | RetailLayout },
            { "lichking.MPQ",                    Expansion, SplitLayout | RetailLayout },
            { "common.MPQ",                      Regular,   RetailLayout },
            { "common-2.MPQ",                    Expansion, RetailLayout },
            { "****\\locale-****.MPQ",           Regular,   RetailLayout },
            { "****\\speech-****.MPQ",           Regular,   RetailLayout },
            { "****\\expansion-locale-****.MPQ", Expansion, RetailLayout },
            { "****\\lichking-locale-****.MPQ",  Expansion, RetailLayout },
            { "****\\expansion-speech-****.MPQ", Expansion, RetailLayout },
            { "****\\lichking-speech-****.MPQ",  Expansion, RetailLayout },
            { "development.MPQ",                 Expansion, SplitLayout },
            { "streaming.MPQ",                   Streaming, SplitLayout },
            { "streamingloc.MPQ",                Streaming, SplitLayout },
        };

        // Wow-64.exe 5.4.8 archive table @ 0x141181270 without the development rows (flag 4) and alternate.MPQ (flag 2): the client
        // opens alternate.MPQ only with overrideArchive, which defaults to 1 for zhCN alone (InitLocaleAndOverrideCVar @ 0x1400028B0).
        // The locale rows (flag 0x20, OpenLocaleArchives @ 0x140009250) come before the base rows (OpenBaseArchives @ 0x140009430).
        constexpr const char* kMopLocaleTable[] = {
            "****\\locale-****.MPQ",
            "****\\speech-****.MPQ",
            "****\\expansion1-speech-****.MPQ",
            "****\\expansion2-speech-****.MPQ",
            "****\\expansion3-speech-****.MPQ",
            "****\\expansion4-speech-****.MPQ",
        };

        constexpr const char* kMopBaseTable[] = {
            "misc.MPQ", "texture.MPQ", "itemtexture.MPQ", "model.MPQ", "world.MPQ", "interface.MPQ", "sound.MPQ",
            "expansion1.MPQ", "expansion2.MPQ", "expansion3.MPQ", "expansion4.MPQ", "signaturefile.MPQ",
        };

        constexpr int kMopTopPriority = 256;

        const char* const kKindNames[] = { "base", "locale", "patch", "patch-wild", "alternate", "update", "update-cache" };
        static_assert(std::size(kKindNames) == (size_t)ArchiveKind::UpdateCache + 1);
        const char* const kReleaseNames[] = { "3.3.5a (12340)", "5.4.8 (18414)" };
        static_assert(std::size(kReleaseNames) == (size_t)ClientRelease::Mop + 1);

        std::string ReplaceLocale(std::string s, const std::string& locale)
        {
            for (size_t pos = s.find("****"); pos != std::string::npos; pos = s.find("****"))
                s.replace(pos, 4, locale);
            return s;
        }

        std::vector<std::string> ListWildcard(const fs::path& root, const std::string& relDir, const std::string& pattern)
        {
            std::vector<std::string> out;
            std::wstring search = (root / relDir / fs::path(pattern)).wstring();

            WIN32_FIND_DATAW fd{};
            HANDLE h = FindFirstFileExW(search.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
            if (h == INVALID_HANDLE_VALUE)
                return out;
            do
            {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                    out.push_back(relDir + PathToUtf8(fd.cFileName));
            } while (FindNextFileW(h, &fd));
            FindClose(h);
            return out;
        }

        ArchiveEntry MakeEntry(const fs::path& root, std::string relative, int priority, ArchiveKind kind)
        {
            ArchiveEntry e;
            e.path = root / fs::path(relative);
            e.relative = std::move(relative);
            e.priority = priority;
            e.kind = kind;
            e.exists = fs::is_regular_file(e.path);
            return e;
        }

        std::vector<ArchiveEntry> BuildWotlkLoadOrder(const fs::path& root, const std::string& locale)
        {
            std::vector<ArchiveEntry> result;

            const bool retail = fs::is_regular_file(root / "Data" / "common.MPQ");
            const int layout = retail ? RetailLayout : SplitLayout;
            const std::string loc = retail ? locale : "----";
            const std::string locDir = "Data\\" + loc + "\\";

            // OpenSplitUpdateArchive @ 0x405AB0: wildcard patches sorted with -SStrCmpI, then patch.MPQ / patch-<loc>.MPQ;
            // the list is walked from its end, priorities 64 upwards, only opened archives consume a slot.
            std::vector<std::string> patches = ListWildcard(root, "Data\\", "patch-?.MPQ");
            std::vector<std::string> locPatches = ListWildcard(root, locDir, "patch-" + loc + "-?.MPQ");
            patches.insert(patches.end(), locPatches.begin(), locPatches.end());
            std::stable_sort(patches.begin(), patches.end(),
                             [](const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) > 0; });
            const size_t firstNamedPatch = patches.size();
            patches.push_back("Data\\patch.MPQ");
            patches.push_back(locDir + "patch-" + loc + ".MPQ");

            int prio = 64;
            auto pushCountingOpened = [&](std::string rel, ArchiveKind kind) {
                ArchiveEntry e = MakeEntry(root, std::move(rel), prio, kind);
                if (e.exists)
                    ++prio;
                result.push_back(std::move(e));
            };
            for (size_t i = patches.size(); i-- > 0;)
                pushCountingOpened(patches[i], i >= firstNamedPatch ? ArchiveKind::Patch : ArchiveKind::PatchWild);

            for (const auto& b : kBaseTable)
                if (b.type == Alternate)
                    pushCountingOpened("Data\\" + ReplaceLocale(b.name, loc), ArchiveKind::Alternate);

            int slot = 63;
            for (const auto& b : kBaseTable)
            {
                if (b.type == Alternate || b.type == Streaming)
                    continue;
                if (b.layouts & layout)
                {
                    ArchiveKind kind = std::strstr(b.name, "****") ? ArchiveKind::Locale : ArchiveKind::Base;
                    result.push_back(MakeEntry(root, "Data\\" + ReplaceLocale(b.name, loc), slot, kind));
                }
                --slot;
            }

            std::stable_sort(result.begin(), result.end(),
                             [](const ArchiveEntry& a, const ArchiveEntry& b) { return a.priority > b.priority; });
            return result;
        }

        // ParseUpdateBuild @ 0x14001F0E0 reads the number in place of '*'; InsertUpdateArchiveSorted @ 0x14001EFD0 drops builds
        // past the client's own and repeats, and keeps the rest newest first.
        std::vector<uint32_t> UpdateBuilds(const fs::path& root, const std::string& relDir, const std::string& stem)
        {
            std::vector<uint32_t> builds;
            for (const std::string& relative : ListWildcard(root, relDir, stem + "*.MPQ"))
            {
                const std::string_view leaf = std::string_view(relative).substr(relDir.size());
                const std::string_view digits = leaf.substr(stem.size());
                uint32_t build = 0;
                const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), build);
                if (error != std::errc() || !EqualsI(std::string_view(end, digits.data() + digits.size()), ".mpq") || build > kMopBuild)
                    continue;
                if (std::find(builds.begin(), builds.end(), build) == builds.end())
                    builds.push_back(build);
            }
            std::sort(builds.begin(), builds.end(), std::greater<>());
            return builds;
        }

        // OpenUpdateArchive @ 0x140005100: the patch cache Data\Cache\... of a build at P, its wow-update archive at P - 1. The client
        // creates a missing cache and writes each patched file it reads into the cache of its top patch, so the cache, above its update,
        // gives the whole file from then on.
        void PushUpdates(std::vector<ArchiveEntry>& result, const fs::path& root, int& prio, const std::string& updateDir, const std::string& set,
                         const std::string& cacheStem)
        {
            const std::string stem = "wow-update-" + set + "-";
            for (const uint32_t build : UpdateBuilds(root, updateDir, stem))
            {
                result.push_back(MakeEntry(root, fmt::format("{}{}.MPQ", cacheStem, build), prio--, ArchiveKind::UpdateCache));
                result.push_back(MakeEntry(root, fmt::format("{}{}{}.MPQ", updateDir, stem, build), prio--, ArchiveKind::Update));
            }
        }

        // OpenArchives @ 0x140009680: locale updates, locale archives, base updates, base archives, priorities from 256 down.
        std::vector<ArchiveEntry> BuildMopLoadOrder(const fs::path& root, const std::string& locale)
        {
            std::vector<ArchiveEntry> result;
            int prio = kMopTopPriority;
            const std::string locDir = "Data\\" + locale + "\\";
            PushUpdates(result, root, prio, locDir, locale, "Data\\Cache\\" + locale + "\\patch-" + locale + "-");
            for (const char* name : kMopLocaleTable)
                result.push_back(MakeEntry(root, "Data\\" + ReplaceLocale(name, locale), prio--, ArchiveKind::Locale));
            PushUpdates(result, root, prio, "Data\\", "base", "Data\\Cache\\patch-base-");
            for (const char* name : kMopBaseTable)
                result.push_back(MakeEntry(root, std::string("Data\\") + name, prio--, ArchiveKind::Base));
            return result;
        }
    }

    const char* ToString(ArchiveKind kind)
    {
        return kKindNames[(size_t)kind];
    }

    const char* ToString(ClientRelease release)
    {
        return kReleaseNames[(size_t)release];
    }

    // world.MPQ is one of the base archives of 5.x and of none of the 3.3.5a layouts.
    ClientRelease DetectRelease(const fs::path& root)
    {
        return fs::is_regular_file(root / "Data" / "world.MPQ") ? ClientRelease::Mop : ClientRelease::Wotlk;
    }

    std::vector<std::string> InstalledLocales(const fs::path& root)
    {
        std::vector<std::string> locales;
        std::error_code ec;
        for (const auto& it : fs::directory_iterator(root / "Data", ec))
        {
            std::string name = PathToUtf8(it.path().filename());
            if (it.is_directory() && name.size() == 4 && fs::is_regular_file(it.path() / ("locale-" + name + ".MPQ")))
                locales.push_back(std::move(name));
        }
        return locales;
    }

    std::string ResolveLocale(const fs::path& root, std::string_view requested)
    {
        const std::vector<std::string> installed = InstalledLocales(root);
        if (requested.empty())
            return installed.empty() ? std::string() : installed.front();
        const auto it = std::find_if(installed.begin(), installed.end(), [&](const std::string& locale) { return EqualsI(locale, requested); });
        if (it == installed.end())
            throw std::invalid_argument(fmt::format("no locale {} under {}: installed: {}", requested, PathToUtf8(root / "Data"), installed.empty() ? "none" : boost::algorithm::join(installed, ", ")));
        return *it;
    }

    std::vector<ArchiveEntry> BuildLoadOrder(const fs::path& root, ClientRelease release, const std::string& locale)
    {
        return release == ClientRelease::Mop ? BuildMopLoadOrder(root, locale) : BuildWotlkLoadOrder(root, locale);
    }
}
