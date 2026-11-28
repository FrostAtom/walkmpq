#include "ArchiveFixture.h"

#include <MpqCore/ArchiveRead.h>

// For the archives a test builds past MpqArchive on purpose, and for byte range locks.
#include <StormLib.h>

#include <boost/test/unit_test.hpp>

#include <bit>
#include <cstring>
#include <execution>
#include <functional>
#include <mutex>

namespace fs = std::filesystem;
using mpq::ArchiveFacts;
using mpq::ArchiveFile;
using mpq::ArchiveLayout;
using mpq::ArchiveRecord;
using mpq::ArchiveSource;
using mpq::EntryKey;
using mpq::Failure;
using mpq::FileMethod;
using mpq::FileVerification;
using mpq::MpqArchive;
using mpq::SignatureKind;
using mpq::SignatureState;
using namespace test;

namespace
{
    size_t CountUnnamed(const std::vector<ArchiveRecord>& records)
    {
        return (size_t)std::count_if(records.begin(), records.end(), [](const ArchiveRecord& r) { return !r.hasName; });
    }

    class FileLock
    {
    public:
        explicit FileLock(const fs::path& path)
        {
            m_file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (m_file == INVALID_HANDLE_VALUE || !LockFileEx(m_file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD, &m_range))
                throw std::runtime_error("cannot lock the archive");
        }
        ~FileLock()
        {
            UnlockFileEx(m_file, 0, MAXDWORD, MAXDWORD, &m_range);
            CloseHandle(m_file);
        }

    private:
        HANDLE m_file = INVALID_HANDLE_VALUE;
        OVERLAPPED m_range{};
    };

    std::vector<std::string> AllSuffixes()
    {
        std::vector<std::string> suffixes;
        for (std::string_view single : { "", "-single" })
            for (std::string_view encrypted : { "", "-encrypted", "-encrypted-v1" })
                for (std::string_view crc : { "", "-nocrc" })
                    suffixes.push_back(fmt::format("{}{}{}", single, encrypted, crc));
        return suffixes;
    }

    struct MatrixContent
    {
        std::string_view tag;
        ByteVector bytes;
        bool shrinks;
    };

    std::vector<MatrixContent> MatrixContents(uint32_t sector)
    {
        std::vector<MatrixContent> contents;
        contents.push_back({ "empty", {}, false });
        contents.push_back({ "byte", { 0x5A }, false });
        contents.push_back({ "noise", NoiseBytes(std::min<size_t>(sector + 17, 20000)), false });
        contents.push_back({ "large", CompressibleBytes(sector + sector / 2 + 7), true });
        return contents;
    }

    std::string DetectedProblem(const FileMethod& method, const std::optional<FileMethod>& detected, const MatrixContent& content)
    {
        if (!detected)
            return "no method detected";
        const bool compressed = (method.fileFlags & MPQ_FILE_COMPRESS) != 0;
        if (!compressed || !content.shrinks || method.firstSector == 0)
        {
            const FileMethod plain{ method.fileFlags, 0, 0 };
            const FileMethod expected = !compressed ? method : content.bytes.empty() ? mpq::WithZlib(method) : plain;
            return *detected == expected ? "" : fmt::format("detected {} instead of {}", mpq::MethodToken(*detected), mpq::MethodToken(expected));
        }
        if (detected->fileFlags != method.fileFlags)
            return fmt::format("detected flags {:#x} instead of {:#x}", detected->fileFlags, method.fileFlags);
        const bool lzma = method.firstSector == MPQ_COMPRESSION_LZMA;
        const bool ok = lzma ? detected->firstSector == MPQ_COMPRESSION_LZMA : detected->firstSector != 0 && (detected->firstSector & ~method.firstSector) == 0;
        return ok ? "" : fmt::format("detected mask {:#x} from {:#x}", detected->firstSector, method.firstSector);
    }

    std::vector<std::string> RunMatrixCell(int format, uint32_t sector, const std::vector<std::string>& tokens)
    {
        std::vector<std::string> problems;
        const std::vector<MatrixContent> contents = MatrixContents(sector);
        TempFolder folder;
        const fs::path path = folder / "matrix.mpq";
        ArchiveLayout layout = Room(format, (uint32_t)(tokens.size() * contents.size()));
        layout.sectorSize = sector;

        struct Written
        {
            std::string name;
            FileMethod method;
            const MatrixContent* content;
        };
        std::vector<Written> written;
        {
            MpqArchive archive = MpqArchive::Create(path, layout);
            for (const std::string& token : tokens)
            {
                const FileMethod method = mpq::ParseMethod(token);
                if (!mpq::FormatSupports(method, format))
                {
                    if (!Refused(Failure::BadUsage, [&] { archive.AddFile({ "refused" }, mpq::MemoryContent(contents[3].bytes), method, 0); }))
                        problems.push_back(fmt::format("{} was not refused", token));
                    continue;
                }
                for (const MatrixContent& content : contents)
                {
                    std::string name = fmt::format("m\\{}\\{}", token, content.tag);
                    try
                    {
                        archive.AddFile({ name }, mpq::MemoryContent(content.bytes), method, 0);
                        written.push_back({ std::move(name), method, &content });
                    }
                    catch (const mpq::ArchiveError& error)
                    {
                        problems.push_back(fmt::format("{}: {}", name, error.what()));
                    }
                }
            }
            archive.Finish();
        }

        const MpqArchive reader = MpqArchive::OpenForList({ path });
        const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
        for (const Written& entry : written)
        {
            try
            {
                if (ReadEntry(reader, { entry.name }) != entry.content->bytes)
                    problems.push_back(fmt::format("{}: other bytes", entry.name));
                const std::string detected = DetectedProblem(entry.method, reader.DetectMethod({ entry.name }), *entry.content);
                if (!detected.empty())
                    problems.push_back(fmt::format("{}: {}", entry.name, detected));
                const FileVerification verdict = verifier.VerifyFile({ entry.name });
                if (verdict.Failed())
                    problems.push_back(fmt::format("{}: verify failed", entry.name));
                if (!entry.content->bytes.empty() && !(verdict.hasCrc && verdict.hasMd5))
                    problems.push_back(fmt::format("{}: nothing to verify", entry.name));
            }
            catch (const std::exception& error)
            {
                problems.push_back(fmt::format("{}: {}", entry.name, error.what()));
            }
        }
        return problems;
    }
}

BOOST_AUTO_TEST_SUITE(mpq_archive_tokens)

BOOST_AUTO_TEST_CASE(method_tokens_read_back_as_the_same_method)
{
    for (std::string_view base : { "stored", "zlib", "lzma", "bzip2", "pkware", "sparse", "sparse+zlib", "sparse+bzip2", "implode", "wave-high", "0x02", "0x2a", "0x3a", "0x00" })
        for (const std::string& suffix : AllSuffixes())
        {
            const std::string token = fmt::format("{}{}", base, suffix);
            const FileMethod method = mpq::ParseMethod(token);
            BOOST_TEST_CONTEXT(token)
            {
                BOOST_TEST((mpq::ParseMethod(mpq::MethodToken(method)) == method));
                BOOST_TEST(mpq::MethodToken(mpq::ParseMethod(mpq::MethodToken(method))) == mpq::MethodToken(method));
            }
        }
    for (std::string_view token : { "huffman", "huffman-encrypted", "huffman-nocrc", "wave", "wave-mono", "wave-encrypted-v1", "wave-mono-nocrc", "0x81", "0x41-encrypted" })
        BOOST_TEST((mpq::ParseMethod(mpq::MethodToken(mpq::ParseMethod(token))) == mpq::ParseMethod(token)), token);
}

BOOST_AUTO_TEST_CASE(method_table_holds_the_constants_of_the_plan)
{
    const auto check = [](std::string_view token, uint32_t flags, uint8_t first, uint8_t next) {
        const FileMethod method = mpq::ParseMethod(token);
        BOOST_TEST_CONTEXT(token)
        {
            BOOST_TEST(method.fileFlags == flags);
            BOOST_TEST((int)method.firstSector == (int)first);
            BOOST_TEST((int)method.nextSectors == (int)next);
        }
    };
    const uint32_t sectored = MPQ_FILE_COMPRESS | MPQ_FILE_SECTOR_CRC;
    check("stored", 0, 0, 0);
    check("zlib", sectored, 0x02, 0x02);
    check("lzma", sectored, 0x12, 0x12);
    check("bzip2", sectored, 0x10, 0x10);
    check("pkware", sectored, 0x08, 0x08);
    check("huffman", sectored, 0x01, 0x01);
    check("sparse", sectored, 0x20, 0x20);
    check("sparse+zlib", sectored, 0x22, 0x22);
    check("sparse+bzip2", sectored, 0x30, 0x30);
    check("implode", MPQ_FILE_IMPLODE | MPQ_FILE_SECTOR_CRC, 0, 0);
    check("wave-high", sectored, 0x08, 0x08);
    check("wave", sectored, 0x08, 0x81);
    check("wave-mono", sectored, 0x08, 0x41);
    check("0x2a", sectored, 0x2A, 0x2A);
    check("zlib-single", MPQ_FILE_COMPRESS | MPQ_FILE_SINGLE_UNIT, 0x02, 0x02);
    check("zlib-nocrc", MPQ_FILE_COMPRESS, 0x02, 0x02);
    check("zlib-encrypted", sectored | MPQ_FILE_ENCRYPTED | MPQ_FILE_KEY_V2, 0x02, 0x02);
    check("zlib-encrypted-v1", sectored | MPQ_FILE_ENCRYPTED, 0x02, 0x02);
    check("lzma-single-encrypted", MPQ_FILE_COMPRESS | MPQ_FILE_SINGLE_UNIT | MPQ_FILE_ENCRYPTED | MPQ_FILE_KEY_V2, 0x12, 0x12);
    check("stored-encrypted", MPQ_FILE_ENCRYPTED | MPQ_FILE_KEY_V2, 0, 0);
}

BOOST_AUTO_TEST_CASE(method_tokens_have_one_canonical_spelling)
{
    const auto canonical = [](std::string_view token) { return mpq::MethodToken(mpq::ParseMethod(token)); };
    BOOST_TEST(canonical("wave-high") == "pkware");
    BOOST_TEST(canonical("0x02") == "zlib");
    BOOST_TEST(canonical("0X12") == "lzma");
    BOOST_TEST(canonical("0x22") == "sparse+zlib");
    BOOST_TEST(canonical("0x7B") == "0x7b");
    BOOST_TEST(canonical("ZLIB-SINGLE") == "zlib-single");
    BOOST_TEST(canonical("stored-nocrc") == "stored");
    BOOST_TEST(canonical("zlib-single-nocrc") == "zlib-single");
    BOOST_TEST(canonical("zlib-encrypted-nocrc") == "zlib-encrypted-nocrc");
    BOOST_TEST(canonical("zlib-single-encrypted-v1") == "zlib-single-encrypted-v1");
    BOOST_TEST(canonical("wave-mono") == "wave-mono");
    BOOST_TEST(canonical("implode-nocrc") == "implode-nocrc");
}

BOOST_AUTO_TEST_CASE(bad_method_tokens_are_refused)
{
    for (std::string_view token : { "", "zip", "zlib-", "-single", "zlib-encrypted-single", "zlib-nocrc-single", "zlib-encrypted-v2", "0x", "0xZZ", "0x100", "2", "0x04", "0x06", "0xFF" })
        BOOST_TEST(Refused(Failure::BadUsage, [&] { mpq::ParseMethod(token); }), token);
    for (std::string_view token : { "huffman-single", "wave-single", "wave-mono-single", "0x01-single", "0x41-single", "0x81-single", "0x40-single" })
        BOOST_TEST(Refused(Failure::BadUsage, [&] { mpq::ParseMethod(token); }), token);
}

BOOST_AUTO_TEST_CASE(method_properties)
{
    BOOST_TEST(mpq::IsLossy(mpq::ParseMethod("wave")));
    BOOST_TEST(mpq::IsLossy(mpq::ParseMethod("0x41")));
    BOOST_TEST(!mpq::IsLossy(mpq::ParseMethod("huffman")));
    BOOST_TEST(!mpq::IsLossy(mpq::ParseMethod("wave-high")));
    BOOST_TEST(mpq::IsSingleUnit(mpq::ParseMethod("stored-single")));
    BOOST_TEST(!mpq::IsSingleUnit(mpq::ParseMethod("zlib")));
    BOOST_TEST(mpq::MethodToken(mpq::WithZlib(mpq::ParseMethod("lzma-single-encrypted"))) == "zlib-single-encrypted");
    BOOST_TEST(mpq::MethodToken(mpq::WithZlib(mpq::ParseMethod("implode-nocrc"))) == "zlib-nocrc");
}

BOOST_AUTO_TEST_CASE(client_reads_only_what_its_code_takes)
{
    for (std::string_view token : { "stored", "zlib", "lzma", "bzip2", "pkware", "sparse", "sparse+zlib", "sparse+bzip2", "zlib-single", "lzma-single-encrypted", "zlib-encrypted-v1", "zlib-nocrc", "wave-high", "0x30", "stored-single-encrypted",
                                    "stored-single-encrypted-v1", "0x00", "0x00-single", "implode", "implode-single", "implode-encrypted", "implode-encrypted-v1-nocrc" })
        BOOST_TEST(mpq::ClientReads(mpq::ParseMethod(token)), token);
    for (std::string_view token : { "huffman", "wave", "wave-mono", "stored-encrypted", "stored-encrypted-v1", "0x0a", "0x81", "0x41" })
        BOOST_TEST(!mpq::ClientReads(mpq::ParseMethod(token)), token);
}

BOOST_AUTO_TEST_CASE(formats_support_what_stormlib_can_read_back)
{
    const auto supports = [](std::string_view token, int format) { return mpq::FormatSupports(mpq::ParseMethod(token), format); };
    BOOST_TEST(!supports("lzma", 1));
    BOOST_TEST(!supports("lzma-single", 1));
    BOOST_TEST(supports("lzma", 2));
    BOOST_TEST(supports("lzma", 3));
    BOOST_TEST(supports("lzma", 4));
    BOOST_TEST(supports("huffman", 1));
    BOOST_TEST(!supports("huffman", 2));
    BOOST_TEST(!supports("huffman", 3));
    BOOST_TEST(!supports("huffman", 4));
    BOOST_TEST(supports("0x0b", 1));
    BOOST_TEST(!supports("0x0a", 2));
    BOOST_TEST(!supports("0x28", 2));
    BOOST_TEST(supports("wave", 2));
    BOOST_TEST(supports("wave-mono", 4));
    BOOST_TEST(!supports("0x40", 2));
    BOOST_TEST(supports("0x40", 1));
    BOOST_TEST(!supports("0x60", 1));
    BOOST_TEST(!supports("0xA1", 1));
    BOOST_TEST(supports("implode", 2));
    BOOST_TEST(supports("stored", 1));
    BOOST_TEST(Refused(Failure::BadUsage, [] { mpq::RequireMethodOnFormat(mpq::ParseMethod("lzma"), 1); }));
    BOOST_TEST(!FailureOf([] { mpq::RequireMethodOnFormat(mpq::ParseMethod("lzma"), 2); }));
}

BOOST_AUTO_TEST_CASE(locale_tokens)
{
    const std::pair<std::string_view, uint32_t> table[] = {
        { "neutral", 0 }, { "zhTW", 0x404 }, { "deDE", 0x407 }, { "enUS", 0x409 }, { "esES", 0x40A }, { "frFR", 0x40C }, { "itIT", 0x410 },
        { "jaJP", 0x411 }, { "koKR", 0x412 }, { "plPL", 0x415 }, { "ptPT", 0x416 }, { "ruRU", 0x419 }, { "enGB", 0x809 },
    };
    for (const auto& [token, locale] : table)
    {
        BOOST_TEST(mpq::ParseLocale(token) == locale, token);
        BOOST_TEST(mpq::LocaleToken(locale) == token);
    }
    BOOST_TEST(mpq::ParseLocale("ENUS") == kEnUs);
    BOOST_TEST(mpq::ParseLocale("0x0409") == kEnUs);
    BOOST_TEST(mpq::ParseLocale("0x0") == 0u);
    BOOST_TEST(mpq::ParseLocale("0xFFFF") == 0xFFFFu);
    BOOST_TEST(mpq::LocaleToken(0x401) == "0x0401");
    BOOST_TEST(mpq::ParseLocale(mpq::LocaleToken(0x401)) == 0x401u);
    for (std::string_view token : { "", "xxXX", "0x", "0x10000", "0xGGGG", "1033" })
        BOOST_TEST(Refused(Failure::BadUsage, [&] { mpq::ParseLocale(token); }), token);
}

BOOST_AUTO_TEST_CASE(service_and_alias_names)
{
    for (std::string_view name : { "(listfile)", "(attributes)", "(signature)", "(LISTFILE)", "(Attributes)" })
        BOOST_TEST(mpq::IsServiceName(name), name);
    for (std::string_view name : { "(a).txt", "(user data)", "(listfile).txt", "dir\\(listfile)", "listfile", "" })
        BOOST_TEST(!mpq::IsServiceName(name), name);
    for (std::string_view name : { "File00000001.xxx", "file00000001.blp", "FILE12345678.", "File00000000.a.b" })
        BOOST_TEST(mpq::IsAliasName(name), name);
    for (std::string_view name : { "File0000001.xxx", "File00000001", "File0000000a.xxx", "Xile00000001.xxx", "dir\\File00000001.xxx", "" })
        BOOST_TEST(!mpq::IsAliasName(name), name);
}

