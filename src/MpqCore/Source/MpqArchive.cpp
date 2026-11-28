#include "StormGuards.h"

#include "MpqCore/MpqArchive.h"
#include "MpqCore/Strings.h"

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <utility>

#include <boost/container/small_vector.hpp>
#include <boost/unordered/unordered_flat_map.hpp>
#include <boost/unordered/unordered_flat_set.hpp>

namespace fs = std::filesystem;

// Public symbols of the static library that StormLib.h leaves out.
DWORD SSignFileCreate(TMPQArchive* ha);
DWORD SSignFileFinish(TMPQArchive* ha);
void AllocateFileName(TMPQArchive* ha, TFileEntry* pFileEntry, const char* szFileName);
TMPQHash* GetFirstHashEntry(TMPQArchive* ha, const char* szFileName);
TMPQHash* GetNextHashEntry(TMPQArchive* ha, TMPQHash* pFirstHash, TMPQHash* pHash);
TFileEntry* GetFileEntryLocale(TMPQArchive* ha, const char* szFileName, LCID lcFileLocale, LPDWORD PtrHashIndex);
DWORD SAttrLoadAttributes(TMPQArchive* ha);

namespace mpq
{
    namespace
    {
        constexpr DWORD kNoServiceFilesFlags = MPQ_OPEN_NO_LISTFILE | MPQ_OPEN_NO_ATTRIBUTES;
        constexpr DWORD kNoNamesOpenFlags = STREAM_FLAG_READ_ONLY | kNoServiceFilesFlags;

        constexpr DWORD kStorageFlags = MPQ_FILE_COMPRESS | MPQ_FILE_IMPLODE | MPQ_FILE_SINGLE_UNIT | MPQ_FILE_ENCRYPTED | MPQ_FILE_KEY_V2 | MPQ_FILE_SECTOR_CRC;
        constexpr DWORD kInternalFileFlags = MPQ_FILE_COMPRESS | MPQ_FILE_SECTOR_CRC;

        // IsIncrementalPatchFile looks at the first SFileWriteFile only and needs 100 bytes, so a file with BSD0 at 0x40 written in one piece would lose its data.
        constexpr size_t kPlainHeadBytes = kPatchHeadBytes - 1;
        constexpr size_t kWriteChunk = 1 << 16;

        struct RawPartCheck
        {
            RawPart part;
            DWORD what;
        };

        constexpr RawPartCheck kRawPartChecks[] = {
            { RawPart::Header, SFILE_VERIFY_MPQ_HEADER },
            { RawPart::Het, SFILE_VERIFY_HET_TABLE },
            { RawPart::Bet, SFILE_VERIFY_BET_TABLE },
            { RawPart::HiBlockTable, SFILE_VERIFY_HIBLOCK_TABLE },
        };

        struct VerdictBit
        {
            bool FileVerification::*field;
            DWORD bit;
        };

        constexpr VerdictBit kVerdictBits[] = {
            { &FileVerification::openFailed, VERIFY_OPEN_ERROR },
            { &FileVerification::readFailed, VERIFY_READ_ERROR },
            { &FileVerification::sectorCrcFailed, VERIFY_FILE_SECTOR_CRC_ERROR },
            { &FileVerification::crcFailed, VERIFY_FILE_CHECKSUM_ERROR },
            { &FileVerification::md5Failed, VERIFY_FILE_MD5_ERROR },
            { &FileVerification::rawMd5Failed, VERIFY_FILE_RAW_MD5_ERROR },
            { &FileVerification::hasSectorCrc, VERIFY_FILE_HAS_SECTOR_CRC },
            { &FileVerification::hasCrc, VERIFY_FILE_HAS_CHECKSUM },
            { &FileVerification::hasMd5, VERIFY_FILE_HAS_MD5 },
            { &FileVerification::hasRawMd5, VERIFY_FILE_HAS_RAW_MD5 },
        };

        // SFileSetLocale is process-wide: it is taken only for a nonzero locale, so GameFileSystem::BuildIndex, which reads in parallel, never touches it.
        class LocaleScope
        {
        public:
            explicit LocaleScope(uint32_t locale) : m_active(locale != 0)
            {
                if (m_active)
                    SFileSetLocale(locale);
            }
            ~LocaleScope()
            {
                if (m_active)
                    SFileSetLocale(0);
            }
            LocaleScope(const LocaleScope&) = delete;
            LocaleScope& operator=(const LocaleScope&) = delete;

        private:
            bool m_active;
        };

        bool HasSlash(std::string_view name)
        {
            return name.find('/') != std::string_view::npos;
        }

        bool HasSemicolon(std::string_view line)
        {
            return line.find(';') != std::string_view::npos;
        }

        // GetPatchFileName of StormLib, which is static.
        std::string NameInChainLink(const TMPQArchive& link, std::string_view name)
        {
            constexpr std::string_view kOldWorld = "OldWorld\\";
            if (!(link.dwFlags & MPQ_FLAG_PATCH) || !link.pPatchPrefix)
                return std::string(name);
            if (StartsWithI(name, kOldWorld))
                name.remove_prefix(kOldWorld.size());
            return std::string(link.pPatchPrefix->szPatchPrefix) + std::string(name);
        }

        // HashStringSlash keeps '/', so in the hash table an entry a foreign tool named with it answers only to that spelling; SFileOpenFileEx falls back to the neutral variant.
        std::string EntrySpelling(void* archive, const EntryKey& key)
        {
            const std::string exact(key.name);
            if (HasSlash(exact))
            {
                const LocaleScope locale(key.locale);
                HANDLE file = nullptr;
                if (SFileOpenFileEx(archive, exact.c_str(), SFILE_OPEN_FROM_MPQ, &file))
                {
                    DWORD opened = 0;
                    SFileGetFileInfo(file, SFileInfoLocale, &opened, sizeof(opened), nullptr);
                    SFileCloseFile(file);
                    if (opened == key.locale)
                        return exact;
                }
            }
            return StoredName(exact);
        }

        std::string StormFailure(std::string_view what, DWORD error)
        {
            return fmt::format("{}: {}", what, ErrorText(error));
        }

        BlockMap ReadBlockMap(TFileStream* stream)
        {
            DWORD bytes = 0;
            FileStream_GetBitmap(stream, nullptr, 0, &bytes);
            std::vector<uint8_t> buffer(bytes);
            if (bytes < sizeof(TStreamBitmap) || !FileStream_GetBitmap(stream, buffer.data(), bytes, nullptr))
                return {};
            TStreamBitmap info;
            std::memcpy(&info, buffer.data(), sizeof(info));
            BlockMap map;
            map.blockSize = info.BlockSize;
            map.blocks = info.BlockCount;
            map.bits.assign(buffer.begin() + sizeof(info), buffer.end());
            for (uint32_t block = 0; block < map.blocks; ++block)
                map.missing += map.Holds(block) ? 0 : 1;
            return map;
        }

        // LoadAnyHashTable and LoadBlockTable answer ERROR_FILE_CORRUPT for any table they could not read.
        std::string MissingBlocksText(const BlockMap& map)
        {
            return fmt::format("{} of its {} blocks are not downloaded", map.missing, map.blocks);
        }

        [[noreturn]] void ThrowOpenFailure(const fs::path& path, DWORD flags)
        {
            const DWORD error = GetLastError();
            std::error_code ec;
            if (fs::is_directory(path, ec))
                throw ArchiveError(Failure::BadUsage, fmt::format("{} is a folder, not an archive", PathToUtf8(path)));
            const std::string what = fmt::format("cannot open archive {}", PathToUtf8(path));
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                throw ArchiveError(Failure::NotFound, StormFailure(what, error));
            if (!(flags & STREAM_FLAG_READ_ONLY) && (error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED || error == ERROR_WRITE_PROTECT))
                throw ArchiveError(Failure::WriteFailed, StormFailure(what, error));
            const std::unique_ptr<TFileStream, decltype(&FileStream_Close)> stream(FileStream_OpenFile(PathToUtf8(path).c_str(), (flags & STREAM_FLAGS_MASK) | STREAM_FLAG_READ_ONLY | STREAM_FLAG_USE_BITMAP), FileStream_Close);
            const BlockMap map = stream ? ReadBlockMap(stream.get()) : BlockMap{};
            if (map.missing != 0)
                throw ArchiveError(Failure::DecodeFailed, fmt::format("{}: {}, and its tables are among them", what, MissingBlocksText(map)));
            throw ArchiveError(Failure::DecodeFailed, StormFailure(what, error));
        }

        // VerifyRawMpqData reads one MD5 per chunk behind the data.
        uint64_t WithRawSums(const TMPQArchive& archive, uint64_t bytes)
        {
            const uint32_t chunk = archive.pHeader->dwRawChunkSize;
            return chunk == 0 || bytes == 0 ? bytes : bytes + ((bytes - 1) / chunk + 1) * MD5_DIGEST_SIZE;
        }

        [[noreturn]] void ThrowBlockMap(const fs::path& path)
        {
            throw ArchiveError(Failure::BadUsage, fmt::format("{} ends with a map of downloaded blocks, which StormLib only reads: copy its files into a new archive with create and copy", PathToUtf8(path)));
        }

        [[noreturn]] void ThrowFilesInOtherSectors(const fs::path& path, uint32_t declared, const FilesInOtherSectors& found)
        {
            throw ArchiveError(Failure::BadUsage, fmt::format("{} declares sectors of {} bytes and keeps {} of its files in sectors of {}: it can only be read and copied from", PathToUtf8(path), declared, found.count, found.sectorSize));
        }

        // SListFileCreateNodeForAllLocales walks the whole hash table for every name, which takes minutes on the archive of a client.
        class NameBinder
        {
        public:
            explicit NameBinder(TMPQArchive& archive) : m_archive(&archive)
            {
                if (!archive.pHashTable)
                    return;
                const DWORD slots = archive.dwFlags & MPQ_FLAG_HASH_TABLE_CUT ? archive.dwRealHashTableSize / sizeof(TMPQHash) : archive.pHeader->dwHashTableSize;
                for (const TMPQHash& hash : std::span<const TMPQHash>(archive.pHashTable, slots))
                    if (MPQ_BLOCK_INDEX(&hash) < archive.dwFileTableSize)
                        m_blocks[KeyOf(hash.dwHashCheck1, hash.dwHashCheck2)].push_back(MPQ_BLOCK_INDEX(&hash));
            }

            void Bind(std::string_view name)
            {
                ForEachEntryOf(name, [&](TFileEntry* entry) { AllocateFileName(m_archive, entry, m_name.c_str()); });
            }

            bool Knows(std::string_view name)
            {
                bool known = false;
                ForEachEntryOf(name, [&](TFileEntry*) { known = true; });
                return known;
            }

        private:
            template <class Visit>
            void ForEachEntryOf(std::string_view name, Visit&& visit)
            {
                m_name.assign(name);
                const char* const text = m_name.c_str();
                // MPQ_HASH_NAME_A and MPQ_HASH_NAME_B of StormCommon.h.
                constexpr DWORD kHashNameA = 0x100;
                constexpr DWORD kHashNameB = 0x200;
                const auto found = m_blocks.find(KeyOf(m_archive->pfnHashString(text, kHashNameA), m_archive->pfnHashString(text, kHashNameB)));
                if (found != m_blocks.end())
                {
                    for (const uint32_t block : found->second)
                        visit(m_archive->pFileTable + block);
                }
                else if (m_archive->pHetTable)
                {
                    if (TFileEntry* const entry = GetFileEntryLocale(m_archive, text, 0, nullptr))
                        visit(entry);
                }
            }

            static uint64_t KeyOf(uint32_t nameA, uint32_t nameB)
            {
                return (uint64_t)nameA << 32 | nameB;
            }

            TMPQArchive* m_archive;
            std::string m_name;
            boost::unordered_flat_map<uint64_t, boost::container::small_vector<uint32_t, 2>> m_blocks;
        };

