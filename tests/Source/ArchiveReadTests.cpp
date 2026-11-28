#include "ArchiveFixture.h"
#include "TestClient.h"

#include <MpqCore/ArchiveRead.h>
#include <MpqCore/DbcDatabase.h>

// For the byte ranges of entries and the process-wide locale.
#include <StormLib.h>

#include <boost/test/unit_test.hpp>

namespace fs = std::filesystem;
using mpq::ArchiveLayout;
using mpq::ArchiveRecord;
using mpq::ArchiveSource;
using mpq::ArchiveSummary;
using mpq::ExtractReport;
using mpq::Failure;
using mpq::FileEntry;
using mpq::FileSelection;
using mpq::GameFileSystem;
using mpq::MpqArchive;
using mpq::SignatureState;
using mpq::VerifyFailure;
using mpq::VerifyReport;
using namespace test;

namespace
{
    using test::Joined;

    class CurrentFolder
    {
    public:
        explicit CurrentFolder(const fs::path& folder) : m_before(fs::current_path()) { fs::current_path(folder); }
        ~CurrentFolder() { fs::current_path(m_before); }
        CurrentFolder(const CurrentFolder&) = delete;
        CurrentFolder& operator=(const CurrentFolder&) = delete;

    private:
        fs::path m_before;
    };

    bool EveryName(std::string_view)
    {
        return true;
    }

    std::string Joined(const std::vector<ArchiveRecord>& records)
    {
        std::string out;
        for (const ArchiveRecord& record : records)
            out += fmt::format("{}{}:{}", out.empty() ? "" : "|", record.name, mpq::LocaleToken(record.locale));
        return out;
    }

    std::string TreeOf(const fs::path& root)
    {
        std::vector<std::string> names;
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root))
            names.push_back(mpq::PathToUtf8(entry.path().lexically_relative(root)));
        std::sort(names.begin(), names.end());
        return Joined(names);
    }

    struct StoredRange
    {
        uint64_t offset = 0;
        uint32_t packed = 0;
    };

    StoredRange StoredRangeOf(const fs::path& path, const std::string& name, uint32_t locale = 0)
    {
        HANDLE archive = nullptr;
        if (!SFileOpenArchive(mpq::PathToUtf8(path).c_str(), 0, STREAM_FLAG_READ_ONLY, &archive))
            throw std::runtime_error("cannot open the archive to find an entry");
        SFileSetLocale(locale);
        HANDLE file = nullptr;
        const bool opened = SFileOpenFileEx(archive, name.c_str(), SFILE_OPEN_FROM_MPQ, &file);
        SFileSetLocale(0);
        StoredRange range;
        if (opened)
        {
            SFileGetFileInfo(file, SFileInfoByteOffset, &range.offset, sizeof(range.offset), nullptr);
            SFileGetFileInfo(file, SFileInfoCompressedSize, &range.packed, sizeof(range.packed), nullptr);
            SFileCloseFile(file);
        }
        SFileCloseArchive(archive);
        if (!opened)
            throw std::runtime_error("no such entry: " + name);
        return range;
    }

    void DamageSector(const fs::path& path, const std::string& name, uint32_t sector)
    {
        const StoredRange range = StoredRangeOf(path, name);
        const uint32_t start = GetU32(ReadDisk(path), range.offset + sector * sizeof(uint32_t));
        FlipDiskByte(path, range.offset + start + 1);
    }

    std::string ErrorsOf(const VerifyReport& report)
    {
        std::vector<std::string> errors;
        for (const VerifyFailure& error : report.errors)
            errors.push_back(fmt::format("{} ({}): {}", error.name, mpq::LocaleToken(error.locale), error.reason));
        return Joined(errors);
    }

    const VerifyFailure* FindError(const VerifyReport& report, std::string_view name)
    {
        const auto found = std::find_if(report.errors.begin(), report.errors.end(), [&](const VerifyFailure& e) { return e.name == name; });
        return found == report.errors.end() ? nullptr : &*found;
    }

    const mpq::ExtractFailure* FindFailure(const ExtractReport& report, std::string_view name)
    {
        const auto found = std::find_if(report.failures.begin(), report.failures.end(), [&](const mpq::ExtractFailure& f) { return f.name == name; });
        return found == report.failures.end() ? nullptr : &*found;
    }

    ExtractReport ExtractAll(const GameFileSystem& view, const fs::path& out)
    {
        return mpq::ExtractFiles(view, mpq::SelectFiles(view, EveryName), out, NoProgress);
    }

    ExtractReport ExtractArchive(const ArchiveSource& source, const fs::path& out)
    {
        GameFileSystem view;
        view.OpenArchive(source);
        return ExtractAll(view, out);
    }

    FileSelection Selecting(std::initializer_list<std::string_view> names)
    {
        FileSelection selection;
        for (std::string_view name : names)
            selection.files.push_back({ std::string(name), 0, 0 });
        return selection;
    }
}

BOOST_AUTO_TEST_SUITE(archive_view)

BOOST_AUTO_TEST_CASE(one_archive_is_a_view_of_one_entry)
{
    TempFolder folder;
    const fs::path path = folder / "Мой архив.mpq";
    WriteArchiveFile(path, { { "папка\\файл.txt", TextBytes("текст") }, { "Interface\\a.lua", TextBytes("a") } });
    GameFileSystem view;
    view.OpenArchive({ path });
    BOOST_TEST(view.IsOpen());
    BOOST_TEST((view.Root() == folder.Path()));
    BOOST_TEST(view.Locale().empty());
    BOOST_REQUIRE(view.Archives().size() == 1u);
    const mpq::OpenedArchive& opened = view.Archives()[0];
    BOOST_TEST(opened.entry.relative == "Мой архив.mpq");
    BOOST_TEST((opened.entry.path == path));
    BOOST_TEST(opened.entry.exists);
    BOOST_TEST(opened.handle.has_value());
    BOOST_TEST(opened.error.empty());
    BOOST_TEST(opened.fileCount == 4u);
    BOOST_TEST(Joined(view.Files()) == "Interface\\a.lua|папка\\файл.txt");
    BOOST_TEST(view.Files()[1].size == TextBytes("текст").size());
    BOOST_TEST(view.Files()[1].archive == 0);
    BOOST_TEST(view.Files()[1].shadowed == 0);
    BOOST_TEST(view.FindEntry("ПАПКА\\файл.txt") == -1);
    BOOST_TEST(view.FindEntry("папка/файл.txt") == 1);
    BOOST_TEST(view.UnnamedRecords().empty());
    BOOST_TEST(view.DeletedNames().empty());
    BOOST_TEST(view.OtherLocaleNames().empty());
}

BOOST_AUTO_TEST_CASE(a_relative_path_gets_an_absolute_root)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("x") } });
    const CurrentFolder inFolder(folder.Path());
    GameFileSystem view;
    view.OpenArchive({ "a.mpq" });
    BOOST_TEST((view.Root() == folder.Path()));
    BOOST_TEST(view.Archives()[0].entry.relative == "a.mpq");
    BOOST_TEST((view.Read("x") == std::optional(TextBytes("x"))));
}

BOOST_AUTO_TEST_CASE(open_flags_reach_the_view)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("x") } });
    const auto openedWith = [&](const fs::path& target, std::string_view flag) {
        ArchiveSource source{ target };
        source.openFlags = mpq::ParseOpenFlags(std::vector<std::string>{ std::string(flag) });
        return source;
    };
    for (std::string_view flag : { "check-crc", "force-v1", "no-header-search" })
    {
        BOOST_TEST_CONTEXT(flag)
        {
            GameFileSystem view;
            view.OpenArchive(openedWith(path, flag));
            BOOST_TEST((view.Read("x") == std::optional(TextBytes("x"))));
            BOOST_TEST(Joined(view.Files()) == "x");
        }
    }
    GameFileSystem view;
    BOOST_TEST((FailureOf([&] { view.OpenArchive(openedWith(path, "stream-part")); }) == Failure::DecodeFailed));
    BOOST_TEST((FailureOf([&] { view.OpenArchive(openedWith(path, "stream-mpqe")); }) == Failure::DecodeFailed));
    BOOST_TEST((FailureOf([&] { view.OpenArchive(openedWith(path, "stream-block4")); }) == Failure::NotFound));

    constexpr size_t kPrefix = 1024;
    ByteVector sfx = NoiseBytes(kPrefix);
    const ByteVector archive = ReadDisk(path);
    sfx.insert(sfx.end(), archive.begin(), archive.end());
    const fs::path exe = folder / "installer.exe";
    BOOST_REQUIRE(mpq::WriteDiskFile(exe, sfx));
    BOOST_TEST((FailureOf([&] { view.OpenArchive(openedWith(exe, "no-header-search")); }) == Failure::DecodeFailed));
}

BOOST_AUTO_TEST_CASE(reading_works_as_on_a_client)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            const ByteVector lua = CompressibleBytes(9000);
            WriteArchiveFile(path, { { "Interface\\a.lua", lua }, { "empty.bin", {} } }, format);
            GameFileSystem view;
            view.OpenArchive({ path });

            BOOST_TEST(view.Exists("interface/A.LUA"));
            BOOST_TEST(view.FindArchive("Interface\\a.lua") == 0);
            BOOST_TEST(view.FindDeletion("Interface\\a.lua") == -1);
            BOOST_TEST((view.Read("Interface\\a.lua") == std::optional(lua)));
            BOOST_TEST((view.ReadFrom(0, "Interface\\a.lua") == std::optional(lua)));
            BOOST_TEST((view.ReadHead(0, "Interface\\a.lua", 16) == std::optional(ByteVector(lua.begin(), lua.begin() + 16))));
            BOOST_TEST((view.FileSize(0, "Interface\\a.lua") == std::optional<uint32_t>(9000)));
            BOOST_TEST((view.Read("empty.bin") == std::optional(ByteVector{})));
            BOOST_TEST(view.FindAllArchives("Interface\\a.lua").size() == 1u);
            BOOST_TEST(view.FindEntry("INTERFACE/a.lua") == 1);

            BOOST_TEST(!view.Exists("absent"));
            BOOST_TEST(view.FindArchive("absent") == -1);
            BOOST_TEST(!view.Read("absent").has_value());
            BOOST_TEST(!view.ReadFrom(1, "Interface\\a.lua").has_value());
            BOOST_TEST(!view.ReadFrom(-1, "Interface\\a.lua").has_value());
            BOOST_TEST(!view.FileSize(0, "absent").has_value());
            BOOST_TEST(view.FindAllArchives("absent").empty());
            BOOST_TEST(view.FindEntry("absent") == -1);
            BOOST_TEST(view.NotFoundMessage("absent") == "not found: absent");
        }
    }
}