BOOST_AUTO_TEST_CASE(attribute_columns)
{
    BOOST_TEST(mpq::ParseAttributeColumns("crc32") == (uint32_t)MPQ_ATTRIBUTE_CRC32);
    BOOST_TEST(mpq::ParseAttributeColumns("filetime") == (uint32_t)MPQ_ATTRIBUTE_FILETIME);
    BOOST_TEST(mpq::ParseAttributeColumns("md5") == (uint32_t)MPQ_ATTRIBUTE_MD5);
    BOOST_TEST(mpq::ParseAttributeColumns("patch-bit") == (uint32_t)MPQ_ATTRIBUTE_PATCH_BIT);
    BOOST_TEST(mpq::ParseAttributeColumns("crc32,filetime,md5,patch-bit") == (uint32_t)MPQ_ATTRIBUTE_ALL);
    BOOST_TEST(mpq::ParseAttributeColumns("md5,crc32,md5") == (uint32_t)(MPQ_ATTRIBUTE_MD5 | MPQ_ATTRIBUTE_CRC32));
    BOOST_TEST(mpq::ParseAttributeColumns("none") == 0u);
    BOOST_TEST(mpq::AttributeColumnsToken(0) == "none");
    BOOST_TEST(mpq::AttributeColumnsToken(mpq::DefaultAttributeColumns()) == "crc32,filetime,md5");
    BOOST_TEST(mpq::AttributeColumnsToken(MPQ_ATTRIBUTE_ALL) == "crc32,filetime,md5,patch-bit");
    BOOST_TEST(mpq::ParseAttributeColumns(mpq::AttributeColumnsToken(MPQ_ATTRIBUTE_PATCH_BIT | MPQ_ATTRIBUTE_MD5)) == (uint32_t)(MPQ_ATTRIBUTE_PATCH_BIT | MPQ_ATTRIBUTE_MD5));
    for (std::string_view tokens : { "", "crc", "crc32,", ",crc32", "crc32,,md5", "none,crc32", "crc32,none", "CRC32" })
        BOOST_TEST(Refused(Failure::BadUsage, [&] { mpq::ParseAttributeColumns(tokens); }), tokens);
}

BOOST_AUTO_TEST_CASE(open_flags)
{
    const auto parse = [](std::vector<std::string> tokens) { return mpq::ParseOpenFlags(tokens); };
    BOOST_TEST(parse({}) == 0u);
    BOOST_TEST(parse({ "force-v1" }) == (uint32_t)MPQ_OPEN_FORCE_MPQ_V1);
    BOOST_TEST(parse({ "no-header-search" }) == (uint32_t)MPQ_OPEN_NO_HEADER_SEARCH);
    BOOST_TEST(parse({ "check-crc" }) == (uint32_t)MPQ_OPEN_CHECK_SECTOR_CRC);
    BOOST_TEST(parse({ "stream-part" }) == (uint32_t)STREAM_PROVIDER_PARTIAL);
    BOOST_TEST(parse({ "stream-mpqe" }) == (uint32_t)STREAM_PROVIDER_MPQE);
    BOOST_TEST(parse({ "stream-block4" }) == (uint32_t)STREAM_PROVIDER_BLOCK4);
    BOOST_TEST(parse({ "check-crc", "no-header-search", "stream-mpqe", "stream-mpqe" }) == (uint32_t)(MPQ_OPEN_CHECK_SECTOR_CRC | MPQ_OPEN_NO_HEADER_SEARCH | STREAM_PROVIDER_MPQE));
    BOOST_TEST(Refused(Failure::BadUsage, [&] { parse({ "stream-part", "stream-mpqe" }); }));
    BOOST_TEST(Refused(Failure::BadUsage, [&] { parse({ "--force-v1" }); }));
    BOOST_TEST(Refused(Failure::BadUsage, [&] { parse({ "" }); }));
    BOOST_TEST(mpq::IsOpenFlagToken("stream-block4"));
    BOOST_TEST(!mpq::IsOpenFlagToken("unnamed"));
    BOOST_TEST(mpq::OpenFlagsAllowEditing(0));
    BOOST_TEST(mpq::OpenFlagsAllowEditing(parse({ "check-crc", "no-header-search" })));
    for (std::string_view token : { "force-v1", "stream-part", "stream-mpqe", "stream-block4" })
        BOOST_TEST(!mpq::OpenFlagsAllowEditing(parse({ std::string(token) })), token);
}

BOOST_AUTO_TEST_CASE(max_files_formula)
{
    BOOST_TEST(mpq::GrownMaxFiles(2) == 3u);
    BOOST_TEST(mpq::GrownMaxFiles(9) == 12u);
    BOOST_TEST(mpq::MaxFilesFor(0) == 3u);
    BOOST_TEST(mpq::MaxFilesFor(7) == 12u);
    BOOST_TEST(mpq::MaxFilesFor(3000) == 4003u);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(name_matching)

BOOST_AUTO_TEST_CASE(wildcards)
{
    BOOST_TEST(mpq::WildcardMatch("*", ""));
    BOOST_TEST(mpq::WildcardMatch("", ""));
    BOOST_TEST(!mpq::WildcardMatch("", "a"));
    BOOST_TEST(!mpq::WildcardMatch("?", ""));
    BOOST_TEST(mpq::WildcardMatch("a*c", "abbbc"));
    BOOST_TEST(mpq::WildcardMatch("a*c", "ac"));
    BOOST_TEST(!mpq::WildcardMatch("a*c", "abd"));
    BOOST_TEST(mpq::WildcardMatch("*.blp", "Textures\\Sub\\x.blp"));
    BOOST_TEST(mpq::WildcardMatch("Textures\\*", "Textures\\Sub\\x.blp"));
    BOOST_TEST(mpq::WildcardMatch("T?xt", "Text"));
    BOOST_TEST(mpq::WildcardMatch("a?b", "a\\b"));
    BOOST_TEST(mpq::WildcardMatch("*a*b*c*", "xxaxxbxxcxx"));
    BOOST_TEST(!mpq::WildcardMatch("*a*b*c*", "xxaxxcxxbxx"));
    BOOST_TEST(mpq::WildcardMatch("*x", "*x"));
    BOOST_TEST(mpq::WildcardMatch("**", "abc"));
}

BOOST_AUTO_TEST_CASE(question_mark_is_one_utf8_character)
{
    BOOST_TEST(mpq::WildcardMatch("?.txt", "я.txt"));
    BOOST_TEST(!mpq::WildcardMatch("??.txt", "я.txt"));
    BOOST_TEST(mpq::WildcardMatch("?", "日"));
    BOOST_TEST(mpq::WildcardMatch("?", "😀"));
    BOOST_TEST(!mpq::WildcardMatch("?", "ab"));
    BOOST_TEST(mpq::WildcardMatch("*?x", "яx"));
    BOOST_TEST(!mpq::WildcardMatch("*??x", "яx"));
    BOOST_TEST(mpq::WildcardMatch("*?я", "яя"));
    BOOST_TEST(mpq::WildcardMatch("папка\\?.txt", "папка\\ф.txt"));
}

BOOST_AUTO_TEST_CASE(case_folds_for_ascii_letters_only)
{
    BOOST_TEST(mpq::WildcardMatch("INTERFACE\\*", "interface\\a"));
    BOOST_TEST(!mpq::WildcardMatch("Я.txt", "я.txt"));
    BOOST_TEST(mpq::WildcardMatch("я.TXT", "я.txt"));
    BOOST_TEST(mpq::MaskMatches("Я", "Я"));
    BOOST_TEST(!mpq::MaskMatches("Я", "я"));
    BOOST_TEST(!mpq::NameMatches("ПАПКА", "папка\\a"));
    BOOST_TEST(mpq::NameMatches("INTER", "interface\\a"));
}

BOOST_AUTO_TEST_CASE(slashes_do_not_differ)
{
    BOOST_TEST(mpq::WildcardMatch("a/b", "a\\b"));
    BOOST_TEST(mpq::WildcardMatch("a\\b", "a/b"));
    BOOST_TEST(mpq::MaskMatches("a/b.txt", "a\\b.txt"));
    BOOST_TEST(mpq::MaskMatches("a/*", "a\\b\\c.txt"));
    BOOST_TEST(mpq::NameMatches("dir/sub", "a\\dir\\sub\\c"));
    BOOST_TEST(mpq::NameMatches("dir\\sub", "a/dir/sub/c"));
}

BOOST_AUTO_TEST_CASE(filter)
{
    BOOST_TEST(mpq::NameMatches("", "anything"));
    BOOST_TEST(mpq::NameMatches("face", "Interface\\a.lua"));
    BOOST_TEST(!mpq::NameMatches("nope", "Interface\\a.lua"));
    BOOST_TEST(mpq::NameMatches("*.lua", "Interface\\a.lua"));
    BOOST_TEST(mpq::NameMatches("a.l?a", "Interface\\a.lua"));
    BOOST_TEST(mpq::NameMatches("?.lua", "Interface\\ф.lua"));
    BOOST_TEST(mpq::NameMatches("Interface", "Other\\Interface2\\x;y"));
    BOOST_TEST(!mpq::NameMatches("b*", "Interface\\a.lua"));
}

BOOST_AUTO_TEST_CASE(masks)
{
    BOOST_TEST(mpq::MaskMatches("a.txt", "A.TXT"));
    BOOST_TEST(!mpq::MaskMatches("a.txt", "dir\\a.txt"));
    BOOST_TEST(mpq::MaskMatches("*\\a.txt", "dir\\a.txt"));
    BOOST_TEST(!mpq::MaskMatches("", "a"));
    BOOST_TEST(!mpq::MaskMatches(";", "a"));
    BOOST_TEST(mpq::MaskMatches("*.mp3;*.dbc", "x.dbc"));
    BOOST_TEST(mpq::MaskMatches("*.mp3;*.dbc", "x.mp3"));
    BOOST_TEST(!mpq::MaskMatches("*.mp3;*.dbc", "x.blp"));
    BOOST_TEST(mpq::MaskMatches("a;b.txt", "a"));
    BOOST_TEST(mpq::MaskMatches("a;b.txt", "b.txt"));
    BOOST_TEST(!mpq::MaskMatches("a;b.txt", "a;b.txt"));
    BOOST_TEST(mpq::MaskMatches(";;x;;", "x"));
    BOOST_TEST(mpq::MaskMatches("Textures\\", "textures\\sub\\x.blp"));
    BOOST_TEST(mpq::MaskMatches("Textures/", "textures\\x.blp"));
    BOOST_TEST(!mpq::MaskMatches("Textures\\", "Textures"));
    BOOST_TEST(!mpq::MaskMatches("Textures\\", "Textures2\\x.blp"));
    BOOST_TEST(mpq::MaskMatches("Tex*\\", "Textures\\x.blp"));
    BOOST_TEST(mpq::MaskMatches("x.blp;Models/", "Models\\m.m2"));
    BOOST_TEST(mpq::MaskMatches("?.txt", "я.txt"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mpq_archive_matrix)

BOOST_AUTO_TEST_CASE(every_method_format_and_sector_reads_back)
{
    std::vector<std::string> tokens;
    for (std::string_view base : { "stored", "zlib", "lzma", "bzip2", "pkware", "huffman", "sparse", "sparse+zlib", "sparse+bzip2", "implode", "wave-high", "0x00", "0x0b", "0x13", "0x3b" })
        for (const std::string& suffix : AllSuffixes())
        {
            std::string token = fmt::format("{}{}", base, suffix);
            if (FailureOf([&] { mpq::ParseMethod(token); }))
                BOOST_TEST((suffix.starts_with("-single") && (mpq::ParseMethod(base).firstSector & MPQ_COMPRESSION_HUFFMANN)), token);
            else
                tokens.push_back(std::move(token));
        }
    struct Cell
    {
        int format;
        uint32_t sector;
    };
    std::vector<Cell> cells;
    for (int format : kFormats)
        for (uint32_t sector : { 1024u, 4096u, 65536u, 1u << 20 })
            cells.push_back({ format, sector });

    // Starts StormLib's one-time setup before the threads race for it.
    {
        TempFolder folder;
        MpqArchive::Create(folder / "first.mpq", {}).Finish();
    }
    std::mutex guard;
    std::vector<std::string> problems;
    std::for_each(std::execution::par, cells.begin(), cells.end(), [&](const Cell& cell) {
        std::vector<std::string> found;
        try
        {
            found = RunMatrixCell(cell.format, cell.sector, tokens);
        }
        catch (const std::exception& error)
        {
            found.push_back(error.what());
        }
        const std::lock_guard lock(guard);
        for (const std::string& problem : found)
            problems.push_back(fmt::format("format {} sector {}: {}", cell.format, cell.sector, problem));
    });
    BOOST_TEST(problems.size() == 0u);
    for (size_t i = 0; i < std::min<size_t>(problems.size(), 40); ++i)
        BOOST_TEST_MESSAGE(problems[i]);
    if (!problems.empty())
        BOOST_ERROR(boost::algorithm::join(std::vector<std::string>(problems.begin(), problems.begin() + std::min<size_t>(problems.size(), 40)), "\n"));
}

BOOST_AUTO_TEST_CASE(every_mask_is_refused_or_reads_back)
{
    const ByteVector packable = CompressibleBytes(9000);
    const ByteVector noise = NoiseBytes(9000);
    const ByteVector stereo = PcmWave(2, 4000);
    const ByteVector mono = PcmWave(1, 8000);
    for (int format : kFormats)
    {
        TempFolder folder;
        const fs::path path = folder / "masks.mpq";
        MpqArchive archive = MpqArchive::Create(path, Room(format, 600));
        for (int mask = 0; mask < 256; ++mask)
        {
            const std::string token = fmt::format("0x{:02x}", mask);
            BOOST_TEST_CONTEXT(fmt::format("format {} mask {}", format, token))
            {
                if (mask & 0x04)
                {
                    BOOST_TEST(Refused(Failure::BadUsage, [&] { mpq::ParseMethod(token); }));
                    continue;
                }
                const FileMethod method = mpq::ParseMethod(token);
                if (!mpq::FormatSupports(method, format))
                {
                    BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.AddFile({ "x" }, mpq::MemoryContent(packable), method, 0); }));
                    continue;
                }
                if (mpq::IsLossy(method))
                {
                    const ByteVector& wave = mask & 0x80 ? stereo : mono;
                    BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.AddFile({ "x" }, mpq::MemoryContent(packable), method, 0); }));
                    const std::string name = token + "\\wave";
                    archive.AddFile({ name }, mpq::MemoryContent(wave), method, 0);
                    BOOST_TEST(ReadEntry(archive, { name }).size() == wave.size());
                    continue;
                }
                const std::string first = token + "\\packable";
                const std::string second = token + "\\noise";
                archive.AddFile({ first }, mpq::MemoryContent(packable), method, 0);
                archive.AddFile({ second }, mpq::MemoryContent(noise), method, 0);
                BOOST_TEST((ReadEntry(archive, { first }) == packable));
                BOOST_TEST((ReadEntry(archive, { second }) == noise));
            }
        }
        archive.Finish();
    }
}

BOOST_AUTO_TEST_CASE(wave_methods_compress_all_sectors_but_the_first)
{
    for (int format : kFormats)
        for (uint32_t sector : { 1024u, 4096u, 65536u })
            for (std::string_view suffix : { "", "-encrypted", "-encrypted-v1", "-nocrc" })
            {
                BOOST_TEST_CONTEXT(fmt::format("format {} sector {} suffix {}", format, sector, suffix))
                {
                    const ByteVector stereo = PcmWave(2, sector);
                    const ByteVector mono = PcmWave(1, sector * 2);
                    const std::string waveToken = fmt::format("wave{}", suffix);
                    const std::string monoToken = fmt::format("wave-mono{}", suffix);
                    TempFolder folder;
                    const fs::path path = folder / "w.mpq";
                    ArchiveLayout layout = Room(format);
                    layout.sectorSize = sector;
                    MpqArchive archive = MpqArchive::Create(path, layout);
                    AddBytes(archive, { "s.wav" }, stereo, waveToken);
                    AddBytes(archive, { "m.wav" }, mono, monoToken);
                    archive.Finish();

                    const MpqArchive reader = MpqArchive::OpenForList({ path });
                    for (const auto& [name, original, token] : { std::tuple{ "s.wav", &stereo, "pkware" }, std::tuple{ "m.wav", &mono, "pkware" } })
                    {
                        const ByteVector back = ReadEntry(reader, { name });
                        BOOST_TEST(back.size() == original->size());
                        BOOST_TEST(std::equal(back.begin(), back.begin() + sector, original->begin()));
                        BOOST_TEST(!std::equal(back.begin(), back.end(), original->begin()));
                        const std::optional<FileMethod> detected = reader.DetectMethod({ name });
                        BOOST_REQUIRE(detected.has_value());
                        BOOST_TEST(mpq::MethodToken(*detected) == fmt::format("{}{}", token, suffix));
                    }
                    const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
                    for (std::string_view name : { "s.wav", "m.wav" })
                    {
                        const FileVerification verdict = verifier.VerifyFile({ name });
                        BOOST_TEST(!verdict.Failed());
                        BOOST_TEST(verdict.lossy);
                    }
                }
            }
}