        std::vector<NameBinder> BindersOfChain(TMPQArchive& first)
        {
            std::vector<NameBinder> binders;
            for (TMPQArchive* one = &first; one; one = one->haPatch)
                binders.emplace_back(*one);
            return binders;
        }

        // SFileAddListFile splits (listfile) at line ends only, while old archives also separate names by ';', as the client's own reading does. HashStringSlash keeps '/', which the client hashes as '\'. AllocateFileName keeps the first name that an entry gets, so the lines as they are go first.
        void BindNamesOfText(std::span<NameBinder> binders, std::string_view text)
        {
            const auto bind = [&](std::string_view name) {
                for (NameBinder& binder : binders)
                    binder.Bind(name);
            };
            const auto bindStoredSpelling = [&](std::string_view name) {
                if (HasSlash(name))
                    bind(StoredName(name));
            };
            ForEachPart(text, "\r\n", bind);
            ForEachPart(text, "\r\n", [&](std::string_view line) {
                bindStoredSpelling(line);
                if (HasSemicolon(line))
                    ForEachPart(line, ";", [&](std::string_view part) {
                        bind(part);
                        bindStoredSpelling(part);
                    });
            });
        }

        std::string ReadNamesText(const fs::path& file)
        {
            RequireNamesFile(file);
            const std::optional<std::vector<uint8_t>> bytes = ReadDiskFile(file);
            if (!bytes)
                throw ArchiveError(Failure::DecodeFailed, fmt::format("cannot read names file {}", PathToUtf8(file)));
            std::string_view text((const char*)bytes->data(), bytes->size());
            if (text.starts_with("\xEF\xBB\xBF"))
                text.remove_prefix(3);
            return std::string(text);
        }

        // CreateListFileCache takes no more than this, and SFileAddInternalListFile no more than the second of a malformed map.
        constexpr DWORD kLongestListfile = 0xC000000;
        constexpr DWORD kLongestListfileOfMalformedMap = 0x40000;

        std::vector<uint8_t> ReadToTheEnd(void* file)
        {
            constexpr size_t kChunk = 1 << 16;
            std::vector<uint8_t> bytes;
            for (;;)
            {
                const size_t have = bytes.size();
                bytes.resize(have + kChunk);
                DWORD got = 0;
                ReadFileBytes(file, bytes.data() + have, kChunk, &got);
                bytes.resize(have + got);
                if (got < kChunk)
                    return bytes;
            }
        }

        std::vector<uint8_t> ReadOneListfile(TMPQArchive& archive)
        {
            HANDLE file = nullptr;
            if (!SFileOpenFileEx(&archive, LISTFILE_NAME, SFILE_OPEN_BASE_FILE, &file))
                return {};
            const bool malformedMap = (archive.dwFlags & MPQ_FLAG_MALFORMED) && !(archive.dwFlags & MPQ_FLAG_PATCH);
            const bool fits = SFileGetFileSize(file, nullptr) <= (malformedMap ? kLongestListfileOfMalformedMap : kLongestListfile);
            std::vector<uint8_t> bytes = fits ? ReadToTheEnd(file) : std::vector<uint8_t>();
            SFileCloseFile(file);
            return bytes;
        }

        // SFileAddInternalListFile reads one per locale, as BrooDat.mpq has them.
        template <class Visit>
        void ForEachListfileText(TMPQArchive& archive, Visit&& visit)
        {
            const auto readOne = [&] {
                const std::vector<uint8_t> bytes = ReadOneListfile(archive);
                visit(std::string_view((const char*)bytes.data(), bytes.size()));
            };
            if (!archive.pHashTable)
            {
                readOne();
                return;
            }
            TMPQHash* const first = GetFirstHashEntry(&archive, LISTFILE_NAME);
            for (TMPQHash* hash = first; hash; hash = GetNextHashEntry(&archive, first, hash))
            {
                const LocaleScope locale(SFILE_MAKE_LCID(hash->Locale, hash->Platform));
                readOne();
            }
        }

        void BindListedNames(TMPQArchive& first)
        {
            std::vector<NameBinder> binders = BindersOfChain(first);
            for (TMPQArchive* one = &first; one; one = one->haPatch)
                ForEachListfileText(*one, [&](std::string_view text) { BindNamesOfText(binders, text); });
        }

        // SFileAddListFile does this only for an archive with a (listfile), and what opens one of them by name does it too, which leaves the name of an entry to depend on what has been asked before.
        void NameServiceEntries(TMPQArchive& archive)
        {
            constexpr const char* kServiceNames[] = { LISTFILE_NAME, ATTRIBUTES_NAME, SIGNATURE_NAME };
            for (const char* const name : kServiceNames)
            {
                if (!archive.pHashTable)
                {
                    if (TFileEntry* const entry = GetFileEntryLocale(&archive, name, 0, nullptr))
                        AllocateFileName(&archive, entry, name);
                    continue;
                }
                TMPQHash* const first = GetFirstHashEntry(&archive, name);
                for (TMPQHash* hash = first; hash; hash = GetNextHashEntry(&archive, first, hash))
                    AllocateFileName(&archive, archive.pFileTable + MPQ_BLOCK_INDEX(hash), name);
            }
        }

        void LoadAttributes(TMPQArchive& archive)
        {
            const TFileEntry* const entry = GetFileEntryLocale(&archive, ATTRIBUTES_NAME, 0, nullptr);
            if (!entry)
                return;
            const SectorSizeScope sectors(archive, SectorSizeOfFile(archive, *entry));
            SAttrLoadAttributes(&archive);
            archive.dwFileFlags2 = entry->dwFlags;
        }

        void ReadServiceFiles(TMPQArchive& archive, DWORD flags)
        {
            NameServiceEntries(archive);
            if (!(flags & MPQ_OPEN_NO_LISTFILE))
            {
                if (const TFileEntry* const entry = GetFileEntryLocale(&archive, LISTFILE_NAME, 0, nullptr))
                {
                    BindListedNames(archive);
                    archive.dwFileFlags1 = entry->dwFlags;
                }
            }
            if (!(flags & MPQ_OPEN_NO_ATTRIBUTES) && !(archive.dwFlags & MPQ_FLAG_BLOCK_TABLE_CUT))
                LoadAttributes(archive);
        }

        void* OpenHandle(const fs::path& path, DWORD flags)
        {
            RequireSoundArchiveFile(path, flags);
            HANDLE handle = nullptr;
            // Every executable embeds a manifest with activeCodePage UTF-8, which is what StormLib's CreateFileA takes paths in. It would read the service files in the wrong sectors, and before the tables are mended.
            if (!SFileOpenArchive(PathToUtf8(path).c_str(), 0, flags | kNoServiceFilesFlags, &handle))
                ThrowOpenFailure(path, flags);
            TMPQArchive& archive = Native(handle);
            MendPackedTables(archive);
            DWORD streamFlags = 0;
            FileStream_GetFlags(archive.pStream, &streamFlags);
            const bool mayWrite = !(flags & (kNoServiceFilesFlags | MPQ_OPEN_FORCE_MPQ_V1)) && !(streamFlags & STREAM_FLAG_READ_ONLY) && !(archive.dwFlags & MPQ_FLAG_MALFORMED) && FileTablesLoaded(archive);
            ReadServiceFiles(archive, flags);
            // An (attributes) that does not read marks the archive as malformed.
            if (mayWrite && !(archive.dwFlags & MPQ_FLAG_MALFORMED))
                archive.dwFlags &= ~MPQ_FLAG_READ_ONLY;
            return handle;
        }

        // BuildFileTableFromBlockTable leaves out what no hash entry leads to and what starts past the end of the file, so only the block table on disk still shows them.
        struct LostBlocks
        {
            uint32_t orphans = 0;
            uint32_t pastEnd = 0;
        };

        int64_t CountFilesWithoutHashEntry(const TMPQArchive& archive)
        {
            if (!archive.pHashTable)
                return 0;
            std::vector<bool> led(archive.dwFileTableSize);
            for (const TMPQHash& hash : std::span<const TMPQHash>(archive.pHashTable, archive.pHeader->dwHashTableSize))
                if (MPQ_BLOCK_INDEX(&hash) < archive.dwFileTableSize)
                    led[MPQ_BLOCK_INDEX(&hash)] = true;
            int64_t alone = 0;
            for (DWORD i = 0; i < archive.dwFileTableSize; ++i)
                if ((archive.pFileTable[i].dwFlags & MPQ_FILE_EXISTS) && !led[i])
                    ++alone;
            return alone;
        }

        LostBlocks FindLostBlocks(TMPQArchive& archive)
        {
            ULONGLONG streamSize = 0;
            FileStream_GetSize(archive.pStream, &streamSize);
            const auto isPastEnd = [&](uint64_t offset, uint32_t packedSize) { return FileOffsetFromMpqOffset(&archive, offset) + packedSize > streamSize; };
            const std::span<const TFileEntry> files(archive.pFileTable, archive.dwFileTableSize);
            const int64_t inFileTable = std::count_if(files.begin(), files.end(), [](const TFileEntry& entry) { return (entry.dwFlags & MPQ_FILE_EXISTS) != 0; });
            const int64_t inFileTablePastEnd = std::count_if(files.begin(), files.end(), [&](const TFileEntry& entry) { return (entry.dwFlags & MPQ_FILE_EXISTS) && isPastEnd(entry.ByteOffset, entry.dwCmpSize); });

            int64_t existing = 0;
            int64_t existingPastEnd = 0;
            const uint32_t blocks = archive.pHeader->dwBlockTableSize;
            if (const BlockTable table = LoadBlocks(archive))
            {
                std::vector<uint16_t> high(blocks);
                if (ULONGLONG at = archive.MpqPos + archive.pHeader->HiBlockTablePos64; archive.pHeader->HiBlockTablePos64 != 0 && !FileStream_Read(archive.pStream, &at, high.data(), blocks * sizeof(uint16_t)))
                    std::fill(high.begin(), high.end(), 0);
                for (uint32_t i = 0; i < blocks; ++i)
                {
                    const TMPQBlock& block = table.get()[i];
                    if (!(block.dwFlags & MPQ_FILE_EXISTS))
                        continue;
                    ++existing;
                    if (isPastEnd((uint64_t)high[i] << 32 | block.dwFilePos, block.dwCSize))
                        ++existingPastEnd;
                }
            }

            LostBlocks lost;
            // BuildFileTable_HetBet has the files whatever the block table holds, and past that the hash table is what lists and opens them.
            if (archive.pHetTable)
            {
                lost.pastEnd = (uint32_t)inFileTablePastEnd;
                lost.orphans = (uint32_t)(std::max<int64_t>(existing - inFileTable, 0) + CountFilesWithoutHashEntry(archive));
                return lost;
            }
            lost.pastEnd = (uint32_t)existingPastEnd;
            lost.orphans = (uint32_t)std::max<int64_t>(existing - existingPastEnd - (inFileTable - inFileTablePastEnd), 0);
            return lost;
        }

        // SFileMpqNumberOfFiles leaves patch files out, and they hold places in the tables like any other entry.
        uint64_t TakenEntries(void* handle)
        {
            const TMPQArchive& archive = Native(handle);
            const auto exists = [](const TFileEntry& entry) { return (entry.dwFlags & MPQ_FILE_EXISTS) != 0; };
            return (uint64_t)std::count_if(archive.pFileTable, archive.pFileTable + archive.dwFileTableSize, exists) + archive.dwReservedFiles;
        }

        uint8_t LastSectorMask(void* file)
        {
            return (uint8_t) static_cast<TMPQFile*>(file)->dwCompression0;
        }

        template <class T>
        T InfoOr(void* handle, SFileInfoClass what, T otherwise)
        {
            T value{};
            return SFileGetFileInfo(handle, what, &value, sizeof(value), nullptr) ? value : otherwise;
        }

        bool ReadOneByte(void* file, uint64_t position)
        {
            LONG high = (LONG)(position >> 32);
            if (SFileSetFilePointer(file, (LONG)(DWORD)position, &high, FILE_BEGIN) == SFILE_INVALID_POS)
                return false;
            uint8_t byte = 0;
            DWORD got = 0;
            return ReadFileBytes(file, &byte, 1, &got) && got == 1;
        }