BOOST_AUTO_TEST_CASE(open_from_gives_a_file_to_stream)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector bytes = NoiseBytes(10000);
    WriteArchiveFile(path, { { "x", bytes } });
    GameFileSystem view;
    view.OpenArchive({ path });
    std::optional<mpq::ArchiveFile> file = view.OpenFrom(0, "x");
    BOOST_REQUIRE(file.has_value());
    ByteVector head(100);
    file->ReadInto(head);
    BOOST_TEST((std::equal(head.begin(), head.end(), bytes.begin())));
    BOOST_TEST((file->ReadExact(9900) == ByteVector(bytes.begin() + 100, bytes.end())));
    ByteVector past(1);
    BOOST_TEST((FailureOf([&] { file->ReadInto(past); }) == Failure::DecodeFailed));
    BOOST_TEST(!view.OpenFrom(0, "absent").has_value());
    BOOST_TEST(!view.OpenFrom(1, "x").has_value());
}

BOOST_AUTO_TEST_CASE(markers_answer_like_the_client)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            BuildArchive(path, Room(format), [](MpqArchive& archive) {
                AddBytes(archive, { "live.txt" }, TextBytes("live"));
                archive.AddMarker({ "Textures\\gone.blp" });
            });
            GameFileSystem view;
            view.OpenArchive({ path });
            BOOST_TEST(Joined(view.Files()) == "live.txt");
            BOOST_TEST(Joined(view.DeletedNames()) == "Textures\\gone.blp");
            BOOST_TEST(!view.Exists("Textures\\gone.blp"));
            BOOST_TEST(view.FindArchive("Textures\\gone.blp") == -1);
            BOOST_TEST(view.FindDeletion("Textures\\gone.blp") == 0);
            BOOST_TEST(view.FindDeletion("TEXTURES/GONE.BLP") == 0);
            BOOST_TEST(!view.Read("Textures\\gone.blp").has_value());
            BOOST_TEST(!view.ReadFrom(0, "Textures\\gone.blp").has_value());
            BOOST_TEST(!view.ReadHead(0, "Textures\\gone.blp", 4).has_value());
            BOOST_TEST(!view.FileSize(0, "Textures\\gone.blp").has_value());
            BOOST_TEST(!view.OpenFrom(0, "Textures\\gone.blp").has_value());
            BOOST_TEST(view.FindAllArchives("Textures\\gone.blp").empty());
            BOOST_TEST(view.FindEntry("Textures\\gone.blp") == -1);
            BOOST_TEST(view.NotFoundMessage("Textures\\gone.blp") == "not found: Textures\\gone.blp is deleted by a.mpq, the client does not see it");
        }
    }
}

BOOST_AUTO_TEST_CASE(service_files_read_by_their_exact_name_only)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "x.txt" }, TextBytes("x"));
        archive.Sign();
    });
    GameFileSystem view;
    view.OpenArchive({ path });
    BOOST_TEST(Joined(view.Files()) == "x.txt");
    for (std::string_view name : { "(listfile)", "(LISTFILE)", "(attributes)", "(signature)" })
    {
        BOOST_TEST_CONTEXT(name)
        {
            BOOST_TEST(view.Exists(std::string(name)));
            BOOST_TEST(view.FindArchive(std::string(name)) == 0);
            BOOST_TEST(view.FindEntry(std::string(name)) == -1);
            BOOST_TEST(view.Read(std::string(name)).has_value());
            BOOST_TEST(view.FileSize(0, std::string(name)).has_value());
        }
    }
    const std::vector<uint8_t> listfile = view.Read("(listfile)").value();
    BOOST_TEST(std::string(listfile.begin(), listfile.end()).find("x.txt") != std::string::npos);
    const ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
    BOOST_TEST(summary.files == 1u);
    BOOST_TEST(summary.markers == 0u);
    BOOST_TEST(summary.unnamed == 0u);
}

BOOST_AUTO_TEST_CASE(names_that_only_look_like_service_files_are_ordinary)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "out";
    WriteArchiveFile(path, { { "(a).txt", TextBytes("a") }, { "(user data)", TextBytes("b") }, { "(listfile).bak", TextBytes("c") } });
    GameFileSystem view;
    view.OpenArchive({ path });
    BOOST_TEST(Joined(view.Files()) == "(a).txt|(listfile).bak|(user data)");
    BOOST_TEST((view.Read("(a).txt") == std::optional(TextBytes("a"))));
    BOOST_TEST(mpq::ReadArchiveSummary({ path }).files == 3u);
    const ExtractReport report = ExtractAll(view, out);
    BOOST_TEST(report.written == 3u);
    BOOST_TEST((ReadDisk(out / "(a).txt") == TextBytes("a")));
    BOOST_TEST((ReadDisk(out / "(user data)") == TextBytes("b")));
}

BOOST_AUTO_TEST_CASE(locale_variants_give_one_line_and_the_source_picks_one)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector neutral = TextBytes("neutral bytes");
    const ByteVector russian = TextBytes("русские байты, их больше");
    const ByteVector english = TextBytes("english");
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "x.txt" }, neutral);
        AddBytes(archive, { "x.txt", kRuRu }, russian);
        AddBytes(archive, { "x.txt", kEnUs }, english);
        AddBytes(archive, { "other.txt" }, TextBytes("other"));
    });

    const LCID before = SFileGetLocale();
    {
        GameFileSystem view;
        view.OpenArchive({ path });
        BOOST_TEST(Joined(view.Files()) == "other.txt|x.txt");
        BOOST_TEST(view.Files()[1].size == neutral.size());
        BOOST_TEST((view.Read("x.txt") == std::optional(neutral)));
        BOOST_TEST(SFileGetLocale() == before);
    }
    const struct
    {
        uint32_t locale;
        const ByteVector& bytes;
    } kCases[] = { { kRuRu, russian }, { kEnUs, english }, { kFrFr, neutral }, { 0, neutral } };
    for (const auto& wanted : kCases)
    {
        BOOST_TEST_CONTEXT(mpq::LocaleToken(wanted.locale))
        {
            ArchiveSource source{ path };
            source.locale = wanted.locale;
            GameFileSystem view;
            view.OpenArchive(source);
            BOOST_TEST(view.Locale().empty());
            BOOST_TEST(view.Files().size() == 2u);
            const int entry = view.FindEntry("x.txt");
            BOOST_REQUIRE(entry >= 0);
            BOOST_TEST(view.Files()[entry].size == wanted.bytes.size());
            BOOST_TEST((view.Read("x.txt") == std::optional(wanted.bytes)));
            BOOST_TEST((view.Read("other.txt") == std::optional(TextBytes("other"))));
            BOOST_TEST((view.FileSize(0, "x.txt") == std::optional((uint32_t)wanted.bytes.size())));
            BOOST_TEST(SFileGetLocale() == before);

            const fs::path out = folder / mpq::LocaleToken(wanted.locale);
            BOOST_TEST(ExtractAll(view, out).written == 2u);
            BOOST_TEST((ReadDisk(out / "x.txt") == wanted.bytes));
            BOOST_TEST(SFileGetLocale() == before);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_name_without_a_variant_for_the_source_stays_out_of_the_files)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "out";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "only russian.txt", kRuRu }, TextBytes("ru"));
        AddBytes(archive, { "plain.txt" }, TextBytes("plain"));
    });
    {
        GameFileSystem view;
        view.OpenArchive({ path });
        BOOST_TEST(Joined(view.Files()) == "plain.txt");
        BOOST_TEST(Joined(view.OtherLocaleNames()) == "only russian.txt");
        BOOST_TEST(!view.Exists("only russian.txt"));
        BOOST_TEST(!view.Read("only russian.txt").has_value());
        const ExtractReport report = ExtractAll(view, out);
        BOOST_TEST(report.written == 1u);
        BOOST_TEST(report.skipped.otherLocales == 1u);
        BOOST_TEST(report.failures.empty());
    }
    const MpqArchive archive = MpqArchive::OpenForList({ path });
    BOOST_TEST(Joined(mpq::ListEntries(archive, "only")) == "only russian.txt:ruRU");

    ArchiveSource source{ path };
    source.locale = kRuRu;
    GameFileSystem view;
    view.OpenArchive(source);
    BOOST_TEST(Joined(view.Files()) == "only russian.txt|plain.txt");
    BOOST_TEST(view.OtherLocaleNames().empty());
    BOOST_TEST((view.Read("only russian.txt") == std::optional(TextBytes("ru"))));
}

BOOST_AUTO_TEST_CASE(every_variant_left_out_is_counted)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "x.txt" }, TextBytes("neutral"));
        AddBytes(archive, { "x.txt", kRuRu }, TextBytes("ru"));
        AddBytes(archive, { "x.txt", kEnUs }, TextBytes("en"));
        AddBytes(archive, { "y.txt" }, TextBytes("plain"));
        AddBytes(archive, { "only.txt", kRuRu }, TextBytes("only"));
    });
    const auto skippedFrom = [&](uint32_t locale, const mpq::NamePredicate& wanted) {
        ArchiveSource source{ path };
        source.locale = locale;
        GameFileSystem view;
        view.OpenArchive(source);
        return mpq::SelectFiles(view, wanted).skipped.otherLocales;
    };
    const auto all = [](std::string_view) { return true; };
    BOOST_TEST(skippedFrom(0, all) == 3u);
    BOOST_TEST(skippedFrom(kRuRu, all) == 2u);
    BOOST_TEST(skippedFrom(kEnUs, all) == 3u);
    BOOST_TEST(skippedFrom(0, [](std::string_view name) { return name == "y.txt"; }) == 0u);
    BOOST_TEST(skippedFrom(0, [](std::string_view name) { return name == "x.txt"; }) == 2u);

    ArchiveSource russian{ path };
    russian.locale = kRuRu;
    GameFileSystem view;
    view.OpenArchive(russian);
    const fs::path out = folder / "out";
    const ExtractReport report = ExtractAll(view, out);
    BOOST_TEST(report.written == 3u);
    BOOST_TEST(report.skipped.otherLocales == 2u);
    BOOST_TEST((ReadDisk(out / "x.txt") == TextBytes("ru")));
}