BOOST_AUTO_TEST_CASE(a_wave_whose_first_sector_does_not_shrink_shows_its_lossy_mask)
{
    constexpr uint32_t kSector = 4096;
    ByteVector wave = PcmWave(2, kSector * 2);
    const ByteVector noise = NoiseBytes(kSector - 100);
    std::copy(noise.begin(), noise.end(), wave.begin() + 100);
    TempFolder folder;
    const fs::path path = folder / "w.mpq";
    MpqArchive archive = MpqArchive::Create(path, Room(2));
    AddBytes(archive, { "w.wav" }, wave, "wave");
    const std::optional<FileMethod> detected = archive.DetectMethod({ "w.wav" });
    BOOST_REQUIRE(detected.has_value());
    BOOST_TEST(mpq::MethodToken(*detected) == "0x81");
    BOOST_TEST(mpq::IsLossy(*detected));
    BOOST_TEST((mpq::ParseMethod(mpq::MethodToken(*detected)) == *detected));
    archive.Finish();
}

BOOST_AUTO_TEST_CASE(wave_tail_of_any_size_reads_back)
{
    constexpr uint32_t kSector = 1024;
    for (int format : kFormats)
    {
        TempFolder folder;
        const fs::path path = folder / "tails.mpq";
        ArchiveLayout layout = Room(format, 2 * 300);
        layout.sectorSize = kSector;
        MpqArchive archive = MpqArchive::Create(path, layout);
        const ByteVector stereo = PcmWave(2, 1000);
        const ByteVector mono = PcmWave(1, 2000);
        std::vector<std::pair<std::string, size_t>> files;
        for (size_t tail = 0; tail < 300; ++tail)
        {
            const size_t size = 3 * kSector + tail;
            const std::string stereoName = fmt::format("s{}", tail);
            const std::string monoName = fmt::format("m{}", tail);
            AddBytes(archive, { stereoName }, std::span(stereo).first(size), "wave");
            AddBytes(archive, { monoName }, std::span(mono).first(size), "wave-mono");
            files.emplace_back(stereoName, size);
            files.emplace_back(monoName, size);
        }
        archive.Finish();
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
        for (const auto& [name, size] : files)
        {
            BOOST_TEST(ReadEntry(reader, { name }).size() == size, name);
            BOOST_TEST(!verifier.VerifyFile({ name }).Failed(), name);
        }
    }
}

BOOST_AUTO_TEST_CASE(wave_methods_need_a_matching_pcm_file)
{
    TempFolder folder;
    MpqArchive archive = MpqArchive::Create(folder / "a.mpq", {});
    const auto add = [&](std::string_view token, std::span<const uint8_t> bytes) { return FailureOf([&] { AddBytes(archive, { "w" }, bytes, token); }); };
    const ByteVector stereo = PcmWave(2, 4000);
    const ByteVector mono = PcmWave(1, 4000);
    const ByteVector text = CompressibleBytes(9000);
    BOOST_TEST((add("wave", text) == Failure::BadUsage));
    BOOST_TEST((add("wave", mono) == Failure::BadUsage));
    BOOST_TEST((add("wave-mono", stereo) == Failure::BadUsage));
    BOOST_TEST((add("wave", {}) == Failure::BadUsage));
    ByteVector eightBit = stereo;
    eightBit[34] = 8;
    BOOST_TEST((add("wave", eightBit) == Failure::BadUsage));
    ByteVector compressedWave = stereo;
    compressedWave[20] = 2;
    BOOST_TEST((add("wave", compressedWave) == Failure::BadUsage));
    BOOST_TEST(!archive.OpenVariant({ "w" }).has_value());
    BOOST_TEST(!add("wave", stereo).has_value());
    BOOST_TEST(!add("wave-mono", mono).has_value());
    BOOST_TEST(!add("wave-high", text).has_value());
    archive.Finish();
}

BOOST_AUTO_TEST_CASE(first_compressed_sector_tells_the_method)
{
    constexpr uint32_t kSector = 4096;
    ByteVector mixed = NoiseBytes(kSector);
    const ByteVector tail = CompressibleBytes(kSector);
    mixed.insert(mixed.end(), tail.begin(), tail.end());
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    MpqArchive archive = MpqArchive::Create(path, Room(2));
    AddBytes(archive, { "lzma" }, mixed, "lzma");
    AddBytes(archive, { "bzip2" }, mixed, "bzip2-encrypted");
    AddBytes(archive, { "noise" }, NoiseBytes(3 * kSector), "lzma");
    AddBytes(archive, { "single" }, NoiseBytes(kSector), "lzma-single");
    AddBytes(archive, { "singleSmall" }, CompressibleBytes(kSector), "lzma-single");
    AddBytes(archive, { "singleEncrypted" }, CompressibleBytes(kSector), "bzip2-single-encrypted");
    AddBytes(archive, { "stored" }, mixed, "stored");
    AddBytes(archive, { "implode" }, mixed, "implode");
    AddBytes(archive, { "empty" }, {}, "lzma");
    AddBytes(archive, { "emptyStored" }, {}, "stored");
    AddBytes(archive, { "emptyImplode" }, {}, "implode");
    archive.Finish();
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    const auto token = [&](std::string_view name) { return mpq::MethodToken(reader.DetectMethod({ name }).value()); };
    BOOST_TEST(token("lzma") == "lzma");
    BOOST_TEST(token("bzip2") == "bzip2-encrypted");
    BOOST_TEST(token("noise") == "uncompressed");
    BOOST_TEST(token("single") == "uncompressed-single");
    BOOST_TEST(token("singleSmall") == "lzma-single");
    BOOST_TEST(token("singleEncrypted") == "bzip2-single-encrypted");
    BOOST_TEST(token("stored") == "stored");
    BOOST_TEST(token("implode") == "implode");
    BOOST_TEST(token("empty") == "zlib");
    BOOST_TEST(token("emptyStored") == "stored");
    BOOST_TEST(token("emptyImplode") == "implode");
    BOOST_TEST(!reader.DetectMethod({ "absent" }).has_value());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mpq_archive_write)

BOOST_AUTO_TEST_CASE(a_sparse_sector_with_few_bytes_after_zeros_reads_back)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    std::vector<std::pair<std::string, ByteVector>> files;
    const std::string_view methods[] = { "sparse", "sparse+zlib", "sparse+bzip2", "sparse-single", "sparse+zlib-single", "sparse+bzip2-single", "sparse-encrypted", "sparse+zlib-single-encrypted-v1" };
    {
        MpqArchive archive = MpqArchive::Create(path, Room(2, 256));
        for (std::string_view method : methods)
            for (size_t size : { 7u, 1000u, 4096u, 5000u, 8192u, 8195u })
                for (size_t tail : { 1u, 2u, 3u, 4u })
                {
                    ByteVector bytes(size);
                    std::fill(bytes.end() - tail, bytes.end(), 0xAB);
                    if (size >= 4096)
                        std::fill_n(bytes.begin() + 4096 - tail, tail, 0xCD);
                    std::string name = fmt::format("{} {} {}.bin", method, size, tail);
                    std::replace(name.begin(), name.end(), '+', '_');
                    AddBytes(archive, { name }, bytes, method);
                    files.emplace_back(std::move(name), std::move(bytes));
                }
        archive.Finish();
    }
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
    for (const auto& [name, bytes] : files)
        BOOST_TEST_CONTEXT(name)
        {
            BOOST_TEST((ReadEntry(reader, { name }) == bytes));
            BOOST_TEST(reader.DetectMethod({ name }).has_value());
            BOOST_TEST(!verifier.VerifyFile({ name }).Failed());
        }
}

BOOST_AUTO_TEST_CASE(any_pattern_of_zeros_survives_sparse)
{
    constexpr size_t kLongestShortFile = 10;
    constexpr size_t kLongFiles = 2000;
    constexpr std::array<size_t, 14> kRunLengths = { 1, 2, 3, 4, 5, 0x7F, 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87 };

    std::vector<ByteVector> files;
    for (size_t size = 1; size <= kLongestShortFile; ++size)
        for (size_t pattern = 0; pattern < (size_t)1 << size; ++pattern)
        {
            ByteVector bytes(size);
            for (size_t bit = 0; bit < size; ++bit)
                bytes[bit] = pattern >> bit & 1 ? 0xAB : 0;
            files.push_back(std::move(bytes));
        }
    const ByteVector draws = NoiseBytes(kLongFiles * 64);
    for (size_t file = 0; file < kLongFiles; ++file)
    {
        ByteVector bytes;
        for (size_t run = 0; run < 64; ++run)
        {
            const uint8_t draw = draws[file * 64 + run];
            bytes.insert(bytes.end(), kRunLengths[draw % kRunLengths.size()], run % 2 ? 0xCD : 0);
        }
        files.push_back(std::move(bytes));
    }

    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    constexpr std::string_view kMethods[] = { "sparse-single", "sparse+zlib" };
    {
        ArchiveLayout layout = Room(2, (uint32_t)(files.size() * std::size(kMethods)));
        layout.sectorSize = 1024;
        MpqArchive archive = MpqArchive::Create(path, layout);
        for (size_t method = 0; method < std::size(kMethods); ++method)
            for (size_t i = 0; i < files.size(); ++i)
                AddBytes(archive, { fmt::format("{}\\{}", method, i) }, files[i], kMethods[method]);
        archive.Finish();
    }
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    for (size_t method = 0; method < std::size(kMethods); ++method)
        for (size_t i = 0; i < files.size(); ++i)
            if (ReadEntry(reader, { fmt::format("{}\\{}", method, i) }) != files[i])
                BOOST_ERROR(fmt::format("file {} with {} reads back different", i, kMethods[method]));
}

BOOST_AUTO_TEST_CASE(a_file_with_bsd0_at_0x40_stays_whole)
{
    ByteVector like = CompressibleBytes(10000);
    std::copy_n("BSD0", 4, like.begin() + 0x40);
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            MpqArchive archive = MpqArchive::Create(path, Room(format));
            AddBytes(archive, { "like" }, like);
            AddBytes(archive, { "likeStored" }, like, "stored");
            AddBytes(archive, { "likeSingle" }, like, "zlib-single");
            archive.Finish();
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            for (std::string_view name : { "like", "likeStored", "likeSingle" })
            {
                std::optional<ArchiveFile> file = reader.OpenVariant({ name });
                BOOST_REQUIRE(file.has_value());
                BOOST_TEST(!file->IsPatch());
                BOOST_TEST(file->Size() == like.size());
                BOOST_TEST((file->ReadAll() == like));
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(a_patch_file_keeps_its_flag_and_applies)
{
    const ByteVector before = CompressibleBytes(9000);
    ByteVector after = before;
    after[5000] ^= 0x55;
    after.resize(9500, 0x33);
    const ByteVector patch = BsdiffPatch(before, after);
    for (int format : kFormats)
        for (std::string_view token : { "zlib", "zlib-single", "lzma", "bzip2", "zlib-nocrc", "zlib-encrypted-v1", "zlib-encrypted-v1-nocrc", "implode", "implode-encrypted-v1", "pkware" })
        {
            if (format == 1 && token == "lzma")
                continue;
            BOOST_TEST_CONTEXT(fmt::format("format {} method {}", format, token))
            try
            {
                TempFolder folder;
                const fs::path basePath = folder / "base.mpq";
                const fs::path patchPath = folder / "patch.mpq";
                WriteArchiveFile(basePath, { { "dir\\a.bin", before }, { "dir\\kept.txt", TextBytes("kept") } }, format);
                {
                    MpqArchive patches = MpqArchive::Create(patchPath, Room(format));
                    patches.AddPatchFile({ "dir\\a.bin" }, mpq::MemoryContent(patch), mpq::ParseMethod(token), 0);
                    patches.Finish();
                }
                {
                    const MpqArchive plain = MpqArchive::OpenForList({ patchPath });
                    const std::vector<ArchiveRecord> records = plain.Records();
                    const ArchiveRecord* record = FindRecord(records, "dir\\a.bin");
                    BOOST_REQUIRE(record != nullptr);
                    BOOST_TEST(record->patch);
                    BOOST_TEST(record->size == after.size());
                    std::optional<ArchiveFile> file = plain.OpenVariant({ "dir\\a.bin" });
                    BOOST_REQUIRE(file.has_value());
                    BOOST_TEST(file->IsPatch());
                    BOOST_TEST(file->Size() == patch.size());
                    BOOST_TEST((file->ReadAll() == patch));
                    const FileVerification verdict = MpqArchive::OpenForVerify({ patchPath }).VerifyFile({ "dir\\a.bin" });
                    BOOST_TEST(!verdict.Failed());
                }
                ArchiveSource chain{ basePath };
                chain.patches = { patchPath };
                const MpqArchive patched = MpqArchive::OpenForList(chain);
                std::optional<ArchiveFile> file = patched.OpenFile("dir\\a.bin");
                BOOST_REQUIRE(file.has_value());
                BOOST_TEST(file->Size() == after.size());
                BOOST_TEST((file->ReadAll() == after));
                std::optional<ArchiveFile> kept = patched.OpenFile("dir\\kept.txt");
                BOOST_REQUIRE(kept.has_value());
                BOOST_TEST((kept->ReadAll() == TextBytes("kept")));
            }
            catch (const mpq::ArchiveError& error)
            {
                BOOST_ERROR(error.what());
            }
        }
}

BOOST_AUTO_TEST_CASE(what_stormlib_does_not_take_for_a_patch_is_refused)
{
    TempFolder folder;
    MpqArchive archive = MpqArchive::Create(folder / "a.mpq", {});
    const ByteVector before = CompressibleBytes(500);
    const ByteVector patch = BsdiffPatch(before, CompressibleBytes(600));
    const auto add = [&](std::span<const uint8_t> bytes, std::string_view token) { return FailureOf([&] { archive.AddPatchFile({ "p" }, mpq::MemoryContent(bytes), mpq::ParseMethod(token), 0); }); };
    BOOST_TEST((add(before, "zlib") == Failure::BadUsage));
    BOOST_TEST((add({}, "zlib") == Failure::BadUsage));
    BOOST_TEST((add(std::span(patch).first(99), "zlib") == Failure::BadUsage));
    BOOST_TEST((add(patch, "wave") == Failure::BadUsage));
    BOOST_TEST((add(patch, "stored") == Failure::BadUsage));
    BOOST_TEST((add(patch, "stored-single") == Failure::BadUsage));
    BOOST_TEST((add(patch, "zlib-encrypted") == Failure::BadUsage));
    BOOST_TEST((add(patch, "zlib-single-encrypted") == Failure::BadUsage));
    BOOST_TEST((add(patch, "zlib-single-encrypted-v1") == Failure::BadUsage));
    BOOST_TEST(!archive.OpenVariant({ "p" }).has_value());
    BOOST_TEST(!add(patch, "zlib").has_value());
    archive.Finish();
}

BOOST_AUTO_TEST_CASE(an_empty_file_over_an_entry_keeps_no_md5)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            {
                MpqArchive archive = MpqArchive::Create(path, Room(format));
                AddBytes(archive, { "was.bin" }, CompressibleBytes(5000));
                AddBytes(archive, { "was.bin" }, {});
                archive.Finish();
            }
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                BOOST_TEST(archive.VerifyFile({ "was.bin" }).hasMd5 == false);
                AddBytes(archive, { "second.bin" }, CompressibleBytes(5000));
                archive.Finish();
            }
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                AddBytes(archive, { "second.bin" }, {});
                archive.Finish();
            }
            const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
            for (std::string_view name : { "was.bin", "second.bin" })
            {
                const FileVerification verdict = verifier.VerifyFile({ name });
                BOOST_TEST(!verdict.Failed());
                BOOST_TEST(!verdict.hasMd5);
                BOOST_TEST(!verdict.hasCrc);
                BOOST_TEST(ReadEntry(verifier, { name }).empty());
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(a_replaced_file_has_only_the_new_content_and_sums)
{
    for (int format : kFormats)
    {
        TempFolder folder;
        const fs::path path = folder / "a.mpq";
        const ByteVector first = CompressibleBytes(5000);
        const ByteVector second = NoiseBytes(7000);
        {
            MpqArchive archive = MpqArchive::Create(path, Room(format));
            AddBytes(archive, { "x" }, first);
            AddBytes(archive, { "x" }, second, "stored");
            archive.Finish();
        }
        const MpqArchive reader = MpqArchive::OpenForVerify({ path });
        BOOST_TEST((ReadEntry(reader, { "x" }) == second));
        BOOST_TEST(!reader.VerifyFile({ "x" }).Failed());
        BOOST_TEST(mpq::MethodToken(reader.DetectMethod({ "x" }).value()) == "stored");
    }
}

BOOST_AUTO_TEST_CASE(names_are_stored_with_backslashes)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, Room(2));
        AddBytes(archive, { "dir/sub/file.txt" }, TextBytes("x"));
        AddBytes(archive, { "кириллица/файл.txt" }, TextBytes("я"));
        archive.AddMarker({ "gone/marker.txt" });
        archive.Finish();
    }
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> records = reader.Records();
    BOOST_TEST(FindRecord(records, "dir\\sub\\file.txt") != nullptr);
    BOOST_TEST(FindRecord(records, "кириллица\\файл.txt") != nullptr);
    BOOST_TEST(FindRecord(records, "gone\\marker.txt") != nullptr);
    BOOST_TEST(reader.OpenFile("dir/sub/file.txt").has_value());
    BOOST_TEST(reader.OpenVariant({ "кириллица/файл.txt" }).has_value());
}