        // SSignFileFinish asks QueryMpqSignatureInfo, which flushes an archive that is still changed, so a save that fails recurs until the stack runs out. The signature goes around a save without it.
        bool SaveChanges(void* handle)
        {
            TMPQArchive& archive = Native(handle);
            // SaveMPQTables sets these only for an archive that needs the hi-block table. Left behind, they keep a smaller archive from opening: error 1392 on formats 2 and 3, 10009 on format 4.
            if (archive.dwFlags & MPQ_FLAG_CHANGED)
            {
                archive.pHeader->HiBlockTablePos64 = 0;
                archive.pHeader->HiBlockTableSize64 = 0;
                // LoadExtTable gives SCompDecompress2 the size of a packed HET table with its header, so one that saved less than that does not load, and SaveMPQTables leaves the fields of a table it did not write pointing at what it writes there now.
                if (!archive.pHetTable)
                {
                    archive.pHeader->HetTablePos64 = 0;
                    archive.pHeader->HetTableSize64 = 0;
                    archive.pHeader->BetTablePos64 = 0;
                    archive.pHeader->BetTableSize64 = 0;
                    std::memset(archive.pHeader->MD5_HetTable, 0, MD5_DIGEST_SIZE);
                    std::memset(archive.pHeader->MD5_BetTable, 0, MD5_DIGEST_SIZE);
                }
            }
            if (!(archive.dwFlags & MPQ_FLAG_CHANGED) || archive.dwFileFlags3 == 0)
                return SFileFlushArchive(handle);
            if (archive.dwFlags & MPQ_FLAG_SIGNATURE_NEW)
            {
                const DWORD openFiles = archive.dwFileCount;
                archive.dwFlags |= MPQ_FLAG_SAVING_TABLES;
                const DWORD created = SSignFileCreate(&archive);
                archive.dwFlags &= ~MPQ_FLAG_SAVING_TABLES;
                // A failed write leaves its file handle unfinished, and the count would keep the archive open for good.
                archive.dwFileCount = openFiles;
                if (created != ERROR_SUCCESS)
                {
                    SetLastError(created);
                    return false;
                }
            }
            const DWORD signatureFlags = std::exchange(archive.dwFileFlags3, 0);
            const bool saved = SFileFlushArchive(handle);
            archive.dwFileFlags3 = signatureFlags;
            if (!saved)
                return false;
            const DWORD signedUp = SSignFileFinish(&archive);
            SetLastError(signedUp);
            return signedUp == ERROR_SUCCESS;
        }

        // What asks about a signature flushes an archive that SaveChanges could not save, and that flush must not sign.
        template <class Query>
        auto WithoutSigning(void* handle, Query&& query)
        {
            TMPQArchive& archive = Native(handle);
            SaveChanges(handle);
            const DWORD signatureFlags = std::exchange(archive.dwFileFlags3, 0);
            const auto answer = query();
            archive.dwFileFlags3 = signatureFlags;
            return answer;
        }

        DWORD SignatureBits(void* handle)
        {
            return WithoutSigning(handle, [&] { return InfoOr<DWORD>(handle, SFileMpqSignatures, 0); });
        }

        DWORD AddNames(void* archive, const std::vector<std::string>& names)
        {
            std::vector<const char*> pointers;
            pointers.reserve(names.size());
            for (const std::string& name : names)
                pointers.push_back(name.c_str());
            return SFileAddListFileEntries(archive, pointers.data(), (DWORD)pointers.size());
        }

        // SFileOpenFileEx and DoMPQSearch_FileEntry drop an uncompressed file larger than the archive as a fake one.
        bool IsVisibleFile(const TMPQArchive& archive, const TFileEntry& entry)
        {
            return (entry.dwFlags & MPQ_FILE_EXISTS) && ((entry.dwFlags & MPQ_FILE_COMPRESS_MASK) != 0 || entry.dwFileSize <= archive.FileSize);
        }

        bool HasEntryNamed(TMPQArchive& archive, const std::string& name)
        {
            // DoMPQSearch lists what the hash table has when there is one, whatever HET says.
            if (archive.pHashTable)
            {
                TMPQHash* const first = GetFirstHashEntry(&archive, name.c_str());
                for (TMPQHash* hash = first; hash; hash = GetNextHashEntry(&archive, first, hash))
                    if (IsVisibleFile(archive, archive.pFileTable[MPQ_BLOCK_INDEX(hash)]))
                        return true;
                return false;
            }
            const TFileEntry* const entry = GetFileEntryLocale(&archive, name.c_str(), 0, nullptr);
            return entry && IsVisibleFile(archive, *entry);
        }

        uint32_t CountMissingNames(void* handle)
        {
            TMPQArchive& archive = Native(handle);
            const auto isThere = [&](std::string_view name) { return HasEntryNamed(archive, std::string(name)) || (HasSlash(name) && HasEntryNamed(archive, StoredName(name))); };
            uint32_t missing = 0;
            ForEachListfileText(archive, [&](std::string_view text) {
                ForEachPart(text, "\r\n", [&](std::string_view line) {
                    if (isThere(line))
                        return;
                    if (!HasSemicolon(line))
                        ++missing;
                    else
                        ForEachPart(line, ";", [&](std::string_view part) { missing += isThere(part) ? 0 : 1; });
                });
            });
            return missing;
        }

        void ReadSourceBytes(const FileContent& content, std::span<uint8_t> into)
        {
            for (size_t filled = 0; filled < into.size();)
            {
                const size_t got = content.read(into.subspan(filled));
                if (got == 0)
                    throw ArchiveError(Failure::WriteFailed, fmt::format("the source ended before its {} bytes", content.size));
                filled += got;
            }
        }

        // SFileFinishFile with missing data drops the entry, which is what an exception leaving a half written file wants.
        class NewFile
        {
        public:
            NewFile(void* archive, const std::string& name, uint64_t fileTime, uint32_t size, uint32_t locale, uint32_t flags) : m_name(name)
            {
                // A map kept as .w3x or .scx takes these flags out of SFileCreateFile without a word.
                if (flags & (MPQ_FILE_SINGLE_UNIT | MPQ_FILE_DELETE_MARKER) & ~Native(archive).dwValidFileFlags)
                    throw ArchiveError(Failure::BadUsage, fmt::format("this kind of archive cannot store {} that way", name));
                if (SFileCreateFile(archive, name.c_str(), fileTime, size, locale, flags, &m_file))
                    return;
                const DWORD error = GetLastError();
                const Failure failure = error == ERROR_INVALID_PARAMETER || error == ERROR_INTERNAL_FILE ? Failure::BadUsage : Failure::WriteFailed;
                throw ArchiveError(failure, StormFailure(fmt::format("cannot add {}", name), error));
            }
            ~NewFile()
            {
                if (m_file)
                    SFileFinishFile(m_file);
            }
            NewFile(const NewFile&) = delete;
            NewFile& operator=(const NewFile&) = delete;

            void Write(std::span<const uint8_t> bytes, uint8_t mask)
            {
                if (!SFileWriteFile(m_file, bytes.data(), (DWORD)bytes.size(), mask))
                    throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot write {}", m_name), GetLastError()));
            }

            void Finish()
            {
                HANDLE file = m_file;
                m_file = nullptr;
                if (!SFileFinishFile(file))
                    throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot finish {}", m_name), GetLastError()));
            }

        private:
            HANDLE m_file = nullptr;
            std::string m_name;
        };

        bool HoldsAdpcm(const std::vector<uint8_t>& sectorMasks)
        {
            return std::any_of(sectorMasks.begin(), sectorMasks.end(), IsLossyMask);
        }

        // The packed size of a patch file counts its TPatchInfo.
        uint64_t UnitDataBytes(void* file)
        {
            const DWORD flags = InfoOr<DWORD>(file, SFileInfoFlags, 0);
            return InfoOr<DWORD>(file, SFileInfoCompressedSize, 0) - (flags & MPQ_FILE_PATCH_FILE ? sizeof(TPatchInfo) : 0);
        }

        template <class Visit>
        bool EverySector(std::span<const uint8_t> bytes, uint64_t step, Visit&& visit)
        {
            for (uint64_t at = 0; at < bytes.size(); at += step)
                if (!visit((size_t)(at / step), bytes.subspan((size_t)at, (size_t)std::min<uint64_t>(step, bytes.size() - at))))
                    return false;
            return true;
        }

        // SCompImplode leaves a sector as it was when that is not smaller, and ReadMpqSectors takes a sector as long as its bytes for one stored as it was.
        bool IsImplodedAsBefore(void* file, bool single, std::span<const uint8_t> bytes)
        {
            if (bytes.empty())
                return true;
            if (!ReadOneByte(file, 0))
                return false;
            const DWORD* const offsets = static_cast<const TMPQFile*>(file)->SectorOffsets;
            if (!single && !offsets)
                return false;
            std::vector<uint8_t> scratch;
            return EverySector(bytes, single ? bytes.size() : SectorSizeOfOpenFile(file), [&](size_t index, std::span<const uint8_t> sector) {
                const uint64_t packed = single ? UnitDataBytes(file) : offsets[index + 1] - offsets[index];
                scratch.resize(sector.size() + 0x100);
                int imploded = (int)sector.size();
                SCompImplode(scratch.data(), &imploded, const_cast<uint8_t*>(sector.data()), (int)sector.size());
                return (packed < sector.size()) == (imploded < (int)sector.size());
            });
        }

        // SFileReadFile clears the mask, and only a sector that it decompresses sets it again.
        template <class Visit>
        bool ForEachSectorMask(void* file, uint32_t size, Visit&& visit)
        {
            for (uint64_t position = 0; position < size; position += SectorSizeOfOpenFile(file))
            {
                if (!ReadOneByte(file, position))
                    return false;
                if (!visit(LastSectorMask(file)))
                    return true;
            }
            return true;
        }

        // A write that crosses from the first sector into the next compresses the next one with the first mask, because WriteDataToMpqFile overwrites its argument.
        void WritePortions(NewFile& file, const FileContent& content, std::span<const uint8_t> head, const FileMethod& method, uint32_t sectorSize)
        {
            const uint64_t size = content.size;
            const uint64_t step = IsSingleUnit(method) ? std::max<uint64_t>(size, 1) : sectorSize;
            const auto sectorEnd = [&](uint64_t position) { return std::min(size, (position / step + 1) * step); };
            const auto maskAt = [&](uint64_t position) { return WrittenMask(MaskOfSector(method, position < step), sectorEnd(position) - position / step * step); };
            if (!head.empty())
                file.Write(head, maskAt(0));
            std::vector<uint8_t> buffer(std::min<uint64_t>(kWriteChunk, size - head.size()));
            for (uint64_t written = head.size(); written < size;)
            {
                const bool oneSector = written < step || IsLossy(method);
                const uint64_t room = oneSector ? sectorEnd(written) - written : size - written;
                const std::span<uint8_t> portion(buffer.data(), (size_t)std::min<uint64_t>(buffer.size(), room));
                ReadSourceBytes(content, portion);
                file.Write(portion, maskAt(written));
                written += portion.size();
            }
        }

        // CompressSparse ends a sector with 0xFF and the last bytes when at most three of them follow a run of zeros, and DecompressSparse refuses that as cut off: StormLib cannot read what it wrote, the client can.
        bool EndsInUnreadableSparseRun(std::span<const uint8_t> sector)
        {
            constexpr size_t kZeroRun = 3;
            constexpr size_t kLongestRun = 3;
            for (size_t run = 1; run <= kLongestRun && sector.size() >= run + kZeroRun; ++run)
            {
                const std::span<const uint8_t> end = sector.last(run + kZeroRun);
                if (end[kZeroRun] != 0 && std::all_of(end.begin(), end.begin() + kZeroRun, [](uint8_t byte) { return byte == 0; }))
                    return true;
            }
            return false;
        }

