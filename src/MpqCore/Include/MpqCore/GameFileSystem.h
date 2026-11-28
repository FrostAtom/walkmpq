#pragma once

#include "MpqCore/LoadOrder.h"
#include "MpqCore/MpqArchive.h"

#include <atomic>
#include <optional>
#include <string>
#include <vector>

#include <boost/container/small_vector.hpp>
#include <boost/unordered/unordered_flat_map.hpp>

namespace mpq
{
    struct OpenedArchive
    {
        ArchiveEntry entry;
        std::optional<MpqArchive> handle;
        std::string error;
        uint32_t fileCount = 0;
    };

    struct FileEntry
    {
        std::string name;
        uint32_t size = 0;
        int archive = -1;
        int shadowed = 0;
    };

    struct ProgressInfo
    {
        std::atomic<int> current{ 0 };
        std::atomic<int> total{ 0 };
        std::atomic<const char*> stage{ "" };
    };

    using ArchiveIndices = boost::container::small_vector<int, 8>;

    // Merged read-only view over the game's archives with the precedence of the client's Wow.exe 3.3.5a or Wow-64.exe 5.4.8.
    class GameFileSystem
    {
    public:
        GameFileSystem() = default;
        ~GameFileSystem();
        GameFileSystem(const GameFileSystem&) = delete;
        GameFileSystem& operator=(const GameFileSystem&) = delete;

        bool Open(const std::filesystem::path& root, std::string locale = {}, ProgressInfo* progress = nullptr);
        void OpenArchive(const ArchiveSource& source);
        void Close();

        void BuildIndex(ProgressInfo* progress = nullptr) const;

        bool IsOpen() const;
        const std::filesystem::path& Root() const { return m_root; }
        const std::string& Locale() const { return m_locale; }
        // One archive opened alone reads with the 3.3.5a rules.
        ClientRelease Release() const { return m_release; }
        const std::vector<OpenedArchive>& Archives() const { return m_archives; }
        const std::vector<FileEntry>& Files() const;
        const std::vector<std::string>& DeletedNames() const;
        const std::vector<std::string>& OtherLocaleNames() const { return m_otherLocales; }
        const std::vector<ArchiveRecord>& UnnamedRecords() const;
        uint32_t UnnamedCount() const { return m_unnamedCount; }

        bool Exists(const std::string& name) const { return FindArchive(name) >= 0; }
        int FindArchive(const std::string& name) const;
        int FindDeletion(const std::string& name) const;
        ArchiveIndices FindAllArchives(const std::string& name) const;
        std::vector<ChainEntry> ChainEntries(const std::string& name) const;
        std::string NotFoundMessage(const std::string& name) const;
        std::optional<ArchiveFile> OpenFrom(int archive, const std::string& name) const;
        std::optional<std::vector<uint8_t>> Read(const std::string& name) const;
        std::optional<std::vector<uint8_t>> ReadFrom(int archive, const std::string& name) const;
        std::optional<std::vector<uint8_t>> ReadHead(int archive, const std::string& name, uint32_t bytes) const;
        std::optional<uint32_t> FileSize(int archive, const std::string& name) const;

        int FindEntry(const std::string& name) const;

        static std::string NormalizeName(std::string name);

    private:
        void SortIndex() const;
        bool PatchesApply() const;

        std::filesystem::path m_root;
        std::string m_locale;
        ClientRelease m_release = ClientRelease::Wotlk;
        std::vector<OpenedArchive> m_archives;
        std::vector<std::string> m_otherLocales;
        mutable std::vector<ArchiveRecord> m_unnamed;
        uint32_t m_unnamedCount = 0;
        mutable bool m_indexed = false;
        mutable std::vector<FileEntry> m_files;
        mutable std::vector<std::string> m_deleted;
        mutable boost::unordered_flat_map<std::string, int> m_byName;
    };
}