BOOST_AUTO_TEST_CASE(a_marker_in_the_chosen_variant_hides_the_name)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "x.txt" }, TextBytes("neutral"));
        archive.AddMarker({ "x.txt", kRuRu });
    });
    {
        GameFileSystem view;
        view.OpenArchive({ path });
        BOOST_TEST(Joined(view.Files()) == "x.txt");
        BOOST_TEST(view.DeletedNames().empty());
    }
    ArchiveSource source{ path };
    source.locale = kRuRu;
    GameFileSystem view;
    view.OpenArchive(source);
    BOOST_TEST(view.Files().empty());
    BOOST_TEST(Joined(view.DeletedNames()) == "x.txt");
    BOOST_TEST(view.FindDeletion("x.txt") == 0);
}

BOOST_AUTO_TEST_CASE(a_names_file_names_entries_and_leaves_the_archive_alone)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            const fs::path names = folder / "имена.txt";
            const fs::path moreNames = folder / "ещё.txt";
            BuildArchive(path, RoomWithoutListfile(format), [](MpqArchive& archive) {
                AddBytes(archive, { "dir\\one.bin" }, TextBytes("one"));
                AddBytes(archive, { "two.bin" }, TextBytes("two"));
                AddBytes(archive, { "три.bin" }, TextBytes("three"));
            });
            BOOST_REQUIRE(mpq::WriteDiskFile(names, TextBytes("dir\\one.bin\r\nnot there.bin\r\n")));
            BOOST_REQUIRE(mpq::WriteDiskFile(moreNames, TextBytes("три.bin\n")));
            const ByteVector disk = ReadDisk(path);

            ArchiveSource source{ path };
            source.namesFiles = { names };
            {
                GameFileSystem view;
                view.OpenArchive(source);
                BOOST_TEST(Joined(view.Files()) == "dir\\one.bin");
                BOOST_TEST(view.UnnamedRecords().size() == 2u);
                BOOST_TEST((view.Read("dir\\one.bin") == std::optional(TextBytes("one"))));
                const ArchiveSummary summary = mpq::ReadArchiveSummary(source);
                BOOST_TEST(summary.files == 1u);
                BOOST_TEST(summary.unnamed == 2u);
            }
            source.namesFiles.push_back(moreNames);
            {
                GameFileSystem view;
                view.OpenArchive(source);
                BOOST_TEST(Joined(view.Files()) == "dir\\one.bin|три.bin");
                BOOST_TEST(view.UnnamedRecords().size() == 1u);
            }
            BOOST_TEST((ReadDisk(path) == disk));

            source.namesFiles = { folder / "нет файла.txt" };
            GameFileSystem view;
            BOOST_TEST((FailureOf([&] { view.OpenArchive(source); }) == Failure::NotFound));
            BOOST_TEST(!view.IsOpen());
        }
    }
}

BOOST_AUTO_TEST_CASE(entries_without_names_stay_out_of_the_files_and_read_by_alias)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            const ByteVector one = NoiseBytes(100);
            const ByteVector two = NoiseBytes(200, 7);
            BuildArchive(path, RoomWithoutListfile(format), [&](MpqArchive& archive) {
                AddBytes(archive, { "one.bin" }, one);
                AddBytes(archive, { "two.bin" }, two);
            });
            GameFileSystem view;
            view.OpenArchive({ path });
            BOOST_TEST(view.Files().empty());
            BOOST_REQUIRE(view.UnnamedRecords().size() == 2u);
            std::vector<ByteVector> read;
            for (const ArchiveRecord& record : view.UnnamedRecords())
            {
                BOOST_TEST_CONTEXT(record.name)
                {
                    BOOST_TEST(!record.hasName);
                    BOOST_TEST(mpq::IsAliasName(record.name));
                    BOOST_TEST(view.Exists(record.name));
                    BOOST_TEST(view.FindArchive(record.name) == 0);
                    BOOST_TEST(view.FindDeletion(record.name) == -1);
                    BOOST_TEST(view.FindEntry(record.name) == -1);
                    BOOST_TEST((view.FileSize(0, record.name) == std::optional(record.size)));
                    read.push_back(view.Read(record.name).value());
                }
            }
            BOOST_TEST((read[0] == one || read[1] == one));
            BOOST_TEST((read[0] == two || read[1] == two));
            BOOST_TEST(view.Exists("File00000000.xxx"));
            const ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
            BOOST_TEST(summary.files == 0u);
            BOOST_TEST(summary.unnamed == 2u);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_partial_listfile_leaves_the_rest_without_names)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path names = folder / "names.txt";
    BuildArchive(path, RoomWithoutListfile(), [](MpqArchive& archive) {
        AddBytes(archive, { "kept.bin" }, TextBytes("kept"));
        AddBytes(archive, { "lost.bin" }, TextBytes("lost"));
    });
    BOOST_REQUIRE(mpq::WriteDiskFile(names, TextBytes("kept.bin\n")));
    {
        MpqArchive archive = MpqArchive::OpenForNames(path);
        archive.MergeNames(names);
        archive.Finish();
    }
    GameFileSystem view;
    view.OpenArchive({ path });
    BOOST_TEST(Joined(view.Files()) == "kept.bin");
    BOOST_REQUIRE(view.UnnamedRecords().size() == 1u);
    BOOST_TEST((view.Read(view.UnnamedRecords()[0].name) == std::optional(TextBytes("lost"))));
    const MpqArchive archive = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> named = mpq::ListEntries(archive, "");
    const std::vector<ArchiveRecord> all = mpq::ListEntriesWithUnnamed(archive, "");
    BOOST_TEST(Joined(named).find("kept.bin") != std::string::npos);
    BOOST_TEST(Joined(named).find("File0") == std::string::npos);
    BOOST_TEST(all.size() == named.size() + 1);
}

BOOST_AUTO_TEST_CASE(a_patch_chain_reads_the_patched_file)
{
    const ByteVector before = CompressibleBytes(9000);
    ByteVector after = before;
    after[5000] ^= 0x55;
    after.resize(9500, 0x33);
    for (int format : { 2, 4 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path base = folder / "база.mpq";
            const fs::path patches = folder / "патч.mpq";
            const fs::path out = folder / "out";
            WriteArchiveFile(base, { { "dir\\a.bin", before }, { "dir\\kept.txt", TextBytes("kept") }, { "dir\\gone.txt", TextBytes("gone") } }, format);
            BuildArchive(patches, Room(format), [&](MpqArchive& archive) {
                archive.AddPatchFile({ "dir\\a.bin" }, mpq::MemoryContent(BsdiffPatch(before, after)), mpq::ParseMethod("zlib"), 0);
                archive.AddMarker({ "dir\\gone.txt" });
                AddBytes(archive, { "dir\\new.txt" }, TextBytes("new"));
            });
            ArchiveSource source{ base };
            source.patches = { patches };
            GameFileSystem view;
            view.OpenArchive(source);
            BOOST_TEST(Joined(view.Files()) == "dir\\a.bin|dir\\kept.txt|dir\\new.txt");
            BOOST_TEST(Joined(view.DeletedNames()) == "dir\\gone.txt");
            BOOST_TEST((view.Read("dir\\a.bin") == std::optional(after)));
            BOOST_TEST((view.FileSize(0, "dir\\a.bin") == std::optional((uint32_t)after.size())));
            BOOST_TEST((view.Read("dir\\kept.txt") == std::optional(TextBytes("kept"))));
            BOOST_TEST((view.Read("dir\\new.txt") == std::optional(TextBytes("new"))));
            BOOST_TEST(!view.Exists("dir\\gone.txt"));
            BOOST_TEST(!view.Read("dir\\gone.txt").has_value());

            const ExtractReport report = ExtractAll(view, out);
            BOOST_TEST(report.written == 3u);
            BOOST_TEST(report.skipped.markers == 1u);
            BOOST_TEST((ReadDisk(out / "dir" / "a.bin") == after));
            BOOST_TEST(!fs::exists(out / "dir" / "gone.txt"));

            source.patches = { folder / "нет патча.mpq" };
            GameFileSystem missing;
            BOOST_TEST((FailureOf([&] { missing.OpenArchive(source); }) == Failure::NotFound));
        }
    }
}

BOOST_AUTO_TEST_CASE(any_extension_and_a_prefix_are_an_archive)
{
    TempFolder folder;
    const fs::path built = folder / "built.mpq";
    WriteArchiveFile(built, { { "x.txt", TextBytes("x") } });
    constexpr size_t kPrefix = 1024;
    ByteVector sfx = NoiseBytes(kPrefix);
    const ByteVector archive = ReadDisk(built);
    sfx.insert(sfx.end(), archive.begin(), archive.end());
    const fs::path exe = folder / "installer.exe";
    BOOST_REQUIRE(mpq::WriteDiskFile(exe, sfx));
    const fs::path map = folder / "map.w3x";
    BOOST_REQUIRE(mpq::WriteDiskFile(map, archive));

    for (const fs::path& path : { exe, map })
    {
        GameFileSystem view;
        view.OpenArchive({ path });
        BOOST_TEST(Joined(view.Files()) == "x.txt");
        BOOST_TEST((view.Read("x.txt") == std::optional(TextBytes("x"))));
        BOOST_TEST(view.Archives()[0].entry.relative == mpq::PathToUtf8(path.filename()));
    }
    BOOST_TEST(mpq::ReadArchiveSummary({ exe }).facts.headerOffset == kPrefix);
    BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ exe }, NoProgress)) == "");
}

