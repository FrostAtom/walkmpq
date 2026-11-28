#pragma once

// The vcpkg StormLib is an ANSI build; MpqCore is compiled with /UUNICODE so TCHAR here matches the library.
#include <StormLib.h>
static_assert(sizeof(TCHAR) == 1, "StormLib must see narrow TCHAR to match the prebuilt library");

#include "MpqCore/MpqArchive.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

// Public symbols of the static library that StormLib.h leaves out.
bool VerifyDataBlockHash(void* pvDataBlock, DWORD cbDataBlock, LPBYTE expected_md5);
ULONGLONG FileOffsetFromMpqOffset(TMPQArchive* ha, ULONGLONG MpqOffset);

namespace mpq
{
    inline TMPQArchive& Native(void* handle)
    {
        return *static_cast<TMPQArchive*>(handle);
    }

    bool ReadStream(TMPQArchive& archive, uint64_t position, std::span<uint8_t> into);
    TMPQHeader RawHeader(TMPQArchive& archive);

    using BlockTable = std::unique_ptr<TMPQBlock, decltype(&std::free)>;
    BlockTable LoadBlocks(TMPQArchive& archive);

    bool MendPackedTables(TMPQArchive& archive);
    bool FileTablesLoaded(TMPQArchive& archive);
    uint64_t TableBytesPastEnd(TMPQArchive& archive);

    void RequirePlainPath(const std::filesystem::path& path);
    void RequireSoundArchiveFile(const std::filesystem::path& path, DWORD flags);

    bool HasStoredFile(void* archive, const char* name);
    bool NameFitsPatchChain(void* archive, std::string_view name);
    void RequireSafePrefixSearch(void* base, const std::filesystem::path& basePath, const std::filesystem::path& patchPath);
    bool PatchIsSafeToApply(std::span<const uint8_t> patch, uint64_t largestFile);
    // MPQ_PATCH_HEADER up to the end of its MD5 block.
    constexpr size_t kPatchMd5HeadBytes = 0x38;
    std::optional<PatchMd5> ReadPatchMd5(std::span<const uint8_t> head);

    bool CanCopyWhenCompacting(TMPQArchive& archive, TFileEntry& entry);

    uint32_t DeclaredSectorSize(const TMPQArchive& archive);
    uint32_t SectorSizeOfFile(TMPQArchive& archive, const TFileEntry& entry);
    uint32_t SectorSizeOfOpenFile(void* handle);
    bool ReadFileBytes(void* file, void* into, DWORD bytes, DWORD* got);
    bool SectorComesOutWhole(TMPQFile* file, uint32_t sector);

    struct FilesInOtherSectors
    {
        uint32_t count = 0;
        uint32_t sectorSize = 0;
    };

    FilesInOtherSectors FindFilesInOtherSectors(TMPQArchive& archive);

    // ReadMpqSectors and AllocateSectorBuffer go by the sector size of the archive, which has one file's worth of truth at a time.
    class SectorSizeScope
    {
    public:
        SectorSizeScope(TMPQArchive& archive, uint32_t sectorSize) : m_archive(archive), m_kept(archive.dwSectorSize)
        {
            if (sectorSize != m_kept)
                m_archive.dwSectorSize = sectorSize;
        }
        ~SectorSizeScope()
        {
            if (m_archive.dwSectorSize != m_kept)
                m_archive.dwSectorSize = m_kept;
        }
        SectorSizeScope(const SectorSizeScope&) = delete;
        SectorSizeScope& operator=(const SectorSizeScope&) = delete;

    private:
        TMPQArchive& m_archive;
        uint32_t m_kept;
    };
}
