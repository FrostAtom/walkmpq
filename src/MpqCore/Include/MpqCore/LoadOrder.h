#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace mpq
{
    // The clients whose rules WalkMPQ follows; a folder is told apart by the archives of its Data.
    enum class ClientRelease : uint8_t
    {
        Wotlk,   // 3.3.5a (12340), Wow.exe
        Mop,     // 5.4.8 (18414), Wow-64.exe
    };

    inline constexpr uint32_t kMopBuild = 18414;

    enum class ArchiveKind : uint8_t
    {
        Base,
        Locale,
        Patch,
        PatchWild,
        Alternate,
        Update,
        UpdateCache,
    };

    struct ArchiveEntry
    {
        std::filesystem::path path;
        std::string relative;
        int priority = 0;
        ArchiveKind kind = ArchiveKind::Base;
        bool exists = false;
    };

    const char* ToString(ArchiveKind kind);
    const char* ToString(ClientRelease release);

    ClientRelease DetectRelease(const std::filesystem::path& root);

    std::vector<std::string> InstalledLocales(const std::filesystem::path& root);

    std::string ResolveLocale(const std::filesystem::path& root, std::string_view requested);

    // Wow.exe 3.3.5a (12340) OpenArchives() @ 0x405DD0, Wow-64.exe 5.4.8 (18414) OpenArchives @ 0x140009680: result sorted
    // by priority descending (= lookup order), missing archives kept with exists = false.
    std::vector<ArchiveEntry> BuildLoadOrder(const std::filesystem::path& root, ClientRelease release, const std::string& locale);
}