BOOST_AUTO_TEST_CASE(a_failed_open_gives_the_right_failure_and_a_closed_view)
{
    TempFolder folder;
    const fs::path good = folder / "good.mpq";
    const fs::path text = folder / "text.mpq";
    const fs::path absent = folder / "absent.mpq";
    const fs::path deep = folder / "нет папки" / "a.mpq";
    WriteArchiveFile(good, { { "x", TextBytes("x") } });
    BOOST_REQUIRE(mpq::WriteDiskFile(text, NoiseBytes(5000)));

    const struct
    {
        fs::path path;
        Failure failure;
    } kCases[] = {
        { text, Failure::DecodeFailed },
        { absent, Failure::NotFound },
        { deep, Failure::NotFound },
        { folder.Path(), Failure::BadUsage },
    };
    for (const auto& wrong : kCases)
    {
        BOOST_TEST_CONTEXT(mpq::PathToUtf8(wrong.path))
        {
            GameFileSystem view;
            view.OpenArchive({ good });
            BOOST_TEST((FailureOf([&] { view.OpenArchive({ wrong.path }); }) == wrong.failure));
            BOOST_TEST(!view.IsOpen());
            BOOST_TEST(view.Archives().empty());
            BOOST_TEST(view.Files().empty());
            BOOST_TEST(view.Root().empty());
            BOOST_TEST((FailureOf([&] { mpq::ReadArchiveSummary({ wrong.path }); }) == wrong.failure));
            BOOST_TEST((FailureOf([&] { mpq::VerifyArchive({ wrong.path }, NoProgress); }) == wrong.failure));
            BOOST_TEST((FailureOf([&] { MpqArchive::OpenForList({ wrong.path }); }) == wrong.failure));
            BOOST_TEST((FailureOf([&] { MpqArchive::OpenForRead({ wrong.path }); }) == wrong.failure));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_view_can_be_closed_and_reopened_on_something_else)
{
    TempFolder folder;
    const fs::path first = folder / "first.mpq";
    const fs::path second = folder / "second.mpq";
    BuildArchive(first, RoomWithoutListfile(), [](MpqArchive& archive) { AddBytes(archive, { "unnamed" }, TextBytes("u")); });
    BuildArchive(second, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "named" }, TextBytes("n"));
        archive.AddMarker({ "marker" });
    });
    GameFileSystem view;
    view.OpenArchive({ first });
    BOOST_TEST(view.UnnamedRecords().size() == 1u);
    view.OpenArchive({ second });
    BOOST_TEST(view.UnnamedRecords().empty());
    BOOST_TEST(Joined(view.Files()) == "named");
    BOOST_TEST(Joined(view.DeletedNames()) == "marker");
    BOOST_TEST(view.Archives()[0].entry.relative == "second.mpq");
    view.Close();
    BOOST_TEST(!view.IsOpen());
    BOOST_TEST(view.Files().empty());
    BOOST_TEST(view.DeletedNames().empty());
    BOOST_TEST(view.Root().empty());

    BOOST_REQUIRE(view.Open(TestClient::Get().Root()));
    BOOST_TEST(view.Archives().size() > 1u);
    BOOST_TEST(!view.Locale().empty());
    BOOST_TEST(view.UnnamedRecords().empty());
    BOOST_TEST(view.Exists(std::string(kLuaFile)));
    view.OpenArchive({ second });
    BOOST_TEST(view.Archives().size() == 1u);
    BOOST_TEST(view.Locale().empty());
    BOOST_TEST(Joined(view.Files()) == "named");
}

BOOST_AUTO_TEST_CASE(a_client_view_lists_what_its_markers_hide)
{
    GameFileSystem view;
    BOOST_REQUIRE(view.Open(TestClient::Get().Root()));
    const std::vector<std::string>& deleted = view.DeletedNames();
    const auto hides = [&](std::string_view name) { return std::find(deleted.begin(), deleted.end(), name) != deleted.end(); };
    BOOST_TEST(hides(kDeletedFile));
    BOOST_TEST(hides(kDeletedOnlyMarker));
    BOOST_TEST(!hides(kRestoredFile));
    BOOST_TEST(view.UnnamedRecords().empty());
    BOOST_TEST(view.OtherLocaleNames().empty());
    BOOST_TEST(view.Exists(std::string(kRestoredFile)));
    BOOST_TEST((std::is_sorted(view.Files().begin(), view.Files().end(), [](const FileEntry& a, const FileEntry& b) { return mpq::NameLess(a.name, b.name); })));
}

BOOST_AUTO_TEST_CASE(sql_and_tables_work_on_one_archive)
{
    TempFolder folder;
    const fs::path path = folder / "таблицы.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "DBFilesClient\\SpellIcon.dbc" }, DbcBuilder("SpellIcon").Row().Set("id", 185).SetText("textureFilename", "Interface\\Icons\\Иконка").Bytes());
        AddBytes(archive, { "DBFilesClient\\Spell.dbc" }, DbcBuilder("Spell").Row().Set("id", 133).SetText("name", "Fireball").SetText("description", "Plain text").Bytes());
        archive.AddMarker({ "DBFilesClient\\CharVariations.dbc" });
    });
    GameFileSystem view;
    view.OpenArchive({ path });
    mpq::DbcDatabase db(view, fs::path(), mpq::SpellText::Branch::Both);

    mpq::SqlResult rows;
    std::string error;
    BOOST_TEST_REQUIRE(db.Query("SELECT textureFilename FROM SpellIcon WHERE id = 185", rows, error), error);
    BOOST_REQUIRE(rows.rows.size() == 1u);
    BOOST_TEST(rows.rows[0][0] == "Interface\\Icons\\Иконка");

    rows = {};
    BOOST_TEST_REQUIRE(db.Query("SELECT source FROM dbc_tables WHERE name = 'SpellIcon'", rows, error), error);
    BOOST_REQUIRE(rows.rows.size() == 1u);
    BOOST_TEST(rows.rows[0][0] == "таблицы.mpq");

    rows = {};
    BOOST_TEST_REQUIRE(db.Query("SELECT spell_desc(133)", rows, error), error);
    BOOST_TEST(rows.rows[0][0] == "Plain text");

    const std::vector<std::string> tables = db.AvailableTables();
    BOOST_TEST((std::find(tables.begin(), tables.end(), "SpellIcon") != tables.end()));
    BOOST_TEST((std::find(tables.begin(), tables.end(), "CharVariations") == tables.end()));
    BOOST_TEST((std::find(tables.begin(), tables.end(), mpq::kItemCacheTable) == tables.end()));

    std::string missing;
    BOOST_TEST(db.Set().Get("SpellIcon") != nullptr);
    BOOST_TEST(db.Set().Get("CharVariations", &missing) == nullptr);
    BOOST_TEST(missing.find("is deleted by таблицы.mpq") != std::string::npos);

    rows = {};
    BOOST_TEST(!db.Query("SELECT * FROM CharVariations", rows, error));
    rows = {};
    BOOST_TEST(!db.Query("SELECT * FROM ItemCache", rows, error));
    BOOST_TEST((db.WdbFolder() == folder.Path() / "Cache" / "WDB"));
    BOOST_TEST(!fs::exists(db.WdbFolder()));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_entries)

BOOST_AUTO_TEST_CASE(names_order_as_bytes_without_ascii_case)
{
    BOOST_TEST(mpq::NameLess("a", "B"));
    BOOST_TEST(mpq::NameLess("A", "b"));
    BOOST_TEST(!mpq::NameLess("b", "A"));
    BOOST_TEST(!mpq::NameLess("a", "A"));
    BOOST_TEST(!mpq::NameLess("A", "a"));
    BOOST_TEST(mpq::NameLess("A", "A\\x"));
    BOOST_TEST(mpq::NameLess("A", "a\\x"));
    BOOST_TEST(!mpq::NameLess("a/b", "A\\B"));
    BOOST_TEST(!mpq::NameLess("A\\B", "a/b"));
    BOOST_TEST(mpq::NameLess("z", "я"));
    BOOST_TEST(mpq::NameLess("Я", "я"));
    BOOST_TEST(!mpq::NameLess("", ""));
    BOOST_TEST(mpq::NameLess("", "a"));
}

BOOST_AUTO_TEST_CASE(entries_come_by_name_then_locale_with_service_files_and_markers)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "x.txt", kRuRu }, TextBytes("ru"));
        AddBytes(archive, { "b.txt" }, TextBytes("b"));
        AddBytes(archive, { "x.txt" }, TextBytes("neutral"));
        AddBytes(archive, { "C\\d.txt" }, TextBytes("d"));
        AddBytes(archive, { "x.txt", kEnUs }, TextBytes("en"));
        AddBytes(archive, { "A.txt" }, TextBytes("a"));
        archive.AddMarker({ "gone.blp" });
        AddBytes(archive, { "(a).txt" }, TextBytes("("));
        AddBytes(archive, { "я.txt" }, TextBytes("я"));
        archive.Sign();
    });
    const MpqArchive archive = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> entries = mpq::ListEntries(archive, "");
    BOOST_TEST(Joined(entries) ==
               "(a).txt:neutral|(attributes):neutral|(listfile):neutral|(signature):neutral|A.txt:neutral|b.txt:neutral|C\\d.txt:neutral|gone.blp:neutral|"
               "x.txt:neutral|x.txt:enUS|x.txt:ruRU|я.txt:neutral");
    BOOST_TEST((mpq::ListEntriesWithUnnamed(archive, "").size() == entries.size()));
    const auto gone = std::find_if(entries.begin(), entries.end(), [](const ArchiveRecord& r) { return r.name == "gone.blp"; });
    BOOST_REQUIRE(gone != entries.end());
    BOOST_TEST(gone->marker);
    BOOST_TEST(gone->hasName);
}

BOOST_AUTO_TEST_CASE(the_filter_is_the_read_filter)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    WriteArchiveFile(path, { { "Interface\\a.lua", TextBytes("a") }, { "Interface\\b.xml", TextBytes("b") }, { "Папка\\ф.lua", TextBytes("ф") }, { "z.blp", TextBytes("z") } });
    const MpqArchive archive = MpqArchive::OpenForList({ path });
    const auto names = [&](std::string_view filter) { return Joined(mpq::ListEntries(archive, filter)); };
    BOOST_TEST(names("*.lua") == "Interface\\a.lua:neutral|Папка\\ф.lua:neutral");
    BOOST_TEST(names("interface") == "Interface\\a.lua:neutral|Interface\\b.xml:neutral");
    BOOST_TEST(names("interface/a") == "Interface\\a.lua:neutral");
    BOOST_TEST(names("Папка") == "Папка\\ф.lua:neutral");
    BOOST_TEST(names("папка") == "");
    BOOST_TEST(names("?.lua") == "Interface\\a.lua:neutral|Папка\\ф.lua:neutral");
    BOOST_TEST(names("listfile") == "(listfile):neutral");
    BOOST_TEST(names("no such name") == "");
    BOOST_TEST(mpq::ListEntriesWithUnnamed(archive, "no such name").empty());
}