        // SCompCompress takes 0x12 for LZMA, not for bzip2 with zlib.
        uint8_t ReadableSparseMask(uint8_t mask, std::span<const uint8_t> sector)
        {
            if (!EndsInUnreadableSparseRun(sector))
                return mask;
            const uint8_t others = mask & ~MPQ_COMPRESSION_SPARSE;
            return others != 0 && others != MPQ_COMPRESSION_LZMA ? others : MPQ_COMPRESSION_ZLIB;
        }

        // SCompCompress keeps the bits of the steps that made the sector smaller, WriteDataToMpqFile gives it level 4 for ADPCM and Huffman and stores a sector as it was when it did not shrink, and SFileReadFile leaves the mask of such a sector at zero.
        bool IsSectorWrittenWith(const FileMethod& method, bool firstSector, std::span<const uint8_t> sector, uint8_t seen, std::vector<uint8_t>& scratch)
        {
            const uint8_t wanted = MaskOfSector(method, firstSector);
            if (IsLossyMask(wanted))
                return (seen & ~wanted) == 0 && (sector.size() < kSmallestLossySector || AdpcmBits(seen) == AdpcmBits(wanted));
            const uint8_t mask = IsSparse(method) ? ReadableSparseMask(wanted, sector) : wanted;
            if (seen != 0 && (mask == MPQ_COMPRESSION_LZMA ? seen != mask : (seen & ~mask) != 0))
                return false;
            if (mask == 0 || sector.empty())
                return seen == 0;
            scratch.resize(sector.size() + 0x100);
            int packed = (int)sector.size();
            const int level = mask & MPQ_COMPRESSION_HUFFMANN ? 4 : -1;
            SCompCompress(scratch.data(), &packed, const_cast<uint8_t*>(sector.data()), (int)sector.size(), mask, 0, level);
            return seen == (packed < (int)sector.size() ? scratch[0] : 0);
        }

        void WriteSparseSectors(NewFile& file, const FileContent& content, std::span<const uint8_t> head, const FileMethod& method, uint32_t sectorSize)
        {
            const uint64_t size = content.size;
            const uint64_t step = IsSingleUnit(method) ? std::max<uint64_t>(size, 1) : sectorSize;
            std::vector<uint8_t> buffer((size_t)std::min(step, size));
            std::copy(head.begin(), head.end(), buffer.begin());
            size_t held = head.size();
            for (uint64_t written = 0; written < size;)
            {
                const std::span<uint8_t> sector(buffer.data(), (size_t)std::min(step, size - written));
                ReadSourceBytes(content, sector.subspan(held));
                const uint8_t mask = ReadableSparseMask(MaskOfSector(method, written < step), sector);
                if (held != 0)
                    file.Write(sector.first(held), mask);
                if (held != sector.size())
                    file.Write(sector.subspan(held), mask);
                written += sector.size();
                held = 0;
            }
        }

        void RequireFreeName(std::string_view name)
        {
            if (IsServiceName(name) || IsAliasName(name))
                throw ArchiveError(Failure::BadUsage, fmt::format("the name is reserved: {}", name));
        }

        void WINAPI ReportCompact(void* progress, DWORD, ULONGLONG done, ULONGLONG total)
        {
            (*static_cast<const CompactProgress*>(progress))(done, total);
        }

        ArchiveError EntryNotFound(const EntryKey& key)
        {
            return ArchiveError(Failure::NotFound, fmt::format("not found: {} ({})", key.name, LocaleToken(key.locale)));
        }

        ArchiveError LocaleTaken(std::string_view name, uint32_t locale)
        {
            return ArchiveError(Failure::BadUsage, fmt::format("{} already has locale {}", name, LocaleToken(locale)));
        }

        // SFileFindFirstFile calls an entry of unknown name File<block number>.<guessed extension>.
        bool IsAliasOfBlock(std::string_view name, uint32_t block)
        {
            return IsAliasName(name) && fmt::format("{:08}", block) == name.substr(4, 8);
        }

        ArchiveRecord ToRecord(const SFILE_FIND_DATA& found)
        {
            ArchiveRecord record;
            record.name = found.cFileName;
            record.locale = SFILE_LOCALE(found.lcLocale);
            record.platform = SFILE_PLATFORM(found.lcLocale);
            record.size = found.dwFileSize;
            record.packedSize = found.dwCompSize;
            record.flags = found.dwFileFlags;
            record.time = (uint64_t)found.dwFileTimeHi << 32 | found.dwFileTimeLo;
            record.marker = (found.dwFileFlags & MPQ_FILE_DELETE_MARKER) != 0;
            record.patch = (found.dwFileFlags & MPQ_FILE_PATCH_FILE) != 0;
            record.hasName = !IsAliasOfBlock(record.name, found.dwBlockIndex);
            return record;
        }

        ArchiveRecord ToRecord(const TFileEntry& entry, std::string name, uint32_t block, LCID lcid)
        {
            ArchiveRecord record;
            record.name = std::move(name);
            record.locale = SFILE_LOCALE(lcid);
            record.platform = SFILE_PLATFORM(lcid);
            record.size = entry.dwFileSize;
            record.packedSize = entry.dwCmpSize;
            record.flags = entry.dwFlags;
            record.time = entry.FileTime;
            record.marker = (entry.dwFlags & MPQ_FILE_DELETE_MARKER) != 0;
            record.patch = (entry.dwFlags & MPQ_FILE_PATCH_FILE) != 0;
            record.hasName = !record.name.empty() && !IsAliasOfBlock(record.name, block);
            return record;
        }

        // What DoMPQSearch visits in one archive, short of SFileOpenFileEx and CreatePseudoFileName, which read the first sector of every entry without a name.
        template <class Visit>
        void ForEachListedEntry(const TMPQArchive& archive, Visit&& visit)
        {
            if (archive.pHashTable)
            {
                for (const TMPQHash& hash : std::span<const TMPQHash>(archive.pHashTable, archive.pHeader->dwHashTableSize))
                    if (const DWORD block = MPQ_BLOCK_INDEX(&hash); block < archive.dwFileTableSize && IsVisibleFile(archive, archive.pFileTable[block]))
                        visit(archive.pFileTable[block], block, SFILE_MAKE_LCID(hash.Locale, hash.Platform));
                return;
            }
            for (DWORD block = 0; block < archive.dwFileTableSize; ++block)
                if (IsVisibleFile(archive, archive.pFileTable[block]))
                    visit(archive.pFileTable[block], block, 0);
        }
    }

    bool BlockMap::Holds(uint32_t block) const
    {
        return block / 8 < bits.size() && (bits[block / 8] >> (block % 8) & 1) != 0;
    }

    bool BlockMap::HoldsRange(uint64_t position, uint64_t bytes) const
    {
        if (missing == 0 || bytes == 0)
            return true;
        for (uint64_t block = position / blockSize; block <= (position + bytes - 1) / blockSize; ++block)
            if (!Holds((uint32_t)block))
                return false;
        return true;
    }

    FileContent MemoryContent(std::span<const uint8_t> bytes)
    {
        return { (uint32_t)bytes.size(), [bytes, position = size_t(0)](std::span<uint8_t> into) mutable {
                    const size_t count = std::min(into.size(), bytes.size() - position);
                    std::copy_n(bytes.begin() + position, count, into.begin());
                    position += count;
                    return count;
                } };
    }

    ArchiveFile::ArchiveFile(void* file, std::string name) : m_file(file), m_name(std::move(name))
    {
        // SFileGetFileSize answers the patched size until the first read loads the patch info, and then the size of what can be read.
        if (IsPatch())
        {
            uint8_t none = 0;
            DWORD got = 0;
            SFileReadFile(m_file, &none, 0, &got, nullptr);
        }
    }

    ArchiveFile::ArchiveFile(ArchiveFile&& other) noexcept
        : m_file(std::exchange(other.m_file, nullptr)), m_name(std::move(other.m_name)), m_patchesChecked(other.m_patchesChecked), m_wholeSector(other.m_wholeSector)
    {
    }

    ArchiveFile& ArchiveFile::operator=(ArchiveFile&& other) noexcept
    {
        std::swap(m_file, other.m_file);
        std::swap(m_name, other.m_name);
        std::swap(m_patchesChecked, other.m_patchesChecked);
        std::swap(m_wholeSector, other.m_wholeSector);
        return *this;
    }

    ArchiveFile::~ArchiveFile()
    {
        if (m_file)
            SFileCloseFile(m_file);
    }

    uint32_t ArchiveFile::Size() const
    {
        return SFileGetFileSize(m_file, nullptr);
    }

    uint32_t ArchiveFile::Flags() const
    {
        return InfoOr<DWORD>(m_file, SFileInfoFlags, 0);
    }

    uint32_t ArchiveFile::Locale() const
    {
        return InfoOr<DWORD>(m_file, SFileInfoLocale, 0);
    }

    uint64_t ArchiveFile::Time() const
    {
        return InfoOr<ULONGLONG>(m_file, SFileInfoFileTime, 0);
    }

    // Wow.exe's FindFileInOneArchive @ 0x45F7D0 answers "deleted" for an empty block flagged MPQ_FILE_DELETE_MARKER and GetFileBlockEntry @ 0x45FA10 stops there, short of the copies in lower archives.
    bool ArchiveFile::IsMarker() const
    {
        return (Flags() & MPQ_FILE_DELETE_MARKER) != 0;
    }

    bool ArchiveFile::IsPatch() const
    {
        return (Flags() & MPQ_FILE_PATCH_FILE) != 0;
    }

    uint32_t ArchiveFile::PatchedSize() const
    {
        return static_cast<const TMPQFile*>(m_file)->pFileEntry->dwFileSize;
    }

    // TFileEntry::md5 stays zero when (attributes) has no MD5 column.
    std::optional<Md5> ArchiveFile::StoredMd5() const
    {
        const TFileEntry& entry = *static_cast<const TMPQFile*>(m_file)->pFileEntry;
        Md5 md5;
        std::copy(std::begin(entry.md5), std::end(entry.md5), md5.begin());
        return std::any_of(md5.begin(), md5.end(), [](uint8_t byte) { return byte != 0; }) ? std::optional(md5) : std::nullopt;
    }

    std::optional<PatchMd5> ArchiveFile::PatchHashes()
    {
        if (!IsPatch())
            return std::nullopt;
        std::vector<uint8_t> head(kPatchMd5HeadBytes);
        DWORD got = 0;
        SFileSetFilePointer(m_file, 0, nullptr, FILE_BEGIN);
        const bool read = SFileReadFile(m_file, head.data(), (DWORD)head.size(), &got, nullptr) || GetLastError() == ERROR_HANDLE_EOF;
        SFileSetFilePointer(m_file, 0, nullptr, FILE_BEGIN);
        head.resize(read ? got : 0);
        return ReadPatchMd5(head);
    }

    // OpenPatchedFile links the versions the same way; FreeFileHandle closes the whole chain from its base.
    void ArchiveFile::ApplyPatches(std::vector<ArchiveFile> patches)
    {
        TMPQFile* last = static_cast<TMPQFile*>(m_file);
        while (last->hfPatch)
            last = last->hfPatch;
        for (ArchiveFile& patch : patches)
        {
            last->hfPatch = static_cast<TMPQFile*>(std::exchange(patch.m_file, nullptr));
            last = last->hfPatch;
        }
        m_patchesChecked = false;
    }

    void ArchiveFile::RequireReadable()
    {
        TMPQFile* const base = static_cast<TMPQFile*>(m_file);
        // ReadMpqFileSingleUnit decrypts with a key of zero when it has no name to make the key of, and gives out the garbage.
        if (base->dwFileKey == 0 && (base->pFileEntry->dwFlags & MPQ_FILE_ENCRYPTED) && (base->pFileEntry->dwFlags & MPQ_FILE_SINGLE_UNIT))
            throw ArchiveError(Failure::DecodeFailed, fmt::format("cannot read {}: the key of an encrypted file comes from its name", m_name));
        if (m_patchesChecked || !base->hfPatch)
            return;
        uint64_t largestFile = 0;
        for (const TMPQFile* version = base; version; version = version->hfPatch)
            largestFile = std::max<uint64_t>(largestFile, version->pFileEntry->dwFileSize);
        for (TMPQFile* patch = base->hfPatch; patch; patch = patch->hfPatch)
        {
            const std::vector<uint8_t> bytes = ReadToTheEnd(patch);
            SFileSetFilePointer(patch, 0, nullptr, FILE_BEGIN);
            if (!PatchIsSafeToApply(bytes, largestFile))
                throw ArchiveError(Failure::DecodeFailed, fmt::format("cannot read {}: a patch of it is broken", m_name));
        }
        m_patchesChecked = true;
    }