BOOST_AUTO_TEST_CASE(reserved_names_are_refused)
{
    TempFolder folder;
    MpqArchive archive = MpqArchive::Create(folder / "a.mpq", Room(2));
    AddBytes(archive, { "a" }, TextBytes("a"));
    for (std::string_view name : { "(listfile)", "(ATTRIBUTES)", "(signature)", "File00000001.xxx", "file00000002.blp" })
    {
        BOOST_TEST(Refused(Failure::BadUsage, [&] { AddBytes(archive, { name }, TextBytes("x")); }), name);
        BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.AddPatchFile({ name }, mpq::MemoryContent(BsdiffPatch(TextBytes("a"), TextBytes("b"))), mpq::ParseMethod("zlib"), 0); }), name);
        BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.AddMarker({ name }); }), name);
        BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.Rename({ "a" }, name); }), name);
    }
    AddBytes(archive, { "(a).txt" }, TextBytes("x"));
    AddBytes(archive, { "(user data)" }, TextBytes("y"));
    BOOST_TEST(archive.OpenVariant({ "(a).txt" }).has_value());
    for (std::string_view name : { "(listfile)", "(attributes)" })
    {
        BOOST_TEST(Refused(Failure::NotFound, [&] { archive.Remove({ name }); }), name);
        BOOST_TEST(Refused(Failure::NotFound, [&] { archive.Rename({ name }, "z"); }), name);
    }
    archive.Finish();
}

BOOST_AUTO_TEST_CASE(a_failing_source_leaves_no_entry)
{
    TempFolder folder;
    MpqArchive archive = MpqArchive::Create(folder / "a.mpq", {});
    const auto shortSource = mpq::FileContent{ 100000, [fed = false](std::span<uint8_t> into) mutable {
                                                  if (fed)
                                                      return size_t(0);
                                                  fed = true;
                                                  std::fill(into.begin(), into.end(), uint8_t(7));
                                                  return into.size();
                                              } };
    const FileMethod zlib = mpq::ParseMethod("zlib");
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.AddFile({ "short" }, shortSource, zlib, 0); }));
    BOOST_TEST(!archive.OpenVariant({ "short" }).has_value());
    int calls = 0;
    const mpq::FileContent failing{ 100000, [&](std::span<uint8_t> into) -> size_t {
                                       if (++calls > 3)
                                           throw mpq::ArchiveError(Failure::DecodeFailed, "the source broke");
                                       std::fill(into.begin(), into.end(), uint8_t(9));
                                       return into.size();
                                   } };
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { archive.AddFile({ "failing" }, failing, zlib, 0); }));
    BOOST_TEST(!archive.OpenVariant({ "failing" }).has_value());
    AddBytes(archive, { "after" }, TextBytes("still works"));
    archive.Finish();
}

BOOST_AUTO_TEST_CASE(a_single_unit_file_has_a_limit)
{
    TempFolder folder;
    MpqArchive archive = MpqArchive::Create(folder / "a.mpq", {});
    const mpq::FileContent huge{ 0x80000000u, [](std::span<uint8_t>) -> size_t { throw std::logic_error("must not be read"); } };
    BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.AddFile({ "huge" }, huge, mpq::ParseMethod("zlib-single"), 0); }));
    archive.Finish();
}

BOOST_AUTO_TEST_CASE(a_map_refuses_the_flags_stormlib_would_drop)
{
    TempFolder folder;
    const ByteVector bytes = TextBytes("some bytes");
    for (std::string_view name : { "map.w3x", "map.scx" })
    {
        const fs::path path = folder / name;
        MpqArchive::Create(path, Room(1)).Finish();
    }
    {
        MpqArchive archive = MpqArchive::OpenForEdit(folder / "map.w3x");
        BOOST_TEST(Refused(Failure::BadUsage, [&] { AddBytes(archive, { "a" }, bytes, "zlib-single"); }));
        AddBytes(archive, { "a" }, bytes, "zlib");
        archive.AddMarker({ "b" });
        archive.Finish();
    }
    MpqArchive archive = MpqArchive::OpenForEdit(folder / "map.scx");
    BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.AddMarker({ "b" }); }));
    BOOST_TEST(!archive.OpenVariant({ "b" }).has_value());
    AddBytes(archive, { "a" }, bytes, "zlib");
    archive.Finish();
}

BOOST_AUTO_TEST_CASE(chunks_of_any_size_write_the_same_bytes)
{
    const ByteVector bytes = CompressibleBytes(200000);
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, {});
        AddBytes(archive, { "whole" }, bytes);
        size_t position = 0;
        const mpq::FileContent dribble{ (uint32_t)bytes.size(), [&](std::span<uint8_t> into) {
                                           const size_t count = std::min<size_t>({ into.size(), 13, bytes.size() - position });
                                           std::copy_n(bytes.begin() + position, count, into.begin());
                                           position += count;
                                           return count;
                                       } };
        archive.AddFile({ "dribble" }, dribble, mpq::ParseMethod("zlib"), 0);
        archive.Finish();
    }
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> records = reader.Records();
    BOOST_TEST(FindRecord(records, "whole")->packedSize == FindRecord(records, "dribble")->packedSize);
    BOOST_TEST((ReadEntry(reader, { "dribble" }) == bytes));
}

BOOST_AUTO_TEST_CASE(reading_in_portions)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector bytes = NoiseBytes(10000);
    WriteArchiveFile(path, { { "x", bytes } });
    const MpqArchive reader = MpqArchive::OpenForRead({ path });
    std::optional<ArchiveFile> file = reader.OpenFile("x");
    BOOST_REQUIRE(file.has_value());
    ByteVector piece(4000);
    ByteVector back;
    while (const size_t got = file->Read(piece))
        back.insert(back.end(), piece.begin(), piece.begin() + got);
    BOOST_TEST((back == bytes));
    std::optional<ArchiveFile> again = reader.OpenFile("x");
    BOOST_TEST((again->ReadExact(100) == ByteVector(bytes.begin(), bytes.begin() + 100)));
    std::optional<ArchiveFile> whole = reader.OpenFile("x");
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { whole->ReadExact(10001); }));
}

BOOST_AUTO_TEST_CASE(file_time_is_kept)
{
    constexpr uint64_t kTime = 0x01D9'0000'1234'5678ull;
    for (int format : kFormats)
    {
        TempFolder folder;
        const fs::path path = folder / "a.mpq";
        ArchiveLayout noTime = Room(format);
        noTime.attributeColumns = MPQ_ATTRIBUTE_CRC32;
        const fs::path noTimePath = folder / "b.mpq";
        const ByteVector bytes = TextBytes("text");
        for (const auto& [target, layout] : { std::pair{ path, Room(format) }, std::pair{ noTimePath, noTime } })
        {
            MpqArchive archive = MpqArchive::Create(target, layout);
            archive.AddFile({ "timed" }, mpq::MemoryContent(bytes), mpq::ParseMethod("zlib"), kTime);
            AddBytes(archive, { "untimed" }, bytes);
            archive.Finish();
        }
        const MpqArchive reader = MpqArchive::OpenForList({ path });
        const std::vector<ArchiveRecord> records = reader.Records();
        BOOST_TEST(FindRecord(records, "timed")->time == kTime);
        BOOST_TEST(FindRecord(records, "untimed")->time == 0u);
        BOOST_TEST(reader.OpenVariant({ "timed" })->Time() == kTime);
        const MpqArchive other = MpqArchive::OpenForList({ noTimePath });
        BOOST_TEST(other.OpenVariant({ "timed" })->Time() == 0u);
    }
}

BOOST_AUTO_TEST_CASE(renaming_an_empty_encrypted_file)
{
    for (int format : kFormats)
        for (std::string_view token : { "zlib-encrypted", "zlib-encrypted-v1", "zlib-single-encrypted", "lzma-encrypted-nocrc", "stored-encrypted", "implode-encrypted" })
        {
            if (format == 1 && token.starts_with("lzma"))
                continue;
            BOOST_TEST_CONTEXT(fmt::format("format {} method {}", format, token))
            {
                constexpr uint64_t kTime = 0x01D9'0000'0000'0001ull;
                TempFolder folder;
                const fs::path path = folder / "a.mpq";
                {
                    MpqArchive archive = MpqArchive::Create(path, Room(format));
                    archive.AddFile({ "dir\\empty.txt" }, mpq::MemoryContent({}), mpq::ParseMethod(token), kTime);
                    AddBytes(archive, { "dir\\taken.txt" }, TextBytes("t"));
                    archive.Finish();
                }
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.Rename({ "dir\\empty.txt" }, "dir\\taken.txt"); }));
                archive.Rename({ "dir\\empty.txt" }, "other\\renamed.txt");
                BOOST_TEST(!archive.OpenVariant({ "dir\\empty.txt" }).has_value());
                std::optional<ArchiveFile> file = archive.OpenVariant({ "other\\renamed.txt" });
                BOOST_REQUIRE(file.has_value());
                BOOST_TEST(file->Size() == 0u);
                BOOST_TEST(file->Time() == kTime);
                BOOST_TEST((file->Flags() & (MPQ_FILE_ENCRYPTED | MPQ_FILE_KEY_V2)) == (mpq::ParseMethod(token).fileFlags & (MPQ_FILE_ENCRYPTED | MPQ_FILE_KEY_V2)));
                file.reset();
                archive.Finish();
            }
        }
}

BOOST_AUTO_TEST_CASE(renaming_recrypts_what_is_encrypted)
{
    const ByteVector packed = CompressibleBytes(9000);
    const ByteVector noise = NoiseBytes(9000);
    for (int format : kFormats)
        for (std::string_view token : { "zlib", "zlib-encrypted", "zlib-encrypted-v1", "zlib-single-encrypted", "stored-encrypted", "implode-encrypted", "stored", "bzip2-encrypted-nocrc" })
        {
            BOOST_TEST_CONTEXT(fmt::format("format {} method {}", format, token))
            {
                TempFolder folder;
                const fs::path path = folder / "a.mpq";
                {
                    MpqArchive archive = MpqArchive::Create(path, Room(format));
                    AddBytes(archive, { "dir\\packed.bin" }, packed, token);
                    AddBytes(archive, { "dir\\noise.bin" }, noise, token);
                    archive.Finish();
                }
                {
                    MpqArchive archive = MpqArchive::OpenForEdit(path);
                    archive.Rename({ "dir/packed.bin" }, "new/first.bin");
                    archive.Rename({ "dir\\noise.bin" }, "new/second.bin");
                    archive.Finish();
                }
                const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
                BOOST_TEST((ReadEntry(verifier, { "new\\first.bin" }) == packed));
                BOOST_TEST((ReadEntry(verifier, { "new\\second.bin" }) == noise));
                BOOST_TEST(!verifier.VerifyFile({ "new\\first.bin" }).Failed());
                BOOST_TEST(!verifier.VerifyFile({ "new\\second.bin" }).Failed());
                BOOST_TEST(!verifier.OpenVariant({ "dir\\packed.bin" }).has_value());
            }
        }
}

BOOST_AUTO_TEST_CASE(renaming_refuses_a_taken_name_and_a_change_of_case)
{
    for (int format : kFormats)
    {
        TempFolder folder;
        MpqArchive archive = MpqArchive::Create(folder / "a.mpq", Room(format));
        AddBytes(archive, { "a.txt" }, TextBytes("a"));
        AddBytes(archive, { "b.txt" }, TextBytes("b"));
        BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.Rename({ "a.txt" }, "b.txt"); }));
        BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.Rename({ "a.txt" }, "A.TXT"); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { archive.Rename({ "absent.txt" }, "c.txt"); }));
        BOOST_TEST((ReadEntry(archive, { "a.txt" }) == TextBytes("a")));
        archive.Finish();
    }
}

BOOST_AUTO_TEST_CASE(aliases_are_not_block_numbers_for_writing)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            ArchiveLayout layout = Room(format);
            layout.listfile = false;
            {
                MpqArchive archive = MpqArchive::Create(path, layout);
                AddBytes(archive, { "one.bin" }, NoiseBytes(100));
                AddBytes(archive, { "two.bin" }, NoiseBytes(200));
                archive.Finish();
            }
            MpqArchive archive = MpqArchive::OpenForEdit(path);
            const std::vector<ArchiveRecord> records = archive.Records();
            const size_t count = records.size();
            std::string alias;
            for (const ArchiveRecord& record : records)
                if (!record.hasName)
                    alias = record.name;
            BOOST_REQUIRE(!alias.empty());
            BOOST_TEST(Refused(Failure::NotFound, [&] { archive.Remove({ alias }); }));
            BOOST_TEST(Refused(Failure::NotFound, [&] { archive.Remove({ "File00000000.xxx" }); }));
            BOOST_TEST(Refused(Failure::NotFound, [&] { archive.Rename({ alias }, "named.bin"); }));
            BOOST_TEST(Refused(Failure::NotFound, [&] { archive.SetFileLocale(alias, 0, kEnUs); }));
            BOOST_TEST(archive.Records().size() == count);
            BOOST_TEST(archive.OpenFile(alias).has_value());
            BOOST_TEST(archive.OpenFile("File00000000.xxx").has_value());
        }
    }
}

BOOST_AUTO_TEST_CASE(finish_reports_a_failed_write)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    MpqArchive archive = MpqArchive::Create(path, {});
    AddBytes(archive, { "a" }, CompressibleBytes(5000));
    {
        const FileLock lock(path);
        BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.Finish(); }));
    }
    archive.Finish();
    BOOST_TEST((ReadEntry(MpqArchive::OpenForRead({ path }), { "a" }) == CompressibleBytes(5000)));
}

BOOST_AUTO_TEST_CASE(compact_reports_a_failed_flush)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    MpqArchive archive = MpqArchive::Create(path, {});
    AddBytes(archive, { "a" }, CompressibleBytes(5000));
    {
        const FileLock lock(path);
        BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.Compact([](uint64_t, uint64_t) {}); }));
    }
    archive.Finish();
}

BOOST_AUTO_TEST_CASE(moved_archives_stay_usable)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("x") } });
    MpqArchive first = MpqArchive::OpenForRead({ path });
    MpqArchive second = std::move(first);
    MpqArchive third = MpqArchive::OpenForRead({ path });
    third = std::move(second);
    BOOST_TEST((ReadEntry(third, { "x" }) == TextBytes("x")));
    std::optional<ArchiveFile> a = third.OpenFile("x");
    ArchiveFile b = std::move(*a);
    a.reset();
    BOOST_TEST((b.ReadAll() == TextBytes("x")));
}

BOOST_AUTO_TEST_SUITE_END()

// Writes and reads 3.75 GiB, about a minute: run by name only.
BOOST_AUTO_TEST_SUITE(mpq_archive_huge, *boost::unit_test::disabled())

BOOST_AUTO_TEST_CASE(a_file_near_the_limit_goes_through)
{
    constexpr uint32_t kSize = 0xF0000000u;
    constexpr size_t kBlock = 1 << 16;
    const auto blockAt = [](uint64_t index) {
        ByteVector block = CompressibleBytes(kBlock);
        std::copy_n((const uint8_t*)&index, sizeof(index), block.begin());
        return block;
    };
    TempFolder folder;
    const fs::path path = folder / "big.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, Room(2));
        uint64_t position = 0;
        const mpq::FileContent content{ kSize, [&](std::span<uint8_t> into) {
                                           const ByteVector block = blockAt(position / kBlock);
                                           const size_t offset = position % kBlock;
                                           const size_t count = std::min({ into.size(), kBlock - offset, (size_t)(kSize - position) });
                                           std::copy_n(block.begin() + offset, count, into.begin());
                                           position += count;
                                           return count;
                                       } };
        archive.AddFile({ "big.bin" }, content, mpq::ParseMethod("zlib"), 0);
        AddBytes(archive, { "after.txt" }, TextBytes("after"));
        archive.Finish();
    }
    const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
    std::optional<ArchiveFile> file = verifier.OpenVariant({ "big.bin" });
    BOOST_REQUIRE(file.has_value());
    BOOST_TEST(file->Size() == kSize);
    ByteVector piece(kBlock);
    uint64_t position = 0;
    bool same = true;
    while (const size_t got = file->Read(piece))
    {
        same = same && std::equal(piece.begin(), piece.begin() + got, blockAt(position / kBlock).begin());
        position += got;
    }
    BOOST_TEST(position == kSize);
    BOOST_TEST(same);
    file.reset();
    BOOST_TEST(!verifier.VerifyFile({ "big.bin" }).Failed());
    BOOST_TEST((ReadEntry(verifier, { "after.txt" }) == TextBytes("after")));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mpq_archive_locale)