BOOST_AUTO_TEST_CASE(entries_with_unnamed_add_aliases_only_in_the_variant)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    BuildArchive(path, RoomWithoutListfile(), [](MpqArchive& archive) {
        AddBytes(archive, { "one.bin" }, TextBytes("one"));
        archive.AddMarker({ "gone.bin" });
    });
    const MpqArchive archive = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> named = mpq::ListEntries(archive, "");
    BOOST_TEST(Joined(named) == "(attributes):neutral");
    const std::vector<ArchiveRecord> all = mpq::ListEntriesWithUnnamed(archive, "");
    BOOST_REQUIRE(all.size() == 3u);
    BOOST_TEST(all[0].name == "(attributes)");
    BOOST_TEST(!all[1].hasName);
    BOOST_TEST(!all[2].hasName);
    BOOST_TEST((std::is_sorted(all.begin(), all.end(), [](const ArchiveRecord& a, const ArchiveRecord& b) { return mpq::NameLess(a.name, b.name); })));
    int markers = 0;
    for (const ArchiveRecord& record : all)
    {
        if (record.marker)
        {
            ++markers;
            BOOST_TEST(mpq::EntryMethodToken(archive, record) == "-");
        }
        else
            BOOST_TEST((mpq::EntryMethodToken(archive, record) == "zlib" || mpq::EntryMethodToken(archive, record) == "uncompressed"));
    }
    BOOST_TEST(markers == 1);
    BOOST_TEST(mpq::ListEntriesWithUnnamed(archive, "*.none").empty());
    BOOST_TEST(mpq::ListEntriesWithUnnamed(archive, "File0").size() == 2u);
}

BOOST_AUTO_TEST_CASE(the_method_token_reads_the_entry)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector packable = CompressibleBytes(20000);
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "stored" }, packable, "stored");
        AddBytes(archive, { "zlib" }, packable, "zlib");
        AddBytes(archive, { "lzma" }, packable, "lzma");
        AddBytes(archive, { "single" }, packable, "lzma-single");
        AddBytes(archive, { "secret" }, packable, "zlib-encrypted");
        AddBytes(archive, { "sparse" }, packable, "0x22");
        AddBytes(archive, { "broken" }, packable, "zlib");
        AddBytes(archive, { "broken one" }, packable, "zlib-single");
        AddBytes(archive, { "variant" }, packable, "stored");
        AddBytes(archive, { "variant", kRuRu }, packable, "bzip2");
        archive.AddMarker({ "gone" });
    });
    DamageSector(path, "broken", 0);
    FlipDiskByte(path, StoredRangeOf(path, "broken one").offset + 1);
    const MpqArchive archive = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> entries = mpq::ListEntries(archive, "");
    const auto tokenOf = [&](std::string_view name, uint32_t locale = 0) {
        const auto found = std::find_if(entries.begin(), entries.end(), [&](const ArchiveRecord& r) { return r.name == name && r.locale == locale; });
        BOOST_REQUIRE(found != entries.end());
        return mpq::EntryMethodToken(archive, *found);
    };
    BOOST_TEST(tokenOf("stored") == "stored");
    BOOST_TEST(tokenOf("zlib") == "zlib");
    BOOST_TEST(tokenOf("lzma") == "lzma");
    BOOST_TEST(tokenOf("single") == "lzma-single");
    BOOST_TEST(tokenOf("secret") == "zlib-encrypted");
    BOOST_TEST(tokenOf("sparse") == "sparse+zlib");
    BOOST_TEST(tokenOf("gone") == "-");
    BOOST_TEST(tokenOf("broken") == "?");
    BOOST_TEST(tokenOf("broken one") == "?");
    BOOST_TEST(tokenOf("variant") == "stored");
    BOOST_TEST(tokenOf("variant", kRuRu) == "bzip2");
}

BOOST_AUTO_TEST_CASE(a_patch_file_is_flagged_and_keeps_its_method)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector before = CompressibleBytes(5000);
    ByteVector after = before;
    after.resize(30000, 0x33);
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        archive.AddPatchFile({ "patched.bin" }, mpq::MemoryContent(BsdiffPatch(before, after)), mpq::ParseMethod("bzip2"), 0);
        AddBytes(archive, { "plain.bin" }, before);
    });
    const MpqArchive archive = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> entries = mpq::ListEntries(archive, ".bin");
    BOOST_REQUIRE(entries.size() == 2u);
    BOOST_TEST(entries[0].name == "patched.bin");
    BOOST_TEST(entries[0].patch);
    BOOST_TEST(!entries[0].marker);
    BOOST_TEST(mpq::EntryMethodToken(archive, entries[0]) == "bzip2");
    BOOST_TEST(!entries[1].patch);
}

BOOST_AUTO_TEST_CASE(a_name_not_in_utf8_is_listed_and_read_as_its_bytes)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const std::string foreign = "\xCF\xE0\xEF\xEA\xE0\\\xF4\xE0\xE9\xEB.txt";
    WriteArchiveFile(path, { { foreign, TextBytes("cp1251") }, { "plain.txt", TextBytes("plain") } });
    const MpqArchive archive = MpqArchive::OpenForList({ path });
    const std::vector<ArchiveRecord> entries = mpq::ListEntries(archive, ".txt");
    BOOST_REQUIRE(entries.size() == 2u);
    BOOST_TEST(entries[0].name == "plain.txt");
    BOOST_TEST(entries[1].name == foreign);
    BOOST_TEST(mpq::EntryMethodToken(archive, entries[1]) == "uncompressed");
    GameFileSystem view;
    view.OpenArchive({ path });
    BOOST_TEST(view.Files().size() == 2u);
    BOOST_TEST((view.Read(foreign) == std::optional(TextBytes("cp1251"))));
}

BOOST_AUTO_TEST_CASE(the_summary_counts_files_markers_and_unnamed)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "x" }, TextBytes("x"));
        AddBytes(archive, { "x", kRuRu }, TextBytes("y"));
        archive.AddMarker({ "gone" });
    });
    const ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
    BOOST_TEST(summary.files == 2u);
    BOOST_TEST(summary.markers == 1u);
    BOOST_TEST(summary.unnamed == 0u);
    BOOST_TEST(summary.fileSize == fs::file_size(path));
    BOOST_TEST(summary.facts.format == 2);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_verify)

BOOST_AUTO_TEST_CASE(a_whole_archive_passes_on_every_format)
{
    for (int format : kFormats)
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            BuildArchive(path, Room(format), [](MpqArchive& archive) {
                AddBytes(archive, { "stored" }, NoiseBytes(5000), "stored");
                AddBytes(archive, { "zlib" }, CompressibleBytes(9000));
                AddBytes(archive, { "single" }, CompressibleBytes(9000), "zlib-single");
                AddBytes(archive, { "secret" }, CompressibleBytes(9000), "zlib-encrypted");
                AddBytes(archive, { "empty" }, {});
                archive.AddMarker({ "gone" });
            });
            const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
            BOOST_TEST(ErrorsOf(report) == "");
            BOOST_TEST(report.checked == 5u);
            BOOST_TEST(report.unchecked == 2u);
            BOOST_TEST(report.unnamed == 0u);
            BOOST_TEST((report.signature == SignatureState::None));
        }
    }
}

BOOST_AUTO_TEST_CASE(empty_files_and_attributes_are_only_read)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "empty one" }, {});
        AddBytes(archive, { "empty two" }, {}, "stored");
        AddBytes(archive, { "full" }, TextBytes("full"));
    });
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST(ErrorsOf(report) == "");
    BOOST_TEST(report.checked == 2u);
    BOOST_TEST(report.unchecked == 3u);
}

BOOST_AUTO_TEST_CASE(damage_is_found_by_each_sum)
{
    const ByteVector noise = NoiseBytes(30000);
    const struct
    {
        std::string_view columns;
        std::string_view reason;
    } kCases[] = {
        { "crc32", "CRC32 mismatch" },
        { "md5", "MD5 mismatch" },
        { "crc32,md5", "CRC32 mismatch, MD5 mismatch" },
    };
    for (const auto& sums : kCases)
    {
        BOOST_TEST_CONTEXT(sums.columns)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            ArchiveLayout layout = Room();
            layout.attributeColumns = mpq::ParseAttributeColumns(sums.columns);
            BuildArchive(path, layout, [&](MpqArchive& archive) {
                AddBytes(archive, { "bad" }, noise, "stored");
                AddBytes(archive, { "good" }, TextBytes("good"));
            });
            BOOST_TEST(ErrorsOf(mpq::VerifyArchive({ path }, NoProgress)) == "");
            FlipDiskByte(path, DiskOffsetOf(path, std::span(noise).subspan(9000, 64)));
            const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
            BOOST_REQUIRE(report.errors.size() == 1u);
            BOOST_TEST(report.errors[0].name == "bad");
            BOOST_TEST(report.errors[0].locale == 0u);
            BOOST_TEST(report.errors[0].reason == sums.reason);
            BOOST_TEST(report.checked == 3u);
        }
    }
}

BOOST_AUTO_TEST_CASE(damage_is_found_by_the_sector_sums)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    ArchiveLayout layout = Room();
    layout.attributeColumns = 0;
    BuildArchive(path, layout, [](MpqArchive& archive) {
        AddBytes(archive, { "bad" }, CompressibleBytes(30000));
        AddBytes(archive, { "good" }, CompressibleBytes(30000));
    });
    {
        const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
        BOOST_TEST(ErrorsOf(report) == "");
    }
    DamageSector(path, "bad", 2);
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_REQUIRE(report.errors.size() == 1u);
    BOOST_TEST(report.errors[0].name == "bad");
    BOOST_TEST(report.errors[0].reason.find("sector checksum mismatch") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(a_sum_block_larger_than_a_sector_leaves_crc32_and_md5)
{
    constexpr size_t kSize = 5u << 20;
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector noise = NoiseBytes(kSize);
    BuildArchive(path, Room(), [&](MpqArchive& archive) { AddBytes(archive, { "big" }, noise); });
    {
        const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
        const mpq::FileVerification verdict = verifier.VerifyFile({ "big" });
        BOOST_TEST(!verdict.Failed());
        BOOST_TEST(!verdict.hasSectorCrc);
        BOOST_TEST(verdict.hasCrc);
        BOOST_TEST(verdict.hasMd5);
    }
    {
        const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
        BOOST_TEST(ErrorsOf(report) == "");
        BOOST_TEST(report.checked == 2u);
    }
    FlipDiskByte(path, DiskOffsetOf(path, std::span(noise).subspan(kSize / 2, 64)));
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_REQUIRE(report.errors.size() == 1u);
    BOOST_TEST(report.errors[0].name == "big");
    BOOST_TEST(report.errors[0].reason == "CRC32 mismatch, MD5 mismatch");
}

BOOST_AUTO_TEST_CASE(every_locale_variant_is_verified)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector neutral = NoiseBytes(5000, 1);
    const ByteVector russian = NoiseBytes(5000, 2);
    const ByteVector english = NoiseBytes(5000, 3);
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "x" }, neutral, "stored");
        AddBytes(archive, { "x", kRuRu }, russian, "stored");
        AddBytes(archive, { "x", kEnUs }, english, "stored");
    });
    {
        const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
        BOOST_TEST(ErrorsOf(report) == "");
        BOOST_TEST(report.checked == 4u);
    }
    FlipDiskByte(path, DiskOffsetOf(path, std::span(russian).subspan(1000, 64)));
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_REQUIRE(report.errors.size() == 1u);
    BOOST_TEST(report.errors[0].name == "x");
    BOOST_TEST(report.errors[0].locale == kRuRu);
}