    void ArchiveFile::RequireWholeSectors(uint64_t position, std::span<const uint8_t> got)
    {
        TMPQFile* const file = static_cast<TMPQFile*>(m_file);
        const DWORD flags = file->pFileEntry->dwFlags;
        if (got.empty() || !(flags & MPQ_FILE_COMPRESS_MASK) || file->hfPatch)
            return;
        const uint64_t readEnd = position + got.size();
        for (uint64_t at = position; at < readEnd;)
        {
            const uint32_t sector = (uint32_t)(at / file->dwSectorSize);
            const uint64_t end = std::min<uint64_t>(readEnd, (sector + 1ull) * file->dwSectorSize);
            const bool mayBeFilled = (flags & MPQ_FILE_SINGLE_UNIT) || got[(size_t)(end - 1 - position)] == 0;
            if (mayBeFilled && m_wholeSector != sector)
            {
                if (!SectorComesOutWhole(file, sector))
                    throw ArchiveError(Failure::DecodeFailed, fmt::format("cannot read {}: sector {} holds less than its place in the file", m_name, sector));
                m_wholeSector = sector;
            }
            at = end;
        }
    }

    size_t ArchiveFile::Read(std::span<uint8_t> into)
    {
        RequireReadable();
        const uint64_t position = static_cast<TMPQFile*>(m_file)->dwFilePos;
        DWORD got = 0;
        if (!into.empty() && !ReadFileBytes(m_file, into.data(), (DWORD)into.size(), &got))
        {
            const DWORD error = GetLastError();
            if (error != ERROR_HANDLE_EOF)
                throw ArchiveError(Failure::DecodeFailed, StormFailure(fmt::format("cannot read {}", m_name), error));
        }
        // Patch_Process answers success whatever becomes of the patches, and then there is nothing to read.
        const TMPQFile* const opened = static_cast<TMPQFile*>(m_file);
        if (got == 0 && !into.empty() && opened->hfPatch && !opened->pbFileData)
            throw ArchiveError(Failure::DecodeFailed, fmt::format("cannot read {}: a patch of it does not fit the version below it: the base is another one, or a patch between them is missing", m_name));
        RequireWholeSectors(position, into.first(got));
        return got;
    }

    void ArchiveFile::ReadInto(std::span<uint8_t> into)
    {
        size_t filled = 0;
        while (filled < into.size())
        {
            const size_t got = Read(into.subspan(filled));
            if (got == 0)
                throw ArchiveError(Failure::DecodeFailed, fmt::format("cannot read {}: it ended after {} of {} bytes", m_name, filled, into.size()));
            filled += got;
        }
    }

    // The size comes from the block table: a damaged one promises gigabytes that the first sectors then fail to give.
    std::vector<uint8_t> ArchiveFile::ReadExact(uint32_t bytes)
    {
        constexpr size_t kFirstBytes = 1 << 20;
        std::vector<uint8_t> data(std::min<size_t>(bytes, kFirstBytes));
        ReadInto(data);
        while (data.size() < bytes)
        {
            const size_t have = data.size();
            data.resize(std::min<size_t>(bytes, have * 2));
            ReadInto(std::span(data).subspan(have));
        }
        return data;
    }

    void RefuseFilesInOtherSectors(const ArchiveFacts& facts, const fs::path& path)
    {
        if (facts.filesInOtherSectors != 0)
            ThrowFilesInOtherSectors(path, facts.sectorSize, { facts.filesInOtherSectors, facts.otherSectorSize });
    }

    void RefuseBlockMap(const ArchiveFacts& facts, const fs::path& path)
    {
        if (facts.blocks != 0)
            ThrowBlockMap(path);
    }

    void RejectExisting(const fs::path& path)
    {
        std::error_code ec;
        if (fs::exists(path, ec))
            throw ArchiveError(Failure::BadUsage, fmt::format("{} already exists", PathToUtf8(path)));
    }

    void RequireNamesFile(const fs::path& file)
    {
        std::error_code ec;
        if (!fs::is_regular_file(ExtendedPath(file), ec))
            throw ArchiveError(Failure::NotFound, fmt::format("no names file: {}", PathToUtf8(file)));
    }

    MpqArchive::MpqArchive(void* handle, fs::path path, uint32_t locale) : m_handle(handle), m_path(std::move(path)), m_locale(locale) {}

    MpqArchive MpqArchive::OpenForRead(const ArchiveSource& source)
    {
        return MpqArchive(OpenHandle(source.path, kNoNamesOpenFlags | source.openFlags), source.path, source.locale);
    }

    // Wow-64.exe 5.4.8 picks the version a patch applies to by the MD5 that (attributes) keeps (ProbeArchiveForFile @ 0x14006DBF0).
    MpqArchive MpqArchive::OpenForPatchedRead(const ArchiveSource& source)
    {
        return MpqArchive(OpenHandle(source.path, STREAM_FLAG_READ_ONLY | MPQ_OPEN_NO_LISTFILE | source.openFlags), source.path, source.locale);
    }

    MpqArchive MpqArchive::OpenForList(const ArchiveSource& source)
    {
        // GetPatchFileName takes an archive opened with MPQ_OPEN_PATCH for one that has a patch prefix.
        if (!source.patches.empty() && (source.openFlags & MPQ_OPEN_PATCH))
            throw ArchiveError(Failure::BadUsage, "a base archive of a patch chain cannot be opened as a patch");
        MpqArchive archive(OpenHandle(source.path, STREAM_FLAG_READ_ONLY | source.openFlags), source.path, source.locale);
        TMPQArchive& base = Native(archive.m_handle);
        for (const fs::path& patch : source.patches)
        {
            RequireSoundArchiveFile(patch, 0);
            RequireSafePrefixSearch(archive.m_handle, source.path, patch);
            // FindPatchPrefix looks at the names of the patch, so it is StormLib that reads its (listfile).
            if (!SFileOpenPatchArchive(archive.m_handle, PathToUtf8(patch).c_str(), nullptr, 0))
                ThrowOpenFailure(patch, STREAM_FLAG_READ_ONLY);
        }
        for (TMPQArchive* one = base.haPatch; one; one = one->haPatch)
            if (MendPackedTables(*one))
                ReadServiceFiles(*one, 0);
        if (base.haPatch && !(source.openFlags & MPQ_OPEN_NO_LISTFILE))
            BindListedNames(base);
        for (const fs::path& names : source.namesFiles)
        {
            const std::string text = ReadNamesText(names);
            if (text.empty())
                throw ArchiveError(Failure::DecodeFailed, fmt::format("names file {} has no names", PathToUtf8(names)));
            std::vector<NameBinder> binders = BindersOfChain(base);
            BindNamesOfText(binders, text);
        }
        return archive;
    }

    // Without (attributes) StormLib would skip CRC32 and MD5.
    MpqArchive MpqArchive::OpenForVerify(const ArchiveSource& source)
    {
        return MpqArchive(OpenHandle(source.path, STREAM_FLAG_READ_ONLY | MPQ_OPEN_NO_LISTFILE | source.openFlags), source.path, source.locale);
    }

    void MpqArchive::RequireEditableLayout() const
    {
        TMPQArchive& archive = Native(m_handle);
        const FilesInOtherSectors found = FindFilesInOtherSectors(archive);
        if (found.count != 0)
            ThrowFilesInOtherSectors(m_path, DeclaredSectorSize(archive), found);
        if (Blocks().blocks != 0)
            ThrowBlockMap(m_path);
    }

    MpqArchive MpqArchive::OpenForEdit(const fs::path& path)
    {
        MpqArchive archive(OpenHandle(path, 0), path, 0);
        archive.RequireEditableLayout();
        return archive;
    }

    // MPQ_OPEN_FORCE_LISTFILE does not go with compacting: only for merging names.
    MpqArchive MpqArchive::OpenForNames(const fs::path& path)
    {
        MpqArchive archive(OpenHandle(path, MPQ_OPEN_FORCE_LISTFILE), path, 0);
        archive.RequireEditableLayout();
        return archive;
    }

    MpqArchive MpqArchive::Create(const fs::path& path, const ArchiveLayout& layout)
    {
        RequireValidLayout(layout);
        RequirePlainPath(path);
        // SFileCreateArchive2 appends the archive to a file that is not one.
        RejectExisting(path);

        SFILE_CREATE_MPQ info{};
        info.cbSize = sizeof(info);
        info.dwMpqVersion = layout.format - 1;
        info.dwStreamFlags = STREAM_PROVIDER_FLAT | BASE_PROVIDER_FILE;
        // MPQ_FILE_DEFAULT_INTERNAL would write small files as a single unit.
        info.dwFileFlags1 = layout.listfile ? kInternalFileFlags : 0;
        info.dwFileFlags2 = layout.attributeColumns ? kInternalFileFlags : 0;
        info.dwAttrFlags = layout.attributeColumns;
        info.dwSectorSize = layout.sectorSize;
        info.dwRawChunkSize = layout.rawChunk;
        // SFileCreateArchive2 adds the service files to this number itself, and SFileSetMaxFileCount takes the whole table. With a zero it would make no service files.
        const uint32_t serviceFiles = (layout.listfile ? 1 : 0) + (layout.attributeColumns ? 1 : 0);
        info.dwMaxFileCount = std::max(layout.maxFiles, serviceFiles + 1) - serviceFiles;
        HANDLE handle = nullptr;
        if (!SFileCreateArchive2(PathToUtf8(path).c_str(), &info, &handle))
            throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot create archive {}", PathToUtf8(path)), GetLastError()));

        MpqArchive archive(handle, path, 0);
        if (layout.format != 1)
            return archive;
        // A format 1 archive being created masks MPQ_FILE_SINGLE_UNIT and MPQ_FILE_PATCH_FILE out of SFileCreateFile; an opened one does not.
        archive.Finish();
        return OpenForEdit(path);
    }

    MpqArchive::MpqArchive(MpqArchive&& other) noexcept : m_handle(std::exchange(other.m_handle, nullptr)), m_path(std::move(other.m_path)), m_locale(other.m_locale) {}

    MpqArchive& MpqArchive::operator=(MpqArchive&& other) noexcept
    {
        std::swap(m_handle, other.m_handle);
        std::swap(m_path, other.m_path);
        std::swap(m_locale, other.m_locale);
        return *this;
    }

    MpqArchive::~MpqArchive()
    {
        if (!m_handle)
            return;
        SaveChanges(m_handle);
        Native(m_handle).dwFileFlags3 = 0;
        SFileCloseArchive(m_handle);
    }

    int MpqArchive::Format() const
    {
        return Native(m_handle).pHeader->wFormatVersion + 1;
    }

    uint32_t MpqArchive::SectorSize() const
    {
        return Native(m_handle).dwSectorSize;
    }

    uint32_t MpqArchive::FileCount() const
    {
        return InfoOr<DWORD>(m_handle, SFileMpqNumberOfFiles, 0);
    }

    uint64_t MpqArchive::StreamSize() const
    {
        return Native(m_handle).FileSize;
    }