BOOST_AUTO_TEST_CASE(variants_of_one_name_live_side_by_side)
{
    for (int format : { 1, 2 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            const ByteVector neutral = TextBytes("neutral text");
            const ByteVector english = TextBytes("english text");
            const ByteVector russian = TextBytes("русский текст");
            {
                MpqArchive archive = MpqArchive::Create(path, Room(format));
                AddBytes(archive, { "x.txt" }, neutral);
                AddBytes(archive, { "x.txt", kEnUs }, english);
                AddBytes(archive, { "x.txt", kRuRu }, russian);
                AddBytes(archive, { "only.txt", kEnUs }, english);
                archive.Finish();
            }
            {
                const MpqArchive reader = MpqArchive::OpenForList({ path });
                const std::vector<ArchiveRecord> records = reader.Records();
                BOOST_TEST(FindRecord(records, "x.txt", 0) != nullptr);
                BOOST_TEST(FindRecord(records, "x.txt", kEnUs) != nullptr);
                BOOST_TEST(FindRecord(records, "x.txt", kRuRu) != nullptr);
                BOOST_TEST(FindRecord(records, "x.txt", kEnUs)->Key().locale == kEnUs);
                BOOST_TEST((ReadEntry(reader, { "x.txt" }) == neutral));
                BOOST_TEST((ReadEntry(reader, { "x.txt", kEnUs }) == english));
                BOOST_TEST((ReadEntry(reader, { "x.txt", kRuRu }) == russian));
                BOOST_TEST(!reader.OpenVariant({ "x.txt", kFrFr }).has_value());
                BOOST_TEST(!reader.OpenVariant({ "only.txt", 0 }).has_value());
                BOOST_TEST(!reader.OpenFile("only.txt").has_value());
                BOOST_TEST(reader.OpenVariant({ "x.txt", kEnUs })->Locale() == kEnUs);
                BOOST_TEST(SFileGetLocale() == 0u);
                const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
                for (uint32_t locale : { 0u, kEnUs, kRuRu })
                    BOOST_TEST(!verifier.VerifyFile({ "x.txt", locale }).Failed());
                BOOST_TEST(verifier.VerifyFile({ "x.txt", kFrFr }).openFailed);
                BOOST_TEST(reader.DetectMethod({ "x.txt", kEnUs }).has_value());
                BOOST_TEST(!reader.DetectMethod({ "x.txt", kFrFr }).has_value());
            }
            for (const auto& [locale, expected] : { std::pair{ kEnUs, english }, std::pair{ kRuRu, russian }, std::pair{ kFrFr, neutral } })
            {
                ArchiveSource source{ path };
                source.locale = locale;
                const MpqArchive reader = MpqArchive::OpenForList(source);
                BOOST_TEST((reader.OpenFile("x.txt")->ReadAll() == expected));
                BOOST_TEST(SFileGetLocale() == 0u);
            }
            ArchiveSource english2{ path };
            english2.locale = kEnUs;
            BOOST_TEST(MpqArchive::OpenForRead(english2).OpenFile("only.txt").has_value());
        }
    }
}

BOOST_AUTO_TEST_CASE(writing_one_variant_leaves_the_others)
{
    for (int format : { 1, 2 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            const ByteVector first = TextBytes("first");
            const ByteVector second = TextBytes("second");
            const ByteVector third = TextBytes("third");
            MpqArchive archive = MpqArchive::Create(path, Room(format));
            AddBytes(archive, { "x" }, first);
            AddBytes(archive, { "x", kEnUs }, second);
            AddBytes(archive, { "x", kRuRu }, third);

            AddBytes(archive, { "x", kEnUs }, third);
            BOOST_TEST((ReadEntry(archive, { "x" }) == first));
            BOOST_TEST((ReadEntry(archive, { "x", kEnUs }) == third));
            AddBytes(archive, { "x", kEnUs }, second);

            AddBytes(archive, { "x", kRuRu }, {});
            BOOST_TEST(ReadEntry(archive, { "x", kRuRu }).empty());
            BOOST_TEST((ReadEntry(archive, { "x", kEnUs }) == second));
            AddBytes(archive, { "x", kRuRu }, third);

            archive.Remove({ "x", kEnUs });
            BOOST_TEST(!archive.OpenVariant({ "x", kEnUs }).has_value());
            BOOST_TEST((ReadEntry(archive, { "x" }) == first));
            BOOST_TEST((ReadEntry(archive, { "x", kRuRu }) == third));
            BOOST_TEST(Refused(Failure::NotFound, [&] { archive.Remove({ "x", kEnUs }); }));
            BOOST_TEST(Refused(Failure::NotFound, [&] { archive.Remove({ "x", kFrFr }); }));

            archive.Rename({ "x", kRuRu }, "y");
            BOOST_TEST(!archive.OpenVariant({ "x", kRuRu }).has_value());
            BOOST_TEST((ReadEntry(archive, { "y", kRuRu }) == third));
            BOOST_TEST((ReadEntry(archive, { "x" }) == first));
            BOOST_TEST(Refused(Failure::NotFound, [&] { archive.Rename({ "x", kRuRu }, "z"); }));

            AddBytes(archive, { "y" }, first);
            BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.Rename({ "x" }, "y"); }));
            archive.Rename({ "x" }, "w");
            BOOST_TEST((ReadEntry(archive, { "w" }) == first));
            BOOST_TEST(SFileGetLocale() == 0u);
            archive.Finish();

            const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
            BOOST_TEST((ReadEntry(verifier, { "y", kRuRu }) == third));
            BOOST_TEST((ReadEntry(verifier, { "y" }) == first));
            BOOST_TEST((ReadEntry(verifier, { "w" }) == first));
            BOOST_TEST(!verifier.VerifyFile({ "y", kRuRu }).Failed());
        }
    }
}

BOOST_AUTO_TEST_CASE(a_variant_changes_locale)
{
    for (int format : { 1, 2 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            {
                MpqArchive archive = MpqArchive::Create(path, Room(format));
                AddBytes(archive, { "x" }, TextBytes("first"));
                AddBytes(archive, { "x", kEnUs }, TextBytes("second"));
                BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.SetFileLocale("x", 0, kEnUs); }));
                BOOST_TEST(Refused(Failure::NotFound, [&] { archive.SetFileLocale("x", kFrFr, kRuRu); }));
                BOOST_TEST(Refused(Failure::NotFound, [&] { archive.SetFileLocale("absent", 0, kRuRu); }));
                archive.SetFileLocale("x", 0, kRuRu);
                archive.SetFileLocale("x", kEnUs, 0);
                archive.Finish();
            }
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST((ReadEntry(reader, { "x", kRuRu }) == TextBytes("first")));
            BOOST_TEST((ReadEntry(reader, { "x" }) == TextBytes("second")));
            BOOST_TEST(!reader.OpenVariant({ "x", kEnUs }).has_value());
        }
    }
}

BOOST_AUTO_TEST_CASE(formats_3_and_4_refuse_a_locale_instead_of_dropping_it)
{
    for (int format : { 3, 4 })
    {
        TempFolder folder;
        MpqArchive archive = MpqArchive::Create(folder / "a.mpq", Room(format));
        AddBytes(archive, { "x" }, TextBytes("x"));
        BOOST_TEST(Refused(Failure::BadUsage, [&] { AddBytes(archive, { "x", kEnUs }, TextBytes("y")); }));
        BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.AddMarker({ "x", kEnUs }); }));
        BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.SetFileLocale("x", 0, kEnUs); }));
        BOOST_TEST((ReadEntry(archive, { "x" }) == TextBytes("x")));
        BOOST_TEST(!archive.OpenVariant({ "x", kEnUs }).has_value());
        archive.Finish();
    }
}

BOOST_AUTO_TEST_CASE(a_failed_locale_operation_restores_the_global_locale)
{
    TempFolder folder;
    MpqArchive archive = MpqArchive::Create(folder / "a.mpq", {});
    AddBytes(archive, { "a", kEnUs }, TextBytes("a"));
    AddBytes(archive, { "b", kEnUs }, TextBytes("b"));
    BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.Rename({ "a", kEnUs }, "b"); }));
    BOOST_TEST(SFileGetLocale() == 0u);
    BOOST_TEST(Refused(Failure::NotFound, [&] { archive.Remove({ "c", kEnUs }); }));
    BOOST_TEST(SFileGetLocale() == 0u);
    archive.Finish();
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mpq_archive_markers)

BOOST_AUTO_TEST_CASE(markers_over_a_file_over_a_marker_and_on_empty_space)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            const ByteVector bytes = CompressibleBytes(5000);
            {
                MpqArchive archive = MpqArchive::Create(path, Room(format));
                AddBytes(archive, { "live" }, bytes);
                AddBytes(archive, { "restored" }, bytes);
                AddBytes(archive, { "kept" }, bytes);
                archive.AddMarker({ "live" });
                archive.AddMarker({ "live" });
                archive.AddMarker({ "absent" });
                archive.AddMarker({ "restored" });
                AddBytes(archive, { "restored" }, bytes);
                archive.AddMarker({ "moved" });
                archive.Rename({ "moved" }, "moved2");
                archive.AddMarker({ "removed" });
                archive.Remove({ "removed" });
                archive.Finish();
            }
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            const std::vector<ArchiveRecord> records = reader.Records();
            for (std::string_view name : { "live", "absent", "moved2" })
            {
                const ArchiveRecord* record = FindRecord(records, name);
                BOOST_REQUIRE(record != nullptr);
                BOOST_TEST(record->marker, name);
                BOOST_TEST(record->size == 0u, name);
                std::optional<ArchiveFile> file = reader.OpenFile(name);
                BOOST_REQUIRE(file.has_value());
                BOOST_TEST(file->IsMarker(), name);
                BOOST_TEST(file->Size() == 0u, name);
            }
            BOOST_TEST(FindRecord(records, "moved") == nullptr);
            BOOST_TEST(FindRecord(records, "removed") == nullptr);
            BOOST_TEST(!FindRecord(records, "restored")->marker);
            BOOST_TEST((ReadEntry(reader, { "restored" }) == bytes));
            BOOST_TEST((ReadEntry(reader, { "kept" }) == bytes));
            const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
            BOOST_TEST(!verifier.VerifyFile({ "restored" }).Failed());
            BOOST_TEST(!verifier.VerifyFile({ "live" }).hasMd5);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_marker_has_a_locale_too)
{
    TempFolder folder;
    MpqArchive archive = MpqArchive::Create(folder / "a.mpq", {});
    AddBytes(archive, { "x" }, TextBytes("x"));
    archive.AddMarker({ "x", kEnUs });
    BOOST_TEST(archive.OpenVariant({ "x", kEnUs })->IsMarker());
    BOOST_TEST(!archive.OpenVariant({ "x" })->IsMarker());
    archive.Finish();
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mpq_archive_tables)

BOOST_AUTO_TEST_CASE(grow_makes_room_on_every_format)
{
    constexpr int kAdded = 100;
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            const ByteVector bytes = TextBytes("some text of a file");
            {
                MpqArchive archive = MpqArchive::Create(path, Room(format, 3));
                AddBytes(archive, { "a" }, bytes);
                AddBytes(archive, { "b" }, bytes);
                AddBytes(archive, { "c" }, bytes);
                const uint32_t before = archive.Facts().maxFiles;
                archive.Grow(1);
                BOOST_TEST(archive.Facts().maxFiles == before);
                archive.Finish();
            }
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                const uint32_t before = archive.Facts().maxFiles;
                archive.Grow(kAdded);
                BOOST_TEST(archive.Facts().maxFiles > before);
                BOOST_TEST(archive.Facts().maxFiles >= mpq::GrownMaxFiles(3 + 2 + kAdded));
                for (int i = 0; i < kAdded; ++i)
                    AddBytes(archive, { fmt::format("grown\\{}.txt", i) }, bytes);
                archive.Finish();
            }
            const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
            BOOST_TEST(verifier.Facts().fileCount == 3u + kAdded + 2u);
            BOOST_TEST((ReadEntry(verifier, { "a" }) == bytes));
            for (int i = 0; i < kAdded; ++i)
            {
                const std::string name = fmt::format("grown\\{}.txt", i);
                BOOST_TEST((ReadEntry(verifier, { name }) == bytes));
                BOOST_TEST(!verifier.VerifyFile({ name }).Failed());
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(grow_works_before_the_first_write_of_a_session_and_after_removals)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            const ByteVector bytes = TextBytes("text");
            {
                MpqArchive archive = MpqArchive::Create(path, Room(format, 0));
                archive.Grow(500);
                for (int i = 0; i < 500; ++i)
                    AddBytes(archive, { fmt::format("{}", i) }, bytes);
                for (int i = 0; i < 400; ++i)
                    archive.Remove({ fmt::format("{}", i) });
                archive.Grow(1000);
                for (int i = 0; i < 1000; ++i)
                    AddBytes(archive, { fmt::format("n{}", i) }, bytes);
                archive.Finish();
            }
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST(reader.Facts().fileCount == 100u + 1000u + 2u);
            BOOST_TEST((ReadEntry(reader, { "n999" }) == bytes));
            BOOST_TEST((ReadEntry(reader, { "499" }) == bytes));
            BOOST_TEST(!reader.OpenVariant({ "0" }).has_value());
        }
    }
}

BOOST_AUTO_TEST_CASE(a_full_table_refuses_a_new_entry)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            MpqArchive archive = MpqArchive::Create(folder / "a.mpq", Room(format, 0));
            const uint32_t capacity = archive.Facts().maxFiles - 2;
            for (uint32_t i = 0; i < capacity; ++i)
                AddBytes(archive, { fmt::format("{}", i) }, TextBytes("x"));
            BOOST_TEST(Refused(Failure::WriteFailed, [&] { AddBytes(archive, { "one more" }, TextBytes("x")); }));
            AddBytes(archive, { "0" }, TextBytes("replacing still works"));
            archive.Finish();
        }
    }
}

BOOST_AUTO_TEST_CASE(grow_has_a_limit)
{
    TempFolder folder;
    MpqArchive archive = MpqArchive::Create(folder / "a.mpq", {});
    BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.Grow(mpq::kMaxEntries); }));
    archive.Finish();
}

BOOST_AUTO_TEST_CASE(set_max_files)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            {
                MpqArchive archive = MpqArchive::Create(path, Room(format, 10));
                for (int i = 0; i < 10; ++i)
                    AddBytes(archive, { fmt::format("{}", i) }, TextBytes("x"));
                BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.SetMaxFiles(11); }));
                BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.SetMaxFiles(mpq::kMaxEntries + 1); }));
                archive.SetMaxFiles(12);
                BOOST_TEST(archive.Facts().maxFiles == 16u);
                archive.Finish();
            }
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                BOOST_TEST(archive.Facts().maxFiles == 16u);
                BOOST_TEST(archive.Facts().hashEntries == 16u);
                archive.SetMaxFiles(1000);
                BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.SetMaxFiles(100); }));
                archive.Finish();
            }
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST(reader.Facts().hashEntries == 1024u);
            BOOST_TEST((ReadEntry(reader, { "9" }) == TextBytes("x")));
        }
    }
}

BOOST_AUTO_TEST_CASE(set_attributes_changes_the_columns)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            const ByteVector bytes = CompressibleBytes(3000);
            WriteArchiveFile(path, { { "a", bytes } }, format);
            for (const uint32_t columns : { (uint32_t)MPQ_ATTRIBUTE_CRC32, (uint32_t)(MPQ_ATTRIBUTE_MD5 | MPQ_ATTRIBUTE_FILETIME), (uint32_t)MPQ_ATTRIBUTE_ALL, mpq::DefaultAttributeColumns() })
            {
                {
                    MpqArchive archive = MpqArchive::OpenForEdit(path);
                    archive.SetAttributes(columns);
                    archive.Finish();
                }
                const MpqArchive reader = MpqArchive::OpenForVerify({ path });
                BOOST_TEST(reader.Facts().attributeColumns == columns);
                const FileVerification verdict = reader.VerifyFile({ "a" });
                BOOST_TEST(!verdict.Failed());
                BOOST_TEST(verdict.hasCrc == ((columns & MPQ_ATTRIBUTE_CRC32) != 0));
                BOOST_TEST(verdict.hasMd5 == ((columns & MPQ_ATTRIBUTE_MD5) != 0));
                BOOST_TEST((ReadEntry(reader, { "a" }) == bytes));
            }
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                archive.SetAttributes(0);
                archive.Finish();
            }
            const MpqArchive reader = MpqArchive::OpenForVerify({ path });
            BOOST_TEST(reader.Facts().attributeColumns == 0u);
            BOOST_TEST(reader.Facts().hasAttributes);
            BOOST_TEST(ReadEntry(reader, { "(attributes)" }).size() == 8u);
            const FileVerification verdict = reader.VerifyFile({ "a" });
            BOOST_TEST(!verdict.Failed());
            BOOST_TEST(!verdict.hasCrc);
            BOOST_TEST(!verdict.hasMd5);
        }
    }
}