BOOST_AUTO_TEST_CASE(service_files_are_verified_too)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector listed = NoiseBytes(30);
    {
        ArchiveLayout layout = Room();
        BuildArchive(path, layout, [&](MpqArchive& archive) { AddBytes(archive, { "x" }, listed, "stored"); });
    }
    const StoredRange range = StoredRangeOf(path, "(attributes)");
    const uint32_t firstSector = GetU32(ReadDisk(path), range.offset);
    FlipDiskByte(path, range.offset + firstSector + 2);
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    const VerifyFailure* failure = FindError(report, "(attributes)");
    BOOST_REQUIRE(failure != nullptr);
    BOOST_TEST(!failure->reason.empty());
}

BOOST_AUTO_TEST_CASE(a_damaged_listfile_does_not_pass)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("x") }, { "y", TextBytes("y") } });
    const StoredRange range = StoredRangeOf(path, "(listfile)");
    const uint32_t firstSector = GetU32(ReadDisk(path), range.offset);
    FlipDiskByte(path, range.offset + firstSector + 2);
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST(FindError(report, "(listfile)") != nullptr);
    BOOST_TEST(report.unnamed == 1u);
}

BOOST_AUTO_TEST_CASE(markers_are_skipped_and_entries_without_names_counted)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path names = folder / "names.txt";
    BuildArchive(path, RoomWithoutListfile(), [](MpqArchive& archive) {
        AddBytes(archive, { "named" }, TextBytes("named"));
        AddBytes(archive, { "lost" }, TextBytes("lost"));
        archive.AddMarker({ "gone" });
    });
    {
        const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
        BOOST_TEST(ErrorsOf(report) == "");
        BOOST_TEST(report.checked == 2u);
        BOOST_TEST(report.unchecked == 1u);
        BOOST_TEST(report.unnamed == 3u);
        BOOST_TEST(Has(report.note, "no (listfile)"));
    }
    BOOST_REQUIRE(mpq::WriteDiskFile(names, TextBytes("named\ngone\n")));
    ArchiveSource source{ path };
    source.namesFiles = { names };
    const VerifyReport report = mpq::VerifyArchive(source, NoProgress);
    BOOST_TEST(ErrorsOf(report) == "");
    BOOST_TEST(report.checked == 2u);
    BOOST_TEST(report.unchecked == 1u);
    BOOST_TEST(report.unnamed == 1u);
}

BOOST_AUTO_TEST_CASE(the_signature_is_checked)
{
    for (int format : { 1, 2 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "a.mpq";
            const ByteVector noise = NoiseBytes(5000);
            BuildArchive(path, Room(format), [&](MpqArchive& archive) {
                AddBytes(archive, { "x" }, noise, "stored");
                archive.Sign();
            });
            {
                const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
                BOOST_TEST((report.signature == SignatureState::WeakValid));
                BOOST_TEST(ErrorsOf(report) == "");
                BOOST_TEST(report.checked == 2u);
                BOOST_TEST(report.unchecked == 2u);
            }
            FlipDiskByte(path, DiskOffsetOf(path, std::span(noise).subspan(1000, 64)));
            const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
            BOOST_TEST((report.signature == SignatureState::WeakInvalid));
            BOOST_TEST(FindError(report, "(signature)") != nullptr);
            BOOST_TEST(FindError(report, "x") != nullptr);
        }
    }
}

BOOST_AUTO_TEST_CASE(a_damaged_signature_file_is_only_a_bad_signature)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "x" }, TextBytes("x"));
        archive.Sign();
    });
    constexpr uint64_t kSignatureBytes = 8;
    FlipDiskByte(path, StoredRangeOf(path, "(signature)").offset + kSignatureBytes);
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST((report.signature == SignatureState::WeakInvalid));
    BOOST_REQUIRE(report.errors.size() == 1u);
    BOOST_TEST(report.errors[0].name == "(signature)");
}

BOOST_AUTO_TEST_CASE(a_signed_raw_chunk_archive_passes)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    ArchiveLayout layout = Room(4);
    layout.rawChunk = 0x1000;
    BuildArchive(path, layout, [](MpqArchive& archive) {
        AddBytes(archive, { "x" }, CompressibleBytes(5000));
        archive.Sign();
    });
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST(ErrorsOf(report) == "");
    BOOST_TEST((report.signature == SignatureState::WeakValid));
}

BOOST_AUTO_TEST_CASE(raw_md5_is_checked_on_a_raw_chunk_archive)
{
    constexpr uint32_t kChunk = 0x1000;
    constexpr uint64_t kBetPosition = 0x34;
    constexpr uint64_t kHetPosition = 0x3C;
    constexpr uint64_t kHetSize = 0x5C;
    constexpr uint64_t kBetSize = 0x64;
    constexpr uint64_t kHeaderMd5 = 0xC0;
    const ByteVector noise = NoiseBytes(30000);
    const auto build = [&](const fs::path& path) {
        ArchiveLayout layout = Room(4);
        layout.rawChunk = kChunk;
        BuildArchive(path, layout, [&](MpqArchive& archive) {
            AddBytes(archive, { "n" }, noise, "stored");
            AddBytes(archive, { "z" }, CompressibleBytes(9000));
            AddBytes(archive, { "e" }, {});
        });
    };
    TempFolder folder;
    {
        const fs::path path = folder / "clean.mpq";
        build(path);
        const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
        BOOST_TEST(ErrorsOf(report) == "");
        BOOST_TEST(report.checked == 4u);
        BOOST_TEST(report.unchecked == 1u);
    }
    {
        const fs::path path = folder / "file.mpq";
        build(path);
        FlipDiskByte(path, DiskOffsetOf(path, std::span(noise).subspan(9000, 64)));
        const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
        BOOST_REQUIRE(report.errors.size() == 1u);
        BOOST_TEST(report.errors[0].name == "n");
        BOOST_TEST(report.errors[0].reason == "raw MD5 mismatch");
    }
    {
        const fs::path path = folder / "het.mpq";
        build(path);
        const ByteVector disk = ReadDisk(path);
        FlipDiskByte(path, GetU64(disk, kHetPosition) + GetU64(disk, kHetSize));
        const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
        BOOST_TEST(FindError(report, "HET table") != nullptr);
    }
    {
        const fs::path path = folder / "bet.mpq";
        build(path);
        const ByteVector disk = ReadDisk(path);
        FlipDiskByte(path, GetU64(disk, kBetPosition) + GetU64(disk, kBetSize));
        const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
        BOOST_TEST(FindError(report, "BET table") != nullptr);
    }
    {
        const fs::path path = folder / "header.mpq";
        build(path);
        FlipDiskByte(path, kHeaderMd5);
        BOOST_TEST((FailureOf([&] { mpq::VerifyArchive({ path }, NoProgress); }) == Failure::DecodeFailed));
    }
}

BOOST_AUTO_TEST_CASE(lossy_files_and_patch_files_are_not_damage)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector before = CompressibleBytes(5000);
    ByteVector after = before;
    after[100] ^= 1;
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "voice.wav" }, PcmWave(2, 20000), "wave");
        archive.AddPatchFile({ "patched.bin" }, mpq::MemoryContent(BsdiffPatch(before, after)), mpq::ParseMethod("zlib"), 0);
    });
    const VerifyReport report = mpq::VerifyArchive({ path }, NoProgress);
    BOOST_TEST(ErrorsOf(report) == "");
    BOOST_TEST(report.unnamed == 0u);
}

BOOST_AUTO_TEST_CASE(a_patch_chain_does_not_change_what_is_verified)
{
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    const fs::path patches = folder / "patch.mpq";
    WriteArchiveFile(base, { { "a", TextBytes("a") } });
    WriteArchiveFile(patches, { { "b", TextBytes("b") }, { "c", TextBytes("c") } });
    ArchiveSource source{ base };
    source.patches = { patches };
    const VerifyReport report = mpq::VerifyArchive(source, NoProgress);
    BOOST_TEST(ErrorsOf(report) == "");
    BOOST_TEST(report.checked == 2u);
}

BOOST_AUTO_TEST_CASE(progress_runs_to_the_total)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("a") }, { "b", TextBytes("b") } });
    uint64_t last = 0;
    uint64_t total = 0;
    int calls = 0;
    mpq::VerifyArchive({ path }, [&](std::string_view stage, uint64_t done, uint64_t all) {
        BOOST_TEST(!stage.empty());
        BOOST_TEST(done >= last);
        last = done;
        total = all;
        ++calls;
    });
    BOOST_TEST(total == 4u);
    BOOST_TEST(last == total);
    BOOST_TEST(calls == 5);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_extract)