    ArchiveFacts MpqArchive::Facts() const
    {
        ArchiveFacts facts;
        facts.format = Format();
        facts.sectorSize = SectorSize();
        const FilesInOtherSectors inOtherSectors = FindFilesInOtherSectors(Native(m_handle));
        facts.otherSectorSize = inOtherSectors.sectorSize;
        facts.filesInOtherSectors = inOtherSectors.count;
        facts.hashEntries = InfoOr<DWORD>(m_handle, SFileMpqHashTableSize, 0);
        facts.blockEntries = InfoOr<DWORD>(m_handle, SFileMpqBlockTableSize, 0);
        facts.maxFiles = InfoOr<DWORD>(m_handle, SFileMpqMaxFileCount, 0);
        facts.fileCount = FileCount();
        facts.headerOffset = InfoOr<ULONGLONG>(m_handle, SFileMpqHeaderOffset, 0);
        TMPQUserData userData{};
        // SFileMpqUserDataOffset answers the offset of the header when there are no user data.
        if (SFileGetFileInfo(m_handle, SFileMpqUserDataHeader, &userData, sizeof(userData), nullptr))
        {
            facts.userDataOffset = InfoOr<ULONGLONG>(m_handle, SFileMpqUserDataOffset, 0);
            facts.userDataSize = userData.cbUserDataSize;
        }
        const uint64_t archiveEnd = facts.headerOffset + InfoOr<ULONGLONG>(m_handle, SFileMpqArchiveSize64, 0);
        const uint64_t trailing = StreamSize() > archiveEnd ? StreamSize() - archiveEnd : 0;
        // The headers of formats 1 and 2 keep the size of the archive in 32 bits.
        facts.trailingBytes = Format() <= 2 ? (uint32_t)trailing : trailing;
        facts.rawChunk = InfoOr<DWORD>(m_handle, SFileMpqRawChunkSize, 0);
        facts.hasHet = InfoOr<ULONGLONG>(m_handle, SFileMpqHetTableSize, 0) != 0;
        facts.hasBet = InfoOr<ULONGLONG>(m_handle, SFileMpqBetTableSize, 0) != 0;
        facts.attributeColumns = SFileGetAttributes(m_handle);
        facts.hasListfile = HasStoredFile(m_handle, LISTFILE_NAME);
        facts.hasAttributes = HasStoredFile(m_handle, ATTRIBUTES_NAME);
        const DWORD signatures = SignatureBits(m_handle);
        facts.signature = signatures & SIGNATURE_TYPE_STRONG ? SignatureKind::Strong : signatures & SIGNATURE_TYPE_WEAK ? SignatureKind::Weak : SignatureKind::None;
        const DWORD flags = InfoOr<DWORD>(m_handle, SFileMpqFlags, 0);
        facts.readOnly = (flags & MPQ_FLAG_READ_ONLY) != 0;
        facts.malformed = (flags & MPQ_FLAG_MALFORMED) != 0;
        facts.map = (flags & (MPQ_FLAG_WAR3_MAP | MPQ_FLAG_STARCRAFT)) != 0;
        TMPQArchive& archive = Native(m_handle);
        facts.formatWord = RawHeader(archive).wFormatVersion;
        if (facts.map && facts.formatWord <= kHighestFormatWord)
            facts.format = facts.formatWord + 1;
        if (archive.dwSubType == MPQ_SUBTYPE_MPQ && !facts.map && facts.formatWord > kHighestFormatWord)
            facts.unknownFormatWord = 1;
        facts.missingNames = CountMissingNames(m_handle);
        const LostBlocks lost = FindLostBlocks(archive);
        facts.orphanBlocks = lost.orphans;
        facts.entriesPastEnd = lost.pastEnd;
        if (!facts.map)
            facts.tableBytesPastEnd = (uint32_t)std::min<uint64_t>(TableBytesPastEnd(archive), UINT32_MAX);
        const BlockMap blocks = Blocks();
        facts.blocks = blocks.blocks;
        facts.missingBlocks = blocks.missing;
        return facts;
    }

    BlockMap MpqArchive::Blocks() const
    {
        std::error_code ec;
        const uint64_t fileSize = fs::file_size(m_path, ec);
        return !ec && fileSize != StreamSize() ? ReadBlockMap(Native(m_handle).pStream) : BlockMap{};
    }

    bool MpqArchive::IsDownloaded(const EntryKey& key, const BlockMap& blocks) const
    {
        const std::optional<ArchiveFile> file = blocks.missing != 0 ? OpenVariant(key) : std::nullopt;
        if (!file)
            return true;
        TMPQArchive& archive = Native(m_handle);
        const TMPQFile& native = *static_cast<const TMPQFile*>(file->m_file);
        const TFileEntry& entry = *native.pFileEntry;
        // ReadMpqFileSingleUnit reads the packed size of a patch file from behind its patch info, which that size already holds, and so past the end of the entry.
        const uint64_t readBytes = (uint64_t)entry.dwCmpSize + (native.pPatchInfo ? native.pPatchInfo->dwLength : 0);
        return blocks.HoldsRange(FileOffsetFromMpqOffset(&archive, entry.ByteOffset), std::max(WithRawSums(archive, entry.dwCmpSize), readBytes));
    }

    bool MpqArchive::IsDownloaded(RawPart part, const BlockMap& blocks) const
    {
        TMPQArchive& archive = Native(m_handle);
        const TMPQHeader& header = *archive.pHeader;
        const auto holds = [&](uint64_t position, uint64_t bytes) { return blocks.HoldsRange(FileOffsetFromMpqOffset(&archive, position), WithRawSums(archive, bytes)); };
        switch (part)
        {
        case RawPart::Header:
            return true;
        case RawPart::Het:
            return holds(header.HetTablePos64, header.HetTableSize64);
        case RawPart::Bet:
            return holds(header.BetTablePos64, header.BetTableSize64);
        case RawPart::HashTable:
            return holds((uint64_t)header.wHashTablePosHi << 32 | header.dwHashTablePos, header.HashTableSize64);
        case RawPart::BlockTable:
            return holds((uint64_t)header.wBlockTablePosHi << 32 | header.dwBlockTablePos, header.BlockTableSize64);
        case RawPart::HiBlockTable:
            return holds(header.HiBlockTablePos64, header.HiBlockTableSize64);
        }
        return true;
    }

    RecordCensus MpqArchive::Census() const
    {
        RecordCensus census;
        const auto count = [&](bool hasName, std::string_view name, bool marker) {
            if (!hasName)
                ++census.unnamed;
            else if (IsServiceName(name))
                return;
            else if (marker)
                ++census.markers;
            else
                ++census.files;
        };
        const TMPQArchive& archive = Native(m_handle);
        if (archive.haPatch)
        {
            for (const ArchiveRecord& record : Records())
                count(record.hasName, record.name, record.marker);
            return census;
        }
        ForEachListedEntry(archive, [&](const TFileEntry& entry, DWORD block, LCID) {
            const std::string_view name = entry.szFileName ? entry.szFileName : "";
            count(!name.empty() && !IsAliasOfBlock(name, block), name, (entry.dwFlags & MPQ_FILE_DELETE_MARKER) != 0);
        });
        return census;
    }

    std::vector<ArchiveRecord> MpqArchive::NamedRecords() const
    {
        const TMPQArchive& archive = Native(m_handle);
        std::vector<ArchiveRecord> records;
        if (archive.haPatch)
        {
            records = Records();
            std::erase_if(records, [](const ArchiveRecord& record) { return !record.hasName; });
            return records;
        }
        ForEachListedEntry(archive, [&](const TFileEntry& entry, DWORD block, LCID lcid) {
            ArchiveRecord record = ToRecord(entry, entry.szFileName ? entry.szFileName : "", block, lcid);
            if (record.hasName)
                records.push_back(std::move(record));
        });
        return records;
    }

    std::vector<ArchiveRecord> MpqArchive::Records() const
    {
        std::vector<ArchiveRecord> records;
        SFILE_FIND_DATA found{};
        HANDLE search = SFileFindFirstFile(m_handle, "*", &found, nullptr);
        if (!search)
        {
            const DWORD error = GetLastError();
            if (error == ERROR_NO_MORE_FILES)
                return records;
            throw ArchiveError(Failure::DecodeFailed, StormFailure(fmt::format("cannot list {}", PathToUtf8(m_path)), error));
        }
        const TMPQArchive& native = Native(m_handle);
        do
        {
            ArchiveRecord record = ToRecord(found);
            // SFILE_FIND_DATA holds MAX_PATH characters of a name. Its block index is of the archive of the chain that the search has come to, so only a single archive can give the rest.
            if (record.name.size() == MAX_PATH - 1 && !native.haPatch && found.dwBlockIndex < native.dwFileTableSize && native.pFileTable[found.dwBlockIndex].szFileName)
                record.name = native.pFileTable[found.dwBlockIndex].szFileName;
            records.push_back(std::move(record));
        } while (SFileFindNextFile(search, &found));
        SFileFindClose(search);
        return records;
    }

    std::optional<ArchiveFile> MpqArchive::OpenEntry(const EntryKey& key) const
    {
        if (!NameFitsPatchChain(m_handle, key.name))
            return std::nullopt;
        std::string spelling = EntrySpelling(m_handle, key);
        const LocaleScope locale(key.locale);
        HANDLE file = nullptr;
        if (SFileOpenFileEx(m_handle, spelling.c_str(), SFILE_OPEN_FROM_MPQ, &file))
            return ArchiveFile(file, std::move(spelling));
        // SFileOpenFileEx falls back from the '/' spelling to its neutral variant.
        if (spelling == key.name || !SFileOpenFileEx(m_handle, std::string(key.name).c_str(), SFILE_OPEN_FROM_MPQ, &file))
            return std::nullopt;
        return ArchiveFile(file, std::string(key.name));
    }

    std::optional<ArchiveFile> MpqArchive::OpenFile(std::string_view name) const
    {
        return OpenEntry({ name, m_locale });
    }

    std::optional<ArchiveFile> MpqArchive::OpenVariant(const EntryKey& key) const
    {
        std::optional<ArchiveFile> file = OpenEntry(key);
        // With a nonzero locale StormLib falls back to the neutral entry.
        if (file && file->Locale() != key.locale)
            return std::nullopt;
        return file;
    }

    std::vector<ChainEntry> MpqArchive::ChainEntries(std::string_view name) const
    {
        std::vector<ChainEntry> entries;
        // SFileOpenFileEx opens File########.xxx as a block number.
        if (!Native(m_handle).haPatch || IsAliasName(name) || !NameFitsPatchChain(m_handle, name))
            return entries;
        const std::string stored = StoredName(name);
        const LocaleScope locale(m_locale);
        int position = 0;
        for (TMPQArchive* link = &Native(m_handle); link; link = link->haPatch, ++position)
        {
            HANDLE file = nullptr;
            if (!SFileOpenFileEx(link, NameInChainLink(*link, stored).c_str(), SFILE_OPEN_BASE_FILE, &file))
                continue;
            const DWORD flags = static_cast<TMPQFile*>(file)->pFileEntry->dwFlags;
            SFileCloseFile(file);
            const std::string leaf = PathToUtf8(PathFromUtf8(FileStream_GetFileName(link->pStream)).filename());
            entries.insert(entries.begin(), ChainEntry{ leaf, position, (flags & MPQ_FILE_DELETE_MARKER) != 0, (flags & MPQ_FILE_PATCH_FILE) != 0 });
        }
        return entries;
    }

    std::optional<FileMethod> MpqArchive::DetectMethod(const EntryKey& key) const
    {
        std::optional<ArchiveFile> file = OpenVariant(key);
        if (!file)
            return std::nullopt;
        try
        {
            file->RequireReadable();
        }
        catch (const ArchiveError&)
        {
            return std::nullopt;
        }
        const uint32_t flags = file->Flags();
        const FileMethod storage{ flags & kStorageFlags, 0, 0 };
        const FileMethod compressed = WithZlib(storage);
        const uint32_t size = file->Size();
        if (size == 0)
            return flags & MPQ_FILE_COMPRESS ? compressed : storage;
        if (!(flags & MPQ_FILE_COMPRESS))
            return ReadOneByte(file->m_file, 0) ? std::optional(storage) : std::nullopt;
        if (flags & MPQ_FILE_SINGLE_UNIT)
        {
            // ArchiveFile has read a patch already, and another read clears the field without decompressing anything.
            const uint8_t maskOfPatch = LastSectorMask(file->m_file);
            if (!ReadOneByte(file->m_file, 0))
                return std::nullopt;
            // Uncompressed data goes through the same code, which then takes its first byte for the mask.
            if (UnitDataBytes(file->m_file) >= size)
                return storage;
            const uint8_t mask = maskOfPatch | LastSectorMask(file->m_file);
            return FileMethod{ storage.fileFlags, mask, mask };
        }
        uint8_t first = 0;
        if (!ForEachSectorMask(file->m_file, size, [&](uint8_t mask) {
                first = mask;
                return mask == 0;
            }))
            return std::nullopt;
        return FileMethod{ storage.fileFlags, first, first };
    }