BOOST_AUTO_TEST_CASE(attributes_cannot_be_added_to_an_archive_without_them)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    ArchiveLayout layout = Room(2);
    layout.attributeColumns = 0;
    {
        MpqArchive archive = MpqArchive::Create(path, layout);
        AddBytes(archive, { "a" }, TextBytes("a"));
        archive.Finish();
    }
    MpqArchive archive = MpqArchive::OpenForEdit(path);
    BOOST_TEST(!archive.Facts().hasAttributes);
    BOOST_TEST(Refused(Failure::BadUsage, [&] { archive.SetAttributes(MPQ_ATTRIBUTE_CRC32); }));
    archive.SetAttributes(0);
    archive.Finish();
}

BOOST_AUTO_TEST_CASE(layouts_create_what_they_say)
{
    for (int format : kFormats)
        for (uint32_t sector : { 1024u, 4096u, 1u << 20 })
        {
            BOOST_TEST_CONTEXT(fmt::format("format {} sector {}", format, sector))
            {
                TempFolder folder;
                const fs::path path = folder / "a.mpq";
                ArchiveLayout layout = Room(format, 10);
                layout.sectorSize = sector;
                {
                    MpqArchive archive = MpqArchive::Create(path, layout);
                    BOOST_TEST(archive.Format() == format);
                    BOOST_TEST(archive.SectorSize() == sector);
                    AddBytes(archive, { "a" }, TextBytes("a"));
                    archive.Finish();
                }
                {
                    const MpqArchive reader = MpqArchive::OpenForList({ path });
                    BOOST_TEST(reader.HasNamedEntry({ "a" }));
                    BOOST_TEST(!reader.HasNamedEntry({ "b" }));
                    BOOST_TEST(!reader.HasNamedEntry({ "a", kEnUs }));
                    BOOST_TEST(!reader.HasNamedEntry({ "(listfile)" }));
                    BOOST_TEST(!reader.HasNamedEntry({ "File00000000.xxx" }));
                }
                const ArchiveFacts facts = MpqArchive::OpenForList({ path }).Facts();
                BOOST_TEST(facts.format == format);
                BOOST_TEST(facts.sectorSize == sector);
                BOOST_TEST(facts.hasHet == (format >= 3));
                BOOST_TEST(facts.hasBet == (format >= 3));
                BOOST_TEST(facts.hashEntries == 16u);
                BOOST_TEST(facts.fileCount == 3u);
                BOOST_TEST(facts.hasListfile);
                BOOST_TEST(facts.hasAttributes);
                BOOST_TEST(facts.attributeColumns == mpq::DefaultAttributeColumns());
                BOOST_TEST(facts.headerOffset == 0u);
                BOOST_TEST(facts.userDataSize == 0u);
                BOOST_TEST(facts.rawChunk == 0u);
                BOOST_TEST((facts.signature == SignatureKind::None));
                BOOST_TEST(facts.readOnly);
                BOOST_TEST(!MpqArchive::OpenForEdit(path).Facts().readOnly);
            }
        }
}

BOOST_AUTO_TEST_CASE(an_empty_archive_is_valid)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            MpqArchive::Create(path, Room(format, 0)).Finish();
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST(reader.Facts().format == format);
            const std::vector<ArchiveRecord> records = reader.Records();
            BOOST_TEST(records.size() == 2u);
            BOOST_TEST(FindRecord(records, "(listfile)") != nullptr);
            BOOST_TEST(FindRecord(records, "(attributes)") != nullptr);
        }
    }
}

BOOST_AUTO_TEST_CASE(an_archive_without_service_files)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            ArchiveLayout layout = Room(format);
            layout.listfile = false;
            layout.attributeColumns = 0;
            MpqArchive archive = MpqArchive::Create(path, layout);
            AddBytes(archive, { "a" }, TextBytes("aaaaaaaaaaaaaaaaaaa"));
            archive.Finish();
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            const ArchiveFacts facts = reader.Facts();
            BOOST_TEST(!facts.hasListfile);
            BOOST_TEST(!facts.hasAttributes);
            BOOST_TEST(facts.attributeColumns == 0u);
            BOOST_TEST(facts.fileCount == 1u);
            BOOST_TEST((ReadEntry(reader, { "a" }) == TextBytes("aaaaaaaaaaaaaaaaaaa")));
        }
    }
}

BOOST_AUTO_TEST_CASE(bad_layouts_are_refused)
{
    TempFolder folder;
    const auto create = [&](auto&& change) {
        ArchiveLayout layout;
        change(layout);
        return FailureOf([&] { MpqArchive::Create(folder / "bad.mpq", layout); });
    };
    BOOST_TEST((create([](ArchiveLayout& l) { l.format = 0; }) == Failure::BadUsage));
    BOOST_TEST((create([](ArchiveLayout& l) { l.format = 5; }) == Failure::BadUsage));
    BOOST_TEST((create([](ArchiveLayout& l) { l.sectorSize = 0; }) == Failure::BadUsage));
    BOOST_TEST((create([](ArchiveLayout& l) { l.sectorSize = 256; }) == Failure::BadUsage));
    BOOST_TEST((create([](ArchiveLayout& l) { l.sectorSize = 512; }) == Failure::BadUsage));
    BOOST_TEST((create([](ArchiveLayout& l) { l.sectorSize = 3000; }) == Failure::BadUsage));
    BOOST_TEST((create([](ArchiveLayout& l) { l.sectorSize = 1u << 21; }) == Failure::BadUsage));
    BOOST_TEST((create([](ArchiveLayout& l) { l.maxFiles = 0; }) == Failure::BadUsage));
    BOOST_TEST((create([](ArchiveLayout& l) { l.maxFiles = mpq::kMaxEntries + 1; }) == Failure::BadUsage));
    BOOST_TEST((create([](ArchiveLayout& l) { l.rawChunk = 0x4000; }) == Failure::BadUsage));
    BOOST_TEST((create([](ArchiveLayout& l) { l.format = 4; l.rawChunk = 0x4001; }) == Failure::BadUsage));
    BOOST_TEST((create([](ArchiveLayout& l) { l.attributeColumns = 0x10; }) == Failure::BadUsage));
    BOOST_TEST(!fs::exists(folder / "bad.mpq"));

    MpqArchive::Create(folder / "taken.mpq", {}).Finish();
    BOOST_TEST(Refused(Failure::BadUsage, [&] { MpqArchive::Create(folder / "taken.mpq", {}); }));
    const fs::path other = folder / "not an archive.bin";
    BOOST_REQUIRE(mpq::WriteDiskFile(other, TextBytes("some file")));
    BOOST_TEST(Refused(Failure::BadUsage, [&] { MpqArchive::Create(other, {}); }));
    BOOST_TEST((ReadDisk(other) == TextBytes("some file")));
}

BOOST_AUTO_TEST_CASE(a_failed_open_tells_why)
{
    TempFolder folder;
    const fs::path absent = folder / "absent.mpq";
    const fs::path text = folder / "text.mpq";
    const fs::path tiny = folder / "tiny.mpq";
    BOOST_REQUIRE(mpq::WriteDiskFile(text, NoiseBytes(5000)));
    BOOST_REQUIRE(mpq::WriteDiskFile(tiny, TextBytes("x")));
    for (const fs::path& path : { absent, folder / "no folder" / "a.mpq" })
    {
        BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForRead({ path }); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForList({ path }); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForVerify({ path }); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForEdit(path); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForNames(path); }));
    }
    for (const fs::path& path : { text, tiny })
    {
        BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForRead({ path }); }));
        BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList({ path }); }));
        BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForVerify({ path }); }));
        BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForEdit(path); }));
        BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForNames(path); }));
    }
    const fs::path held = folder / "held.mpq";
    WriteArchiveFile(held, { { "x", TextBytes("x") } });
    HANDLE exclusive = CreateFileW(held.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    BOOST_REQUIRE(exclusive != INVALID_HANDLE_VALUE);
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { MpqArchive::OpenForEdit(held); }));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForRead({ held }); }));
    CloseHandle(exclusive);
    const MpqArchive reader = MpqArchive::OpenForRead({ held });
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { MpqArchive::OpenForEdit(held); }));
}

BOOST_AUTO_TEST_CASE(read_only_handles_refuse_every_change)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("x") } });
    const uint64_t before = fs::file_size(path);
    MpqArchive reader = MpqArchive::OpenForList({ path });
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { AddBytes(reader, { "y" }, TextBytes("y")); }));
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { reader.Remove({ "x" }); }));
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { reader.Rename({ "x" }, "z"); }));
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { reader.SetAttributes(0); }));
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { reader.Sign(); }));
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { reader.Compact([](uint64_t, uint64_t) {}); }));
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { reader.Grow(100); }));
    reader.Finish();
    BOOST_TEST(fs::file_size(path) == before);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mpq_archive_signature)

BOOST_AUTO_TEST_CASE(sign_and_verify)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            const ByteVector bytes = NoiseBytes(5000);
            {
                MpqArchive archive = MpqArchive::Create(path, Room(format));
                AddBytes(archive, { "a" }, bytes);
                archive.Finish();
            }
            BOOST_TEST((MpqArchive::OpenForList({ path }).VerifySignature() == SignatureState::None));
            BOOST_TEST((MpqArchive::OpenForList({ path }).Facts().signature == SignatureKind::None));
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                archive.Sign();
                archive.Finish();
            }
            {
                const MpqArchive reader = MpqArchive::OpenForList({ path });
                BOOST_TEST((reader.Facts().signature == SignatureKind::Weak));
                BOOST_TEST((reader.VerifySignature() == SignatureState::WeakValid));
                BOOST_TEST(FindRecord(reader.Records(), "(signature)") != nullptr);
                BOOST_TEST((ReadEntry(reader, { "a" }) == bytes));
            }
            // StormLib signs again when it saves a signed archive.
            const ByteVector added = CompressibleBytes(3000);
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                AddBytes(archive, { "b" }, added);
                archive.Finish();
            }
            {
                const MpqArchive reader = MpqArchive::OpenForList({ path });
                BOOST_TEST((reader.VerifySignature() == SignatureState::WeakValid));
                BOOST_TEST((ReadEntry(reader, { "b" }) == added));
            }
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                archive.Remove({ "b" });
                archive.Compact([](uint64_t, uint64_t) {});
                archive.Finish();
            }
            BOOST_TEST((MpqArchive::OpenForList({ path }).VerifySignature() == SignatureState::WeakValid));

            FlipDiskByte(path, DiskOffsetOf(path, std::span(bytes).first(64)));
            BOOST_TEST((MpqArchive::OpenForList({ path }).VerifySignature() == SignatureState::WeakInvalid));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_new_archive_can_be_signed_before_its_first_save)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, Room(2));
        AddBytes(archive, { "a" }, TextBytes("a"));
        archive.Sign();
        archive.Finish();
    }
    BOOST_TEST((MpqArchive::OpenForVerify({ path }).VerifySignature() == SignatureState::WeakValid));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mpq_archive_compact)

BOOST_AUTO_TEST_CASE(compact_after_every_kind_of_change)
{
    const ByteVector kept = NoiseBytes(20000);
    const ByteVector old = NoiseBytes(30000, 77);
    const ByteVector fresh = CompressibleBytes(9000);
    using Change = std::function<void(MpqArchive&)>;
    const std::pair<std::string_view, Change> changes[] = {
        { "replace", [&](MpqArchive& a) { AddBytes(a, { "old.bin" }, fresh); } },
        { "replace with empty", [&](MpqArchive& a) { AddBytes(a, { "old.bin" }, {}); } },
        { "remove", [&](MpqArchive& a) { a.Remove({ "old.bin" }); } },
        { "rename", [&](MpqArchive& a) { a.Rename({ "old.bin" }, "dir\\renamed.bin"); } },
        { "rename encrypted", [&](MpqArchive& a) { a.Rename({ "secret.bin" }, "dir\\secret2.bin"); } },
        { "add", [&](MpqArchive& a) { AddBytes(a, { "new.bin" }, fresh, "zlib-encrypted"); } },
        { "marker", [&](MpqArchive& a) { a.AddMarker({ "old.bin" }); } },
        { "marker on empty space", [&](MpqArchive& a) { a.AddMarker({ "gone.bin" }); } },
        { "other method", [&](MpqArchive& a) { AddBytes(a, { "old.bin" }, old, "bzip2-single"); } },
        { "attributes", [&](MpqArchive& a) { a.SetAttributes(MPQ_ATTRIBUTE_CRC32); } },
        { "grow", [&](MpqArchive& a) { a.Grow(200); } },
        { "max files", [&](MpqArchive& a) { a.SetMaxFiles(100); } },
        { "sign", [&](MpqArchive& a) { a.Sign(); } },
    };
    for (int format : kFormats)
        for (const auto& [title, change] : changes)
        {
            BOOST_TEST_CONTEXT(fmt::format("format {}: {}", format, title))
            {
                TempFolder folder;
                const fs::path path = folder / "a.mpq";
                {
                    MpqArchive archive = MpqArchive::Create(path, Room(format, 16));
                    AddBytes(archive, { "kept.bin" }, kept);
                    AddBytes(archive, { "old.bin" }, old);
                    AddBytes(archive, { "secret.bin" }, kept, "zlib-encrypted");
                    AddBytes(archive, { "empty.bin" }, {});
                    archive.AddMarker({ "marker.bin" });
                    archive.Finish();
                }
                std::vector<std::pair<uint64_t, uint64_t>> reports;
                {
                    MpqArchive archive = MpqArchive::OpenForEdit(path);
                    change(archive);
                    archive.Compact([&](uint64_t done, uint64_t total) { reports.emplace_back(done, total); });
                    archive.Finish();
                }
                BOOST_TEST(!reports.empty());
                BOOST_TEST(!fs::exists(path.native() + L".tmp"));
                const uint64_t once = fs::file_size(path);
                {
                    const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
                    BOOST_TEST((ReadEntry(verifier, { "kept.bin" }) == kept));
                    BOOST_TEST(!verifier.VerifyFile({ "kept.bin" }).Failed());
                    BOOST_TEST(verifier.OpenVariant({ "marker.bin" })->IsMarker());
                    if (title == "add")
                        BOOST_TEST((ReadEntry(verifier, { "new.bin" }) == fresh));
                    if (title == "replace")
                        BOOST_TEST((ReadEntry(verifier, { "old.bin" }) == fresh));
                    if (title == "rename")
                        BOOST_TEST((ReadEntry(verifier, { "dir\\renamed.bin" }) == old));
                    if (title == "rename encrypted")
                        BOOST_TEST((ReadEntry(verifier, { "dir\\secret2.bin" }) == kept));
                    if (title == "remove")
                        BOOST_TEST(!verifier.OpenVariant({ "old.bin" }).has_value());
                    if (title == "other method")
                        BOOST_TEST(mpq::MethodToken(verifier.DetectMethod({ "old.bin" }).value()) == "uncompressed-single");
                    if (title == "sign")
                        BOOST_TEST((verifier.VerifySignature() == SignatureState::WeakValid));
                }
                {
                    MpqArchive archive = MpqArchive::OpenForEdit(path);
                    archive.Compact([](uint64_t, uint64_t) {});
                    archive.Finish();
                }
                BOOST_TEST(fs::file_size(path) == once);
            }
        }
}

BOOST_AUTO_TEST_CASE(compact_gets_rid_of_old_data)
{
    for (int format : kFormats)
    {
        TempFolder folder;
        const fs::path path = folder / "a.mpq";
        const ByteVector old = NoiseBytes(200000);
        const ByteVector kept = NoiseBytes(1000, 5);
        {
            MpqArchive archive = MpqArchive::Create(path, Room(format));
            AddBytes(archive, { "old" }, old, "stored");
            AddBytes(archive, { "kept" }, kept, "stored");
            archive.Finish();
        }
        const uint64_t before = fs::file_size(path);
        {
            MpqArchive archive = MpqArchive::OpenForEdit(path);
            archive.Remove({ "old" });
            archive.Finish();
        }
        BOOST_TEST(fs::file_size(path) >= before - 1000);
        {
            MpqArchive archive = MpqArchive::OpenForEdit(path);
            archive.Compact([](uint64_t, uint64_t) {});
            archive.Finish();
        }
        BOOST_TEST(fs::file_size(path) < 50000u);
        BOOST_TEST((ReadEntry(MpqArchive::OpenForRead({ path }), { "kept" }) == kept));
    }
}

BOOST_AUTO_TEST_CASE(writing_after_compact)
{
    for (int format : kFormats)
    {
        TempFolder folder;
        const fs::path path = folder / "a.mpq";
        const ByteVector bytes = CompressibleBytes(9000);
        WriteArchiveFile(path, { { "a", bytes } }, format);
        MpqArchive archive = MpqArchive::OpenForEdit(path);
        archive.Compact([](uint64_t, uint64_t) {});
        AddBytes(archive, { "b" }, bytes);
        archive.Finish();
        const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
        for (std::string_view name : { "a", "b" })
        {
            BOOST_TEST((ReadEntry(verifier, { name }) == bytes));
            BOOST_TEST(!verifier.VerifyFile({ name }).Failed());
        }
    }
}