BOOST_AUTO_TEST_CASE(the_path_check_refuses_what_windows_cannot_hold)
{
    for (std::string_view name : {
             "", "\\a", "a\\", "a\\\\b", "/a", "a/", "a//b", ".", "..", "..\\x", "../x", "a\\..\\b", "a\\.\\b", "a/../b", "a\\..", "a.", "a ", "a..", "a. ", "a .", "a.\\b", "a \\b", "dir\\b.", "dir\\b ",
             "a:b.txt", "C:\\x", "\\\\server\\share\\x", "a<b", "a>b", "a\"b", "a|b", "a?b", "a*b", "a\x01" "b", "a\tb", "a\nb", "a\rb", "a\x1F" "b",
             "NUL", "nul", "NuL.txt", "NUL.tar.gz", "NUL .txt", "CON", "con.lua", "CON\\x", "x\\CON", "x\\aux.txt\\y", "PRN", "prn.dat", "AUX", "COM1", "com9.txt", "LPT1", "LPT9.dat", "x\\lpt5\\y", "COM\xC2\xB9", "lpt\xC2\xB3.txt",
             "\xFF\xFE.txt", "a\xD0", "\xCF\xE0\xEF\xEA\xE0\\x.txt" })
    {
        BOOST_TEST_CONTEXT(name)
        {
            BOOST_TEST(mpq::ExtractPathProblem(name).has_value());
        }
    }
    for (std::string_view name : {
             "a", "a.txt", "dir\\a.txt", "dir/a.txt", "a b\\c d.txt", ".hidden", "..a", "a..b", "a.b.c", " a", "(a).txt", "(listfile)", "(user data)", "папка\\файл.txt", "日本語.txt", "a;b.txt", "a'b", "a&b", "#a", "a,b", "a=b", "a+b", "[a]", "{a}", "%a%", "a!b", "File00000001.xxx",
             "COM", "COM0", "COM10", "COMA", "LPT", "LPT0", "LPT10", "CONSOLE", "CON1", "NULL", "NUL1.txt", "AUXILIARY.txt", "PRN2", "x\\CONFIG\\y", "CO", "A" })
    {
        BOOST_TEST_CONTEXT(name)
        {
            BOOST_TEST(!mpq::ExtractPathProblem(name).has_value());
        }
    }
    BOOST_TEST(mpq::ExtractPathProblem("..\\x").value().find("..") != std::string::npos);
    BOOST_TEST(mpq::ExtractPathProblem("x\\NUL.txt").value().find("NUL.txt") != std::string::npos);
    BOOST_TEST(mpq::ExtractPathProblem("\xFF").value().find("UTF-8") != std::string::npos);
    BOOST_TEST(mpq::ExtractPathProblem("a:b").value().find("0x3a") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(files_land_on_their_paths_in_the_order_of_their_names)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "Выгрузка" / "вложенная";
    const ByteVector big = CompressibleBytes(6u << 20);
    BuildArchive(path, Room(), [&](MpqArchive& archive) {
        AddBytes(archive, { "z\\last.txt" }, TextBytes("last"));
        AddBytes(archive, { "Папка\\файл.txt" }, TextBytes("файл"));
        AddBytes(archive, { "a\\big.bin" }, big);
        AddBytes(archive, { "empty.bin" }, {});
        AddBytes(archive, { "stored.bin" }, TextBytes("stored"), "stored");
        AddBytes(archive, { "secret.bin" }, TextBytes("secret"), "zlib-encrypted");
    });
    GameFileSystem view;
    view.OpenArchive({ path });
    std::vector<std::string> stages;
    uint64_t last = 0;
    uint64_t total = 0;
    const ExtractReport report = mpq::ExtractFiles(view, mpq::SelectFiles(view, EveryName), out, [&](std::string_view stage, uint64_t done, uint64_t all) {
        BOOST_TEST(!stage.empty());
        BOOST_TEST(done >= last);
        last = done;
        total = all;
    });
    BOOST_TEST(total == 6u);
    BOOST_TEST(last == 6u);
    BOOST_TEST(report.written == 6u);
    BOOST_TEST(report.failures.empty());
    BOOST_TEST(report.bytes == big.size() + TextBytes("lastфайлstoredsecret").size());
    BOOST_TEST((ReadDisk(out / "a" / "big.bin") == big));
    BOOST_TEST((ReadDisk(out / mpq::PathFromUtf8("Папка") / mpq::PathFromUtf8("файл.txt")) == TextBytes("файл")));
    BOOST_TEST((ReadDisk(out / "z" / "last.txt") == TextBytes("last")));
    BOOST_TEST((ReadDisk(out / "stored.bin") == TextBytes("stored")));
    BOOST_TEST((ReadDisk(out / "secret.bin") == TextBytes("secret")));
    BOOST_TEST(fs::file_size(out / "empty.bin") == 0u);
}

BOOST_AUTO_TEST_CASE(forbidden_names_fail_and_nothing_leaves_the_folder)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "out";
    const std::vector<std::string> names = {
        "a:b.txt", "NUL", "NUL.txt", "COM1", "CON\\x", "..\\x", "a.", "a ", "dir\\..\\..\\up.txt", "dir\\.\\x", "d.\\x", "d \\x",
        "lpt9.dat", "aux.tar.gz", "q?.txt", "s*.txt", "p|.txt", "l<.txt", "g>.txt", "d\".txt", "ctl\x01.txt", "C:\\abs.txt", "\\rooted.txt", "dir\\\\double.txt",
    };
    BuildArchive(path, Room(2, 64), [&](MpqArchive& archive) {
        for (const std::string& name : names)
            AddBytes(archive, { name }, TextBytes("forbidden"));
        AddBytes(archive, { "ok.txt" }, TextBytes("ok"));
    });
    GameFileSystem view;
    view.OpenArchive({ path });
    BOOST_TEST(view.Files().size() == names.size() + 1);
    const ExtractReport report = ExtractAll(view, out);
    BOOST_TEST(report.written == 1u);
    BOOST_TEST(report.failures.size() == names.size());
    for (const std::string& name : names)
    {
        BOOST_TEST_CONTEXT(name)
        {
            const mpq::ExtractFailure* failure = FindFailure(report, name);
            BOOST_REQUIRE(failure != nullptr);
            BOOST_TEST(!failure->reason.empty());
        }
    }
    BOOST_TEST(TreeOf(out) == "ok.txt");
    BOOST_TEST(TreeOf(folder.Path()) == "a.mpq|out|out\\ok.txt");
}

BOOST_AUTO_TEST_CASE(a_name_not_in_utf8_fails_the_extraction_only)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "out";
    const std::string foreign = "\xF4\xE0\xE9\xEB.txt";
    WriteArchiveFile(path, { { foreign, TextBytes("cp1251") }, { "ok.txt", TextBytes("ok") } });
    const ExtractReport report = ExtractArchive({ path }, out);
    BOOST_TEST(report.written == 1u);
    BOOST_REQUIRE(report.failures.size() == 1u);
    BOOST_TEST(report.failures[0].name == foreign);
    BOOST_TEST(report.failures[0].reason.find("UTF-8") != std::string::npos);
    BOOST_TEST(TreeOf(out) == "ok.txt");
}

BOOST_AUTO_TEST_CASE(names_differing_by_case_keep_the_first_written)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "out";
    WriteArchiveFile(path, { { "Я.txt", TextBytes("большая") }, { "я.txt", TextBytes("малая") }, { "ДИР\\ф.txt", TextBytes("один") }, { "дир\\Ф.txt", TextBytes("два") }, { "дир\\другой.txt", TextBytes("три") } });
    const ExtractReport report = ExtractArchive({ path }, out);
    BOOST_TEST(report.written == 3u);
    BOOST_REQUIRE(report.failures.size() == 2u);
    const mpq::ExtractFailure* failure = FindFailure(report, "я.txt");
    BOOST_REQUIRE(failure != nullptr);
    BOOST_TEST(failure->reason.find("Я.txt") != std::string::npos);
    BOOST_TEST(FindFailure(report, "дир\\Ф.txt") != nullptr);
    BOOST_TEST((ReadDisk(out / mpq::PathFromUtf8("Я.txt")) == TextBytes("большая")));
    BOOST_TEST((ReadDisk(out / mpq::PathFromUtf8("ДИР") / mpq::PathFromUtf8("ф.txt")) == TextBytes("один")));
    BOOST_TEST((ReadDisk(out / mpq::PathFromUtf8("ДИР") / mpq::PathFromUtf8("другой.txt")) == TextBytes("три")));
}

BOOST_AUTO_TEST_CASE(ascii_case_collides_in_a_list_too)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "out";
    WriteArchiveFile(path, { { "a.txt", TextBytes("bytes") } });
    GameFileSystem view;
    view.OpenArchive({ path });
    const ExtractReport report = mpq::ExtractFiles(view, Selecting({ "A.TXT", "a.txt", "a.TXT" }), out, NoProgress);
    BOOST_TEST(report.written == 1u);
    BOOST_TEST(report.failures.size() == 2u);
    BOOST_TEST(report.bytes == 5u);
}

BOOST_AUTO_TEST_CASE(a_file_and_a_folder_of_one_name_keep_what_came_first)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    {
        const fs::path out = folder / "file first";
        WriteArchiveFile(path, { { "A", TextBytes("file") }, { "A\\x", TextBytes("under") }, { "B.txt", TextBytes("b") } });
        const ExtractReport report = ExtractArchive({ path }, out);
        BOOST_TEST(report.written == 2u);
        BOOST_REQUIRE(report.failures.size() == 1u);
        BOOST_TEST(report.failures[0].name == "A\\x");
        BOOST_TEST((ReadDisk(out / "A") == TextBytes("file")));
        BOOST_TEST((ReadDisk(out / "B.txt") == TextBytes("b")));

        GameFileSystem view;
        view.OpenArchive({ path });
        const fs::path reversed = folder / "reversed";
        const ExtractReport again = mpq::ExtractFiles(view, Selecting({ "B.txt", "A\\x", "A" }), reversed, NoProgress);
        BOOST_TEST(again.written == 2u);
        BOOST_TEST((ReadDisk(reversed / "A") == TextBytes("file")));
    }
    const fs::path other = folder / "b.mpq";
    WriteArchiveFile(other, { { "Я\\x", TextBytes("under") }, { "я", TextBytes("file") } });
    const fs::path out = folder / "folder first";
    const ExtractReport report = ExtractArchive({ other }, out);
    BOOST_TEST(report.written == 1u);
    BOOST_REQUIRE(report.failures.size() == 1u);
    BOOST_TEST(report.failures[0].name == "я");
    BOOST_TEST((ReadDisk(out / mpq::PathFromUtf8("Я") / "x") == TextBytes("under")));
}