    // A handle of its own: a sector that is cached already gives no mask.
    std::optional<std::vector<uint8_t>> MpqArchive::SectorMasks(const EntryKey& key) const
    {
        std::optional<ArchiveFile> file = OpenVariant(key);
        if (!file)
            return std::nullopt;
        file->RequireReadable();
        if (!(file->Flags() & MPQ_FILE_COMPRESS) || file->Size() == 0)
            return std::vector<uint8_t>();
        if (file->Flags() & MPQ_FILE_SINGLE_UNIT)
        {
            const std::optional<FileMethod> current = DetectMethod(key);
            return current ? std::optional(std::vector<uint8_t>{ current->firstSector }) : std::nullopt;
        }
        std::vector<uint8_t> masks;
        if (!ForEachSectorMask(file->m_file, file->Size(), [&](uint8_t mask) {
                masks.push_back(mask);
                return true;
            }))
            return std::nullopt;
        return masks;
    }

    MethodMatch MpqArchive::MatchMethod(const EntryKey& key, std::span<const uint8_t> bytes, const FileMethod& method) const
    {
        MethodMatch match;
        const std::optional<ArchiveFile> file = OpenVariant(key);
        const std::optional<std::vector<uint8_t>> masks = SectorMasks(key);
        if (!file || !masks)
            return match;
        match.holdsAdpcm = HoldsAdpcm(*masks);
        if ((file->Flags() & kStorageFlags) != method.fileFlags)
            return match;
        if (!IsSingleUnit(method) && file->Size() != bytes.size())
            return match;
        if (method.fileFlags & MPQ_FILE_IMPLODE)
        {
            match.same = IsImplodedAsBefore(file->m_file, IsSingleUnit(method), bytes);
            return match;
        }
        match.same = masks->empty();
        if (match.same)
            return match;
        const uint64_t step = IsSingleUnit(method) ? bytes.size() : SectorSizeOfOpenFile(file->m_file);
        if (masks->size() != (bytes.size() + step - 1) / step)
            return match;
        std::vector<uint8_t> scratch;
        match.same = EverySector(bytes, step, [&](size_t index, std::span<const uint8_t> sector) { return IsSectorWrittenWith(method, index == 0, sector, (*masks)[index], scratch); });
        return match;
    }

    FileVerification MpqArchive::VerifyFile(const EntryKey& key) const
    {
        FileVerification result;
        std::optional<ArchiveFile> file = OpenVariant(key);
        if (!file)
        {
            result.openFailed = true;
            return result;
        }
        // SFileOpenFileEx by a block number makes no key, and AllocateSectorOffsets and ReadMpqSectors look for it at the first read. ReadMpqFileSingleUnit does not look.
        if (static_cast<const TMPQFile*>(file->m_file)->dwFileKey == 0 && (file->Flags() & MPQ_FILE_ENCRYPTED))
        {
            if ((file->Flags() & MPQ_FILE_SINGLE_UNIT) || (!ReadOneByte(file->m_file, 0) && GetLastError() == ERROR_UNKNOWN_FILE_KEY))
            {
                result.keyUnknown = true;
                return result;
            }
            file = OpenVariant(key);
        }
        try
        {
            file->RequireReadable();
        }
        catch (const ArchiveError&)
        {
            result.readFailed = true;
            return result;
        }
        const std::string stored = EntrySpelling(m_handle, key);
        DWORD verdict = 0;
        {
            const LocaleScope locale(key.locale);
            const SectorSizeScope sectors(Native(m_handle), SectorSizeOfOpenFile(file->m_file));
            verdict = SFileVerifyFile(m_handle, stored.c_str(), SFILE_VERIFY_ALL);
        }
        for (const VerdictBit& one : kVerdictBits)
            result.*one.field = (verdict & one.bit) != 0;
        // SSignFileFinish writes over the zeros of SSignFileCreate, whose MD5 and raw MD5 stay saved; SFileVerifyArchive is what checks this file.
        if (EqualsI(key.name, SIGNATURE_NAME))
        {
            result.md5Failed = false;
            result.rawMd5Failed = false;
            result.hasMd5 = false;
            result.hasRawMd5 = false;
        }
        // StormLib stores CRC32 and MD5 of the bytes given to it and compares them with what ADPCM gives back.
        if (result.crcFailed || result.md5Failed)
            result.lossy = HoldsAdpcm(SectorMasks(key).value_or(std::vector<uint8_t>()));
        if (result.lossy)
        {
            result.crcFailed = false;
            result.md5Failed = false;
        }
        // SFileVerifyFile takes the patched size for what it has to read from a patch file, and so it never gets to the sums. VerifyFile keeps the MD5 of the bytes of a patch file in its patch info.
        if (result.readFailed && file->IsPatch())
        {
            try
            {
                file = OpenVariant(key);
                std::vector<uint8_t> bytes = file->ReadAll();
                result.readFailed = false;
                TPatchInfo* const info = static_cast<const TMPQFile*>(file->m_file)->pPatchInfo;
                if (info && std::any_of(std::begin(info->md5), std::end(info->md5), [](uint8_t byte) { return byte != 0; }))
                {
                    result.hasMd5 = true;
                    result.md5Failed = !VerifyDataBlockHash(bytes.data(), (DWORD)bytes.size(), info->md5);
                }
            }
            catch (const ArchiveError&)
            {
            }
        }
        // With no sums SFileVerifyFile does not see a sector that comes short.
        if (!result.Failed() && !result.Checked())
        {
            try
            {
                std::vector<uint8_t> chunk(kWriteChunk);
                while (file->Read(chunk) != 0)
                {
                }
            }
            catch (const ArchiveError&)
            {
                result.readFailed = true;
            }
        }
        return result;
    }

    bool MpqArchive::VerifyRaw(RawPart part) const
    {
        TMPQArchive& archive = Native(m_handle);
        TMPQHeader& header = *archive.pHeader;
        // SFileVerifyRawData answers success for these two whatever they hold, and the header of format 4 has their MD5.
        const auto tableFits = [&](uint64_t position, uint64_t bytes, uint8_t* md5) {
            if (header.wFormatVersion != MPQ_FORMAT_VERSION_4 || bytes == 0)
                return true;
            if (bytes > archive.FileSize)
                return false;
            std::vector<uint8_t> table((size_t)bytes);
            return ReadStream(archive, FileOffsetFromMpqOffset(&archive, position), table) && VerifyDataBlockHash(table.data(), (DWORD)bytes, md5);
        };
        if (part == RawPart::HashTable)
            return tableFits((uint64_t)header.wHashTablePosHi << 32 | header.dwHashTablePos, header.HashTableSize64, header.MD5_HashTable);
        if (part == RawPart::BlockTable)
            return tableFits((uint64_t)header.wBlockTablePosHi << 32 | header.dwBlockTablePos, header.BlockTableSize64, header.MD5_BlockTable);
        // VerifyRawMpqData wants one MD5 per chunk behind the header, which has room for the one that SFileOpenArchive has checked already.
        if (part == RawPart::Header && header.dwRawChunkSize < MPQ_HEADER_SIZE_V4 - MD5_DIGEST_SIZE)
            return true;
        const auto check = std::find_if(std::begin(kRawPartChecks), std::end(kRawPartChecks), [&](const RawPartCheck& c) { return c.part == part; });
        return SFileVerifyRawData(m_handle, check->what, nullptr) == ERROR_SUCCESS;
    }

    SignatureState MpqArchive::VerifySignature() const
    {
        struct Verdict
        {
            DWORD code;
            SignatureState state;
        };
        constexpr Verdict kVerdicts[] = {
            { ERROR_NO_SIGNATURE, SignatureState::None },
            { ERROR_WEAK_SIGNATURE_OK, SignatureState::WeakValid },
            { ERROR_WEAK_SIGNATURE_ERROR, SignatureState::WeakInvalid },
            { ERROR_STRONG_SIGNATURE_OK, SignatureState::StrongValid },
            { ERROR_STRONG_SIGNATURE_ERROR, SignatureState::StrongInvalid },
        };
        const DWORD code = WithoutSigning(m_handle, [&] { return SFileVerifyArchive(m_handle); });
        // The archive size in the header, which clients do not use and protectors fill with garbage, reaches past the file.
        if (code == ERROR_VERIFY_FAILED)
        {
            const DWORD signatures = SignatureBits(m_handle);
            return signatures & SIGNATURE_TYPE_STRONG ? SignatureState::StrongInvalid : signatures & SIGNATURE_TYPE_WEAK ? SignatureState::WeakInvalid : SignatureState::None;
        }
        const auto verdict = std::find_if(std::begin(kVerdicts), std::end(kVerdicts), [&](const Verdict& v) { return v.code == code; });
        if (verdict == std::end(kVerdicts))
            throw ArchiveError(Failure::DecodeFailed, StormFailure(fmt::format("cannot check the signature of {}", PathToUtf8(m_path)), code));
        return verdict->state;
    }

    bool MpqArchive::HasNamedEntry(const EntryKey& key) const
    {
        if (IsServiceName(key.name))
            return false;
        const std::string stored = StoredName(key.name);
        if (!IsAliasName(stored))
            return OpenVariant(key).has_value();
        // SFileRemoveFile and SFileHasFile open File########.xxx as a block number when no entry carries that name.
        const std::vector<ArchiveRecord> records = Records();
        return std::any_of(records.begin(), records.end(), [&](const ArchiveRecord& r) { return r.hasName && r.Key().locale == key.locale && EqualsI(r.name, stored); });
    }

    void MpqArchive::RequireNamedRecord(const EntryKey& key) const
    {
        if (!HasNamedEntry(key))
            throw EntryNotFound(key);
    }

    void MpqArchive::AddBody(const EntryKey& key, const FileContent& content, const FileMethod& method, uint64_t fileTime, std::span<const uint8_t> head)
    {
        const std::string stored = StoredName(key.name);
        // SFileCreateFile replaces an entry by the hash of the name it is given, and a name kept with '/' hashes apart from it.
        if (EntrySpelling(m_handle, key) != stored)
            Remove(key);
        NewFile file(m_handle, stored, fileTime, content.size, key.locale, method.fileFlags | MPQ_FILE_REPLACEEXISTING);
        if (IsSparse(method))
            WriteSparseSectors(file, content, head, method, SectorSize());
        else
            WritePortions(file, content, head, method, SectorSize());
        file.Finish();
    }

    void MpqArchive::RequireNewEntry(const EntryKey& key, const FileContent& content, const FileMethod& method) const
    {
        RequireFreeName(key.name);
        RequireLocaleOnFormat(key.locale, Format());
        RequireMethodOnFormat(method, Format());
        if (const std::optional<std::string> problem = SizeProblem(content.size, method, Format()))
            throw ArchiveError(Failure::BadUsage, NamedProblem(key.name, *problem));
    }

    void MpqArchive::AddFile(const EntryKey& key, const FileContent& content, const FileMethod& method, uint64_t fileTime)
    {
        RequireNewEntry(key, content, method);
        std::vector<uint8_t> head(std::min<size_t>(content.size, kPlainHeadBytes));
        ReadSourceBytes(content, head);
        RequireWaveFor(method, head);
        // SFileCreateFile keeps the old MD5 of a replaced entry until the last sector is written, and an empty file has none.
        if (content.size == 0 && OpenVariant(key))
            Remove(key);
        AddBody(key, content, method, fileTime, head);
    }