BOOST_AUTO_TEST_CASE(sfx_prefix_and_user_data_survive)
{
    const ByteVector bytes = NoiseBytes(9000);
    TempFolder folder;
    const fs::path plain = folder / "plain.mpq";
    WriteArchiveFile(plain, { { "a", bytes } });
    const ByteVector archive = ReadDisk(plain);

    constexpr uint32_t kPrefix = 2048;
    const ByteVector prefix = NoiseBytes(kPrefix, 11);
    ByteVector sfx = prefix;
    sfx.insert(sfx.end(), archive.begin(), archive.end());
    const fs::path sfxPath = folder / "self.exe";
    BOOST_REQUIRE(mpq::WriteDiskFile(sfxPath, sfx));

    constexpr uint32_t kUserDataBytes = 0x200;
    ByteVector userData;
    PutText(userData, "MPQ\x1B");
    PutLe(userData, kUserDataBytes - 16, 4);
    PutLe(userData, kUserDataBytes, 4);
    PutLe(userData, 16, 4);
    userData.resize(kUserDataBytes, 0x77);
    const ByteVector userHead = userData;
    userData.insert(userData.end(), archive.begin(), archive.end());
    const fs::path userPath = folder / "user.w3x";
    BOOST_REQUIRE(mpq::WriteDiskFile(userPath, userData));
    const fs::path userPathMpq = folder / "user.mpq";
    BOOST_REQUIRE(mpq::WriteDiskFile(userPathMpq, userData));

    {
        const ArchiveFacts facts = MpqArchive::OpenForList({ sfxPath }).Facts();
        BOOST_TEST(facts.headerOffset == kPrefix);
        BOOST_TEST(facts.userDataSize == 0u);
    }
    {
        const ArchiveFacts facts = MpqArchive::OpenForList({ userPathMpq }).Facts();
        BOOST_TEST(facts.headerOffset == kUserDataBytes);
        BOOST_TEST(facts.userDataOffset == 0u);
        BOOST_TEST(facts.userDataSize == kUserDataBytes - 16);
    }

    for (const auto& [path, head] : { std::pair{ sfxPath, prefix }, std::pair{ userPathMpq, userHead } })
    {
        {
            MpqArchive edited = MpqArchive::OpenForEdit(path);
            AddBytes(edited, { "b" }, TextBytes("b"));
            edited.Finish();
        }
        BOOST_TEST(std::equal(head.begin(), head.end(), ReadDisk(path).begin()));
        {
            MpqArchive edited = MpqArchive::OpenForEdit(path);
            edited.Remove({ "b" });
            edited.Compact([](uint64_t, uint64_t) {});
            edited.Finish();
        }
        BOOST_TEST(std::equal(head.begin(), head.end(), ReadDisk(path).begin()));
        const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
        BOOST_TEST((ReadEntry(verifier, { "a" }) == bytes));
        BOOST_TEST(!verifier.VerifyFile({ "a" }).Failed());
    }
}

BOOST_AUTO_TEST_CASE(compact_moves_encrypted_files_with_the_keys_their_new_places_need)
{
    constexpr size_t kBigBytes = 1 << 20;
    const ByteVector big = NoiseBytes(kBigBytes);
    constexpr std::string_view kMethods[] = { "zlib-encrypted", "zlib-single-encrypted", "stored-encrypted", "stored-single-encrypted", "zlib-encrypted-v1", "stored-encrypted-v1" };
    for (const int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            std::vector<std::pair<std::string, ByteVector>> kept;
            {
                MpqArchive archive = MpqArchive::Create(path, Room(format));
                AddBytes(archive, { "big.bin" }, big, "stored");
                uint64_t seed = 1;
                for (const std::string_view method : kMethods)
                {
                    kept.emplace_back(fmt::format("dir\\{}.bin", method), seed % 2 ? CompressibleBytes(9000 + (size_t)seed) : NoiseBytes(9000 + (size_t)seed, seed));
                    AddBytes(archive, { kept.back().first }, kept.back().second, method);
                    ++seed;
                }
                archive.Finish();
            }
            const uint64_t before = fs::file_size(path);
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                archive.Remove({ "big.bin" });
                archive.Compact([](uint64_t, uint64_t) {});
                archive.Finish();
            }
            BOOST_TEST(fs::file_size(path) + kBigBytes <= before);
            const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
            const ByteVector disk = ReadDisk(path);
            for (const auto& [name, bytes] : kept)
                BOOST_TEST_CONTEXT(name)
                {
                    BOOST_TEST((ReadEntry(verifier, { name }) == bytes));
                    BOOST_TEST(!verifier.VerifyFile({ name }).Failed());
                }
        }
    }
}

BOOST_AUTO_TEST_CASE(tables_stay_where_the_client_looks_for_them)
{
    constexpr size_t kHeaderBytesAt = 4;
    constexpr size_t kHashPosAt = 16;
    constexpr size_t kBlockPosAt = 20;
    constexpr size_t kHashCountAt = 24;
    constexpr uint32_t kHashEntryBytes = 16;
    const auto check = [](const fs::path& path, int format) {
        const ByteVector bytes = ReadDisk(path);
        const auto field = [&](size_t at) {
            uint32_t value = 0;
            std::memcpy(&value, bytes.data() + at, sizeof(value));
            return value;
        };
        const uint32_t hashCount = field(kHashCountAt);
        BOOST_TEST(field(kHeaderBytesAt) == (format == 1 ? 32u : 44u));
        BOOST_TEST(field(kBlockPosAt) == field(kHashPosAt) + kHashEntryBytes * hashCount);
        BOOST_TEST(std::has_single_bit(hashCount));
    };
    for (const int format : { 1, 2 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            {
                MpqArchive archive = MpqArchive::Create(path, Room(format, 2));
                archive.Finish();
            }
            check(path, format);
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                archive.Grow(100);
                for (int i = 0; i < 100; ++i)
                    AddBytes(archive, { fmt::format("f{}.txt", i) }, CompressibleBytes(2000));
                archive.Finish();
            }
            check(path, format);
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                archive.Remove({ "f7.txt" });
                archive.Rename({ "f8.txt" }, "g8.txt");
                AddBytes(archive, { "f9.txt" }, NoiseBytes(9000));
                archive.Finish();
            }
            check(path, format);
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                archive.Compact([](uint64_t, uint64_t) {});
                archive.Finish();
            }
            check(path, format);
        }
    }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mpq_archive_names)

BOOST_AUTO_TEST_CASE(records_of_an_archive_without_a_listfile)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            ArchiveLayout layout = Room(format);
            layout.listfile = false;
            {
                MpqArchive archive = MpqArchive::Create(path, layout);
                AddBytes(archive, { "dir\\one.bin" }, NoiseBytes(1000));
                AddBytes(archive, { "two.bin" }, TextBytes("x"));
                archive.AddMarker({ "three.bin" });
                archive.Finish();
            }
            const uint64_t before = fs::file_size(path);
            {
                const MpqArchive reader = MpqArchive::OpenForList({ path });
                const std::vector<ArchiveRecord> records = reader.Records();
                BOOST_TEST(records.size() == 4u);
                BOOST_TEST(CountUnnamed(records) == 3u);
                BOOST_TEST(FindRecord(records, "(attributes)") != nullptr);
                BOOST_TEST(std::count_if(records.begin(), records.end(), [](const ArchiveRecord& r) { return r.marker; }) == 1);
                for (const ArchiveRecord& record : records)
                {
                    BOOST_TEST(record.hasName == !mpq::IsAliasName(record.name), record.name);
                    BOOST_TEST(reader.OpenFile(record.name).has_value(), record.name);
                }
                BOOST_TEST(reader.OpenVariant({ "dir\\one.bin" }).has_value());
            }
            const fs::path names = folder / "names.txt";
            BOOST_REQUIRE(mpq::WriteDiskFile(names, TextBytes("dir\\one.bin\r\ntwo.bin\r\nnot there.bin\r\n")));
            ArchiveSource source{ path };
            source.namesFiles = { names };
            {
                const MpqArchive reader = MpqArchive::OpenForList(source);
                const std::vector<ArchiveRecord> records = reader.Records();
                BOOST_TEST(records.size() == 4u);
                BOOST_TEST(CountUnnamed(records) == 1u);
                BOOST_TEST(FindRecord(records, "dir\\one.bin") != nullptr);
                BOOST_TEST(FindRecord(records, "two.bin") != nullptr);
            }
            BOOST_TEST(fs::file_size(path) == before);
            source.namesFiles = { folder / "no names.txt" };
            BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForList(source); }));
        }
    }
}

BOOST_AUTO_TEST_CASE(records_describe_each_entry)
{
    constexpr uint64_t kTime = 0x01D9'0000'0000'0042ull;
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector packable = CompressibleBytes(9000);
    const ByteVector noise = NoiseBytes(3000);
    {
        MpqArchive archive = MpqArchive::Create(path, Room(2));
        archive.AddFile({ "dir\\packed.bin", kEnUs }, mpq::MemoryContent(packable), mpq::ParseMethod("zlib"), kTime);
        AddBytes(archive, { "stored.bin" }, noise, "stored");
        archive.AddMarker({ "gone.bin" });
        archive.AddPatchFile({ "patch.bin" }, mpq::MemoryContent(BsdiffPatch(packable, packable)), mpq::ParseMethod("zlib"), 0);
        archive.Finish();
    }
    const std::vector<ArchiveRecord> records = MpqArchive::OpenForList({ path }).Records();
    BOOST_TEST(records.size() == 6u);
    const ArchiveRecord* packed = FindRecord(records, "dir\\packed.bin", kEnUs);
    BOOST_REQUIRE(packed != nullptr);
    BOOST_TEST(packed->locale == kEnUs);
    BOOST_TEST(packed->platform == 0u);
    BOOST_TEST(packed->size == packable.size());
    BOOST_TEST(packed->packedSize < packable.size());
    BOOST_TEST((packed->flags & MPQ_FILE_COMPRESS) != 0u);
    BOOST_TEST(packed->time == kTime);
    BOOST_TEST(packed->hasName);
    BOOST_TEST(!packed->marker);
    BOOST_TEST(!packed->patch);
    const ArchiveRecord* stored = FindRecord(records, "stored.bin");
    BOOST_REQUIRE(stored != nullptr);
    BOOST_TEST(stored->size == noise.size());
    BOOST_TEST(stored->packedSize == noise.size());
    BOOST_TEST(FindRecord(records, "gone.bin")->marker);
    BOOST_TEST(FindRecord(records, "patch.bin")->patch);
    BOOST_TEST(FindRecord(records, "patch.bin")->size == packable.size());
}

BOOST_AUTO_TEST_CASE(what_stormlib_cannot_do_without_names_is_refused)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            ArchiveLayout layout = Room(format, 2);
            layout.listfile = false;
            {
                MpqArchive archive = MpqArchive::Create(path, layout);
                AddBytes(archive, { "one.bin" }, NoiseBytes(1000));
                archive.Finish();
            }
            MpqArchive archive = MpqArchive::OpenForEdit(path);
            BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.Compact([](uint64_t, uint64_t) {}); }));
            BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.Grow(1000); }));
            BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.SetMaxFiles(1000); }));
        }
    }
}

BOOST_AUTO_TEST_CASE(merging_names_fills_the_listfile)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            ArchiveLayout layout = Room(format);
            layout.listfile = false;
            const ByteVector one = NoiseBytes(1000);
            const ByteVector two = CompressibleBytes(2000);
            const ByteVector secret = NoiseBytes(3000, 3);
            {
                MpqArchive archive = MpqArchive::Create(path, layout);
                AddBytes(archive, { "dir\\one.bin" }, one);
                AddBytes(archive, { "two.bin" }, two);
                AddBytes(archive, { "secret.bin" }, secret, "zlib-encrypted");
                archive.Finish();
            }
            const fs::path half = folder / "half.txt";
            BOOST_REQUIRE(mpq::WriteDiskFile(half, TextBytes("\xEF\xBB\xBF" "dir/one.bin\r\nDIR\\ONE.BIN\nnot there.bin\nFile00000000.xxx\n(attributes)\n\n")));
            {
                MpqArchive archive = MpqArchive::OpenForNames(path);
                const mpq::NamesMerge merge = archive.MergeNames(half);
                BOOST_TEST(merge.accepted == 1u);
                BOOST_TEST(merge.dropped == 3u);
                BOOST_TEST(merge.leftUnnamed == 2u);
                BOOST_TEST(merge.changed);
                archive.Finish();
            }
            {
                const MpqArchive reader = MpqArchive::OpenForList({ path });
                BOOST_TEST(reader.Facts().hasListfile);
                const std::vector<ArchiveRecord> records = reader.Records();
                BOOST_TEST(CountUnnamed(records) == 2u);
                BOOST_TEST(FindRecord(records, "dir\\one.bin") != nullptr);
                const ByteVector list = ReadEntry(reader, { "(listfile)" });
                BOOST_TEST(std::string(list.begin(), list.end()).find("dir\\one.bin") != std::string::npos);
                BOOST_TEST(std::string(list.begin(), list.end()).find("not there") == std::string::npos);
                BOOST_TEST(std::string(list.begin(), list.end()).find("File0000") == std::string::npos);
            }
            const fs::path all = folder / "all.txt";
            BOOST_REQUIRE(mpq::WriteDiskFile(all, TextBytes("dir\\one.bin\ntwo.bin\nsecret.bin")));
            {
                MpqArchive archive = MpqArchive::OpenForNames(path);
                const mpq::NamesMerge merge = archive.MergeNames(all);
                BOOST_TEST(merge.accepted == 3u);
                BOOST_TEST(merge.dropped == 0u);
                BOOST_TEST(merge.leftUnnamed == 0u);
                archive.Finish();
            }
            {
                const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
                BOOST_TEST((ReadEntry(verifier, { "dir\\one.bin" }) == one));
                BOOST_TEST((ReadEntry(verifier, { "two.bin" }) == two));
                BOOST_TEST((ReadEntry(verifier, { "secret.bin" }) == secret));
                BOOST_TEST(!verifier.VerifyFile({ "secret.bin" }).Failed());
            }
            {
                MpqArchive archive = MpqArchive::OpenForEdit(path);
                BOOST_TEST(CountUnnamed(archive.Records()) == 0u);
                archive.Compact([](uint64_t, uint64_t) {});
                archive.Finish();
            }
            BOOST_TEST((ReadEntry(MpqArchive::OpenForRead({ path }), { "two.bin" }) == two));

            const ByteVector unchanged = ReadDisk(path);
            {
                MpqArchive archive = MpqArchive::OpenForNames(path);
                const mpq::NamesMerge merge = archive.MergeNames(all);
                BOOST_TEST(merge.accepted == 3u);
                BOOST_TEST(!merge.changed);
                archive.Finish();
            }
            BOOST_TEST((ReadDisk(path) == unchanged));
        }
    }
}

BOOST_AUTO_TEST_CASE(merging_names_finds_entries_of_any_locale)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    ArchiveLayout layout = Room(2);
    layout.listfile = false;
    {
        MpqArchive archive = MpqArchive::Create(path, layout);
        AddBytes(archive, { "only english", kEnUs }, TextBytes("x"));
        AddBytes(archive, { "both" }, TextBytes("y"));
        AddBytes(archive, { "both", kRuRu }, TextBytes("z"));
        archive.Finish();
    }
    const fs::path names = folder / "names.txt";
    BOOST_REQUIRE(mpq::WriteDiskFile(names, TextBytes("only english\nboth\n")));
    {
        MpqArchive archive = MpqArchive::OpenForNames(path);
        const mpq::NamesMerge merge = archive.MergeNames(names);
        BOOST_TEST(merge.accepted == 2u);
        BOOST_TEST(merge.dropped == 0u);
        BOOST_TEST(merge.leftUnnamed == 0u);
        archive.Finish();
    }
    const std::vector<ArchiveRecord> records = MpqArchive::OpenForList({ path }).Records();
    BOOST_TEST(FindRecord(records, "only english", kEnUs) != nullptr);
    BOOST_TEST(FindRecord(records, "both", 0) != nullptr);
    BOOST_TEST(FindRecord(records, "both", kRuRu) != nullptr);
    BOOST_TEST(CountUnnamed(records) == 0u);
}