BOOST_AUTO_TEST_CASE(a_folder_that_cannot_be_written_fails_every_file)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path file = folder / "a file";
    WriteArchiveFile(path, { { "a", TextBytes("a") }, { "b\\c", TextBytes("c") } });
    BOOST_REQUIRE(mpq::WriteDiskFile(file, TextBytes("in the way")));
    for (const fs::path& out : { file, file / "under" })
    {
        const ExtractReport report = ExtractArchive({ path }, out);
        BOOST_TEST(report.written == 0u);
        BOOST_TEST(report.bytes == 0u);
        BOOST_REQUIRE(report.failures.size() == 2u);
        BOOST_TEST(report.failures[0].reason.find("cannot write") == 0u);
    }
    BOOST_TEST((ReadDisk(file) == TextBytes("in the way")));
}

BOOST_AUTO_TEST_CASE(a_file_that_breaks_midway_is_removed_and_the_rest_written)
{
    constexpr size_t kBeyondOneChunk = 3u << 20;
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "out";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "a.txt" }, TextBytes("a"));
        AddBytes(archive, { "b\\broken.bin" }, CompressibleBytes(kBeyondOneChunk));
        AddBytes(archive, { "c.txt" }, TextBytes("c"));
    });
    DamageSector(path, "b\\broken.bin", 600);
    BOOST_REQUIRE(mpq::WriteDiskFile(out / "b" / "broken.bin", TextBytes("older run")));

    ArchiveSource source{ path };
    source.openFlags = mpq::ParseOpenFlags(std::vector<std::string>{ "check-crc" });
    const ExtractReport report = ExtractArchive(source, out);
    BOOST_TEST(report.written == 2u);
    BOOST_REQUIRE(report.failures.size() == 1u);
    BOOST_TEST(report.failures[0].name == "b\\broken.bin");
    BOOST_TEST(report.failures[0].reason.find("cannot read") == 0u);
    BOOST_TEST(report.bytes == 2u);
    BOOST_TEST(!fs::exists(out / "b" / "broken.bin"));
    BOOST_TEST((ReadDisk(out / "c.txt") == TextBytes("c")));
}

BOOST_AUTO_TEST_CASE(a_broken_file_without_sector_checks_fails_too)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "out";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "broken" }, CompressibleBytes(30000), "zlib-single");
        AddBytes(archive, { "fine" }, TextBytes("fine"));
    });
    FlipDiskByte(path, StoredRangeOf(path, "broken").offset + 1);
    const ExtractReport report = ExtractArchive({ path }, out);
    BOOST_TEST(report.written == 1u);
    BOOST_REQUIRE(report.failures.size() == 1u);
    BOOST_TEST(report.failures[0].name == "broken");
    BOOST_TEST(!fs::exists(out / "broken"));
}

BOOST_AUTO_TEST_CASE(existing_files_are_overwritten_and_others_left_alone)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "out";
    WriteArchiveFile(path, { { "dir\\a.txt", TextBytes("new") } });
    BOOST_REQUIRE(mpq::WriteDiskFile(out / "dir" / "a.txt", TextBytes("older and longer")));
    BOOST_REQUIRE(mpq::WriteDiskFile(out / "dir" / "keep.txt", TextBytes("keep")));
    const ExtractReport first = ExtractArchive({ path }, out);
    BOOST_TEST(first.written == 1u);
    BOOST_TEST((ReadDisk(out / "dir" / "a.txt") == TextBytes("new")));
    BOOST_TEST((ReadDisk(out / "dir" / "keep.txt") == TextBytes("keep")));
    const ExtractReport second = ExtractArchive({ path }, out);
    BOOST_TEST(second.written == 1u);
    BOOST_TEST(second.failures.empty());
}

BOOST_AUTO_TEST_CASE(what_stands_at_the_target_survives_a_failed_open)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "out";
    WriteArchiveFile(path, { { "folder", TextBytes("file") }, { "locked.txt", TextBytes("new") } });
    BOOST_REQUIRE(mpq::WriteDiskFile(out / "folder" / "child.txt", TextBytes("child")));
    BOOST_REQUIRE(mpq::WriteDiskFile(out / "locked.txt", TextBytes("old")));
    BOOST_REQUIRE(SetFileAttributesW((out / "locked.txt").c_str(), FILE_ATTRIBUTE_READONLY));
    const ExtractReport report = ExtractArchive({ path }, out);
    BOOST_REQUIRE(SetFileAttributesW((out / "locked.txt").c_str(), FILE_ATTRIBUTE_NORMAL));
    BOOST_TEST(report.written == 0u);
    BOOST_TEST(report.failures.size() == 2u);
    BOOST_TEST((ReadDisk(out / "folder" / "child.txt") == TextBytes("child")));
    BOOST_TEST((ReadDisk(out / "locked.txt") == TextBytes("old")));
}

BOOST_AUTO_TEST_CASE(markers_and_entries_without_names_are_counted_not_written)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const fs::path out = folder / "out";
    BuildArchive(path, Room(), [](MpqArchive& archive) {
        AddBytes(archive, { "Textures\\a.blp" }, TextBytes("a"));
        archive.AddMarker({ "Textures\\gone.blp" });
        archive.AddMarker({ "Models\\gone.m2" });
    });
    GameFileSystem view;
    view.OpenArchive({ path });
    const ExtractReport all = ExtractAll(view, out);
    BOOST_TEST(all.written == 1u);
    BOOST_TEST(all.failures.empty());
    BOOST_TEST(all.skipped.markers == 2u);
    BOOST_TEST(all.skipped.unnamed == 0u);
    BOOST_TEST(TreeOf(out) == "Textures|Textures\\a.blp");

    const FileSelection textures = mpq::SelectFiles(view, [](std::string_view name) { return mpq::NameMatches("Textures", name); });
    BOOST_TEST(textures.files.size() == 1u);
    BOOST_TEST(textures.skipped.markers == 1u);

    const FileSelection none = mpq::SelectFiles(view, [](std::string_view name) { return mpq::NameMatches("no such name", name); });
    BOOST_TEST(none.files.empty());
    BOOST_TEST(none.skipped.markers == 0u);
    const fs::path untouched = folder / "untouched";
    const ExtractReport empty = mpq::ExtractFiles(view, none, untouched, NoProgress);
    BOOST_TEST(empty.written == 0u);
    BOOST_TEST(empty.failures.empty());
    BOOST_TEST(!fs::exists(untouched));

    const ExtractReport handMade = mpq::ExtractFiles(view, Selecting({ "Textures\\gone.blp" }), folder / "marker", NoProgress);
    BOOST_TEST(handMade.written == 0u);
    BOOST_TEST(handMade.failures.size() == 1u);
    BOOST_TEST(!fs::exists(folder / "marker" / "Textures" / "gone.blp"));
}

BOOST_AUTO_TEST_CASE(aliases_come_out_only_when_asked_for)
{
    TempFolder folder;
    const fs::path path = folder / "a.mpq";
    const ByteVector one = NoiseBytes(100, 11);
    const ByteVector two = NoiseBytes(200, 22);
    BuildArchive(path, RoomWithoutListfile(), [&](MpqArchive& archive) {
        AddBytes(archive, { "one.bin" }, one);
        AddBytes(archive, { "two.bin" }, two);
        archive.AddMarker({ "gone.bin" });
    });
    GameFileSystem view;
    view.OpenArchive({ path });
    const fs::path plain = folder / "plain";
    const ExtractReport withoutAliases = ExtractAll(view, plain);
    BOOST_TEST(withoutAliases.written == 0u);
    BOOST_TEST(withoutAliases.skipped.unnamed == 3u);
    BOOST_TEST(withoutAliases.skipped.markers == 0u);
    BOOST_TEST(!fs::exists(plain));

    const fs::path aliased = folder / "aliased";
    const FileSelection selection = mpq::SelectFilesWithUnnamed(view, EveryName);
    BOOST_TEST(selection.files.size() == 2u);
    BOOST_TEST(selection.skipped.unnamed == 0u);
    BOOST_TEST(selection.skipped.markers == 1u);
    BOOST_TEST((std::is_sorted(selection.files.begin(), selection.files.end(), [](const FileEntry& a, const FileEntry& b) { return mpq::NameLess(a.name, b.name); })));
    const ExtractReport withAliases = mpq::ExtractFiles(view, selection, aliased, NoProgress);
    BOOST_TEST(withAliases.written == 2u);
    BOOST_TEST(withAliases.failures.empty());
    BOOST_TEST(withAliases.bytes == one.size() + two.size());
    for (const FileEntry& file : selection.files)
    {
        const ByteVector read = ReadDisk(aliased / mpq::PathFromUtf8(file.name));
        BOOST_TEST((read == one || read == two));
    }
    const FileSelection filtered = mpq::SelectFilesWithUnnamed(view, [](std::string_view name) { return mpq::NameMatches("*.none", name); });
    BOOST_TEST(filtered.files.empty());
    BOOST_TEST(filtered.skipped.unnamed == 0u);
    BOOST_TEST(filtered.skipped.markers == 0u);
}

BOOST_AUTO_TEST_CASE(a_client_view_extracts_the_winning_copies)
{
    TempFolder folder;
    const fs::path out = folder / "out";
    GameFileSystem view;
    BOOST_REQUIRE(view.Open(TestClient::Get().Root()));
    const FileSelection selection = mpq::SelectFiles(view, [](std::string_view name) { return mpq::NameMatches("Interface\\FrameXML", name); });
    BOOST_TEST(selection.skipped.markers == 2u);
    BOOST_TEST(selection.skipped.unnamed == 0u);
    const ExtractReport report = mpq::ExtractFiles(view, selection, out, NoProgress);
    BOOST_TEST(report.failures.empty());
    BOOST_TEST(report.written == selection.files.size());
    BOOST_TEST(report.skipped.markers == 2u);
    const fs::path shadowed = out / mpq::PathFromUtf8(kShadowedFile);
    BOOST_TEST((ReadDisk(shadowed) == TextBytes("-- patched copy\n")));
    BOOST_TEST((ReadDisk(out / mpq::PathFromUtf8(kRestoredFile)) == TextBytes("-- restored\n")));
    BOOST_TEST(!fs::exists(out / mpq::PathFromUtf8(kDeletedFile)));
    BOOST_TEST(!fs::exists(out / mpq::PathFromUtf8(kDeletedOnlyMarker)));
}

BOOST_AUTO_TEST_SUITE_END()