    void MpqArchive::AddPatchFile(const EntryKey& key, const FileContent& content, const FileMethod& method, uint64_t fileTime)
    {
        RequireNewEntry(key, content, method);
        if (!CanStorePatch(method))
            throw ArchiveError(Failure::BadUsage, fmt::format("a patch cannot be stored with method {}", MethodToken(method)));
        std::vector<uint8_t> head(std::min<size_t>(content.size, kPatchHeadBytes));
        ReadSourceBytes(content, head);
        RequirePatchHead(key.name, head);
        AddBody(key, content, method, fileTime, head);
    }

    void MpqArchive::AddMarker(const EntryKey& key)
    {
        RequireFreeName(key.name);
        RequireLocaleOnFormat(key.locale, Format());
        if (OpenVariant(key))
            Remove(key);
        NewFile(m_handle, StoredName(key.name), 0, 0, key.locale, MPQ_FILE_DELETE_MARKER).Finish();
    }

    uint32_t MpqArchive::Remove(const EntryKey& key)
    {
        RequireNamedRecord(key);
        uint32_t removed = 0;
        // A foreign tool can leave one name and locale under both slashes, and a protector can point two hash entries of one name at one block.
        do
        {
            const std::string stored = EntrySpelling(m_handle, key);
            const LocaleScope locale(key.locale);
            if (!SFileRemoveFile(m_handle, stored.c_str(), 0))
                throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot remove {}", key.name), GetLastError()));
            ++removed;
        } while (HasNamedEntry(key));
        return removed;
    }

    void MpqArchive::Rename(const EntryKey& key, std::string_view newName)
    {
        RequireNamedRecord(key);
        RequireFreeName(newName);
        const std::string stored = EntrySpelling(m_handle, key);
        const std::string newStored = StoredName(newName);
        const auto nameTaken = [&] { return ArchiveError(Failure::BadUsage, fmt::format("the name is taken: {}", newName)); };
        std::optional<ArchiveFile> file = OpenVariant(key);
        const uint32_t flags = file->Flags();
        const uint32_t size = file->Size();
        const uint64_t fileTime = file->Time();
        file.reset();
        if (size == 0 && (flags & MPQ_FILE_ENCRYPTED))
        {
            // SFileRenameFile on an empty encrypted file divides by zero in AllocateSectorOffsets.
            if (OpenVariant({ newStored, key.locale }))
                throw nameTaken();
            Remove(key);
            NewFile(m_handle, newStored, fileTime, 0, key.locale, flags & kStorageFlags).Finish();
            return;
        }
        const LocaleScope locale(key.locale);
        if (SFileRenameFile(m_handle, stored.c_str(), newStored.c_str()))
            return;
        const DWORD error = GetLastError();
        if (error == ERROR_ALREADY_EXISTS)
            throw nameTaken();
        throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot rename {}", key.name), error));
    }

    void MpqArchive::SetFileLocale(std::string_view name, uint32_t from, uint32_t to)
    {
        const EntryKey key{ name, from };
        RequireNamedRecord(key);
        RequireLocaleOnFormat(to, Format());
        const std::optional<ArchiveFile> file = OpenVariant(key);
        if (SFileSetFileLocale(file->m_file, to))
            return;
        const DWORD error = GetLastError();
        if (error == ERROR_ALREADY_EXISTS)
            throw LocaleTaken(name, to);
        throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot change the locale of {}", name), error));
    }

    // SFileOpenFileEx names only the variant it opens; SFileAddListFileEntries names every variant and does not mark the archive as changed.
    void MpqArchive::LearnName(std::string_view name)
    {
        if (const DWORD error = AddNames(m_handle, { std::string(name), StoredName(name) }); error != ERROR_SUCCESS)
            throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot look for {}", name), error));
    }

    void MpqArchive::RemoveUnnamed(const EntryKey& alias)
    {
        const std::string name(alias.name);
        if (!SFileRemoveFile(m_handle, name.c_str(), 0))
            throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot remove {}", name), GetLastError()));
    }

    void MpqArchive::SetUnnamedLocale(const EntryKey& alias, uint32_t to)
    {
        RequireLocaleOnFormat(to, Format());
        const std::optional<ArchiveFile> file = OpenVariant(alias);
        if (!file)
            throw EntryNotFound(alias);
        TMPQArchive& archive = Native(m_handle);
        TMPQFile* const native = static_cast<TMPQFile*>(file->m_file);
        const TMPQHash& entry = *native->pHashEntry;
        // SFileSetFileLocale looks for the pseudo-name, which no hash entry carries, so it would not see another variant of the real name.
        const bool taken = std::any_of(archive.pHashTable, archive.pHashTable + archive.pHeader->dwHashTableSize, [&](const TMPQHash& other) {
            return other.dwHashCheck1 == entry.dwHashCheck1 && other.dwHashCheck2 == entry.dwHashCheck2 && (DWORD)SFILE_MAKE_LCID(other.Locale, other.Platform) == to;
        });
        if (taken)
            throw LocaleTaken(alias.name, to);
        // SFileSetFileLocale wants a name in the file table, and CreatePseudoFileName leaves none for a file of less than 8 bytes.
        AllocateFileName(&archive, native->pFileEntry, std::string(alias.name).c_str());
        if (!SFileSetFileLocale(file->m_file, to))
            throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot change the locale of {}", alias.name), GetLastError()));
    }

    void MpqArchive::Grow(uint32_t newEntries)
    {
        const uint64_t blocks = TakenEntries(m_handle) + newEntries;
        if (blocks <= SFileGetMaxFileCount(m_handle))
            return;
        if (blocks > kMaxEntries)
            throw ArchiveError(Failure::BadUsage, TooManyEntries(blocks));
        if (!SFileSetMaxFileCount(m_handle, GrownMaxFiles((uint32_t)blocks)))
            throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot grow {}", PathToUtf8(m_path)), GetLastError()));
    }

    void MpqArchive::SetMaxFiles(uint32_t count)
    {
        const uint64_t entries = TakenEntries(m_handle);
        if (count < entries || count > kMaxEntries)
            throw ArchiveError(Failure::BadUsage, MaxFilesOutOfRange(entries, count));
        if (SFileSetMaxFileCount(m_handle, count))
            return;
        const DWORD error = GetLastError();
        // The file table is as long as the hash table even when it holds less, and SFileSetMaxFileCount takes it for occupied: the table only grows.
        if (error == ERROR_DISK_FULL)
            throw ArchiveError(Failure::BadUsage, fmt::format("max files can only grow from {}, not become {}", SFileGetMaxFileCount(m_handle), count));
        throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot resize {}", PathToUtf8(m_path)), error));
    }

    void MpqArchive::SetAttributes(uint32_t columns)
    {
        // SFileSetAttributes takes the columns and saves nothing when the archive has no (attributes).
        if (columns != 0 && Native(m_handle).dwFileFlags2 == 0)
            throw ArchiveError(Failure::BadUsage, fmt::format("{} has no (attributes) to add columns to: the file comes only with create --attributes, so copy the files into a new archive", PathToUtf8(m_path)));
        const uint32_t added = columns & ~SFileGetAttributes(m_handle);
        if (!SFileSetAttributes(m_handle, columns))
            throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot set attributes of {}", PathToUtf8(m_path)), GetLastError()));
        if (!(added & (MPQ_ATTRIBUTE_CRC32 | MPQ_ATTRIBUTE_MD5)))
            return;
        // A column that was not in the file is all zeros until the sums are counted again.
        for (const ArchiveRecord& record : Records())
        {
            if (!record.hasName || record.size == 0 || IsServiceName(record.name))
                continue;
            const LocaleScope locale(record.Key().locale);
            if (!SFileUpdateFileAttributes(m_handle, record.name.c_str()))
                throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot count the sums of {}", record.name), GetLastError()));
        }
    }

    void MpqArchive::Sign()
    {
        if (!SFileSignArchive(m_handle, SIGNATURE_TYPE_WEAK))
            throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot sign {}", PathToUtf8(m_path)), GetLastError()));
    }

    void MpqArchive::Compact(const CompactProgress& progress)
    {
        // SFileCompactArchive flushes by itself but does not look at the result.
        FlushOrThrow();
        TMPQArchive& archive = Native(m_handle);
        if (!(archive.dwFlags & MPQ_FLAG_READ_ONLY) && archive.dwFileCount == 0)
            for (DWORD i = 0; i < archive.dwFileTableSize; ++i)
                if (!CanCopyWhenCompacting(archive, archive.pFileTable[i]))
                    throw ArchiveError(Failure::WriteFailed, fmt::format("cannot compact {}: a sector table of {} is broken", PathToUtf8(m_path), archive.pFileTable[i].szFileName));
        SFileSetCompactCallback(m_handle, ReportCompact, const_cast<CompactProgress*>(&progress));
        const bool compacted = SFileCompactArchive(m_handle, nullptr, false);
        const DWORD error = GetLastError();
        SFileSetCompactCallback(m_handle, nullptr, nullptr);
        if (!compacted)
            throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot compact {}", PathToUtf8(m_path)), error));
    }

    NamesMerge MpqArchive::MergeNames(const fs::path& namesFile)
    {
        const std::string text = ReadNamesText(namesFile);
        NamesMerge merge;
        std::vector<std::string> accepted;
        boost::unordered_flat_set<std::string, HashI, EqualToI> seen;
        NameBinder binder(Native(m_handle));
        ForEachPart(text, "\r\n", [&](std::string_view line) {
            const std::string name = StoredName(line);
            if (IsAliasName(name) || IsServiceName(name) || !binder.Knows(name))
                ++merge.dropped;
            else if (seen.insert(name).second)
                accepted.push_back(name);
        });
        if (accepted.empty())
            throw ArchiveError(Failure::NotFound, fmt::format("none of the names in {} is in the archive", PathToUtf8(namesFile)));
        merge.accepted = (uint32_t)accepted.size();

        const uint32_t unnamedBefore = Census().unnamed;
        for (const std::string& name : accepted)
            binder.Bind(name);
        merge.leftUnnamed = Census().unnamed;
        merge.changed = merge.leftUnnamed != unnamedBefore;
        // Adding names does not mark the archive as changed.
        if (merge.changed && !SFileSetAttributes(m_handle, SFileGetAttributes(m_handle)))
            throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot update {}", PathToUtf8(m_path)), GetLastError()));
        return merge;
    }

    void MpqArchive::FlushOrThrow()
    {
        if (!SaveChanges(m_handle))
            throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot save {}", PathToUtf8(m_path)), GetLastError()));
    }

    void MpqArchive::Finish()
    {
        // SFileCloseArchive does not report a failed write of the tables.
        FlushOrThrow();
        // ConvertMpqHeaderToFormat4 marks format 1 with tables from here on as malformed, and the file table of that hides files from 2 GiB.
        const TMPQHeader& header = *Native(m_handle).pHeader;
        if (Format() == 1 && ((header.dwHashTablePos | header.dwBlockTablePos) >= kMaxFormat1File))
            throw ArchiveError(Failure::WriteFailed, fmt::format("format 1 holds less than 2 GiB, and {} would pass that", PathToUtf8(m_path)));
        // ConvertMpqHeaderToFormat4 refuses format 3 with a block table that starts at the end of the archive, which is where SaveMPQTables puts one of no entries, and it takes a position of zero for no table.
        if (header.wFormatVersion == MPQ_FORMAT_VERSION_3 && header.dwBlockTableSize == 0)
        {
            const uint32_t noPosition = 0;
            ULONGLONG at = Native(m_handle).MpqPos + offsetof(TMPQHeader, dwBlockTablePos);
            if (!FileStream_Write(Native(m_handle).pStream, &at, &noPosition, sizeof(noPosition)))
                throw ArchiveError(Failure::WriteFailed, StormFailure(fmt::format("cannot save {}", PathToUtf8(m_path)), GetLastError()));
        }
        SFileCloseArchive(std::exchange(m_handle, nullptr));
    }
}