BOOST_AUTO_TEST_CASE(merging_names_fails_when_nothing_can_be_done)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    ArchiveLayout layout = Room(2);
    layout.listfile = false;
    layout.attributeColumns = 0;
    layout.maxFiles = 4;
    {
        MpqArchive archive = MpqArchive::Create(path, layout);
        for (int i = 0; i < 4; ++i)
            AddBytes(archive, { fmt::format("{}", i) }, TextBytes("x"));
        archive.Finish();
    }
    const fs::path foreign = folder / "foreign.txt";
    BOOST_REQUIRE(mpq::WriteDiskFile(foreign, TextBytes("other\nnames\nFile00000000.xxx\n")));
    const fs::path empty = folder / "empty.txt";
    BOOST_REQUIRE(mpq::WriteDiskFile(empty, {}));
    const fs::path fit = folder / "fit.txt";
    BOOST_REQUIRE(mpq::WriteDiskFile(fit, TextBytes("0\n1\n2\n3\n")));
    {
        MpqArchive archive = MpqArchive::OpenForNames(path);
        BOOST_TEST(Refused(Failure::NotFound, [&] { archive.MergeNames(foreign); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { archive.MergeNames(empty); }));
        BOOST_TEST(Refused(Failure::NotFound, [&] { archive.MergeNames(folder / "absent.txt"); }));
    }
    MpqArchive archive = MpqArchive::OpenForNames(path);
    archive.MergeNames(fit);
    BOOST_TEST(Refused(Failure::WriteFailed, [&] { archive.Finish(); }));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mpq_archive_verify)

BOOST_AUTO_TEST_CASE(a_damaged_byte_is_found)
{
    const ByteVector noise = NoiseBytes(9000);
    for (int format : kFormats)
        for (std::string_view token : { "stored", "stored-single", "zlib-nocrc" })
        {
            BOOST_TEST_CONTEXT(fmt::format("format {} method {}", format, token))
            {
                TempFolder folder;
                const fs::path path = folder / "a.mpq";
                {
                    MpqArchive archive = MpqArchive::Create(path, Room(format));
                    AddBytes(archive, { "n" }, noise, token);
                    archive.Finish();
                }
                BOOST_TEST(!MpqArchive::OpenForVerify({ path }).VerifyFile({ "n" }).Failed());
                FlipDiskByte(path, DiskOffsetOf(path, std::span(noise).subspan(4000, 64)));
                const FileVerification verdict = MpqArchive::OpenForVerify({ path }).VerifyFile({ "n" });
                BOOST_TEST(verdict.Failed());
                BOOST_TEST(verdict.crcFailed);
                BOOST_TEST(verdict.md5Failed);
            }
        }
}

BOOST_AUTO_TEST_CASE(a_damaged_sector_is_found_by_its_sum_and_by_check_crc)
{
    constexpr uint32_t kSector = 4096;
    const ByteVector noise = NoiseBytes(3 * kSector);
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            {
                MpqArchive archive = MpqArchive::Create(path, Room(format));
                AddBytes(archive, { "n" }, noise);
                archive.Finish();
            }
            const FileVerification good = MpqArchive::OpenForVerify({ path }).VerifyFile({ "n" });
            BOOST_TEST(good.hasSectorCrc);
            BOOST_TEST(!good.Failed());
            BOOST_TEST(good.Checked());
            FlipDiskByte(path, DiskOffsetOf(path, std::span(noise).subspan(kSector, 64)));
            const FileVerification bad = MpqArchive::OpenForVerify({ path }).VerifyFile({ "n" });
            BOOST_TEST(bad.Failed());
            BOOST_TEST(bad.sectorCrcFailed);

            ArchiveSource checked{ path };
            checked.openFlags = mpq::ParseOpenFlags(std::vector<std::string>{ "check-crc" });
            const MpqArchive reader = MpqArchive::OpenForRead(checked);
            std::optional<ArchiveFile> file = reader.OpenFile("n");
            BOOST_TEST(Refused(Failure::DecodeFailed, [&] { file->ReadAll(); }));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_file_without_sums_has_nothing_to_check)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    ArchiveLayout layout = Room(2);
    layout.attributeColumns = 0;
    {
        MpqArchive archive = MpqArchive::Create(path, layout);
        AddBytes(archive, { "n" }, NoiseBytes(1000), "stored");
        archive.Finish();
    }
    const FileVerification verdict = MpqArchive::OpenForVerify({ path }).VerifyFile({ "n" });
    BOOST_TEST(!verdict.Failed());
    BOOST_TEST(!verdict.Checked());
}

BOOST_AUTO_TEST_CASE(lossy_files_mismatch_their_sums_but_verify_clean)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector wave = PcmWave(2, 20000);
    {
        MpqArchive archive = MpqArchive::Create(path, Room(2));
        AddBytes(archive, { "w.wav" }, wave, "wave");
        archive.Finish();
    }
    {
        // StormLib sums what it was given, so its own verdict on a lossy file is a mismatch.
        HANDLE raw = nullptr;
        BOOST_REQUIRE(SFileOpenArchive(mpq::PathToUtf8(path).c_str(), 0, STREAM_FLAG_READ_ONLY | MPQ_OPEN_NO_LISTFILE, &raw));
        const DWORD verdict = SFileVerifyFile(raw, "w.wav", SFILE_VERIFY_ALL);
        BOOST_TEST((verdict & VERIFY_FILE_CHECKSUM_ERROR) != 0u);
        BOOST_TEST((verdict & VERIFY_FILE_MD5_ERROR) != 0u);
        BOOST_TEST((verdict & VERIFY_FILE_SECTOR_CRC_ERROR) == 0u);
        SFileCloseArchive(raw);
    }
    const FileVerification clean = MpqArchive::OpenForVerify({ path }).VerifyFile({ "w.wav" });
    BOOST_TEST(!clean.Failed());
    BOOST_TEST(clean.lossy);
    BOOST_TEST(clean.hasCrc);
    BOOST_TEST(clean.hasMd5);

    const uint64_t dataEnd = fs::file_size(path) / 2;
    FlipDiskByte(path, dataEnd);
    const FileVerification damaged = MpqArchive::OpenForVerify({ path }).VerifyFile({ "w.wav" });
    BOOST_TEST(damaged.Failed());
    BOOST_TEST(damaged.sectorCrcFailed);
}

BOOST_AUTO_TEST_CASE(a_method_stormlib_cannot_read_shows_as_unknown)
{
    TempFolder folder;
    const fs::path path = folder / "foreign.mpq";
    const ByteVector bytes = CompressibleBytes(9000);
    {
        // A format 1 archive with LZMA: only a foreign tool writes that.
        HANDLE raw = nullptr;
        BOOST_REQUIRE(SFileCreateArchive(mpq::PathToUtf8(path).c_str(), MPQ_CREATE_LISTFILE | MPQ_CREATE_ATTRIBUTES | MPQ_CREATE_ARCHIVE_V1, 16, &raw));
        HANDLE file = nullptr;
        BOOST_REQUIRE(SFileCreateFile(raw, "lzma.bin", 0, (DWORD)bytes.size(), 0, MPQ_FILE_COMPRESS | MPQ_FILE_SECTOR_CRC, &file));
        BOOST_REQUIRE(SFileWriteFile(file, bytes.data(), 90, MPQ_COMPRESSION_LZMA));
        BOOST_REQUIRE(SFileWriteFile(file, bytes.data() + 90, (DWORD)bytes.size() - 90, MPQ_COMPRESSION_LZMA));
        BOOST_REQUIRE(SFileFinishFile(file));
        BOOST_REQUIRE(SFileCloseArchive(raw));
    }
    const MpqArchive reader = MpqArchive::OpenForVerify({ path });
    BOOST_TEST(!reader.DetectMethod({ "lzma.bin" }).has_value());
    const FileVerification verdict = reader.VerifyFile({ "lzma.bin" });
    BOOST_TEST(verdict.Failed());
    BOOST_TEST(verdict.readFailed);
    std::optional<ArchiveFile> file = reader.OpenVariant({ "lzma.bin" });
    BOOST_REQUIRE(file.has_value());
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { file->ReadAll(); }));
}

BOOST_AUTO_TEST_CASE(raw_data_sums_of_format_4)
{
    constexpr uint32_t kChunk = 0x1000;
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector noise = NoiseBytes(30000);
    ArchiveLayout layout = Room(4);
    layout.rawChunk = kChunk;
    {
        MpqArchive archive = MpqArchive::Create(path, layout);
        AddBytes(archive, { "n" }, noise, "stored");
        AddBytes(archive, { "z" }, CompressibleBytes(9000));
        AddBytes(archive, { "e" }, {});
        archive.Finish();
    }
    const auto checkAll = [&](bool fileGood) {
        const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
        BOOST_TEST(verifier.Facts().rawChunk == kChunk);
        for (const mpq::RawPart part : { mpq::RawPart::Header, mpq::RawPart::Het, mpq::RawPart::Bet, mpq::RawPart::HashTable, mpq::RawPart::BlockTable, mpq::RawPart::HiBlockTable })
            BOOST_TEST(verifier.VerifyRaw(part));
        BOOST_TEST(verifier.VerifyFile({ "z" }).hasRawMd5);
        BOOST_TEST(!verifier.VerifyFile({ "z" }).rawMd5Failed);
        const FileVerification verdict = verifier.VerifyFile({ "n" });
        BOOST_TEST(verdict.hasRawMd5);
        BOOST_TEST(verdict.rawMd5Failed == !fileGood);
        BOOST_TEST(verdict.Failed() == !fileGood);
        BOOST_TEST(!verifier.VerifyFile({ "e" }).Failed());
    };
    checkAll(true);
    {
        MpqArchive archive = MpqArchive::OpenForEdit(path);
        AddBytes(archive, { "added" }, TextBytes("added"));
        archive.Rename({ "z" }, "z2");
        archive.Rename({ "z2" }, "z");
        archive.Finish();
    }
    checkAll(true);
    {
        MpqArchive archive = MpqArchive::OpenForEdit(path);
        archive.Compact([](uint64_t, uint64_t) {});
        archive.Finish();
    }
    checkAll(true);
    FlipDiskByte(path, DiskOffsetOf(path, std::span(noise).subspan(9000, 64)));
    checkAll(false);
}

BOOST_AUTO_TEST_CASE(damaged_tables_of_format_4_with_raw_sums_are_named)
{
    constexpr uint32_t kChunk = 0x1000;
    constexpr size_t kHashPosAt = 16;
    constexpr size_t kBlockPosAt = 20;
    struct Case
    {
        size_t positionAt;
        mpq::RawPart part;
        std::string_view name;
    };
    constexpr Case cases[] = {
        { kHashPosAt, mpq::RawPart::HashTable, "hash table" },
        { kBlockPosAt, mpq::RawPart::BlockTable, "block table" },
    };
    for (const Case& one : cases)
    {
        BOOST_TEST_CONTEXT(one.name)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            ArchiveLayout layout = Room(4);
            layout.rawChunk = kChunk;
            {
                MpqArchive archive = MpqArchive::Create(path, layout);
                AddBytes(archive, { "z" }, CompressibleBytes(9000));
                archive.Finish();
            }
            ByteVector bytes = ReadDisk(path);
            uint32_t tableAt = 0;
            std::memcpy(&tableAt, bytes.data() + one.positionAt, sizeof(tableAt));
            FlipDiskByte(path, tableAt + 5);

            const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
            BOOST_TEST(!verifier.VerifyRaw(one.part));
            const mpq::VerifyReport report = mpq::VerifyArchive({ path }, [](std::string_view, uint64_t, uint64_t) {});
            BOOST_TEST(std::any_of(report.errors.begin(), report.errors.end(), [&](const mpq::VerifyFailure& error) { return error.name == one.name; }));
        }
    }
}

BOOST_AUTO_TEST_CASE(raw_checks_pass_when_there_is_nothing_to_check)
{
    for (int format : kFormats)
    {
        TempFolder folder;
        const fs::path path = folder / "a.mpq";
        WriteArchiveFile(path, { { "a", TextBytes("a") } }, format);
        const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
        BOOST_TEST(verifier.VerifyRaw(mpq::RawPart::Header));
        BOOST_TEST(!verifier.VerifyFile({ "a" }).hasRawMd5);
    }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mpq_archive_sources)

BOOST_AUTO_TEST_CASE(a_patch_chain_shows_the_newest_files)
{
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path first = folder / "first.mpq";
    const fs::path second = folder / "second.mpq";
    WriteArchiveFile(base, { { "a", TextBytes("base a") }, { "b", TextBytes("base b") }, { "c", TextBytes("base c") } });
    WriteArchiveFile(first, { { "a", TextBytes("first a") }, { "d", TextBytes("first d") } });
    WriteArchiveFile(second, { { "a", TextBytes("second a") } });
    {
        MpqArchive marker = MpqArchive::OpenForEdit(second);
        marker.AddMarker({ "b" });
        marker.Finish();
    }
    ArchiveSource source{ base };
    source.patches = { first, second };
    const MpqArchive reader = MpqArchive::OpenForList(source);
    BOOST_TEST((reader.OpenFile("a")->ReadAll() == TextBytes("second a")));
    BOOST_TEST((reader.OpenFile("c")->ReadAll() == TextBytes("base c")));
    BOOST_TEST((reader.OpenFile("d")->ReadAll() == TextBytes("first d")));
    BOOST_TEST(!reader.OpenFile("b").has_value());

    source.patches = { folder / "absent.mpq" };
    BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForList(source); }));
    const fs::path text = folder / "text.mpq";
    BOOST_REQUIRE(mpq::WriteDiskFile(text, NoiseBytes(5000)));
    source.patches = { text };
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(source); }));
}

BOOST_AUTO_TEST_CASE(open_flags_reach_stormlib)
{
    TempFolder folder;
    const fs::path plain = folder / "plain.mpq";
    WriteArchiveFile(plain, { { "a", TextBytes("a") } });
    const ByteVector archive = ReadDisk(plain);
    ByteVector sfx = NoiseBytes(1024, 9);
    sfx.insert(sfx.end(), archive.begin(), archive.end());
    const fs::path sfxPath = folder / "self.bin";
    BOOST_REQUIRE(mpq::WriteDiskFile(sfxPath, sfx));

    const auto sourceWith = [](const fs::path& path, std::string token) {
        ArchiveSource source{ path };
        source.openFlags = mpq::ParseOpenFlags(std::vector<std::string>{ std::move(token) });
        return source;
    };
    BOOST_TEST(MpqArchive::OpenForList({ sfxPath }).OpenFile("a").has_value());
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForList(sourceWith(sfxPath, "no-header-search")); }));
    BOOST_TEST(MpqArchive::OpenForList(sourceWith(plain, "no-header-search")).OpenFile("a").has_value());

    const MpqArchive forced = MpqArchive::OpenForList(sourceWith(plain, "force-v1"));
    BOOST_TEST(forced.Format() == 1);
    BOOST_TEST(forced.Facts().readOnly);
    BOOST_TEST((ReadEntry(forced, { "a" }) == TextBytes("a")));

    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForRead(sourceWith(plain, "stream-part")); }));
    BOOST_TEST(Refused(Failure::DecodeFailed, [&] { MpqArchive::OpenForRead(sourceWith(plain, "stream-mpqe")); }));
    BOOST_TEST(Refused(Failure::NotFound, [&] { MpqArchive::OpenForRead(sourceWith(plain, "stream-block4")); }));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(file_system_names)

BOOST_AUTO_TEST_CASE(only_service_names_stay_out_of_the_client_view)
{
    TempFolder folder;
    const fs::path data = folder.Path() / "Data";
    fs::create_directories(data / "enUS");
    WriteArchiveFile(data / "enUS" / "locale-enUS.MPQ", { { "x.txt", TextBytes("x") } });
    WriteArchiveFile(data / "common.MPQ", { { "(a).txt", TextBytes("a") }, { "(user data)", TextBytes("b") }, { "plain.txt", TextBytes("c") } });
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(folder.Path(), "enUS"));
    BOOST_TEST(gfs.IsOpen());
    std::vector<std::string> names;
    for (const mpq::FileEntry& file : gfs.Files())
        names.push_back(file.name);
    const std::vector<std::string> expected{ "(a).txt", "(user data)", "plain.txt", "x.txt" };
    BOOST_TEST(names == expected, boost::test_tools::per_element());
    BOOST_TEST((gfs.FileSize(gfs.FindArchive("(a).txt"), "(a).txt") == 1u));
    BOOST_TEST(gfs.Read("(listfile)").has_value());
    BOOST_TEST(gfs.Read("(user data)").has_value());
    gfs.Close();
    BOOST_TEST(!gfs.IsOpen());
}

BOOST_AUTO_TEST_CASE(a_broken_archive_keeps_its_error)
{
    TempFolder folder;
    const fs::path data = folder.Path() / "Data";
    fs::create_directories(data / "enUS");
    WriteArchiveFile(data / "enUS" / "locale-enUS.MPQ", { { "x.txt", TextBytes("x") } });
    BOOST_REQUIRE(mpq::WriteDiskFile(data / "common.MPQ", NoiseBytes(4096)));
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(folder.Path(), "enUS"));
    bool sawBroken = false;
    for (const mpq::OpenedArchive& archive : gfs.Archives())
        if (archive.entry.exists && !archive.handle)
        {
            sawBroken = true;
            BOOST_TEST(!archive.error.empty());
            BOOST_TEST(archive.fileCount == 0u);
        }
    BOOST_TEST(sawBroken);
    BOOST_TEST(gfs.Read("x.txt").has_value());
}

BOOST_AUTO_TEST_SUITE_END()
