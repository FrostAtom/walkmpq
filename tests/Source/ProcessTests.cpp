#include "ArchiveFixture.h"
#include "ProcessRun.h"
#include "TestClient.h"

#include <MpqCore/ArchiveRead.h>
#include <MpqCore/Blp.h>
#include <MpqCore/Image.h>
#include <MpqCore/Strings.h>

#include <boost/algorithm/string.hpp>
#include <boost/test/unit_test.hpp>

#include <chrono>
#include <future>

#include <stdio.h>

namespace fs = std::filesystem;
using mpq::json;
using namespace test;

namespace
{
    fs::path CaptureFolder()
    {
        return TestClient::Get().Scratch() / "process";
    }

    Ran RunExe(const char* exe, std::string_view arguments, std::string_view input = {})
    {
        return RunCommand(CaptureFolder(), fmt::format("\"{}\" {}", exe, arguments), input);
    }

    std::string Root()
    {
        return Quoted(TestClient::Get().Root());
    }
}

BOOST_AUTO_TEST_SUITE(executables)

BOOST_AUTO_TEST_CASE(every_exe_runs_in_the_utf8_code_page_storm_lib_paths_need)
{
    for (const char* exe : { WALKMPQ_MCP_EXE, WALKMPQ_CLI_EXE, WALKMPQ_UI_EXE })
        BOOST_TEST_CONTEXT(exe)
        {
            const auto bytes = mpq::ReadDiskFile(mpq::PathFromUtf8(exe));
            BOOST_REQUIRE(bytes.has_value());
            BOOST_TEST(std::string_view((const char*)bytes->data(), bytes->size()).find("<activeCodePage") != std::string_view::npos);
        }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mcp_process)

BOOST_AUTO_TEST_CASE(speaks_newline_delimited_json_and_survives_garbage)
{
    std::string input;
    input += "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\"}}\n";
    input += "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n";
    input += "this is not json\n";
    input += "\n";
    input += ToolLine(2, "sql", { { "sql", "SELECT name FROM Spell WHERE id = 133" } });
    input += "[{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"ping\"},{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"nope\"}]\n";
    input += ToolLine(5, "file", { { "op", "grep" }, { "text", "Огонь" } });

    const Ran ran = RunExe(WALKMPQ_MCP_EXE, Root(), input);
    BOOST_TEST(ran.exitCode == 0);
    std::vector<std::string> lines;
    boost::algorithm::split(lines, ran.out, boost::algorithm::is_any_of("\n"));
    BOOST_TEST(lines.back().empty());
    lines.pop_back();
    BOOST_REQUIRE(lines.size() == 5u);

    BOOST_TEST(json::parse(lines[0])["result"]["serverInfo"]["name"].get<std::string>() == "WalkMPQMcp");
    BOOST_TEST(json::parse(lines[1])["error"]["code"].get<int>() == -32700);
    const json sql = json::parse(json::parse(lines[2])["result"]["content"][0]["text"].get<std::string>());
    BOOST_TEST(sql["row"]["name"].get<std::string>() == "Fireball");
    const json batch = json::parse(lines[3]);
    BOOST_TEST(batch[0]["id"].get<int>() == 3);
    BOOST_TEST(batch[1]["error"]["code"].get<int>() == -32601);
    const json grep = json::parse(json::parse(lines[4])["result"]["content"][0]["text"].get<std::string>());
    BOOST_TEST(grep["matches"].get<int>() == 1);
}

BOOST_AUTO_TEST_CASE(starts_without_touching_the_client)
{
    const Ran ran = RunExe(WALKMPQ_MCP_EXE, "\"C:\\no\\such\\client\"", "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}\n");
    BOOST_TEST(ran.exitCode == 0);
    BOOST_TEST(json::parse(ran.out)["result"].contains("protocolVersion"));
}

BOOST_AUTO_TEST_CASE(bad_options_exit_with_an_error)
{
    const Ran ran = RunExe(WALKMPQ_MCP_EXE, Root() + " --cond ture");
    BOOST_TEST(ran.exitCode == 1);
    BOOST_TEST(ran.err.find("--cond must be") == 0u);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_process)

BOOST_AUTO_TEST_CASE(sql_as_csv_and_json)
{
    Ran ran = RunExe(WALKMPQ_CLI_EXE, Root() + " -q sql \"SELECT id, name FROM Spell WHERE id = 133\"");
    BOOST_TEST(ran.exitCode == 0);
    BOOST_TEST(ran.out.find("id") == 0u);
    BOOST_TEST(ran.out.find("Fireball") != std::string::npos);

    ran = RunExe(WALKMPQ_CLI_EXE, Root() + " -q --json sql \"SELECT id, id, name, NULL AS n, 1.5 AS f FROM Spell WHERE id = 133\"");
    BOOST_TEST(ran.exitCode == 0);
    const json rows = json::parse(ran.out);
    BOOST_REQUIRE(rows.size() == 1u);
    BOOST_TEST(rows[0]["id"].get<int>() == 133);
    BOOST_TEST(rows[0]["id_1"].get<int>() == 133);
    BOOST_TEST(rows[0]["name"].get<std::string>() == "Fireball");
    BOOST_TEST(rows[0]["n"].is_null());
    BOOST_TEST(rows[0]["f"].get<double>() == 1.5);

    ran = RunExe(WALKMPQ_CLI_EXE, Root() + " -q --json sql \"SELECT id FROM Spell WHERE id = -1\"");
    BOOST_TEST(json::parse(ran.out).empty());
}

BOOST_AUTO_TEST_CASE(sql_errors_set_the_exit_code)
{
    const Ran ran = RunExe(WALKMPQ_CLI_EXE, Root() + " -q sql \"DROP TABLE Spell\"");
    BOOST_TEST(ran.exitCode == 4);
    BOOST_TEST(ran.err.find("read-only") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(dbc_dump_as_json_is_valid)
{
    const Ran ran = RunExe(WALKMPQ_CLI_EXE, Root() + " -q --json dbc SpellRange");
    BOOST_TEST(ran.exitCode == 0);
    const json rows = json::parse(ran.out);
    BOOST_TEST(rows[0]["displayName"].get<std::string>() == "Long Range");
    BOOST_TEST(rows[0]["rangeMax_0"].get<double>() == 35.0);
}

BOOST_AUTO_TEST_CASE(extract_reports_a_failed_write)
{
    const fs::path out = TestClient::Get().Scratch() / "cli-extract.lua";
    Ran ran = RunExe(WALKMPQ_CLI_EXE, fmt::format("{} -q extract \"{}\" \"{}\"", Root(), kLuaFile, mpq::PathToUtf8(out)));
    BOOST_TEST(ran.exitCode == 0);
    BOOST_TEST(fs::is_regular_file(out));

    ran = RunExe(WALKMPQ_CLI_EXE, fmt::format("{} -q extract \"{}\" \"{}\"", Root(), kLuaFile, mpq::PathToUtf8(out / "under-a-file.lua")));
    BOOST_TEST(ran.exitCode == 3);
    BOOST_TEST(ran.err.find("cannot write") == 0u);
}

BOOST_AUTO_TEST_CASE(usage_errors)
{
    BOOST_TEST(RunExe(WALKMPQ_CLI_EXE, Root() + " --cond ture sql \"SELECT 1\"").exitCode == 1);
    BOOST_TEST(RunExe(WALKMPQ_CLI_EXE, Root() + " sql --locale").exitCode == 1);
    BOOST_TEST(RunExe(WALKMPQ_CLI_EXE, "").exitCode == 1);
    BOOST_TEST(RunExe(WALKMPQ_CLI_EXE, "\"C:\\no\\such\\client\" info").exitCode == 2);
    BOOST_TEST(RunExe(WALKMPQ_CLI_EXE, Root() + " which no\\such\\file").exitCode == 2);
    const Ran wrongLocale = RunExe(WALKMPQ_CLI_EXE, Root() + " --locale xxXX info");
    BOOST_TEST(wrongLocale.exitCode == 1);
    BOOST_TEST(wrongLocale.err.find("no locale xxXX") == 0u);
    const Ran deleted = RunExe(WALKMPQ_CLI_EXE, fmt::format("{} which \"{}\"", Root(), kDeletedFile));
    BOOST_TEST(deleted.exitCode == 2);
    BOOST_TEST(deleted.err.find("is deleted by Data\\patch.MPQ") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(info_and_which)
{
    Ran ran = RunExe(WALKMPQ_CLI_EXE, Root() + " info");
    BOOST_TEST(ran.exitCode == 0);
    BOOST_TEST(ran.out.find("Data\\patch-2.MPQ") < ran.out.find("Data\\common.MPQ"));
    BOOST_TEST(ran.out.find("merged index: ") != std::string::npos);
    ran = RunExe(WALKMPQ_CLI_EXE, fmt::format("{} which \"{}\"", Root(), kShadowedFile));
    BOOST_TEST(ran.exitCode == 0);
    BOOST_TEST(ran.out.find("->") < ran.out.find("Data\\common.MPQ"));
}

BOOST_AUTO_TEST_CASE(enums_need_no_client)
{
    const Ran ran = RunExe(WALKMPQ_CLI_EXE, "enums aura");
    BOOST_TEST(ran.exitCode == 0);
    BOOST_TEST(ran.out.find("ADD_FLAT_MODIFIER") != std::string::npos);
    BOOST_TEST(RunExe(WALKMPQ_CLI_EXE, "enums nosuchset").exitCode == 2);
    const Ran sets = RunExe(WALKMPQ_CLI_EXE, "enums");
    BOOST_TEST(sets.exitCode == 0);
    BOOST_TEST(sets.out.find("aura") != std::string::npos);
    const Ran onClient = RunExe(WALKMPQ_CLI_EXE, Root() + " enums");
    BOOST_TEST(onClient.exitCode == 1);
    BOOST_TEST(onClient.err.find("unknown command: enums") == 0u);
}

BOOST_AUTO_TEST_SUITE_END()

namespace
{
    Ran Cli(std::string_view arguments, std::string_view input = {})
    {
        return RunExe(WALKMPQ_CLI_EXE, arguments, input);
    }

    Ran CliIn(const fs::path& folder, std::string_view arguments)
    {
        return RunCommand(CaptureFolder(), fmt::format("cd /d {} && \"{}\" {}", Quoted(folder), WALKMPQ_CLI_EXE, arguments));
    }

    Ran OnArchive(const fs::path& archive, std::string_view rest, std::string_view input = {})
    {
        return Cli(fmt::format("{} {}", Quoted(archive), rest), input);
    }

    void CheckExit(const Ran& ran, int code)
    {
        BOOST_TEST_INFO(ran.arguments);
        BOOST_TEST_INFO(ran.err);
        BOOST_TEST(ran.exitCode == code);
    }

    std::vector<std::string> LinesOf(const std::string& text)
    {
        std::vector<std::string> lines;
        boost::algorithm::split(lines, text, boost::algorithm::is_any_of("\n"));
        for (std::string& line : lines)
            boost::algorithm::trim_right_if(line, boost::algorithm::is_any_of("\r"));
        return lines;
    }

    std::string Field(const std::string& text, std::string_view name)
    {
        const std::string prefix = std::string(name) + ": ";
        for (const std::string& line : LinesOf(text))
            if (line.starts_with(prefix))
                return line.substr(prefix.size());
        return fmt::format("<no {}>", name);
    }

    std::string EntryRow(const std::string& text, std::string_view name)
    {
        const std::string prefix = std::string(name) + " ";
        for (const std::string& line : LinesOf(text))
            if (line.starts_with(prefix))
                return line;
        return fmt::format("<no {}>", name);
    }

    std::string WordOfEntryRow(const std::string& text, std::string_view name, size_t index)
    {
        std::vector<std::string> words;
        const std::string row = EntryRow(text, name);
        boost::algorithm::split(words, row, boost::algorithm::is_space(), boost::algorithm::token_compress_on);
        return index < words.size() ? words[index] : std::string();
    }

    std::string Text(std::span<const uint8_t> bytes)
    {
        return std::string(bytes.begin(), bytes.end());
    }

    std::string Stored(const fs::path& archive, std::string_view name, uint32_t locale = 0)
    {
        const mpq::MpqArchive reader = mpq::MpqArchive::OpenForList({ archive });
        return Text(ReadEntry(reader, { name, locale }));
    }

    std::string NamesIn(const fs::path& archive)
    {
        const mpq::MpqArchive reader = mpq::MpqArchive::OpenForList({ archive });
        std::vector<std::string> names;
        for (const mpq::ArchiveRecord& record : mpq::ListEntries(reader, ""))
            if (!mpq::IsServiceName(record.name))
                names.push_back(record.name);
        return boost::algorithm::join(names, "|");
    }

    void CheckVerifies(const fs::path& archive)
    {
        const Ran ran = OnArchive(archive, "-q verify");
        CheckExit(ran, 0);
        BOOST_TEST(Field(ran.out, "errors") == "0");
        BOOST_TEST(Field(ran.out, "unnamed") == "0");
    }

    void WriteUnnamedArchive(const fs::path& path)
    {
        BuildArchive(path, RoomWithoutListfile(), [](mpq::MpqArchive& archive) {
            AddBytes(archive, { "first.txt" }, TextBytes("first"));
            AddBytes(archive, { "second.txt" }, TextBytes("second"));
        });
    }

    void WriteLocaleArchive(const fs::path& path)
    {
        BuildArchive(path, Room(), [](mpq::MpqArchive& archive) {
            AddBytes(archive, { "both.txt" }, TextBytes("neutral"));
            AddBytes(archive, { "both.txt", kRuRu }, TextBytes("russian"));
            AddBytes(archive, { "only.txt", kEnUs }, TextBytes("english"));
        });
    }

    ByteVector HalfNoise(size_t size)
    {
        ByteVector bytes = NoiseBytes(size);
        for (size_t i = 0; i < size; i += 2)
            bytes[i] = 0;
        return bytes;
    }

    constexpr uint64_t kFirstFileOffset = 0x2C;
    constexpr std::string_view kDamagedFile = "a.bin";

    // The first file added lies right behind the header, and half of each of its sectors survives the compression.
    void WriteDamagedArchive(const fs::path& path)
    {
        WriteArchiveFile(path, { { std::string(kDamagedFile), HalfNoise(20000) }, { "b.txt", TextBytes("b") } });
        FlipDiskByte(path, kFirstFileOffset + 1000);
    }

    ByteVector ArchiveBytes(const TempFolder& folder, const DiskTree& files)
    {
        const fs::path path = folder / "flat-source.mpq";
        fs::remove(path);
        WriteArchiveFile(path, files);
        return ReadDisk(path);
    }

    ByteVector PatchedVersion(const ByteVector& before)
    {
        ByteVector after = before;
        after[100] ^= 0x7F;
        after[before.size() / 2] ^= 0x33;
        after.resize(before.size() + 1500, 0x21);
        return after;
    }

    constexpr std::string_view kWithPatch = "dir\\a.bin";

    void WritePatchArchive(const TempFolder& folder, const fs::path& path, std::span<const uint8_t> before, std::span<const uint8_t> after)
    {
        const fs::path patch = folder / "patch.bin";
        WriteDisk(patch, BsdiffPatch(before, after));
        fs::remove(path);
        CheckExit(OnArchive(path, "-q create"), 0);
        CheckExit(OnArchive(path, fmt::format("-q add-patch {} {}", Quoted(patch), kWithPatch)), 0);
    }

    class ReadOnlyFile
    {
    public:
        explicit ReadOnlyFile(const fs::path& path) : m_path(path) { fs::permissions(m_path, fs::perms::owner_read); }
        ~ReadOnlyFile() { fs::permissions(m_path, fs::perms::all); }
        ReadOnlyFile(const ReadOnlyFile&) = delete;
        ReadOnlyFile& operator=(const ReadOnlyFile&) = delete;

    private:
        fs::path m_path;
    };

    std::vector<json> WrittenFiles(const std::string& out)
    {
        std::vector<json> files;
        bool listed = false;
        for (const std::string& line : LinesOf(out))
        {
            if (line == "written:")
                listed = true;
            else if (listed && line.starts_with("  "))
                files.push_back(json::parse(line));
            else
                listed = false;
        }
        return files;
    }

    void CheckWritten(const Ran& ran, const fs::path& file)
    {
        CheckExit(ran, 0);
        const std::vector<json> written = WrittenFiles(ran.out);
        BOOST_REQUIRE(written.size() == 1u);
        BOOST_TEST(written[0]["path"].get<std::string>() == mpq::PathToUtf8(file));
        BOOST_TEST(written[0]["bytes"].get<uint64_t>() == fs::file_size(file));
    }

    ByteVector GreyPng(uint32_t side)
    {
        mpq::Image image;
        image.width = side;
        image.height = side;
        image.rgba.assign((size_t)side * side * 4, 200);
        return mpq::EncodePng(image);
    }

    ByteVector MonoPcmWav(uint32_t frames)
    {
        ByteVector out;
        const auto text = [&](std::string_view part) { out.insert(out.end(), part.begin(), part.end()); };
        const auto number = [&](uint32_t value, int bytes) {
            for (int i = 0; i < bytes; ++i)
                out.push_back((uint8_t)(value >> (8 * i)));
        };
        const uint32_t dataSize = frames * 2;
        text("RIFF");
        number(36 + dataSize, 4);
        text("WAVEfmt ");
        number(16, 4);
        number(1, 2);
        number(1, 2);
        number(22050, 4);
        number(22050 * 2, 4);
        number(2, 2);
        number(16, 2);
        text("data");
        number(dataSize, 4);
        for (uint32_t i = 0; i < frames; ++i)
            number(i * 300, 2);
        return out;
    }
}

BOOST_AUTO_TEST_SUITE(cli_plan_examples)

BOOST_AUTO_TEST_CASE(create_an_archive_from_a_folder)
{
    TempFolder folder;
    const fs::path work = folder / "work";
    WriteTree(work, { { "a.txt", TextBytes("a") }, { "sub\\b.txt", TextBytes("b") } });

    const Ran created = CliIn(folder.Path(), "new.mpq create");
    CheckExit(created, 0);
    BOOST_TEST(Field(created.out, "files") == "0");
    const Ran added = CliIn(folder.Path(), fmt::format("new.mpq add {}", Quoted(work)));
    CheckExit(added, 0);
    BOOST_TEST(Field(added.out, "added") == "2");
    BOOST_TEST(Field(added.out, "files") == "2");

    const fs::path archive = folder / "new.mpq";
    BOOST_TEST(NamesIn(archive) == "a.txt|sub\\b.txt");
    BOOST_TEST(Stored(archive, "sub\\b.txt") == "b");
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(create_in_one_pass_with_different_methods)
{
    const ByteVector packable = CompressibleBytes(100000);
    TempFolder folder;
    const fs::path work = folder / "work";
    WriteTree(work, { { "a.txt", packable }, { "music\\s.mp3", packable }, { "DBFilesClient\\t.dbc", packable } });
    const fs::path first = folder / "old" / "first.mpq";
    fs::create_directories(first.parent_path());
    WriteArchiveFile(first, { { "copied.txt", packable } });

    const std::string workText = mpq::PathToUtf8(work);
    const json operations = json::array({
        { { "op", "add" }, { "file", workText }, { "except", "*.mp3;*.dbc" } },
        { { "op", "add" }, { "file", workText }, { "mask", "*.mp3" }, { "method", "stored" } },
        { { "op", "add" }, { "file", workText }, { "mask", "*.dbc" }, { "method", "lzma-single" } },
        { { "op", "copy" }, { "from", mpq::PathToUtf8(first) } },
    });
    WriteText(folder / "операции.json", operations.dump(2));

    const Ran created = CliIn(folder.Path(), "new.mpq create --sector 65536 операции.json");
    CheckExit(created, 0);
    BOOST_TEST(Field(created.out, "added") == "4");

    const fs::path archive = folder / "new.mpq";
    BOOST_TEST(MethodOf(archive, "a.txt") == "zlib");
    BOOST_TEST(MethodOf(archive, "music\\s.mp3") == "stored");
    BOOST_TEST(MethodOf(archive, "DBFilesClient\\t.dbc") == "lzma-single");
    BOOST_TEST(MethodOf(archive, "copied.txt") == "zlib");
    BOOST_TEST(Field(OnArchive(archive, "info").out, "sector") == "65536");
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(change_a_ready_archive)
{
    const ByteVector big = CompressibleBytes(50000);
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "DBFilesClient\\one.dbc", big },
                                { "kept.txt", TextBytes("kept") },
                                { "Models\\Old\\m.m2", TextBytes("model") },
                                { "Textures\\gone.blp", TextBytes("gone") },
                                { "Textures\\old\\x.blp", TextBytes("x") } });
    WriteArchiveFile(folder / "other.mpq", { { "Textures\\c.blp", TextBytes("c") }, { "Elsewhere\\no.txt", TextBytes("no") } });
    WriteTree(folder / "new", { { "b.blp", big } });
    const auto step = [&](std::string_view command) {
        const Ran ran = CliIn(folder.Path(), fmt::format("a.mpq {}", command));
        CheckExit(ran, 0);
        return ran.out;
    };

    BOOST_TEST(Field(step(fmt::format("add {} Textures\\b.blp --method lzma", Quoted(folder / "new" / "b.blp"))), "added") == "1");
    BOOST_TEST(MethodOf(archive, "Textures\\b.blp") == "lzma");

    BOOST_TEST(Field(step("copy other.mpq \"Textures\\*\""), "added") == "1");
    BOOST_TEST(Stored(archive, "Textures\\c.blp") == "c");
    BOOST_TEST(!Has(NamesIn(archive), "Elsewhere"));

    BOOST_TEST(Field(step("remove \"Textures\\old\\*\""), "removed") == "1");
    BOOST_TEST(!Has(NamesIn(archive), "x.blp"));

    BOOST_TEST(Field(step("rename Models\\Old\\ Models\\New\\"), "renamed") == "1");
    BOOST_TEST(Stored(archive, "Models\\New\\m.m2") == "model");

    const std::string marked = step("mark-deleted Textures\\gone.blp");
    BOOST_TEST(Field(marked, "replaced") == "1");
    BOOST_TEST(Field(marked, "markers") == "1");

    BOOST_TEST(Field(step("set-method \"*.dbc\" lzma"), "recompressed") == "1");
    BOOST_TEST(MethodOf(archive, "DBFilesClient\\one.dbc") == "lzma");

    const uint64_t before = fs::file_size(archive);
    const std::string compacted = step("compact");
    const uint64_t after = fs::file_size(archive);
    BOOST_TEST(after < before);
    BOOST_TEST(Field(compacted, "bytes") == fmt::to_string(after));
    BOOST_TEST(Stored(archive, "kept.txt") == "kept");
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(read_an_archive)
{
    const ByteVector big = CompressibleBytes(50000);
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "Textures\\b.blp", big }, { "Interface\\a.lua", TextBytes("lua") } });

    const Ran info = CliIn(folder.Path(), "a.mpq info");
    CheckExit(info, 0);
    BOOST_TEST(Field(info.out, "format") == "2");
    BOOST_TEST(Field(info.out, "files") == "2");

    const Ran entries = CliIn(folder.Path(), "a.mpq entries Textures");
    CheckExit(entries, 0);
    BOOST_TEST(Has(entries.out, "Textures\\b.blp"));
    BOOST_TEST(!Has(entries.out, "a.lua"));

    const fs::path out = folder / "out";
    CheckExit(CliIn(folder.Path(), fmt::format("a.mpq extract Textures\\b.blp {}", Quoted(out / "b.blp"))), 0);
    BOOST_TEST((ReadDisk(out / "b.blp") == big));

    const Ran unpacked = CliIn(folder.Path(), fmt::format("a.mpq unpack {}", Quoted(out)));
    CheckExit(unpacked, 0);
    BOOST_TEST(Field(unpacked.out, "written") == "2");
    BOOST_TEST((ReadDisk(out / "Textures" / "b.blp") == big));
    BOOST_TEST(TextOf(out / "Interface" / "a.lua") == "lua");

    CheckExit(CliIn(folder.Path(), "a.mpq verify"), 0);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_first_argument)

BOOST_AUTO_TEST_CASE(a_folder_with_data_is_a_client)
{
    const Ran ran = Cli(Root() + " info");
    CheckExit(ran, 0);
    BOOST_TEST(Has(ran.out, "merged index"));
    BOOST_TEST(Has(ran.out, "Data\\common.MPQ"));
}

BOOST_AUTO_TEST_CASE(anything_else_is_an_archive_with_any_extension)
{
    TempFolder folder;
    for (const char* name : { "plain.mpq", "UPPER.MPQ", "Mixed.MpQ", "mod.SC2Data", "no extension", "имя архива.dat" })
    {
        const fs::path path = folder / name;
        CheckExit(OnArchive(path, "create"), 0);
        BOOST_TEST(Field(OnArchive(path, "info").out, "format") == "2");
        CheckVerifies(path);
    }

    const fs::path map = folder / "map.w3x";
    CheckExit(OnArchive(map, "create"), 0);
    const fs::path file = folder / "file.txt";
    WriteText(file, "file");
    CheckExit(OnArchive(map, fmt::format("add {}", Quoted(file))), 0);
    CheckExit(OnArchive(map, fmt::format("add {} one.txt --method zlib-single", Quoted(file))), 1);
    BOOST_TEST(OnArchive(map, "read file.txt").out == "file");
    CheckVerifies(map);
}

BOOST_AUTO_TEST_CASE(an_sfx_is_an_archive_and_its_prefix_survives_an_edit)
{
    TempFolder folder;
    const ByteVector prefix(0x400, 0x90);
    const fs::path path = folder / "setup.exe";
    WriteDisk(path, Concatenated(prefix, ArchiveBytes(folder, { { "kept.txt", TextBytes("kept") } })));

    const Ran info = OnArchive(path, "info");
    CheckExit(info, 0);
    BOOST_TEST(Field(info.out, "header_offset") == "1024");
    BOOST_TEST(Field(info.out, "files") == "1");

    const fs::path added = folder / "added.txt";
    WriteText(added, "added");
    CheckExit(OnArchive(path, fmt::format("add {}", Quoted(added))), 0);
    const ByteVector bytes = ReadDisk(path);
    BOOST_TEST(std::equal(prefix.begin(), prefix.end(), bytes.begin()));
    BOOST_TEST(Stored(path, "added.txt") == "added");
    BOOST_TEST(Stored(path, "kept.txt") == "kept");
    CheckVerifies(path);
}

BOOST_AUTO_TEST_CASE(a_folder_without_data_is_bad_usage)
{
    TempFolder folder;
    CheckExit(OnArchive(folder.Path(), "info"), 1);
    CheckExit(OnArchive(folder.Path(), "list"), 1);
    CheckExit(OnArchive(folder.Path(), "entries"), 1);
    CheckExit(OnArchive(folder.Path(), "create"), 1);
    CheckExit(OnArchive(folder.Path(), "compact"), 1);
}

BOOST_AUTO_TEST_CASE(a_missing_file_is_not_found_except_for_create)
{
    TempFolder folder;
    const fs::path missing = folder / "missing.mpq";
    for (const char* command : { "info", "list", "entries", "verify", "read x", "probe x.blp", "unpack out", "compact", "sign", "remove x", "merge-names x" })
        CheckExit(OnArchive(missing, command), 2);
    CheckExit(OnArchive(missing, "create"), 0);
    BOOST_TEST(fs::is_regular_file(missing));
}

BOOST_AUTO_TEST_CASE(a_file_that_is_no_archive_does_not_decode)
{
    TempFolder folder;
    const fs::path path = folder / "not an archive.txt";
    WriteText(path, "just some text that is no archive at all");
    const fs::path names = folder / "names.txt";
    WriteText(names, "a\n");
    for (const std::string& command : { std::string("info"), std::string("list"), std::string("entries"), std::string("verify"), std::string("read x"), std::string("compact"), std::string("remove x"), fmt::format("merge-names {}", Quoted(names)) })
        CheckExit(OnArchive(path, command), 4);
    BOOST_TEST(TextOf(path) == "just some text that is no archive at all");
}

BOOST_AUTO_TEST_CASE(archive_commands_on_a_client_are_bad_usage)
{
    for (const char* command : { "entries", "verify", "create", "add x", "add-patch x y", "copy x", "remove x", "rename a b", "mark-deleted x", "set-method x zlib", "set-locale x neutral ruRU",
                                 "set-attributes crc32", "set-max-files 10", "sign", "compact", "edit x", "merge-names x" })
        CheckExit(Cli(fmt::format("{} {}", Root(), command)), 1);
}

BOOST_AUTO_TEST_CASE(arguments_are_checked_before_the_target_and_the_target_before_the_list)
{
    TempFolder folder;
    const fs::path missing = folder / "missing.mpq";
    for (const char* command : { "nosuchcommand", "add", "add a b c", "add x --method nosuch", "add x --locale nosuch", "add x --bogus", "add x --mask", "add-patch x", "copy", "remove", "remove a b", "rename a",
                                 "mark-deleted", "set-method x", "set-method x nosuch", "set-locale x", "set-locale x neutral nosuch", "set-attributes", "set-attributes nosuch", "set-max-files",
                                 "set-max-files many", "sign x", "compact x", "compact --bogus", "edit", "edit a b", "merge-names", "merge-names a b", "info x", "entries a b", "verify x", "unpack",
                                 "unpack a b c", "entries --bogus", "verify --unnamed", "info --bogus", "read", "read a b", "which", "list a b", "tables x", "describe", "spell", "probe", "probe a b", "dbc",
                                 "dbc-all", "extract", "extract a b c", "list --stream-part --stream-mpqe", "list --locale nosuch", "list --locale", "list --names-file", "list --patch", "list --wdb", "list --cond", "list --cond ture", "sql --bogus", "sql a b",
                                 "sql -f", "sql a -f b", "add x --except", "add x --method", "add x --locale", "copy x --except", "copy x --method", "copy x --locale", "copy x --names-file", "copy x --patch", "remove x --locale",
                                 "rename a b --locale", "mark-deleted x --locale", "set-method x zlib --locale" })
        CheckExit(OnArchive(missing, command), 1);
    BOOST_TEST(!fs::exists(missing));

    const fs::path broken = folder / "broken.json";
    WriteText(broken, "this is no json");
    CheckExit(OnArchive(missing, fmt::format("edit {}", Quoted(broken))), 2);

    const fs::path notArchive = folder / "not archive.bin";
    WriteText(notArchive, "no archive here");
    CheckExit(OnArchive(notArchive, fmt::format("edit {}", Quoted(broken))), 4);

    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    CheckExit(OnArchive(archive, fmt::format("edit {}", Quoted(broken))), 1);
    CheckExit(OnArchive(archive, fmt::format("edit {}", Quoted(folder / "no list.json"))), 2);
}

BOOST_AUTO_TEST_CASE(usage_without_arguments)
{
    const Ran ran = Cli("");
    CheckExit(ran, 1);
    for (const char* command : { "entries", "verify", "unpack", "create", "add", "add-patch", "copy", "remove", "rename", "mark-deleted", "set-method", "set-locale", "set-attributes", "set-max-files", "sign", "compact", "edit",
                                 "merge-names", "--allow-unnamed", "--force-v1", "--no-header-search", "--check-crc", "--stream-part", "--stream-mpqe", "--stream-block4", "--names-file", "--patch", "--keep-time", "--mask",
                                 "--except", "--format", "--sector", "--max-files", "--raw-chunk", "--attributes", "--no-listfile", "--replace", "--unnamed", "--skip-unreadable", "lzma", "sparse+bzip2", "-encrypted-v1", "-nocrc", "ruRU", "0xNNNN", "the size of a patch file is that of the patched file" })
    {
        BOOST_TEST_INFO(command);
        BOOST_TEST(Has(ran.out, command));
    }
    CheckExit(Cli(fmt::format("{} nosuchcommand", Root())), 1);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_read)

BOOST_AUTO_TEST_CASE(info_shows_all_about_an_archive)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    BuildArchive(archive, Room(2, 8), [](mpq::MpqArchive& mpqArchive) {
        AddBytes(mpqArchive, { "a.txt" }, TextBytes("a"));
        mpqArchive.AddMarker({ "gone.txt" });
    });
    const Ran ran = OnArchive(archive, "info");
    CheckExit(ran, 0);
    BOOST_TEST(Field(ran.out, "format") == "2");
    BOOST_TEST(Field(ran.out, "sector") == "4096");
    BOOST_TEST(Field(ran.out, "files") == "1");
    BOOST_TEST(Field(ran.out, "markers") == "1");
    BOOST_TEST(Field(ran.out, "unnamed") == "0");
    BOOST_TEST(Field(ran.out, "file_size") == fmt::to_string(fs::file_size(archive)));
    BOOST_TEST(Field(ran.out, "hash_entries") != "0");
    BOOST_TEST(Field(ran.out, "block_entries") != "0");
    BOOST_TEST(Field(ran.out, "max_files") != "0");
    BOOST_TEST(Field(ran.out, "header_offset") == "0");
    BOOST_TEST(Field(ran.out, "user_data_offset") == "0");
    BOOST_TEST(Field(ran.out, "user_data_size") == "0");
    BOOST_TEST(Field(ran.out, "raw_chunk") == "0");
    BOOST_TEST(Field(ran.out, "het") == "false");
    BOOST_TEST(Field(ran.out, "bet") == "false");
    BOOST_TEST(Field(ran.out, "attributes") == "crc32,filetime,md5");
    BOOST_TEST(Field(ran.out, "listfile") == "true");
    BOOST_TEST(Field(ran.out, "signature") == "none");
    BOOST_TEST(Field(ran.out, "read_only") == "false");
    BOOST_TEST(ran.err.empty());
}

BOOST_AUTO_TEST_CASE(info_shows_user_data)
{
    TempFolder folder;
    constexpr uint32_t kUserBlock = 0x600;
    constexpr uint32_t kUserBytes = 0x500;
    ByteVector head;
    PutText(head, "MPQ\x1B");
    PutLe(head, kUserBytes, 4);
    PutLe(head, kUserBlock, 4);
    PutLe(head, 16, 4);
    head.resize(kUserBlock, 0x5A);
    const fs::path path = folder / "user.bin";
    WriteDisk(path, Concatenated(head, ArchiveBytes(folder, { { "a.txt", TextBytes("a") } })));
    const Ran ran = OnArchive(path, "info");
    CheckExit(ran, 0);
    BOOST_TEST(Field(ran.out, "user_data_size") == fmt::to_string(kUserBytes));
    BOOST_TEST(Field(ran.out, "header_offset") == fmt::to_string(kUserBlock));
}

BOOST_AUTO_TEST_CASE(list_takes_a_filter_also_on_a_client)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "Interface\\a.lua", TextBytes("a") }, { "Interface\\b.xml", TextBytes("b") }, { "other.lua", TextBytes("c") } });

    const auto listed = [&](std::string_view rest) {
        const Ran ran = OnArchive(archive, rest);
        CheckExit(ran, 0);
        return ran.out;
    };
    const std::string all = listed("list");
    BOOST_TEST((Has(all, "a.lua") && Has(all, "b.xml") && Has(all, "other.lua")));
    const std::string byPart = listed("list interface");
    BOOST_TEST((Has(byPart, "a.lua") && Has(byPart, "b.xml") && !Has(byPart, "other.lua")));
    const std::string bySlash = listed("list Interface/a");
    BOOST_TEST((Has(bySlash, "a.lua") && !Has(bySlash, "b.xml")));
    const std::string byWildcard = listed("list \"*.lua\"");
    BOOST_TEST((Has(byWildcard, "a.lua") && Has(byWildcard, "other.lua") && !Has(byWildcard, "b.xml")));
    BOOST_TEST(listed("list nothing-like-it").empty());

    const Ran client = Cli(fmt::format("{} list \"Fix*.lua\"", Root()));
    CheckExit(client, 0);
    BOOST_TEST(Has(client.out, kLuaFile));
    BOOST_TEST(!Has(client.out, "Shadowed"));
    BOOST_TEST(Cli(fmt::format("{} -q list Fixture.lua", Root())).out == client.out);
}

BOOST_AUTO_TEST_CASE(which_on_one_archive)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    BuildArchive(archive, Room(), [](mpq::MpqArchive& mpqArchive) {
        AddBytes(mpqArchive, { "a.txt" }, TextBytes("a"));
        mpqArchive.AddMarker({ "gone.txt" });
    });
    const Ran which = OnArchive(archive, "which a.txt");
    CheckExit(which, 0);
    BOOST_TEST(Has(which.out, "-> prio"));
    BOOST_TEST(Has(which.out, "a.mpq"));
    const Ran marker = OnArchive(archive, "which gone.txt");
    CheckExit(marker, 2);
    BOOST_TEST(Has(marker.err, "is deleted by"));
    CheckExit(OnArchive(archive, "which nothing.txt"), 2);
}

BOOST_AUTO_TEST_CASE(entries_show_every_column)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    BuildArchive(archive, Room(), [](mpq::MpqArchive& mpqArchive) {
        AddBytes(mpqArchive, { "file.txt" }, CompressibleBytes(9000), "lzma");
        AddBytes(mpqArchive, { "file.txt", kRuRu }, TextBytes("russian"), "stored");
        mpqArchive.AddFile({ "dated.txt" }, mpq::MemoryContent(TextBytes("dated")), mpq::ParseMethod("zlib"), 133000000000000000ull);
        mpqArchive.AddMarker({ "gone.txt" });
    });
    const Ran ran = OnArchive(archive, "entries");
    CheckExit(ran, 0);
    const std::vector<std::string> lines = LinesOf(ran.out);
    BOOST_TEST(boost::algorithm::starts_with(lines[0], "name"));
    BOOST_TEST(Has(lines[0], "locale"));
    BOOST_TEST(Has(lines[0], "packed"));
    BOOST_TEST(Has(lines[0], "date"));

    BOOST_TEST(WordOfEntryRow(ran.out, "(listfile)", 1) == "neutral");
    BOOST_TEST(WordOfEntryRow(ran.out, "(attributes)", 1) == "neutral");
    BOOST_TEST(WordOfEntryRow(ran.out, "file.txt", 1) == "neutral");
    BOOST_TEST(WordOfEntryRow(ran.out, "file.txt", 2) == "9000");
    BOOST_TEST(WordOfEntryRow(ran.out, "file.txt", 4) == "lzma");
    const std::string dated = EntryRow(ran.out, "dated.txt");
    BOOST_TEST(Has(dated, "2022-"));
    BOOST_TEST(Has(dated, "Z"));
    BOOST_TEST(WordOfEntryRow(ran.out, "gone.txt", 2) == "0");
    BOOST_TEST(WordOfEntryRow(ran.out, "gone.txt", 4) == "-");
    const std::vector<std::string> russian = [&] {
        std::vector<std::string> rows;
        for (const std::string& line : LinesOf(ran.out))
            if (line.starts_with("file.txt") && Has(line, "ruRU"))
                rows.push_back(line);
        return rows;
    }();
    BOOST_REQUIRE(russian.size() == 1u);
    BOOST_TEST(Has(russian[0], "stored"));
    BOOST_TEST(!Has(EntryRow(ran.out, "file.txt"), "2022-"));

    const Ran filtered = OnArchive(archive, "entries \"*.txt\"");
    BOOST_TEST(!Has(filtered.out, "(listfile)"));
    BOOST_TEST(Has(filtered.out, "dated.txt"));
    CheckExit(OnArchive(archive, "entries nothing-like-it"), 0);
}

BOOST_AUTO_TEST_CASE(a_tail_of_a_strong_signature_that_does_not_match_is_an_error)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    WriteDisk(archive, Concatenated(ReadDisk(archive), StrongSignatureTail()));

    BOOST_TEST(Field(OnArchive(archive, "info").out, "signature") == "strong");
    const Ran verified = OnArchive(archive, "verify");
    CheckExit(verified, 4);
    BOOST_TEST(Field(verified.out, "signature") == "strong-invalid");
    BOOST_TEST(Has(verified.out, "(signature)"));
}

BOOST_AUTO_TEST_CASE(a_map_shows_what_it_is_and_verify_checks_it)
{
    TempFolder folder;
    const fs::path built = folder / "built.mpq";
    WriteArchiveFile(built, { { "a.txt", CompressibleBytes(9000) }, { "b.txt", TextBytes("marker of the second file") } });
    const fs::path map = folder / "m.w3x";
    fs::rename(built, map);

    const Ran info = OnArchive(map, "info");
    CheckExit(info, 0);
    BOOST_TEST(Field(info.out, "format") == "2");
    BOOST_TEST(Field(info.out, "map") == "true");
    BOOST_TEST(Field(info.out, "read_only") == "false");
    BOOST_TEST(Field(info.out, "attributes") == "crc32,filetime,md5");
    const Ran clean = OnArchive(map, "verify");
    CheckExit(clean, 0);
    BOOST_TEST(!Has(clean.out, "note:"));
    BOOST_TEST(Field(clean.out, "unchecked") != Field(clean.out, "checked"));

    FlipDiskByte(map, DiskOffsetOf(map, TextBytes("marker of the second file")));
    const Ran damaged = OnArchive(map, "verify");
    CheckExit(damaged, 4);
    BOOST_TEST(Has(damaged.out, "b.txt"));
}

BOOST_AUTO_TEST_CASE(a_damaged_archive_fails_verify_and_unpack_and_refuses_an_edit)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", CompressibleBytes(9000) }, { "b.bin", NoiseBytes(20000) }, { "c.bin", TextBytes("ccc") } });
    ByteVector bytes = ReadDisk(archive);
    uint32_t blockAt = 0;
    std::memcpy(&blockAt, bytes.data() + 20, sizeof(blockAt));
    bytes[blockAt + 2] ^= 1;
    WriteDisk(archive, bytes);

    const Ran info = OnArchive(archive, "info");
    CheckExit(info, 0);
    BOOST_TEST(Field(info.out, "missing_names") + Field(info.out, "orphan_blocks") + Field(info.out, "entries_past_end") != "000");
    CheckExit(OnArchive(archive, "verify"), 4);
    const Ran unpacked = OnArchive(archive, fmt::format("unpack {}", Quoted(folder / "out")));
    CheckExit(unpacked, 3);
    BOOST_TEST(Field(unpacked.out, "skipped_lost") != "0");

    const fs::path file = folder / "new.txt";
    WriteText(file, "new");
    const ByteVector before = ReadDisk(archive);
    const Ran refused = OnArchive(archive, fmt::format("add {}", Quoted(file)));
    CheckExit(refused, 3);
    BOOST_TEST(Has(refused.err, "damaged"));
    CheckExit(OnArchive(archive, "compact --allow-unnamed"), 3);
    BOOST_TEST((ReadDisk(archive) == before));
    CheckExit(OnArchive(archive, fmt::format("add {} --allow-unnamed", Quoted(file))), 0);
}

BOOST_AUTO_TEST_CASE(entries_mark_a_patch_and_an_unreadable_method)
{
    const ByteVector before = NoiseBytes(8000);
    TempFolder folder;
    const fs::path patches = folder / "patches.mpq";
    WritePatchArchive(folder, patches, before, PatchedVersion(before));
    const Ran patch = OnArchive(patches, "entries");
    CheckExit(patch, 0);
    BOOST_TEST(Has(EntryRow(patch.out, kWithPatch), "patch"));

    const fs::path damaged = folder / "damaged.mpq";
    WriteDamagedArchive(damaged);
    const Ran ran = OnArchive(damaged, "entries");
    CheckExit(ran, 0);
    BOOST_TEST(WordOfEntryRow(ran.out, kDamagedFile, 4) == "?");
    BOOST_TEST(WordOfEntryRow(ran.out, "b.txt", 4) == "uncompressed");
}

BOOST_AUTO_TEST_CASE(entries_and_list_without_names)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteUnnamedArchive(archive);

    const Ran hidden = OnArchive(archive, "entries");
    CheckExit(hidden, 0);
    BOOST_TEST(!Has(hidden.out, "File0"));
    BOOST_TEST(Field(OnArchive(archive, "info").out, "unnamed") == "2");

    const Ran shown = OnArchive(archive, "entries --unnamed");
    CheckExit(shown, 0);
    BOOST_TEST(Has(shown.out, "File0"));

    const std::vector<std::string> lines = LinesOf(shown.out);
    const auto alias = std::find_if(lines.begin(), lines.end(), [](const std::string& line) { return line.starts_with("File0"); });
    BOOST_REQUIRE(alias != lines.end());
    const std::string name = alias->substr(0, alias->find(' '));
    const Ran read = OnArchive(archive, fmt::format("read {}", name));
    CheckExit(read, 0);
    BOOST_TEST((read.out == "first" || read.out == "second"));
    const fs::path out = folder / "alias.bin";
    CheckExit(OnArchive(archive, fmt::format("extract {} {}", name, Quoted(out))), 0);
    BOOST_TEST(TextOf(out) == read.out);
}

BOOST_AUTO_TEST_CASE(entries_and_list_tell_how_many_entries_they_leave_out)
{
    constexpr std::string_view kNotice = "entries without a name are not shown: 2; see them with entries --unnamed";
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteUnnamedArchive(archive);
    for (std::string_view command : { "entries", "list", "-q entries", "-q list" })
    {
        const Ran ran = OnArchive(archive, command);
        CheckExit(ran, 0);
        BOOST_TEST(Has(ran.err, kNotice));
    }
    const Ran shown = OnArchive(archive, "entries --unnamed");
    CheckExit(shown, 0);
    BOOST_TEST(!Has(shown.err, "not shown"));
    for (std::string_view command : { "entries nothing-like-this", "list nothing-like-this" })
        BOOST_TEST(!Has(OnArchive(archive, command).err, "not shown"));

    const fs::path named = folder / "named.mpq";
    WriteArchiveFile(named, { { "a.txt", TextBytes("a") } });
    for (std::string_view command : { "entries", "list" })
        BOOST_TEST(!Has(OnArchive(named, command).err, "not shown"));
}

BOOST_AUTO_TEST_CASE(verify_reports_counts_and_exits_by_the_result)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    BuildArchive(archive, Room(), [](mpq::MpqArchive& mpqArchive) {
        AddBytes(mpqArchive, { "a.txt" }, TextBytes("a"));
        AddBytes(mpqArchive, { "a.txt", kRuRu }, TextBytes("b"));
        mpqArchive.AddMarker({ "gone.txt" });
    });
    const Ran good = OnArchive(archive, "verify");
    CheckExit(good, 0);
    BOOST_TEST(Field(good.out, "checked") != "0");
    BOOST_TEST(Field(good.out, "unchecked") == "1");
    BOOST_TEST(Field(good.out, "unnamed") == "0");
    BOOST_TEST(Field(good.out, "signature") == "none");
    BOOST_TEST(Field(good.out, "errors") == "0");
    BOOST_TEST(Has(good.err, "Verifying"));

    const fs::path damaged = folder / "damaged.mpq";
    WriteDamagedArchive(damaged);
    const Ran bad = OnArchive(damaged, "verify");
    CheckExit(bad, 4);
    BOOST_TEST(Field(bad.out, "errors") == "1");
    BOOST_TEST(Has(bad.out, "error: a.bin (neutral): "));

    const fs::path unnamed = folder / "unnamed.mpq";
    WriteUnnamedArchive(unnamed);
    const Ran noNames = OnArchive(unnamed, "verify");
    CheckExit(noNames, 0);
    BOOST_TEST(Field(noNames.out, "unnamed") == "2");
    BOOST_TEST(Field(noNames.out, "errors") == "0");
    BOOST_TEST(Has(noNames.out, "note: the archive has no (listfile)"));

    const fs::path clean = folder / "clean.mpq";
    WriteArchiveFile(clean, { { "stored.bin", NoiseBytes(40000) } });
    CheckExit(OnArchive(clean, "sign"), 0);
    BOOST_TEST(Field(OnArchive(clean, "verify").out, "signature") == "weak-valid");
    FlipDiskByte(clean, kFirstFileOffset + 100);
    const Ran wrongSignature = OnArchive(clean, "verify");
    CheckExit(wrongSignature, 4);
    BOOST_TEST(Field(wrongSignature.out, "signature") == "weak-invalid");
    BOOST_TEST(Has(wrongSignature.out, "error: (signature)"));
}

BOOST_AUTO_TEST_CASE(read_gives_bytes_and_tells_the_causes_apart)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    const ByteVector noise = NoiseBytes(9000);
    BuildArchive(archive, Room(), [&](mpq::MpqArchive& mpqArchive) {
        AddBytes(mpqArchive, { "noise.bin" }, noise);
        mpqArchive.AddMarker({ "gone.txt" });
    });
    const Ran bytes = OnArchive(archive, "read noise.bin");
    CheckExit(bytes, 0);
    BOOST_TEST((bytes.out == Text(noise)));

    const Ran listfile = OnArchive(archive, "read \"(listfile)\"");
    CheckExit(listfile, 0);
    BOOST_TEST((listfile.out == Stored(archive, "(listfile)")));
    BOOST_TEST(Has(listfile.out, "noise.bin\r\n"));
    const Ran attributes = OnArchive(archive, "read \"(ATTRIBUTES)\"");
    CheckExit(attributes, 0);
    BOOST_TEST((attributes.out == Stored(archive, "(attributes)")));

    const Ran missing = OnArchive(archive, "read nothing.bin");
    CheckExit(missing, 2);
    BOOST_TEST(Has(missing.err, "not found: nothing.bin"));
    BOOST_TEST(missing.out.empty());

    const Ran marker = OnArchive(archive, "read gone.txt");
    CheckExit(marker, 2);
    BOOST_TEST(Has(marker.err, "is deleted by a.mpq"));

    const fs::path damaged = folder / "damaged.mpq";
    WriteDamagedArchive(damaged);
    const Ran broken = OnArchive(damaged, fmt::format("read {}", kDamagedFile));
    CheckExit(broken, 4);
    BOOST_TEST(Has(broken.err, "cannot read a.bin"));
    BOOST_TEST(broken.out.empty());
    CheckExit(OnArchive(damaged, "read b.txt"), 0);
}

BOOST_AUTO_TEST_CASE(extract_writes_under_the_current_folder_or_where_it_is_told)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    BuildArchive(archive, Room(), [](mpq::MpqArchive& mpqArchive) {
        AddBytes(mpqArchive, { "Dir\\Name.txt" }, TextBytes("named"));
        AddBytes(mpqArchive, { "..\\up.txt" }, TextBytes("up"));
        AddBytes(mpqArchive, { "a:b.txt" }, TextBytes("colon"));
        AddBytes(mpqArchive, { "NUL" }, TextBytes("device"));
        AddBytes(mpqArchive, { "dir\\COM1.txt" }, TextBytes("device"));
        mpqArchive.AddMarker({ "gone.txt" });
    });
    const fs::path place = folder / "place";
    fs::create_directories(place);
    const std::string target = Quoted(archive);

    CheckExit(CliIn(place, fmt::format("{} extract Dir/Name.txt", target)), 0);
    BOOST_TEST(TextOf(place / "Dir" / "Name.txt") == "named");
    const fs::path listfile = place / "(listfile)";
    CheckExit(CliIn(place, fmt::format("{} extract \"(listfile)\"", target)), 0);
    BOOST_TEST(Has(TextOf(listfile), "Dir\\Name.txt"));

    for (const char* name : { "..\\up.txt", "a:b.txt", "NUL", "dir\\COM1.txt" })
    {
        const Ran refused = CliIn(place, fmt::format("{} extract \"{}\"", target, name));
        CheckExit(refused, 3);
        BOOST_TEST(Has(refused.err, "cannot write"));
    }
    BOOST_TEST(!fs::exists(folder / "up.txt"));

    const fs::path chosen = folder / "chosen.bin";
    for (const char* name : { "..\\up.txt", "a:b.txt", "NUL" })
    {
        CheckExit(OnArchive(archive, fmt::format("extract \"{}\" {}", name, Quoted(chosen))), 0);
        BOOST_TEST(fs::is_regular_file(chosen));
    }

    CheckExit(OnArchive(archive, "extract nothing.txt"), 2);
    const Ran marker = OnArchive(archive, "extract gone.txt");
    CheckExit(marker, 2);
    BOOST_TEST(Has(marker.err, "is deleted by"));

    const fs::path damaged = folder / "damaged.mpq";
    WriteDamagedArchive(damaged);
    CheckExit(OnArchive(damaged, fmt::format("extract {} {}", kDamagedFile, Quoted(chosen))), 4);

    const Ran underFile = OnArchive(archive, fmt::format("extract Dir\\Name.txt {}", Quoted(chosen / "under.txt")));
    CheckExit(underFile, 3);
    BOOST_TEST(Has(underFile.err, "cannot write"));
}

BOOST_AUTO_TEST_CASE(unpack_an_archive)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    BuildArchive(archive, Room(), [](mpq::MpqArchive& mpqArchive) {
        AddBytes(mpqArchive, { "Dir\\one.txt" }, TextBytes("one"));
        AddBytes(mpqArchive, { "two.dat" }, TextBytes("two"));
        mpqArchive.AddMarker({ "gone.txt" });
    });
    const fs::path out = folder / "out";
    const Ran all = OnArchive(archive, fmt::format("unpack {}", Quoted(out)));
    CheckExit(all, 0);
    BOOST_TEST(Field(all.out, "written") == "2");
    BOOST_TEST(Field(all.out, "bytes") == "6");
    BOOST_TEST(Field(all.out, "failed") == "0");
    BOOST_TEST(Field(all.out, "skipped_markers") == "1");
    BOOST_TEST(Field(all.out, "skipped_unnamed") == "0");
    BOOST_TEST(Field(all.out, "skipped_other_locales") == "0");
    BOOST_TEST(TextOf(out / "Dir" / "one.txt") == "one");
    BOOST_TEST(!fs::exists(out / "(listfile)"));
    BOOST_TEST(!fs::exists(out / "gone.txt"));

    WriteText(out / "two.dat", "overwritten");
    CheckExit(OnArchive(archive, fmt::format("unpack {}", Quoted(out))), 0);
    BOOST_TEST(TextOf(out / "two.dat") == "two");

    const fs::path filtered = folder / "filtered";
    const Ran some = OnArchive(archive, fmt::format("unpack {} \"*.txt\"", Quoted(filtered)));
    CheckExit(some, 0);
    BOOST_TEST(Field(some.out, "written") == "1");
    BOOST_TEST(fs::exists(filtered / "Dir" / "one.txt"));
    BOOST_TEST(!fs::exists(filtered / "two.dat"));

    const Ran none = OnArchive(archive, fmt::format("unpack {} nothing-like-it", Quoted(folder / "none")));
    CheckExit(none, 0);
    BOOST_TEST(Field(none.out, "written") == "0");
}

BOOST_AUTO_TEST_CASE(unpack_goes_on_after_bad_names_and_a_case_clash)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    BuildArchive(archive, Room(), [](mpq::MpqArchive& mpqArchive) {
        AddBytes(mpqArchive, { "..\\up.txt" }, TextBytes("up"));
        AddBytes(mpqArchive, { "a:b.txt" }, TextBytes("colon"));
        AddBytes(mpqArchive, { "NUL" }, TextBytes("device"));
        AddBytes(mpqArchive, { "good.txt" }, TextBytes("good"));
        AddBytes(mpqArchive, { "Папка\\Я.txt" }, TextBytes("upper"));
        AddBytes(mpqArchive, { "Папка\\я.txt" }, TextBytes("lower"));
        AddBytes(mpqArchive, { "bytes\xCF\xF0.txt" }, TextBytes("not utf-8"));
    });
    const fs::path out = folder / "nested" / "out";
    const Ran ran = OnArchive(archive, fmt::format("unpack {}", Quoted(out)));
    CheckExit(ran, 3);
    BOOST_TEST(Field(ran.out, "written") == "2");
    BOOST_TEST(Field(ran.out, "failed") == "5");
    BOOST_TEST(Has(ran.err, "up.txt"));
    BOOST_TEST(Has(ran.err, "a:b.txt"));
    BOOST_TEST(Has(ran.err, "NUL"));
    BOOST_TEST(Has(ran.err, "differs only by case"));
    BOOST_TEST(Has(ran.err, "bytes\xEF\xBF\xBD"));
    BOOST_TEST(una::is_valid_utf8(ran.err));
    BOOST_TEST(TextOf(out / "good.txt") == "good");
    BOOST_TEST(!fs::exists(folder / "nested" / "up.txt"));
    BOOST_TEST(fs::exists(out / mpq::PathFromUtf8("Папка") / mpq::PathFromUtf8("Я.txt")));
}

BOOST_AUTO_TEST_CASE(unpack_reports_what_it_left_out)
{
    TempFolder folder;
    const fs::path out = folder / "out";

    const fs::path unnamed = folder / "unnamed.mpq";
    WriteUnnamedArchive(unnamed);
    const Ran skipped = OnArchive(unnamed, fmt::format("unpack {}", Quoted(out)));
    CheckExit(skipped, 3);
    BOOST_TEST(Field(skipped.out, "skipped_unnamed") == "2");
    BOOST_TEST(Field(skipped.out, "written") == "0");
    const Ran withAliases = OnArchive(unnamed, fmt::format("unpack {} --unnamed", Quoted(out)));
    CheckExit(withAliases, 0);
    BOOST_TEST(Field(withAliases.out, "written") == "2");
    BOOST_TEST(Field(withAliases.out, "skipped_unnamed") == "0");

    const fs::path damaged = folder / "damaged.mpq";
    WriteDamagedArchive(damaged);
    const Ran broken = OnArchive(damaged, fmt::format("unpack {}", Quoted(folder / "damaged")));
    CheckExit(broken, 3);
    BOOST_TEST(Field(broken.out, "failed") == "1");
    BOOST_TEST(Field(broken.out, "written") == "1");
    BOOST_TEST(!fs::exists(folder / "damaged" / kDamagedFile));
    BOOST_TEST(Has(broken.err, "a.bin: "));

    const fs::path locales = folder / "locales.mpq";
    WriteLocaleArchive(locales);
    const Ran neutral = OnArchive(locales, fmt::format("unpack {}", Quoted(folder / "neutral")));
    CheckExit(neutral, 3);
    BOOST_TEST(Field(neutral.out, "skipped_other_locales") == "2");
    BOOST_TEST(TextOf(folder / "neutral" / "both.txt") == "neutral");
    const Ran english = OnArchive(locales, fmt::format("unpack {} --locale enUS", Quoted(folder / "english")));
    CheckExit(english, 3);
    BOOST_TEST(Field(english.out, "skipped_other_locales") == "1");
    BOOST_TEST(TextOf(folder / "english" / "only.txt") == "english");
    BOOST_TEST(TextOf(folder / "english" / "both.txt") == "neutral");
    const Ran russian = OnArchive(locales, fmt::format("unpack {} --locale ruRU", Quoted(folder / "russian")));
    CheckExit(russian, 3);
    BOOST_TEST(TextOf(folder / "russian" / "both.txt") == "russian");
}

BOOST_AUTO_TEST_CASE(unpack_a_client)
{
    TempFolder folder;
    const fs::path out = folder / "out";
    const Ran ran = Cli(fmt::format("{} unpack {}", Root(), Quoted(out)));
    CheckExit(ran, 0);
    BOOST_TEST(Field(ran.out, "written") != "0");
    BOOST_TEST(Field(ran.out, "failed") == "0");
    BOOST_TEST(Field(ran.out, "skipped_markers") != "0");
    BOOST_TEST(fs::is_regular_file(out / mpq::PathFromUtf8(kLuaFile)));
    BOOST_TEST(TextOf(out / mpq::PathFromUtf8(kShadowedFile)) == "-- patched copy\n");
    BOOST_TEST(!fs::exists(out / mpq::PathFromUtf8(kDeletedFile)));

    const fs::path some = folder / "some";
    const Ran filtered = Cli(fmt::format("{} unpack {} \"Fix*.lua\" --unnamed", Root(), Quoted(some)));
    CheckExit(filtered, 0);
    BOOST_TEST(Field(filtered.out, "written") == "1");
    CheckExit(Cli(fmt::format("{} unpack {} --bogus", Root(), Quoted(some))), 1);
}

BOOST_AUTO_TEST_CASE(tables_of_one_archive)
{
    TempFolder folder;
    const fs::path unpacked = folder / "unpacked";
    CheckExit(Cli(fmt::format("{} -q unpack {}", Root(), Quoted(unpacked))), 0);
    const fs::path archive = folder / "from client.mpq";
    CheckExit(OnArchive(archive, "-q create"), 0);
    CheckExit(OnArchive(archive, fmt::format("-q add {}", Quoted(unpacked))), 0);

    const Ran rows = OnArchive(archive, "-q --json dbc SpellRange");
    CheckExit(rows, 0);
    BOOST_TEST(json::parse(rows.out)[0]["displayName"].get<std::string>() == "Long Range");
    const Ran csv = OnArchive(archive, "dbc SpellRange");
    CheckExit(csv, 0);
    BOOST_TEST(Has(csv.out, "Long Range"));
    BOOST_TEST(Has(csv.err, "from client.mpq"));
    const fs::path csvFile = folder / "range.csv";
    CheckExit(OnArchive(archive, fmt::format("dbc SpellRange {}", Quoted(csvFile))), 0);
    BOOST_TEST(Has(TextOf(csvFile), "Long Range"));
    CheckExit(OnArchive(archive, "dbc NoSuchTable"), 2);

    const fs::path allTables = folder / "tables";
    CheckExit(OnArchive(archive, fmt::format("-q dbc-all {}", Quoted(allTables))), 0);
    BOOST_TEST(fs::is_regular_file(allTables / "SpellRange.csv"));

    const Ran tables = OnArchive(archive, "tables");
    CheckExit(tables, 0);
    BOOST_TEST(Has(tables.out, "SpellRange"));
    BOOST_TEST(Has(tables.out, "from client.mpq"));

    const Ran describe = OnArchive(archive, "describe SpellRange");
    CheckExit(describe, 0);
    BOOST_TEST(Has(describe.out, "displayName"));
    CheckExit(OnArchive(archive, "describe NoSuchTable"), 2);

    const Ran sql = OnArchive(archive, "-q sql \"SELECT name FROM Spell WHERE id = 133\"");
    CheckExit(sql, 0);
    BOOST_TEST(Has(sql.out, "Fireball"));
    CheckExit(OnArchive(archive, "-q sql \"DROP TABLE Spell\""), 4);
    const fs::path script = folder / "запрос.sql";
    WriteText(script, "SELECT name FROM Spell WHERE id = 143;");
    const Ran sqlFile = OnArchive(archive, fmt::format("-q sql -f {}", Quoted(script)));
    CheckExit(sqlFile, 0);
    BOOST_TEST(Has(sqlFile.out, "Fireball"));
    CheckExit(OnArchive(archive, fmt::format("-q sql -f {}", Quoted(folder / "no such.sql"))), 2);
    const Ran repl = OnArchive(archive, "-q sql", "SELECT name FROM Spell WHERE id = 133;\n.quit\n");
    CheckExit(repl, 0);
    BOOST_TEST(Has(repl.out, "Fireball"));

    const Ran spell = OnArchive(archive, "spell 133");
    CheckExit(spell, 0);
    BOOST_TEST(Has(spell.out, "Fireball"));
    CheckExit(OnArchive(archive, "spell 133 --cond true"), 0);
    CheckExit(OnArchive(archive, "spell 133 --cond ture"), 1);
    CheckExit(OnArchive(archive, fmt::format("tables --wdb {}", Quoted(folder / "no cache.wdb"))), 0);
    CheckExit(OnArchive(archive, "spell 999999"), 2);

    const Ran probe = OnArchive(archive, "probe Interface\\Icons\\Spell_Fire.blp");
    CheckExit(probe, 0);
    BOOST_TEST(Field(probe.out, "format") == "BLP2 uncompressed BGRA");
    BOOST_TEST(Field(probe.out, "width") == "2");
    const fs::path blp = folder / "fire.blp", tga = folder / "fire.tga";
    CheckExit(OnArchive(archive, fmt::format("-q extract Interface\\Icons\\Spell_Fire.blp {}", Quoted(blp))), 0);
    CheckExit(Cli(fmt::format("-q convert {} {}", Quoted(blp), Quoted(tga))), 0);
    BOOST_TEST(fs::is_regular_file(tga));
    const fs::path png = folder / "fire.png";
    const Ran converted = OnArchive(archive, fmt::format("-q convert Interface\\Icons\\Spell_Fire.blp {}", Quoted(png)));
    CheckExit(converted, 0);
    BOOST_TEST(Has(converted.out, "fire.png"));
    mpq::Image fire;
    BOOST_TEST(mpq::DecodeImage("png", ReadDisk(png), fire));
    BOOST_TEST(fire.width == 2u);
    CheckExit(OnArchive(archive, fmt::format("-q convert Interface\\Icons\\Spell_Fire.blp {}", Quoted(png))), 1);
    CheckExit(OnArchive(archive, fmt::format("-q convert Interface\\Icons\\None.blp {}", Quoted(folder / "none.png"))), 2);
    CheckExit(OnArchive(archive, fmt::format("-q convert Interface\\Icons\\Spell_Fire.blp {} --replace --skip-mips 0", Quoted(png))), 0);
    CheckExit(OnArchive(archive, fmt::format("-q convert Interface\\Icons\\Spell_Fire.blp {} --replace --codec pcm", Quoted(png))), 1);
    const Ran bad = OnArchive(archive, "probe Interface\\Icons\\Bad.blp");
    CheckExit(bad, 4);
    BOOST_TEST(Has(bad.err, "Interface\\Icons\\Bad.blp: "));
    CheckExit(OnArchive(archive, "probe nothing.blp"), 2);

    const Ran enums = OnArchive(archive, "enums");
    CheckExit(enums, 1);
    BOOST_TEST(Has(enums.err, "unknown command: enums"));
}

BOOST_AUTO_TEST_CASE(tables_of_an_archive_without_them)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    const fs::path out = folder / "all";
    CheckExit(OnArchive(archive, fmt::format("dbc-all {}", Quoted(out))), 0);
    CheckExit(OnArchive(archive, "tables"), 0);
    CheckExit(OnArchive(archive, "spell 133"), 2);
    CheckExit(OnArchive(archive, "-q sql \"SELECT 1 AS one\""), 0);
    CheckExit(OnArchive(archive, "-q sql \"SELECT name FROM Spell\""), 4);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_source_options)

BOOST_AUTO_TEST_CASE(names_show_entries_without_writing_them)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteUnnamedArchive(archive);
    const std::vector<uint8_t> before = ReadDisk(archive);
    const fs::path first = folder / "имена первые.txt";
    const fs::path second = folder / "second.txt";
    WriteText(first, "first.txt\r\n");
    WriteText(second, "second.txt\r\nnot in the archive.txt\r\n");

    const Ran one = OnArchive(archive, fmt::format("entries --names-file {}", Quoted(first)));
    CheckExit(one, 0);
    BOOST_TEST(Has(one.out, "first.txt"));
    BOOST_TEST(!Has(one.out, "second.txt"));
    const Ran both = OnArchive(archive, fmt::format("info --names-file {} --names-file {}", Quoted(first), Quoted(second)));
    CheckExit(both, 0);
    BOOST_TEST(Field(both.out, "files") == "2");
    BOOST_TEST(Field(both.out, "unnamed") == "0");
    const Ran read = OnArchive(archive, fmt::format("--names-file {} read first.txt", Quoted(first)));
    CheckExit(read, 0);
    BOOST_TEST(read.out == "first");
    CheckExit(OnArchive(archive, fmt::format("verify --names-file {} --names-file {}", Quoted(first), Quoted(second))), 0);
    const Ran unpacked = OnArchive(archive, fmt::format("unpack {} --names-file {} --names-file {}", Quoted(folder / "out"), Quoted(first), Quoted(second)));
    CheckExit(unpacked, 0);
    BOOST_TEST(TextOf(folder / "out" / "second.txt") == "second");

    BOOST_TEST((ReadDisk(archive) == before));
    BOOST_TEST(Field(OnArchive(archive, "info").out, "unnamed") == "2");
    CheckExit(OnArchive(archive, fmt::format("info --names-file {}", Quoted(folder / "no such names.txt"))), 2);
}

BOOST_AUTO_TEST_CASE(patches_apply_in_their_order)
{
    const ByteVector before = NoiseBytes(8000);
    const ByteVector mid = PatchedVersion(before);
    const ByteVector last = PatchedVersion(mid);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    WriteArchiveFile(base, { { std::string(kWithPatch), before }, { "kept.txt", TextBytes("kept") } });
    const fs::path firstPatch = folder / "first patch.mpq";
    const fs::path secondPatch = folder / "second patch.mpq";
    WritePatchArchive(folder, firstPatch, before, mid);
    WritePatchArchive(folder, secondPatch, mid, last);

    BOOST_TEST((OnArchive(base, fmt::format("read {}", kWithPatch)).out == Text(before)));
    const Ran one = OnArchive(base, fmt::format("--patch {} read {}", Quoted(firstPatch), kWithPatch));
    CheckExit(one, 0);
    BOOST_TEST((one.out == Text(mid)));
    const Ran two = OnArchive(base, fmt::format("--patch {} --patch {} read {}", Quoted(firstPatch), Quoted(secondPatch), kWithPatch));
    CheckExit(two, 0);
    BOOST_TEST((two.out == Text(last)));
    const fs::path out = folder / "patched.bin";
    CheckExit(OnArchive(base, fmt::format("extract {} {} --patch {}", kWithPatch, Quoted(out), Quoted(firstPatch))), 0);
    BOOST_TEST((ReadDisk(out) == mid));
    const Ran unpacked = OnArchive(base, fmt::format("unpack {} --patch {}", Quoted(folder / "unpacked"), Quoted(firstPatch)));
    CheckExit(unpacked, 0);
    BOOST_TEST((ReadDisk(folder / "unpacked" / "dir" / "a.bin") == mid));

    CheckExit(OnArchive(base, fmt::format("--patch {} list", Quoted(folder / "no such patch.mpq"))), 2);
    const fs::path notArchive = folder / "no archive.bin";
    WriteText(notArchive, "no archive here");
    CheckExit(OnArchive(base, fmt::format("--patch {} list", Quoted(notArchive))), 4);
}

BOOST_AUTO_TEST_CASE(force_v1_and_no_header_search)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    const Ran forced = OnArchive(archive, "info --force-v1");
    CheckExit(forced, 0);
    BOOST_TEST(Field(forced.out, "format") == "1");
    BOOST_TEST(Field(forced.out, "read_only") == "true");
    BOOST_TEST(OnArchive(archive, "--force-v1 read a.txt").out == "a");

    const fs::path sfx = folder / "setup.exe";
    WriteDisk(sfx, Concatenated(ByteVector(0x200, 0x90), ReadDisk(archive)));
    CheckExit(OnArchive(sfx, "info"), 0);
    CheckExit(OnArchive(sfx, "info --no-header-search"), 4);
    CheckExit(OnArchive(archive, "info --no-header-search"), 0);
    CheckExit(OnArchive(archive, "list --no-header-search"), 0);
}

BOOST_AUTO_TEST_CASE(check_crc_fails_the_read_of_a_damaged_sector)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    const ByteVector noise = NoiseBytes(9000);
    WriteArchiveFile(archive, { { "a.bin", noise } });
    const Ran good = OnArchive(archive, "read a.bin --check-crc");
    CheckExit(good, 0);
    BOOST_TEST((good.out == Text(noise)));
    FlipDiskByte(archive, DiskOffsetOf(archive, std::span(noise).subspan(4096, 64)) + 10);
    CheckExit(OnArchive(archive, "read a.bin --check-crc"), 4);
    const Ran unchecked = OnArchive(archive, "read a.bin");
    CheckExit(unchecked, 0);
    BOOST_TEST((unchecked.out != Text(noise)));
}

BOOST_AUTO_TEST_CASE(stream_flags_read_their_containers)
{
    const ByteVector inner = CompressibleBytes(70000);
    TempFolder folder;
    const ByteVector flat = ArchiveBytes(folder, { { "dir\\inner.txt", inner } });

    const fs::path part = folder / "whole.MPQ.part";
    WriteDisk(part, PartContainer(flat, 0x1000));
    const Ran partInfo = OnArchive(part, "info --stream-part");
    CheckExit(partInfo, 0);
    BOOST_TEST(Field(partInfo.out, "files") == "1");
    BOOST_TEST(Field(partInfo.out, "read_only") == "true");
    BOOST_TEST((OnArchive(part, "read dir\\inner.txt --stream-part").out == Text(inner)));
    CheckExit(OnArchive(part, "verify --stream-part"), 0);

    const fs::path set = folder / "set.MPQ";
    WriteDisk(fs::path(set) += ".0", Block4FileOf(flat));
    const Ran setInfo = OnArchive(set, "info --stream-block4");
    CheckExit(setInfo, 0);
    BOOST_TEST(Field(setInfo.out, "files") == "1");
    BOOST_TEST((OnArchive(set, "read dir\\inner.txt --stream-block4").out == Text(inner)));

    const fs::path plain = folder / "flat-source.mpq";
    CheckExit(OnArchive(plain, "info --stream-part"), 4);
    CheckExit(OnArchive(plain, "info --stream-mpqe"), 4);
    CheckExit(OnArchive(plain, "info --stream-block4"), 2);
    CheckExit(OnArchive(plain, "info --stream-part --stream-mpqe"), 1);

    const fs::path copied = folder / "copied.mpq";
    CheckExit(OnArchive(copied, "-q create"), 0);
    const Ran fromPart = OnArchive(copied, fmt::format("copy {} --stream-part", Quoted(part)));
    CheckExit(fromPart, 0);
    BOOST_TEST(Field(fromPart.out, "added") == "1");
    BOOST_TEST((Stored(copied, "dir\\inner.txt") == Text(inner)));
    const fs::path copiedFromSet = folder / "copied from set.mpq";
    CheckExit(OnArchive(copiedFromSet, "-q create"), 0);
    CheckExit(OnArchive(copiedFromSet, fmt::format("copy {} --stream-block4", Quoted(set))), 0);
    BOOST_TEST((Stored(copiedFromSet, "dir\\inner.txt") == Text(inner)));
}

BOOST_AUTO_TEST_CASE(locale_picks_a_variant_on_an_archive_and_a_folder_on_a_client)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteLocaleArchive(archive);
    const fs::path out = folder / "out.txt";
    BOOST_TEST(OnArchive(archive, "read both.txt").out == "neutral");
    BOOST_TEST(OnArchive(archive, "read both.txt --locale neutral").out == "neutral");
    BOOST_TEST(OnArchive(archive, "read both.txt --locale ruRU").out == "russian");
    BOOST_TEST(OnArchive(archive, "--locale 0x419 read both.txt").out == "russian");
    BOOST_TEST(OnArchive(archive, "read both.txt --locale frFR").out == "neutral");
    BOOST_TEST(OnArchive(archive, "read only.txt --locale enUS").out == "english");
    const Ran otherLocale = OnArchive(archive, "read only.txt");
    CheckExit(otherLocale, 2);
    BOOST_TEST(Has(otherLocale.err, "not found: only.txt; it is there in enUS, choose with --locale"));
    CheckExit(OnArchive(archive, "read only.txt --locale frFR"), 2);
    BOOST_TEST(!Has(OnArchive(archive, "read nothing.txt").err, "--locale"));
    CheckExit(OnArchive(archive, "which only.txt"), 2);
    BOOST_TEST(Has(OnArchive(archive, "which only.txt").err, "enUS"));
    BOOST_TEST(Has(OnArchive(archive, fmt::format("extract only.txt {}", Quoted(out))).err, "enUS"));
    CheckExit(OnArchive(archive, fmt::format("extract both.txt {} --locale ruRU", Quoted(out))), 0);
    BOOST_TEST(TextOf(out) == "russian");
    CheckExit(OnArchive(archive, "list --locale nosuch"), 1);
    CheckExit(OnArchive(archive, "read both.txt --locale nosuch"), 1);
    CheckExit(OnArchive(archive, "verify --locale nosuch"), 1);
    CheckExit(OnArchive(archive, "info --locale nosuch"), 1);
    CheckExit(OnArchive(archive, "verify"), 0);

    const Ran client = Cli(fmt::format("{} --locale enUS info", Root()));
    CheckExit(client, 0);
    BOOST_TEST(Has(client.out, "locale: enUS"));
    CheckExit(Cli(fmt::format("{} --locale ruRU info", Root())), 1);
}

BOOST_AUTO_TEST_CASE(archive_options_are_not_for_a_client_nor_for_edits)
{
    const std::string client = Root();
    for (const char* option : { "--force-v1", "--no-header-search", "--check-crc", "--stream-part", "--stream-mpqe", "--stream-block4", "--names-file x", "--patch x" })
    {
        CheckExit(Cli(fmt::format("{} list {}", client, option)), 1);
        TempFolder folder;
        const fs::path archive = folder / "a.mpq";
        WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
        const std::vector<uint8_t> before = ReadDisk(archive);
        CheckExit(OnArchive(archive, fmt::format("remove a.txt {}", option)), 1);
        BOOST_TEST((ReadDisk(archive) == before));
    }
}

BOOST_AUTO_TEST_CASE(verify_refuses_the_options_it_would_not_look_at)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    for (std::string_view rest : { "verify --patch none.mpq", "--patch none.mpq verify", "verify --locale ruRU" })
    {
        const Ran ran = OnArchive(archive, rest);
        CheckExit(ran, 1);
        BOOST_TEST(Has(ran.err, "unexpected option"));
    }
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(a_chain_names_the_archive_that_changed_or_deleted_a_file)
{
    const ByteVector before = NoiseBytes(8000);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    WriteArchiveFile(base, { { std::string(kWithPatch), before }, { "kept.txt", TextBytes("kept") } });
    const fs::path patched = folder / "first patch.mpq";
    WritePatchArchive(folder, patched, before, PatchedVersion(before));
    const fs::path marked = folder / "marked.mpq";
    CheckExit(OnArchive(marked, "-q create"), 0);
    CheckExit(OnArchive(marked, fmt::format("-q mark-deleted {}", kWithPatch)), 0);

    const Ran which = OnArchive(base, fmt::format("--patch {} which {}", Quoted(patched), kWithPatch));
    CheckExit(which, 0);
    const std::vector<std::string> rows = LinesOf(which.out);
    BOOST_REQUIRE(rows.size() >= 3u);
    BOOST_TEST(Has(rows[1], "-> prio   1  first patch.mpq  (patch)"));
    BOOST_TEST(Has(rows[2], "prio   0  base.mpq"));
    BOOST_TEST(!Has(rows[2], "->"));

    const Ran untouched = OnArchive(base, fmt::format("--patch {} which kept.txt", Quoted(patched)));
    CheckExit(untouched, 0);
    BOOST_TEST(Has(LinesOf(untouched.out)[1], "-> prio   0  base.mpq"));

    const std::string chain = fmt::format("--patch {} --patch {}", Quoted(patched), Quoted(marked));
    for (const std::string command : { fmt::format("which {}", kWithPatch), fmt::format("read {}", kWithPatch) })
    {
        const Ran deleted = OnArchive(base, fmt::format("{} {}", chain, command));
        CheckExit(deleted, 2);
        BOOST_TEST(Has(deleted.err, fmt::format("{} is deleted by marked.mpq", kWithPatch)));
        BOOST_TEST(Has(deleted.err, "a copy remains in base.mpq"));
    }

    const fs::path noBase = folder / "no base.mpq";
    WriteArchiveFile(noBase, { { "kept.txt", TextBytes("kept") } });
    const Ran orphan = OnArchive(noBase, fmt::format("--patch {} which {}", Quoted(patched), kWithPatch));
    CheckExit(orphan, 2);
    BOOST_TEST(Has(orphan.err, "first patch.mpq has only a patch of it"));

    const Ran alone = OnArchive(base, "which absent.txt");
    CheckExit(alone, 2);
    BOOST_TEST(boost::algorithm::trim_copy(alone.err) == "not found: absent.txt");
}

BOOST_AUTO_TEST_CASE(a_patch_that_does_not_fit_is_named_as_the_reason)
{
    const ByteVector before = NoiseBytes(8000);
    const ByteVector mid = PatchedVersion(before);
    TempFolder folder;
    const fs::path base = folder / "base.mpq";
    WriteArchiveFile(base, { { std::string(kWithPatch), before }, { "kept.txt", TextBytes("kept") }, { "DBFilesClient\\A.dbc", before } });
    const fs::path later = folder / "later.mpq";
    WritePatchArchive(folder, later, mid, PatchedVersion(mid));
    const fs::path patchFile = folder / "dbc patch.bin";
    WriteDisk(patchFile, BsdiffPatch(mid, PatchedVersion(mid)));
    CheckExit(OnArchive(later, fmt::format("-q add-patch {} DBFilesClient\\A.dbc", Quoted(patchFile))), 0);

    const std::string chain = fmt::format("--patch {}", Quoted(later));
    const fs::path out = folder / "out.bin";
    for (const std::string command : { fmt::format("read {}", kWithPatch), fmt::format("extract {} {}", kWithPatch, Quoted(out)), fmt::format("probe {}", kWithPatch), std::string("dbc A") })
    {
        const Ran ran = OnArchive(base, fmt::format("{} {}", chain, command));
        CheckExit(ran, 4);
        BOOST_TEST(Has(ran.err, "does not fit"));
        BOOST_TEST(Has(ran.err, "missing"));
        BOOST_TEST(!Has(ran.err, "not found"));
    }
    BOOST_TEST(Has(OnArchive(base, fmt::format("{} describe A", chain)).err, "does not fit"));
    BOOST_TEST((OnArchive(base, fmt::format("{} read kept.txt", chain)).out == "kept"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_create)

BOOST_AUTO_TEST_CASE(every_format)
{
    TempFolder folder;
    const fs::path file = folder / "file.txt";
    WriteText(file, "file");
    for (const int format : { 1, 2, 3, 4 })
    {
        BOOST_TEST_CONTEXT("format " << format)
        {
            const fs::path archive = folder / fmt::format("format {}.mpq", format);
            const Ran created = OnArchive(archive, fmt::format("create --format {}", format));
            CheckExit(created, 0);
            BOOST_TEST(!Has(created.err, "the client does not read"));
            const Ran info = OnArchive(archive, "info");
            BOOST_TEST(Field(info.out, "format") == fmt::to_string(format));
            BOOST_TEST(Field(info.out, "het") == (format >= 3 ? "true" : "false"));
            BOOST_TEST(Field(info.out, "bet") == (format >= 3 ? "true" : "false"));

            const Ran added = OnArchive(archive, fmt::format("add {} --method zlib", Quoted(file)));
            CheckExit(added, 0);
            BOOST_TEST(!Has(added.err, "the client does not read"));
            BOOST_TEST(Stored(archive, "file.txt") == "file");
            CheckExit(OnArchive(archive, "remove file.txt"), 0);
            CheckExit(OnArchive(archive, fmt::format("add {}", Quoted(file))), 0);
            CheckExit(OnArchive(archive, "compact"), 0);
            BOOST_TEST(OnArchive(archive, "read file.txt").out == "file");
            CheckVerifies(archive);
            BOOST_TEST(Field(OnArchive(archive, "info").out, "format") == fmt::to_string(format));
        }
    }
}

BOOST_AUTO_TEST_CASE(sector_max_files_raw_chunk_attributes_listfile)
{
    TempFolder folder;
    const auto infoOf = [&](std::string_view options) {
        const fs::path archive = folder / "a.mpq";
        fs::remove(archive);
        const Ran created = OnArchive(archive, fmt::format("create {}", options));
        CheckExit(created, 0);
        return OnArchive(archive, "info").out;
    };
    BOOST_TEST(Field(infoOf(""), "sector") == "4096");
    BOOST_TEST(Field(infoOf(""), "listfile") == "true");
    BOOST_TEST(Field(infoOf(""), "attributes") == "crc32,filetime,md5");
    BOOST_TEST(Field(infoOf(""), "raw_chunk") == "0");
    BOOST_TEST(Field(infoOf("--sector 1024"), "sector") == "1024");
    BOOST_TEST(Field(infoOf("--sector 1048576"), "sector") == "1048576");
    BOOST_TEST(std::stoi(Field(infoOf("--max-files 1000"), "max_files")) >= 1000);
    BOOST_TEST(Field(infoOf("--format 4 --raw-chunk 4096"), "raw_chunk") == "4096");
    BOOST_TEST(Field(infoOf("--attributes crc32"), "attributes") == "crc32");
    BOOST_TEST(Field(infoOf("--attributes crc32,md5,patch-bit"), "attributes") == "crc32,md5,patch-bit");
    BOOST_TEST(Field(infoOf("--attributes none"), "attributes") == "none");
    BOOST_TEST(Field(infoOf("--no-listfile"), "listfile") == "false");

    const fs::path raw = folder / "raw.mpq";
    CheckExit(OnArchive(raw, "create --format 4 --raw-chunk 4096"), 0);
    const fs::path file = folder / "file.bin";
    const ByteVector noise = NoiseBytes(20000);
    WriteDisk(file, noise);
    CheckExit(OnArchive(raw, fmt::format("add {}", Quoted(file))), 0);
    CheckVerifies(raw);
    FlipDiskByte(raw, DiskOffsetOf(raw, std::span(noise).subspan(4096, 64)) + 10);
    const Ran damaged = OnArchive(raw, "verify");
    CheckExit(damaged, 4);
    BOOST_TEST(Has(damaged.out, "file.bin"));
}

BOOST_AUTO_TEST_CASE(every_option_with_a_wrong_value)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    for (const char* options : { "--format 0", "--format 5", "--format x", "--format", "--sector 512", "--sector 3000", "--sector 2097152", "--sector x", "--sector", "--max-files 0", "--max-files 524289", "--max-files x",
                                 "--max-files", "--raw-chunk 4096", "--format 3 --raw-chunk 4096", "--format 4 --raw-chunk 3000", "--raw-chunk x", "--raw-chunk", "--attributes x", "--attributes crc32,", "--attributes",
                                 "--bogus", "--method zlib", "--locale ruRU", "--allow-unnamed", "--names-file x", "--stream-part", "a.json b.json" })
    {
        CheckExit(OnArchive(archive, fmt::format("create {}", options)), 1);
        BOOST_TEST(!fs::exists(archive));
    }
}

BOOST_AUTO_TEST_CASE(replace_and_the_folder_of_the_archive)
{
    TempFolder folder;
    const fs::path archive = folder / "deep" / "er" / "a.mpq";
    CheckExit(OnArchive(archive, "create"), 0);
    BOOST_TEST(fs::is_regular_file(archive));
    const fs::path file = folder / "a.txt";
    WriteText(file, "a");
    CheckExit(OnArchive(archive, fmt::format("add {}", Quoted(file))), 0);

    const Ran again = OnArchive(archive, "create");
    CheckExit(again, 1);
    BOOST_TEST(Has(again.err, fmt::format("{} already exists", mpq::PathToUtf8(archive))));
    BOOST_TEST(Stored(archive, "a.txt") == "a");

    const Ran replaced = OnArchive(archive, "create --replace");
    CheckExit(replaced, 0);
    BOOST_TEST(Field(replaced.out, "files") == "0");
    BOOST_TEST(NamesIn(archive).empty());

    const fs::path notArchive = folder / "any file.bin";
    WriteText(notArchive, "any bytes");
    CheckExit(OnArchive(notArchive, "create"), 1);
    CheckExit(OnArchive(notArchive, "create --replace"), 0);
    BOOST_TEST(Field(OnArchive(notArchive, "info").out, "format") == "2");
    BOOST_TEST(NoWorkFiles(archive));
}

BOOST_AUTO_TEST_CASE(a_list_of_operations_goes_after_the_arguments_and_fails_as_a_whole)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    const fs::path list = folder / "list.json";

    CheckExit(OnArchive(archive, fmt::format("create {}", Quoted(folder / "no such list.json"))), 2);
    BOOST_TEST(!fs::exists(archive));

    WriteText(list, "[{ \"op\": \"nosuch\" }]");
    const Ran unknown = OnArchive(archive, fmt::format("create {}", Quoted(list)));
    CheckExit(unknown, 1);
    BOOST_TEST(Has(unknown.err, "operation 1"));
    BOOST_TEST(!fs::exists(archive));

    WriteText(list, "[]");
    const Ran empty = OnArchive(archive, fmt::format("create {}", Quoted(list)));
    CheckExit(empty, 0);
    BOOST_TEST(Field(empty.out, "files") == "0");
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_edit)

BOOST_AUTO_TEST_CASE(add_a_file_by_its_leaf_a_name_or_a_prefix)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    CheckExit(OnArchive(archive, "create"), 0);
    const fs::path file = folder / "file.txt";
    WriteText(file, "file");
    const fs::path empty = folder / "empty folder";
    fs::create_directories(empty);

    CheckExit(OnArchive(archive, fmt::format("add {}", Quoted(file))), 0);
    CheckExit(OnArchive(archive, fmt::format("add {} Dir\\exact.txt", Quoted(file))), 0);
    CheckExit(OnArchive(archive, fmt::format("add {} Prefix\\", Quoted(file))), 0);
    CheckExit(OnArchive(archive, fmt::format("add {} Slash/name.txt", Quoted(file))), 0);
    BOOST_TEST(NamesIn(archive) == "Dir\\exact.txt|file.txt|Prefix\\file.txt|Slash\\name.txt");

    const Ran replaced = OnArchive(archive, fmt::format("add {} FILE.TXT", Quoted(file)));
    CheckExit(replaced, 0);
    BOOST_TEST(Field(replaced.out, "replaced") == "1");
    BOOST_TEST(Field(replaced.out, "added") == "0");

    CheckExit(OnArchive(archive, fmt::format("add {} --mask \"*.txt\"", Quoted(file))), 1);
    CheckExit(OnArchive(archive, fmt::format("add {} --except \"*.txt\"", Quoted(file))), 1);
    CheckExit(OnArchive(archive, fmt::format("add {}", Quoted(folder / "no such file"))), 2);
    CheckExit(OnArchive(archive, fmt::format("add {}", Quoted(empty))), 2);
    for (const char* name : { "..\\x.txt", "a:b.txt", "NUL", "\"(listfile)\"", "File00000001.xxx", "bad.", "\\rooted.txt" })
    {
        const Ran refused = OnArchive(archive, fmt::format("add {} {}", Quoted(file), name));
        CheckExit(refused, 1);
    }
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(add_a_folder_with_masks_and_a_prefix)
{
    TempFolder folder;
    const fs::path work = folder / "work";
    WriteTree(work, { { "a.txt", TextBytes("a") }, { "b.dbc", TextBytes("b") }, { "Sub\\c.txt", TextBytes("c") }, { "Sub\\d.mp3", TextBytes("d") } });
    const fs::path archive = folder / "a.mpq";
    const auto fresh = [&] {
        CheckExit(OnArchive(archive, "-q create --replace"), 0);
    };

    fresh();
    CheckExit(OnArchive(archive, fmt::format("add {}", Quoted(work))), 0);
    BOOST_TEST(NamesIn(archive) == "a.txt|b.dbc|Sub\\c.txt|Sub\\d.mp3");

    fresh();
    CheckExit(OnArchive(archive, fmt::format("add {} Base", Quoted(work))), 0);
    BOOST_TEST(NamesIn(archive) == "Base\\a.txt|Base\\b.dbc|Base\\Sub\\c.txt|Base\\Sub\\d.mp3");

    fresh();
    CheckExit(OnArchive(archive, fmt::format("add {} Base\\ --mask \"*.txt\"", Quoted(work))), 0);
    BOOST_TEST(NamesIn(archive) == "Base\\a.txt|Base\\Sub\\c.txt");

    fresh();
    CheckExit(OnArchive(archive, fmt::format("add {} --except \"*.txt;Sub/\"", Quoted(work))), 0);
    BOOST_TEST(NamesIn(archive) == "b.dbc");

    fresh();
    CheckExit(OnArchive(archive, fmt::format("add {} --mask \"SUB\\*\" --except \"*.MP3\"", Quoted(work))), 0);
    BOOST_TEST(NamesIn(archive) == "Sub\\c.txt");

    fresh();
    const Ran nothing = OnArchive(archive, fmt::format("add {} --mask \"*.none\"", Quoted(work)));
    CheckExit(nothing, 0);
    BOOST_TEST(Field(nothing.out, "added") == "0");

    fresh();
    WriteText(work / "archive inside.mpq", "another archive");
    const fs::path inPlace = work / "self.mpq";
    CheckExit(OnArchive(inPlace, "-q create"), 0);
    CheckExit(OnArchive(inPlace, fmt::format("add {}", Quoted(work))), 0);
    BOOST_TEST(NamesIn(inPlace) == "a.txt|archive inside.mpq|b.dbc|Sub\\c.txt|Sub\\d.mp3");
}

BOOST_AUTO_TEST_CASE(add_with_a_method_a_locale_and_the_time_of_the_file)
{
    const ByteVector packable = CompressibleBytes(50000);
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    CheckExit(OnArchive(archive, "create"), 0);
    const fs::path file = folder / "file.bin";
    WriteDisk(file, packable);

    for (const char* method : { "stored", "zlib", "lzma", "bzip2", "pkware", "sparse", "sparse+zlib", "sparse+bzip2", "zlib-single", "lzma-single", "zlib-encrypted", "lzma-single-encrypted", "zlib-encrypted-v1", "zlib-nocrc", "0x22" })
    {
        const Ran added = OnArchive(archive, fmt::format("add {} m.bin --method {}", Quoted(file), method));
        CheckExit(added, 0);
        BOOST_TEST_INFO(method);
        BOOST_TEST((Stored(archive, "m.bin") == Text(packable)));
    }
    CheckExit(OnArchive(archive, fmt::format("add {} m.bin --method lzma-single-encrypted", Quoted(file))), 0);
    BOOST_TEST(WordOfEntryRow(OnArchive(archive, "entries").out, "m.bin", 4) == "lzma-single-encrypted");
    CheckVerifies(archive);

    const Ran warned = OnArchive(archive, fmt::format("-q add {} s.bin --method stored-encrypted", Quoted(file)));
    CheckExit(warned, 0);
    BOOST_TEST(Has(warned.err, "the client does not read method stored-encrypted"));
    BOOST_TEST(Has(warned.err, "warning: "));

    for (const char* method : { "nosuch", "zlib-", "-single", "0x04", "0x100", "huffman", "huffman-single" })
        CheckExit(OnArchive(archive, fmt::format("add {} x.bin --method {}", Quoted(file), method)), 1);

    const fs::path format1 = folder / "format 1.mpq";
    CheckExit(OnArchive(format1, "-q create --format 1"), 0);
    CheckExit(OnArchive(format1, fmt::format("add {} --method lzma", Quoted(file))), 1);
    CheckExit(OnArchive(format1, fmt::format("add {} --method huffman", Quoted(file))), 0);

    const Ran local = OnArchive(archive, fmt::format("add {} l.bin --locale ruRU", Quoted(file)));
    CheckExit(local, 0);
    BOOST_TEST(Has(local.err, "the client does not see entries of locale ruRU"));
    BOOST_TEST((Stored(archive, "l.bin", kRuRu) == Text(packable)));
    BOOST_TEST(WordOfEntryRow(OnArchive(archive, "entries").out, "l.bin", 1) == "ruRU");
    CheckExit(OnArchive(archive, fmt::format("add {} x.bin --locale nosuch", Quoted(file))), 1);

    const fs::path wave = folder / "sound.wav";
    WriteDisk(wave, PcmWave(2, 20000));
    CheckExit(OnArchive(archive, fmt::format("add {} --method wave", Quoted(wave))), 0);
    CheckExit(OnArchive(archive, fmt::format("add {} mono.wav --method wave-mono", Quoted(wave))), 1);
    CheckExit(OnArchive(archive, fmt::format("add {} no.wav --method wave", Quoted(file))), 1);
    CheckVerifies(archive);

    const std::string plain = EntryRow(OnArchive(archive, "entries").out, "m.bin");
    BOOST_TEST(!Has(plain, "Z"));
    fs::last_write_time(file, fs::file_time_type(fs::file_time_type::duration(133000000000000000ll)));
    CheckExit(OnArchive(archive, fmt::format("add {} dated.bin --keep-time", Quoted(file))), 0);
    BOOST_TEST(Has(EntryRow(OnArchive(archive, "entries").out, "dated.bin"), "2022-06-18T"));

    const fs::path format3 = folder / "format 3.mpq";
    CheckExit(OnArchive(format3, "-q create --format 3"), 0);
    CheckExit(OnArchive(format3, fmt::format("add {} --locale ruRU", Quoted(file))), 1);
}

BOOST_AUTO_TEST_CASE(add_patch)
{
    const ByteVector before = NoiseBytes(8000);
    const ByteVector after = PatchedVersion(before);
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    CheckExit(OnArchive(archive, "-q create"), 0);
    const fs::path patch = folder / "patch.bin";
    WriteDisk(patch, BsdiffPatch(before, after));

    const Ran added = OnArchive(archive, fmt::format("add-patch {} {}", Quoted(patch), kWithPatch));
    CheckExit(added, 0);
    BOOST_TEST(Field(added.out, "added") == "1");
    BOOST_TEST(Has(EntryRow(OnArchive(archive, "entries").out, kWithPatch), "patch"));

    const Ran local = OnArchive(archive, fmt::format("add-patch {} other.bin --locale ruRU", Quoted(patch)));
    CheckExit(local, 0);
    BOOST_TEST(Has(local.err, "locale ruRU"));
    BOOST_TEST(WordOfEntryRow(OnArchive(archive, "entries").out, "other.bin", 1) == "ruRU");

    const fs::path plain = folder / "plain.bin";
    WriteText(plain, "this is no patch");
    CheckExit(OnArchive(archive, fmt::format("add-patch {} x.bin", Quoted(plain))), 1);
    CheckExit(OnArchive(archive, fmt::format("add-patch {} x.bin", Quoted(folder / "no such file"))), 2);
    CheckExit(OnArchive(archive, fmt::format("add-patch {} x.bin --locale nosuch", Quoted(patch))), 1);
    CheckExit(OnArchive(archive, fmt::format("add-patch {} a:b.bin", Quoted(patch))), 1);
    CheckExit(OnArchive(archive, fmt::format("add-patch {} x.bin --method zlib", Quoted(patch))), 1);
}

BOOST_AUTO_TEST_CASE(copy_with_masks_a_method_a_locale_and_the_time)
{
    const ByteVector packable = CompressibleBytes(50000);
    TempFolder folder;
    const fs::path source = folder / "source.mpq";
    BuildArchive(source, Room(), [&](mpq::MpqArchive& archive) {
        AddBytes(archive, { "Textures\\a.blp" }, packable, "lzma-single");
        AddBytes(archive, { "Textures\\b.dat" }, TextBytes("b"));
        AddBytes(archive, { "Textures\\b.dat", kRuRu }, TextBytes("b in russian"));
        archive.AddFile({ "dated.txt" }, mpq::MemoryContent(TextBytes("dated")), mpq::ParseMethod("zlib"), 133000000000000000ull);
        archive.AddMarker({ "gone.txt" });
    });
    const fs::path target = folder / "target.mpq";
    const auto fresh = [&] {
        CheckExit(OnArchive(target, "-q create --replace"), 0);
    };

    fresh();
    const Ran all = OnArchive(target, fmt::format("copy {}", Quoted(source)));
    CheckExit(all, 0);
    BOOST_TEST(Field(all.out, "added") == "5");
    BOOST_TEST(Field(all.out, "markers") == "1");
    BOOST_TEST(MethodOf(target, "Textures\\a.blp") == "lzma-single");
    BOOST_TEST(Stored(target, "Textures\\b.dat", kRuRu) == "b in russian");
    BOOST_TEST(!Has(EntryRow(OnArchive(target, "entries").out, "dated.txt"), "Z"));
    CheckVerifies(target);

    fresh();
    CheckExit(OnArchive(target, fmt::format("copy {} \"Textures\\*\"", Quoted(source))), 0);
    BOOST_TEST(NamesIn(target) == "Textures\\a.blp|Textures\\b.dat|Textures\\b.dat");

    fresh();
    CheckExit(OnArchive(target, fmt::format("copy {} \"Textures/\" --except \"*.blp\"", Quoted(source))), 0);
    BOOST_TEST(NamesIn(target) == "Textures\\b.dat|Textures\\b.dat");

    fresh();
    const Ran method = OnArchive(target, fmt::format("copy {} \"*.blp\" --method zlib", Quoted(source)));
    CheckExit(method, 0);
    BOOST_TEST(MethodOf(target, "Textures\\a.blp") == "zlib");

    fresh();
    CheckExit(OnArchive(target, fmt::format("copy {} --locale ruRU", Quoted(source))), 0);
    BOOST_TEST(NamesIn(target) == "Textures\\b.dat");
    BOOST_TEST(Stored(target, "Textures\\b.dat", kRuRu) == "b in russian");

    fresh();
    CheckExit(OnArchive(target, fmt::format("copy {} dated.txt --keep-time", Quoted(source))), 0);
    BOOST_TEST(Has(EntryRow(OnArchive(target, "entries").out, "dated.txt"), "2022-"));

    fresh();
    const Ran nothing = OnArchive(target, fmt::format("copy {} \"*.none\"", Quoted(source)));
    CheckExit(nothing, 0);
    BOOST_TEST(Field(nothing.out, "added") == "0");

    const fs::path format1 = folder / "format 1.mpq";
    CheckExit(OnArchive(format1, "-q create --format 1"), 0);
    const Ran converted = OnArchive(format1, fmt::format("copy {} \"*.blp\"", Quoted(source)));
    CheckExit(converted, 0);
    BOOST_TEST(Field(converted.out, "converted") == "1");
    BOOST_TEST(MethodOf(format1, "Textures\\a.blp") == "zlib-single");

    CheckExit(OnArchive(target, fmt::format("copy {}", Quoted(target))), 1);
    CheckExit(OnArchive(target, fmt::format("copy {}", Quoted(folder / "no such.mpq"))), 2);
    CheckExit(OnArchive(target, fmt::format("copy {} --method nosuch", Quoted(source))), 1);
    CheckExit(OnArchive(target, fmt::format("copy {} --locale nosuch", Quoted(source))), 1);
    CheckExit(OnArchive(target, fmt::format("copy {} --mask x", Quoted(source))), 1);
    const fs::path notArchive = folder / "no archive.bin";
    WriteText(notArchive, "no archive here");
    CheckExit(OnArchive(target, fmt::format("copy {}", Quoted(notArchive))), 3);
}

BOOST_AUTO_TEST_CASE(copy_takes_the_options_of_its_source)
{
    const ByteVector before = NoiseBytes(8000);
    const ByteVector after = PatchedVersion(before);
    TempFolder folder;
    const fs::path target = folder / "target.mpq";
    const auto fresh = [&] {
        CheckExit(OnArchive(target, "-q create --replace"), 0);
    };

    const fs::path unnamed = folder / "unnamed.mpq";
    WriteUnnamedArchive(unnamed);
    fresh();
    CheckExit(OnArchive(target, fmt::format("copy {}", Quoted(unnamed))), 2);
    const fs::path names = folder / "names.txt";
    WriteText(names, "first.txt\r\n");
    const Ran named = OnArchive(target, fmt::format("copy {} --names-file {}", Quoted(unnamed), Quoted(names)));
    CheckExit(named, 0);
    BOOST_TEST(Field(named.out, "added") == "1");
    BOOST_TEST(Field(named.out, "skipped_unnamed") == "1");
    BOOST_TEST(Stored(target, "first.txt") == "first");

    const fs::path base = folder / "base.mpq";
    WriteArchiveFile(base, { { std::string(kWithPatch), before } });
    const fs::path patches = folder / "patches.mpq";
    WritePatchArchive(folder, patches, before, after);
    fresh();
    const Ran patched = OnArchive(target, fmt::format("copy {} --patch {}", Quoted(base), Quoted(patches)));
    CheckExit(patched, 0);
    BOOST_TEST((Stored(target, kWithPatch) == Text(after)));
    CheckVerifies(target);

    fresh();
    const Ran carried = OnArchive(target, fmt::format("copy {}", Quoted(patches)));
    CheckExit(carried, 0);
    BOOST_TEST(Field(carried.out, "skipped_patch") == "0");
    BOOST_TEST(Has(EntryRow(OnArchive(target, "entries").out, kWithPatch), "patch"));

    fresh();
    CheckExit(OnArchive(target, fmt::format("copy {} --force-v1", Quoted(base))), 0);
    BOOST_TEST((Stored(target, kWithPatch) == Text(before)));

    const fs::path sfx = folder / "setup.exe";
    WriteDisk(sfx, Concatenated(ByteVector(0x200, 0x90), ReadDisk(base)));
    fresh();
    CheckExit(OnArchive(target, fmt::format("copy {} --no-header-search", Quoted(sfx))), 3);
    CheckExit(OnArchive(target, fmt::format("copy {}", Quoted(sfx))), 0);
    fresh();
    CheckExit(OnArchive(target, fmt::format("copy {} --check-crc", Quoted(base))), 0);
    CheckExit(OnArchive(target, fmt::format("copy {} --stream-part --stream-mpqe", Quoted(base))), 1);
}

BOOST_AUTO_TEST_CASE(copy_can_leave_out_what_does_not_read)
{
    TempFolder folder;
    const fs::path source = folder / "damaged.mpq";
    WriteDamagedArchive(source);
    const fs::path target = folder / "target.mpq";
    WriteArchiveFile(target, { { std::string(kDamagedFile), TextBytes("what was there") } });
    const std::vector<uint8_t> before = ReadDisk(target);

    const Ran stopped = OnArchive(target, fmt::format("copy {}", Quoted(source)));
    CheckExit(stopped, 3);
    BOOST_TEST(Has(stopped.err, "cannot read a.bin"));
    BOOST_TEST((ReadDisk(target) == before));

    const Ran saved = OnArchive(target, fmt::format("-q copy {} --skip-unreadable", Quoted(source)));
    CheckExit(saved, 0);
    BOOST_TEST(Field(saved.out, "skipped_unreadable") == "1");
    BOOST_TEST(Field(saved.out, "added") == "1");
    BOOST_TEST(Has(saved.err, "warning: skipped: cannot read a.bin"));
    BOOST_TEST(Stored(target, kDamagedFile) == "what was there");
    BOOST_TEST(Stored(target, "b.txt") == "b");

    const std::vector<uint8_t> added = ReadDisk(target);
    const fs::path file = folder / "file.txt";
    WriteText(file, "x");
    CheckExit(OnArchive(target, fmt::format("add {} --skip-unreadable", Quoted(file))), 1);
    CheckExit(OnArchive(target, "remove b.txt --skip-unreadable"), 1);
    BOOST_TEST((ReadDisk(target) == added));
}

BOOST_AUTO_TEST_CASE(an_edit_of_an_archive_with_entries_without_names_warns_about_their_numbers)
{
    constexpr std::string_view kWarning = "saving renumbers the aliases";
    TempFolder folder;
    const fs::path file = folder / "file.txt";
    WriteText(file, "x");

    const fs::path unnamed = folder / "unnamed.mpq";
    WriteUnnamedArchive(unnamed);
    const Ran warned = OnArchive(unnamed, fmt::format("-q add {} --allow-unnamed", Quoted(file)));
    CheckExit(warned, 0);
    BOOST_TEST(Has(warned.err, kWarning));
    BOOST_TEST(Has(warned.err, "entries --unnamed"));

    const fs::path named = folder / "named.mpq";
    WriteArchiveFile(named, { { "a.txt", TextBytes("a") } });
    BOOST_TEST(!Has(OnArchive(named, fmt::format("-q add {} --allow-unnamed", Quoted(file))).err, kWarning));
}

BOOST_AUTO_TEST_CASE(remove_with_masks_and_a_locale)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    const auto refill = [&] {
        fs::remove(archive);
        BuildArchive(archive, Room(), [](mpq::MpqArchive& mpqArchive) {
            AddBytes(mpqArchive, { "a.txt" }, TextBytes("a"));
            AddBytes(mpqArchive, { "b.txt" }, TextBytes("b"));
            AddBytes(mpqArchive, { "c.dat" }, TextBytes("c"));
            AddBytes(mpqArchive, { "c.dat", kRuRu }, TextBytes("c in russian"));
            AddBytes(mpqArchive, { "Dir\\d.txt" }, TextBytes("d"));
            mpqArchive.AddMarker({ "gone.txt" });
        });
    };

    refill();
    const Ran semicolons = OnArchive(archive, "remove \"a.txt;b.txt\"");
    CheckExit(semicolons, 0);
    BOOST_TEST(Field(semicolons.out, "removed") == "2");
    BOOST_TEST(NamesIn(archive) == "c.dat|c.dat|Dir\\d.txt|gone.txt");

    refill();
    const Ran allLocales = OnArchive(archive, "remove c.dat");
    CheckExit(allLocales, 0);
    BOOST_TEST(Field(allLocales.out, "removed") == "2");

    refill();
    const Ran oneLocale = OnArchive(archive, "remove c.dat --locale ruRU");
    CheckExit(oneLocale, 0);
    BOOST_TEST(Field(oneLocale.out, "removed") == "1");
    BOOST_TEST(Stored(archive, "c.dat") == "c");

    refill();
    CheckExit(OnArchive(archive, "remove Dir/"), 0);
    BOOST_TEST(!Has(NamesIn(archive), "Dir"));
    CheckExit(OnArchive(archive, "remove gone.txt"), 0);
    BOOST_TEST(!Has(NamesIn(archive), "gone.txt"));
    CheckExit(OnArchive(archive, "remove \"*.none\""), 2);
    CheckExit(OnArchive(archive, "remove \"(listfile)\""), 2);
    CheckExit(OnArchive(archive, "remove a.txt --locale ruRU"), 2);
    CheckExit(OnArchive(archive, "remove a.txt --locale nosuch"), 1);
    BOOST_TEST(Stored(archive, "a.txt") == "a");
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(rename_an_entry_a_folder_and_a_locale)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    BuildArchive(archive, Room(), [](mpq::MpqArchive& mpqArchive) {
        AddBytes(mpqArchive, { "a.txt" }, TextBytes("a"));
        AddBytes(mpqArchive, { "taken.txt" }, TextBytes("taken"));
        AddBytes(mpqArchive, { "both.txt" }, TextBytes("neutral"));
        AddBytes(mpqArchive, { "both.txt", kRuRu }, TextBytes("russian"));
        AddBytes(mpqArchive, { "Dir\\one.txt" }, TextBytes("one"));
        mpqArchive.AddMarker({ "Dir\\gone.txt" });
    });
    CheckExit(OnArchive(archive, "rename a.txt b.txt"), 0);
    BOOST_TEST(Stored(archive, "b.txt") == "a");
    CheckExit(OnArchive(archive, "rename both.txt russian.txt --locale ruRU"), 0);
    BOOST_TEST(Stored(archive, "russian.txt", kRuRu) == "russian");
    BOOST_TEST(Stored(archive, "both.txt") == "neutral");

    const Ran moved = OnArchive(archive, "rename Dir\\ New/");
    CheckExit(moved, 0);
    BOOST_TEST(Field(moved.out, "renamed") == "2");
    BOOST_TEST(Stored(archive, "New\\one.txt") == "one");
    BOOST_TEST(Has(NamesIn(archive), "New\\gone.txt"));

    CheckExit(OnArchive(archive, "rename b.txt taken.txt"), 1);
    CheckExit(OnArchive(archive, "rename b.txt TAKEN.TXT"), 1);
    CheckExit(OnArchive(archive, "rename b.txt New\\"), 1);
    CheckExit(OnArchive(archive, "rename New\\ other.txt"), 1);
    CheckExit(OnArchive(archive, "rename New\\ New\\Sub\\"), 1);
    CheckExit(OnArchive(archive, "rename b.txt a:b.txt"), 1);
    CheckExit(OnArchive(archive, "rename nothing.txt c.txt"), 2);
    CheckExit(OnArchive(archive, "rename \"(listfile)\" c.txt"), 2);
    CheckExit(OnArchive(archive, "rename b.txt c.txt --locale nosuch"), 1);
    BOOST_TEST(Stored(archive, "b.txt") == "a");
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(mark_deleted_counts_and_a_locale)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });

    const Ran overFile = OnArchive(archive, "mark-deleted a.txt");
    CheckExit(overFile, 0);
    BOOST_TEST(Field(overFile.out, "replaced") == "1");
    BOOST_TEST(Field(overFile.out, "markers") == "1");
    CheckExit(OnArchive(archive, "read a.txt"), 2);

    const Ran onEmpty = OnArchive(archive, "mark-deleted b.txt");
    CheckExit(onEmpty, 0);
    BOOST_TEST(Field(onEmpty.out, "added") == "1");

    const fs::path file = folder / "a.txt";
    WriteText(file, "again");
    const Ran fileOverMarker = OnArchive(archive, fmt::format("add {}", Quoted(file)));
    CheckExit(fileOverMarker, 0);
    BOOST_TEST(Field(fileOverMarker.out, "replaced") == "1");

    const Ran local = OnArchive(archive, "mark-deleted c.txt --locale ruRU");
    CheckExit(local, 0);
    BOOST_TEST(WordOfEntryRow(OnArchive(archive, "entries").out, "c.txt", 1) == "ruRU");
    CheckExit(OnArchive(archive, "mark-deleted c.txt --locale nosuch"), 1);
    CheckExit(OnArchive(archive, "mark-deleted a:b.txt"), 1);
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(set_method_with_masks_and_a_locale)
{
    const ByteVector packable = CompressibleBytes(50000);
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    BuildArchive(archive, Room(), [&](mpq::MpqArchive& mpqArchive) {
        AddBytes(mpqArchive, { "a.dbc" }, packable);
        AddBytes(mpqArchive, { "b.dbc" }, packable);
        AddBytes(mpqArchive, { "b.dbc", kRuRu }, packable);
        mpqArchive.AddMarker({ "gone.dbc" });
    });
    const Ran changed = OnArchive(archive, "set-method b.dbc lzma --locale ruRU");
    CheckExit(changed, 0);
    BOOST_TEST(Field(changed.out, "recompressed") == "1");
    BOOST_TEST(MethodOf(archive, "b.dbc", kRuRu) == "lzma");
    BOOST_TEST(MethodOf(archive, "b.dbc") == "zlib");

    const Ran all = OnArchive(archive, "set-method \"*.dbc\" zlib-encrypted");
    CheckExit(all, 0);
    BOOST_TEST(Field(all.out, "recompressed") == "3");
    BOOST_TEST(MethodOf(archive, "a.dbc") == "zlib-encrypted");
    const Ran same = OnArchive(archive, "set-method \"*.dbc\" zlib-encrypted");
    CheckExit(same, 0);
    BOOST_TEST(Field(same.out, "recompressed") == "0");
    CheckExit(OnArchive(archive, "set-method \"*.none\" zlib"), 2);
    CheckExit(OnArchive(archive, "set-method a.dbc nosuch"), 1);
    CheckExit(OnArchive(archive, "set-method a.dbc zlib --locale nosuch"), 1);
    BOOST_TEST((Stored(archive, "a.dbc") == Text(packable)));
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(set_locale)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    const Ran warned = OnArchive(archive, "-q set-locale a.txt neutral ruRU");
    CheckExit(warned, 0);
    BOOST_TEST(Has(warned.err, "locale ruRU"));
    BOOST_TEST(WordOfEntryRow(OnArchive(archive, "entries").out, "a.txt", 1) == "ruRU");
    BOOST_TEST(Stored(archive, "a.txt", kRuRu) == "a");
    CheckExit(OnArchive(archive, "set-locale a.txt ruRU 0x409"), 0);
    BOOST_TEST(WordOfEntryRow(OnArchive(archive, "entries").out, "a.txt", 1) == "enUS");
    CheckExit(OnArchive(archive, "set-locale a.txt nosuch ruRU"), 1);
    CheckExit(OnArchive(archive, "set-locale a.txt enUS nosuch"), 1);
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(set_attributes)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    CheckExit(OnArchive(archive, "set-attributes crc32"), 0);
    BOOST_TEST(Field(OnArchive(archive, "info").out, "attributes") == "crc32");
    CheckExit(OnArchive(archive, "set-attributes crc32,filetime,md5,patch-bit"), 0);
    BOOST_TEST(Field(OnArchive(archive, "info").out, "attributes") == "crc32,filetime,md5,patch-bit");
    CheckExit(OnArchive(archive, "set-attributes none"), 0);
    BOOST_TEST(Field(OnArchive(archive, "info").out, "attributes") == "none");
    CheckExit(OnArchive(archive, "set-attributes nosuch"), 1);
    CheckExit(OnArchive(archive, "set-attributes crc32,"), 1);
    CheckVerifies(archive);

    const fs::path bare = folder / "bare.mpq";
    CheckExit(OnArchive(bare, "-q create --attributes none"), 0);
    CheckExit(OnArchive(bare, "set-attributes crc32"), 1);
}

BOOST_AUTO_TEST_CASE(set_max_files)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") }, { "b.txt", TextBytes("b") } });
    CheckExit(OnArchive(archive, "set-max-files 1000"), 0);
    BOOST_TEST(std::stoi(Field(OnArchive(archive, "info").out, "max_files")) >= 1000);
    BOOST_TEST(Stored(archive, "a.txt") == "a");
    CheckExit(OnArchive(archive, "set-max-files 1"), 1);
    CheckExit(OnArchive(archive, "set-max-files many"), 1);
    CheckExit(OnArchive(archive, "set-max-files -5"), 1);
    CheckExit(OnArchive(archive, "set-max-files 524289"), 1);
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(sign_then_verify_and_sign_again_on_save)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    BOOST_TEST(Field(OnArchive(archive, "info").out, "signature") == "none");
    CheckExit(OnArchive(archive, "sign"), 0);
    BOOST_TEST(Field(OnArchive(archive, "info").out, "signature") == "weak");
    BOOST_TEST(Field(OnArchive(archive, "verify").out, "signature") == "weak-valid");
    CheckVerifies(archive);

    const fs::path file = folder / "b.txt";
    WriteText(file, "b");
    CheckExit(OnArchive(archive, fmt::format("add {}", Quoted(file))), 0);
    BOOST_TEST(Field(OnArchive(archive, "verify").out, "signature") == "weak-valid");
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(compact_removes_what_is_left_behind)
{
    const ByteVector noise = NoiseBytes(100000);
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "first.bin", noise }, { "second.txt", TextBytes("second") } });
    CheckExit(OnArchive(archive, "remove first.bin"), 0);
    const uint64_t before = fs::file_size(archive);
    const Ran compacted = OnArchive(archive, "compact");
    CheckExit(compacted, 0);
    const uint64_t after = fs::file_size(archive);
    BOOST_TEST(after < before);
    BOOST_TEST(Field(compacted.out, "bytes") == fmt::to_string(after));
    BOOST_TEST(Stored(archive, "second.txt") == "second");
    CheckExit(OnArchive(archive, "compact"), 0);
    BOOST_TEST(fs::file_size(archive) == after);
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(merge_names)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteUnnamedArchive(archive);
    const fs::path names = folder / "имена.txt";

    WriteText(names, "first.txt\r\nnot in the archive.txt\r\n");
    const Ran half = OnArchive(archive, fmt::format("-q merge-names {}", Quoted(names)));
    CheckExit(half, 0);
    BOOST_TEST(Field(half.out, "accepted") == "1");
    BOOST_TEST(Field(half.out, "dropped") == "1");
    BOOST_TEST(Field(half.out, "left_unnamed") == "1");
    BOOST_TEST(Field(half.out, "changed") == "true");
    BOOST_TEST(Has(half.err, "warning: "));
    BOOST_TEST(Has(half.err, "stops seeing 1 entry"));
    BOOST_TEST(Field(OnArchive(archive, "info").out, "unnamed") == "1");

    WriteText(names, "\xEF\xBB\xBFsecond.txt\n");
    CheckExit(OnArchive(archive, fmt::format("merge-names {} --allow-unnamed", Quoted(names))), 1);
    BOOST_TEST(Field(OnArchive(archive, "info").out, "unnamed") == "1");
    const Ran rest = OnArchive(archive, fmt::format("merge-names {}", Quoted(names)));
    CheckExit(rest, 0);
    BOOST_TEST(Field(rest.out, "left_unnamed") == "0");
    BOOST_TEST(Field(OnArchive(archive, "info").out, "unnamed") == "0");
    BOOST_TEST(Stored(archive, "second.txt") == "second");
    CheckVerifies(archive);

    const uint64_t size = fs::file_size(archive);
    const Ran same = OnArchive(archive, fmt::format("merge-names {}", Quoted(names)));
    CheckExit(same, 0);
    BOOST_TEST(Field(same.out, "changed") == "false");
    BOOST_TEST(fs::file_size(archive) == size);

    WriteText(names, "nothing like it.txt\n");
    CheckExit(OnArchive(archive, fmt::format("merge-names {}", Quoted(names))), 2);
    CheckExit(OnArchive(archive, fmt::format("merge-names {}", Quoted(folder / "no such names.txt"))), 2);
    CheckExit(OnArchive(archive, fmt::format("merge-names {} --mask x", Quoted(names))), 1);
}

BOOST_AUTO_TEST_CASE(allow_unnamed_on_every_edit)
{
    TempFolder folder;
    const fs::path file = folder / "file.txt";
    WriteText(file, "file");
    const fs::path list = folder / "list.json";
    WriteText(list, "[]");
    const fs::path archive = folder / "a.mpq";
    const std::vector<std::string> commands = { fmt::format("add {}", Quoted(file)), "mark-deleted gone.txt", "set-locale nothing.txt neutral ruRU", "set-attributes crc32", "set-max-files 100", "sign", fmt::format("edit {}", Quoted(list)) };
    for (const std::string& command : commands)
    {
        BOOST_TEST_CONTEXT(command)
        {
            fs::remove(archive);
            WriteUnnamedArchive(archive);
            const std::vector<uint8_t> before = ReadDisk(archive);
            const Ran refused = OnArchive(archive, command);
            CheckExit(refused, 3);
            BOOST_TEST(Has(refused.err, "have no name"));
            BOOST_TEST((ReadDisk(archive) == before));
        }
    }
    for (const std::string& command : { commands[0], commands[1], commands[3], commands[5], commands[6] })
    {
        BOOST_TEST_CONTEXT(command)
        {
            fs::remove(archive);
            WriteUnnamedArchive(archive);
            const Ran allowed = OnArchive(archive, fmt::format("-q {} --allow-unnamed", command));
            CheckExit(allowed, 0);
            BOOST_TEST(Has(allowed.err, "has no (listfile): a new name stays out of any list"));
        }
    }

    fs::remove(archive);
    WriteUnnamedArchive(archive);
    CheckExit(OnArchive(archive, "compact --allow-unnamed"), 3);
    CheckExit(OnArchive(archive, "set-max-files 100 --allow-unnamed"), 3);
    CheckExit(OnArchive(archive, "remove \"*.none\" --allow-unnamed"), 2);
    CheckExit(OnArchive(archive, fmt::format("copy {} --allow-unnamed", Quoted(file))), 3);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_edit_list)

BOOST_AUTO_TEST_CASE(relative_paths_count_from_the_folder_of_the_file_and_a_bom_is_skipped)
{
    TempFolder folder;
    const fs::path place = folder / "папка списка";
    WriteTree(place, { { "данные\\файл.txt", TextBytes("файл") }, { "single.txt", TextBytes("single") } });
    WriteArchiveFile(place / "source.mpq", { { "copied.txt", TextBytes("copied") } });
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "old.txt", TextBytes("old") }, { "marked.txt", TextBytes("marked") }, { "renamed.txt", TextBytes("renamed") }, { "packed.txt", CompressibleBytes(9000) } });
    const fs::path list = place / "операции.json";
    WriteText(list, "\xEF\xBB\xBF[\n"
                    "  { \"op\": \"remove\", \"mask\": \"old.txt\" },\n"
                    "  { \"op\": \"add\", \"file\": \"данные\", \"name\": \"Папка\\\\\" },\n"
                    "  { \"op\": \"add\", \"file\": \"single.txt\", \"name\": \"one.txt\", \"method\": \"stored\" },\n"
                    "  { \"op\": \"copy\", \"from\": \"source.mpq\" },\n"
                    "  { \"op\": \"mark-deleted\", \"name\": \"marked.txt\" },\n"
                    "  { \"op\": \"rename\", \"old\": \"renamed.txt\", \"new\": \"new name.txt\" },\n"
                    "  { \"op\": \"set-method\", \"mask\": \"packed.txt\", \"method\": \"lzma\" },\n"
                    "  { \"op\": \"set-max-files\", \"count\": 100 },\n"
                    "  { \"op\": \"sign\" },\n"
                    "  { \"op\": \"compact\" }\n"
                    "]\n");
    const Ran ran = CliIn(folder.Path(), fmt::format("a.mpq edit {}", Quoted(list)));
    CheckExit(ran, 0);
    BOOST_TEST(Field(ran.out, "removed") == "1");
    BOOST_TEST(Field(ran.out, "added") == "3");
    BOOST_TEST(Field(ran.out, "replaced") == "1");
    BOOST_TEST(Field(ran.out, "renamed") == "1");
    BOOST_TEST(Field(ran.out, "recompressed") == "1");
    BOOST_TEST(Stored(archive, "Папка\\файл.txt") == "файл");
    BOOST_TEST(MethodOf(archive, "one.txt") == "stored");
    BOOST_TEST(Stored(archive, "copied.txt") == "copied");
    BOOST_TEST(Stored(archive, "new name.txt") == "renamed");
    BOOST_TEST(MethodOf(archive, "packed.txt") == "lzma");
    CheckVerifies(archive);
    BOOST_TEST(Field(OnArchive(archive, "verify").out, "signature") == "weak-valid");
}

BOOST_AUTO_TEST_CASE(a_relative_list_counts_its_paths_from_its_own_folder_not_from_the_current_one)
{
    TempFolder folder;
    WriteTree(folder / "lists", { { "data\\file.txt", TextBytes("near the list") } });
    WriteTree(folder.Path(), { { "data\\file.txt", TextBytes("near the current folder") } });
    WriteArchiveFile(folder / "lists" / "source.mpq", { { "copied.txt", TextBytes("copied") } });
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "old.txt", TextBytes("old") } });
    WriteText(folder / "lists" / "ops.json", "[ { \"op\": \"add\", \"file\": \"data\\\\file.txt\", \"name\": \"file.txt\" }, { \"op\": \"copy\", \"from\": \"source.mpq\" } ]");

    const Ran ran = CliIn(folder.Path(), "a.mpq edit lists\\ops.json");
    CheckExit(ran, 0);
    BOOST_TEST(Field(ran.out, "added") == "2");
    BOOST_TEST(Stored(archive, "file.txt") == "near the list");
    BOOST_TEST(Stored(archive, "copied.txt") == "copied");

    WriteText(folder / "lists" / "missing.json", "[ { \"op\": \"add\", \"file\": \"only-in-the-current-folder.txt\" } ]");
    WriteText(folder / "only-in-the-current-folder.txt", "x");
    CheckExit(CliIn(folder.Path(), "a.mpq edit lists\\missing.json"), 2);
}

BOOST_AUTO_TEST_CASE(an_error_in_the_last_operation_changes_nothing)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") }, { "b.txt", TextBytes("b") } });
    const std::vector<uint8_t> before = ReadDisk(archive);
    const fs::path list = folder / "list.json";

    struct Failing
    {
        std::string_view last;
        int code;
        std::string_view message;
    };
    const Failing kFailing[] = {
        { "{ \"op\": \"remove\", \"mask\": \"*.none\" }", 2, "operation 3: nothing matches" },
        { "{ \"op\": \"rename\", \"old\": \"none.txt\", \"new\": \"c.txt\" }", 2, "operation 3: nothing to rename" },
        { "{ \"op\": \"rename\", \"old\": \"a.txt\", \"new\": \"new.txt\" }", 1, "operation 3: new.txt: the name is taken" },
        { "{ \"op\": \"mark-deleted\", \"name\": \"a:b.txt\" }", 1, "operation 3: a:b.txt" },
        { "{ \"op\": \"add\", \"file\": \"no such file\" }", 2, "operation 3: no file or folder" },
        { "{ \"op\": \"set-method\", \"mask\": \"a.txt\", \"method\": \"nosuch\" }", 1, "operation 3: unknown method" },
        { "{ \"op\": \"nosuch\" }", 1, "operation 3: unknown operation" },
        { "{ \"op\": \"remove\", \"mask\": \"a.txt\", \"extra\": 1 }", 1, "operation 3: operation remove has no field extra" },
        { "{ \"op\": \"set-max-files\", \"count\": 1 }", 1, "operation 3" },
        { "{ \"op\": \"set-max-files\", \"count\": \"many\" }", 1, "operation 3: field count" },
    };
    for (const Failing& failing : kFailing)
    {
        BOOST_TEST_CONTEXT(failing.last)
        {
            WriteText(list, fmt::format("[{{ \"op\": \"remove\", \"mask\": \"b.txt\" }}, {{ \"op\": \"mark-deleted\", \"name\": \"new.txt\" }}, {}]", failing.last));
            const Ran ran = OnArchive(archive, fmt::format("edit {}", Quoted(list)));
            CheckExit(ran, failing.code);
            BOOST_TEST(Has(ran.err, failing.message));
            BOOST_TEST(ran.out.empty());
            BOOST_TEST((ReadDisk(archive) == before));
            BOOST_TEST(NoWorkFiles(archive));
        }
    }

    for (const std::string_view broken : { "{ not json", "{ \"op\": \"compact\" }", "42" })
    {
        WriteText(list, broken);
        CheckExit(OnArchive(archive, fmt::format("edit {}", Quoted(list))), 1);
        BOOST_TEST((ReadDisk(archive) == before));
    }

    WriteText(list, "[]");
    const Ran empty = OnArchive(archive, fmt::format("edit {}", Quoted(list)));
    CheckExit(empty, 0);
    BOOST_TEST(Field(empty.out, "files") == "2");
    BOOST_TEST((ReadDisk(archive) == before));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_text_and_quoting)

BOOST_AUTO_TEST_CASE(stdout_has_the_result_and_stderr_the_rest)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    const fs::path file = folder / "file.txt";
    WriteText(file, "file");

    const Ran created = OnArchive(archive, "create");
    CheckExit(created, 0);
    BOOST_TEST(Has(created.out, "added: 0"));
    BOOST_TEST(Has(created.out, "bytes: "));
    BOOST_TEST(!Has(created.out, "warnings"));
    BOOST_TEST(!Has(created.out, "save:"));
    BOOST_TEST(Has(created.err, "save:"));

    const Ran added = OnArchive(archive, fmt::format("add {}", Quoted(file)));
    CheckExit(added, 0);
    for (const char* field : { "added", "replaced", "removed", "renamed", "recompressed", "converted", "skipped_unnamed", "skipped_patch", "files", "markers", "bytes" })
        BOOST_TEST(Field(added.out, field) != fmt::format("<no {}>", field));
    BOOST_TEST(Has(added.err, "copy archive:"));
    BOOST_TEST(!Has(added.err, "added:"));

    const Ran failed = OnArchive(archive, "remove nothing.txt");
    CheckExit(failed, 2);
    BOOST_TEST(failed.out.empty());
    BOOST_TEST(Has(failed.err, "nothing matches: nothing.txt"));

    const Ran read = OnArchive(archive, "list");
    BOOST_TEST(Has(read.out, "file.txt"));
    BOOST_TEST(!Has(read.out, "file(s)"));
    BOOST_TEST(Has(read.err, "1 file(s)"));
}

BOOST_AUTO_TEST_CASE(quiet_takes_away_the_progress_and_leaves_warnings_and_errors)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    const fs::path file = folder / "file.txt";
    WriteText(file, "file");

    for (const char* quiet : { "-q", "--quiet" })
    {
        const Ran created = OnArchive(archive, fmt::format("create --replace {}", quiet));
        CheckExit(created, 0);
        BOOST_TEST(created.err.empty());
        BOOST_TEST(Has(created.out, "added: 0"));

        const Ran added = OnArchive(archive, fmt::format("{} add {}", quiet, Quoted(file)));
        CheckExit(added, 0);
        BOOST_TEST(added.err.empty());

        const Ran warned = OnArchive(archive, fmt::format("add {} w.txt --method stored-encrypted {}", Quoted(file), quiet));
        CheckExit(warned, 0);
        BOOST_TEST(Has(warned.err, "warning: the client does not read method stored-encrypted"));
        BOOST_TEST(!Has(warned.err, "save:"));

        const Ran failed = OnArchive(archive, fmt::format("remove nothing.txt {}", quiet));
        CheckExit(failed, 2);
        BOOST_TEST(Has(failed.err, "nothing matches"));

        const Ran verified = OnArchive(archive, fmt::format("verify {}", quiet));
        CheckExit(verified, 0);
        BOOST_TEST(verified.err.empty());
        BOOST_TEST(Field(verified.out, "errors") == "0");
    }
}

BOOST_AUTO_TEST_CASE(cyrillic_in_paths_names_masks_and_lists)
{
    TempFolder folder;
    const fs::path work = folder / "Рабочая папка";
    WriteTree(work, { { "Текстуры\\Файл один.txt", TextBytes("один") }, { "Текстуры\\Файл два.dat", TextBytes("два") }, { "Другое\\ё.txt", TextBytes("ё") } });
    const fs::path archive = folder / "Архив с именем.mpq";
    CheckExit(OnArchive(archive, "create"), 0);

    const Ran added = OnArchive(archive, fmt::format("add {} --mask \"Текстуры\\*.txt;Другое/\"", Quoted(work)));
    CheckExit(added, 0);
    BOOST_TEST(NamesIn(archive) == "Другое\\ё.txt|Текстуры\\Файл один.txt");

    const Ran entries = OnArchive(archive, "entries Текстуры");
    CheckExit(entries, 0);
    BOOST_TEST(Has(entries.out, "Текстуры\\Файл один.txt"));
    BOOST_TEST(!Has(entries.out, "ё.txt"));

    const Ran filtered = OnArchive(archive, "list \"Файл ?дин*\"");
    CheckExit(filtered, 0);
    BOOST_TEST(Has(filtered.out, "Файл один.txt"));

    const Ran read = OnArchive(archive, "read \"Текстуры\\Файл один.txt\"");
    CheckExit(read, 0);
    BOOST_TEST(read.out == "один");

    CheckExit(OnArchive(archive, "rename \"Текстуры\\Файл один.txt\" \"Новое\\Имя.txt\""), 0);
    BOOST_TEST(Stored(archive, "Новое\\Имя.txt") == "один");
    CheckExit(OnArchive(archive, "remove \"Другое\\?.txt\""), 0);
    BOOST_TEST(NamesIn(archive) == "Новое\\Имя.txt");
    const Ran missing = OnArchive(archive, "read Нет");
    CheckExit(missing, 2);
    BOOST_TEST(Has(missing.err, "not found: Нет"));

    const fs::path list = folder / "список операций.json";
    WriteText(list, mpq::DumpJson(json::array({ { { "op", "add" }, { "file", mpq::PathToUtf8(work / mpq::PathFromUtf8("Текстуры")) }, { "name", "Из списка\\" }, { "mask", "*.dat" } } })));
    const Ran applied = OnArchive(archive, fmt::format("edit {}", Quoted(list)));
    CheckExit(applied, 0);
    BOOST_TEST(Stored(archive, "Из списка\\Файл два.dat") == "два");

    const fs::path out = folder / "Выгрузка";
    const Ran unpacked = OnArchive(archive, fmt::format("unpack {} \"*.dat\"", Quoted(out)));
    CheckExit(unpacked, 0);
    BOOST_TEST(TextOf(out / mpq::PathFromUtf8("Из списка") / mpq::PathFromUtf8("Файл два.dat")) == "два");
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(a_name_that_is_not_utf8_is_shown_with_replacement_bytes)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    BuildArchive(archive, Room(), [](mpq::MpqArchive& mpqArchive) { AddBytes(mpqArchive, { "bytes\xCF\xF0.txt" }, TextBytes("x")); });
    for (const char* command : { "list", "entries" })
    {
        const Ran ran = OnArchive(archive, command);
        CheckExit(ran, 0);
        BOOST_TEST(una::is_valid_utf8(ran.out));
        BOOST_TEST(Has(ran.out, "bytes\xEF\xBF\xBD"));
    }
    CheckExit(OnArchive(archive, "verify"), 0);
    const fs::path target = folder / "target.mpq";
    CheckExit(OnArchive(target, "-q create"), 0);
    CheckExit(OnArchive(target, fmt::format("copy {}", Quoted(archive))), 0);
    BOOST_TEST(NamesIn(target) == "bytes\xCF\xF0.txt");
}

BOOST_AUTO_TEST_CASE(the_name_with_replacement_bytes_that_entries_shows_is_not_found)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    BuildArchive(archive, Room(), [](mpq::MpqArchive& mpqArchive) { AddBytes(mpqArchive, { "bytes\xCF\xF0.txt" }, TextBytes("x")); });
    constexpr std::string_view kShown = "bytes\xEF\xBF\xBD\xEF\xBF\xBD.txt";
    BOOST_TEST(Has(OnArchive(archive, "entries").out, kShown));
    const Ran ran = OnArchive(archive, fmt::format("read \"{}\"", kShown));
    CheckExit(ran, 2);
    BOOST_TEST(ran.out.empty());
    BOOST_TEST(Has(ran.err, "not found"));
}

BOOST_AUTO_TEST_CASE(quotes_and_a_backslash_at_the_end_of_a_mask)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    const auto refill = [&] {
        fs::remove(archive);
        WriteArchiveFile(archive, { { "Dir\\a.txt", TextBytes("a") }, { "Dir\\b.txt", TextBytes("b") }, { "with space.txt", TextBytes("c") }, { "x;y.txt", TextBytes("d") } });
    };
    refill();

    const Ran escaped = OnArchive(archive, "remove \"Dir\\\"");
    CheckExit(escaped, 2);
    BOOST_TEST(Has(escaped.err, "nothing matches: Dir\""));

    const Ran forward = OnArchive(archive, "remove \"Dir/\"");
    CheckExit(forward, 0);
    BOOST_TEST(Field(forward.out, "removed") == "2");

    refill();
    const Ran bare = OnArchive(archive, "remove Dir\\");
    CheckExit(bare, 0);
    BOOST_TEST(Field(bare.out, "removed") == "2");

    CheckExit(OnArchive(archive, "rename \"with space.txt\" \"q\\\"uo\\\"te.txt\""), 1);
    CheckExit(OnArchive(archive, "rename \"with space.txt\" \"other space.txt\""), 0);
    BOOST_TEST(Stored(archive, "other space.txt") == "c");
    CheckExit(OnArchive(archive, "read \"other space.txt\""), 0);

    const Ran namesWithSemicolon = OnArchive(archive, "remove \"x;y.txt\"");
    CheckExit(namesWithSemicolon, 2);
    CheckExit(OnArchive(archive, "rename \"x;y.txt\" plain.txt"), 0);
    CheckExit(OnArchive(archive, "remove plain.txt"), 0);
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_exit_codes)

BOOST_AUTO_TEST_CASE(ok_for_filters_and_masks_that_match_nothing)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    const fs::path source = folder / "source.mpq";
    WriteArchiveFile(source, { { "b.txt", TextBytes("b") } });
    WriteTree(folder / "work", { { "c.txt", TextBytes("c") } });
    for (const std::string& command : { std::string("list nothing"), std::string("entries nothing"), fmt::format("unpack {} nothing", Quoted(folder / "out")), fmt::format("add {} --mask nothing", Quoted(folder / "work")),
                                        fmt::format("add {} --except \"*\"", Quoted(folder / "work")), fmt::format("copy {} nothing", Quoted(source)), fmt::format("copy {} --except \"*\"", Quoted(source)) })
        CheckExit(OnArchive(archive, command), 0);
    BOOST_TEST(NamesIn(archive) == "a.txt");
}

BOOST_AUTO_TEST_CASE(bad_usage_for_what_the_plan_forbids)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") }, { "b.txt", TextBytes("b") } });
    const std::vector<uint8_t> before = ReadDisk(archive);
    const fs::path file = folder / "file.txt";
    WriteText(file, "file");
    const fs::path format1 = folder / "format 1.mpq";
    WriteArchiveFile(format1, { { "a.txt", TextBytes("a") } }, 1);

    CheckExit(OnArchive(archive, fmt::format("copy {}", Quoted(archive))), 1);
    CheckExit(OnArchive(archive, "rename a.txt b.txt"), 1);
    CheckExit(OnArchive(archive, "create"), 1);
    CheckExit(OnArchive(archive, fmt::format("add {} x.txt --method lzma-nosuch", Quoted(file))), 1);
    CheckExit(OnArchive(archive, fmt::format("add {} con.txt", Quoted(file))), 1);
    CheckExit(OnArchive(format1, fmt::format("add {} --method lzma", Quoted(file))), 1);
    CheckExit(OnArchive(format1, "set-method a.txt lzma"), 1);
    CheckExit(OnArchive(archive, "set-max-files 524289"), 1);
    CheckExit(OnArchive(archive, "rename a.txt c\\"), 1);
    BOOST_TEST((ReadDisk(archive) == before));
}

BOOST_AUTO_TEST_CASE(not_found_for_what_is_named_and_absent)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    const fs::path empty = folder / "empty";
    fs::create_directories(empty);
    const fs::path unnamed = folder / "unnamed.mpq";
    WriteUnnamedArchive(unnamed);
    const fs::path names = folder / "names.txt";
    WriteText(names, "not in there.txt\n");

    CheckExit(OnArchive(folder / "missing.mpq", "compact"), 2);
    CheckExit(OnArchive(archive, fmt::format("copy {}", Quoted(folder / "missing.mpq"))), 2);
    CheckExit(OnArchive(archive, "read nothing.txt"), 2);
    CheckExit(OnArchive(archive, "which nothing.txt"), 2);
    CheckExit(OnArchive(archive, "remove nothing.txt"), 2);
    CheckExit(OnArchive(archive, "set-method nothing.txt lzma"), 2);
    CheckExit(OnArchive(archive, fmt::format("add {}", Quoted(empty))), 2);
    CheckExit(OnArchive(archive, fmt::format("copy {}", Quoted(unnamed))), 2);
    CheckExit(OnArchive(unnamed, fmt::format("merge-names {}", Quoted(names))), 2);
}

BOOST_AUTO_TEST_CASE(write_failed_for_a_busy_or_read_only_archive_and_unnamed_entries)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    const std::vector<uint8_t> before = ReadDisk(archive);
    const fs::path file = folder / "file.txt";
    WriteText(file, "file");
    const std::string add = fmt::format("add {}", Quoted(file));

    {
        const HeldFile held(archive);
        const Ran busy = OnArchive(archive, add);
        CheckExit(busy, 3);
        BOOST_TEST(Has(busy.err, "in use"));
    }
    {
        const ReadOnlyFile readOnly(archive);
        CheckExit(OnArchive(archive, add), 3);
        const Ran info = OnArchive(archive, "info");
        CheckExit(info, 0);
        BOOST_TEST(Field(info.out, "read_only") == "true");
    }
    {
        const HeldFile lock(fs::path(archive) += ".lock");
        const Ran second = OnArchive(archive, add);
        CheckExit(second, 3);
        BOOST_TEST(Has(second.err, "another run"));
    }
    BOOST_TEST((ReadDisk(archive) == before));

    const fs::path unnamed = folder / "unnamed.mpq";
    WriteUnnamedArchive(unnamed);
    CheckExit(OnArchive(unnamed, add), 3);
    CheckExit(OnArchive(unnamed, "compact --allow-unnamed"), 3);
    CheckExit(OnArchive(unnamed, fmt::format("unpack {}", Quoted(folder / "out"))), 3);

    const fs::path noListfile = folder / "no listfile.mpq";
    CheckExit(OnArchive(noListfile, "-q create --no-listfile"), 0);
    CheckExit(OnArchive(noListfile, add), 3);

    const fs::path damaged = folder / "damaged.mpq";
    WriteDamagedArchive(damaged);
    CheckExit(OnArchive(archive, fmt::format("copy {}", Quoted(damaged))), 3);
    CheckExit(OnArchive(archive, fmt::format("copy {}", Quoted(file))), 3);
    BOOST_TEST((ReadDisk(archive) == before));
}

BOOST_AUTO_TEST_CASE(write_failed_for_an_archive_under_a_file)
{
    TempFolder folder;
    const fs::path file = folder / "file.txt";
    WriteText(file, "file");
    const Ran ran = OnArchive(file / "a.mpq", "create");
    CheckExit(ran, 3);
    BOOST_TEST(Has(ran.err, "file.txt"));
    BOOST_TEST(TextOf(file) == "file");
}

BOOST_AUTO_TEST_CASE(decode_failed_for_what_cannot_be_read)
{
    TempFolder folder;
    const fs::path notArchive = folder / "not archive.mpq";
    WriteText(notArchive, "no archive here");
    CheckExit(OnArchive(notArchive, "info"), 4);
    CheckExit(OnArchive(notArchive, "compact"), 4);
    const fs::path damaged = folder / "damaged.mpq";
    WriteDamagedArchive(damaged);
    CheckExit(OnArchive(damaged, "verify"), 4);
    CheckExit(OnArchive(damaged, fmt::format("read {}", kDamagedFile)), 4);
    CheckExit(OnArchive(damaged, fmt::format("extract {} {}", kDamagedFile, Quoted(folder / "x.bin"))), 4);
}

BOOST_AUTO_TEST_CASE(a_second_run_on_one_archive_is_refused_while_the_first_works)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "kept.txt", TextBytes("kept") } });
    const fs::path slow = folder / "slow.bin";
    WriteDisk(slow, NoiseBytes(2 << 20));
    const fs::path quick = folder / "quick.txt";
    WriteText(quick, "quick");
    TestClient::Get();

    const std::string command = fmt::format("\"{}\" {} add {} --method lzma", WALKMPQ_CLI_EXE, Quoted(archive), Quoted(slow));
    std::future<Ran> first = std::async(std::launch::async, [&] { return RunCommand(folder / "first run", command); });
    const fs::path lock = fs::path(archive) += ".lock";
    while (!fs::exists(lock) && first.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready)
        ;
    const Ran second = OnArchive(archive, fmt::format("add {}", Quoted(quick)));
    const Ran finished = first.get();

    CheckExit(finished, 0);
    CheckExit(second, 3);
    BOOST_TEST(Has(second.err, "another run"));
    BOOST_TEST(NamesIn(archive) == "kept.txt|slow.bin");
    CheckVerifies(archive);
    BOOST_TEST(NoWorkFiles(archive));

    CheckExit(OnArchive(archive, fmt::format("add {}", Quoted(quick))), 0);
    BOOST_TEST(NamesIn(archive) == "kept.txt|quick.txt|slow.bin");
}

BOOST_AUTO_TEST_CASE(a_killed_run_leaves_the_archive_and_the_next_run_cleans_up)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "kept.txt", TextBytes("kept") } });
    const ByteVector before = ReadDisk(archive);
    const fs::path big = folder / "big.bin";
    WriteDisk(big, NoiseBytes(32 << 20));
    const fs::path quick = folder / "quick.txt";
    WriteText(quick, "quick");
    const fs::path work = folder / "killed run";
    fs::create_directories(work);

    {
        const ChildProcess run(work, fmt::format("\"{}\" {} add {} --method lzma", WALKMPQ_CLI_EXE, Quoted(archive), Quoted(big)));
        while (run.Alive() && !Has(run.Err(), "add:"))
            ;
        BOOST_REQUIRE_MESSAGE(run.Alive(), run.Err());
        run.Kill();
        BOOST_TEST(run.Wait() != 0);
    }

    BOOST_TEST((ReadDisk(archive) == before));
    BOOST_TEST(!fs::exists(fs::path(archive) += ".lock"));
    BOOST_TEST(fs::exists(fs::path(archive) += ".tmp"));
    BOOST_TEST(Stored(archive, "kept.txt") == "kept");

    CheckExit(OnArchive(archive, fmt::format("add {}", Quoted(quick))), 0);
    BOOST_TEST(NamesIn(archive) == "kept.txt|quick.txt");
    BOOST_TEST(NoWorkFiles(archive));
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_arguments)

BOOST_AUTO_TEST_CASE(an_argument_on_two_dashes_is_never_a_name_or_a_path)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    const ByteVector before = ReadDisk(archive);
    const fs::path file = folder / "new.bin";
    WriteText(file, "new");

    const std::string add = fmt::format("add {}", Quoted(file));
    for (const std::string& command : { add + " --method=lzma", add + " --", add + " --1", add + " \"--name with space\"", add + " \"--except=my dir\"", std::string("-- ") + add, std::string("unpack --out=x"),
                                        std::string("unpack out --"), std::string("remove --x=y"), std::string("rename a.txt --b=c"), std::string("rename --b=c a.txt"), std::string("mark-deleted --x=y"), std::string("set-locale --a=b neutral ruRU"),
                                        std::string("entries --="), std::string("list --=x"), std::string("read --x=y"), std::string("which --"), std::string("extract a.txt --out=x"), std::string("create --format=1"), std::string("merge-names --x=y"), std::string("edit --x=y") })
        BOOST_TEST_CONTEXT(command)
        {
            const Ran ran = CliIn(folder.Path(), fmt::format("a.mpq {}", command));
            CheckExit(ran, 1);
            BOOST_TEST(Has(ran.err, "unexpected option --"));
        }
    BOOST_TEST((ReadDisk(archive) == before));
    BOOST_TEST(!fs::exists(folder / "--out=x"));
    BOOST_TEST(!fs::exists(folder / "out"));

    const Ran beforeTheCommand = CliIn(folder.Path(), "a.mpq --x=y create");
    CheckExit(beforeTheCommand, 1);
    BOOST_TEST(Has(beforeTheCommand.err, "unexpected option --x=y"));
    CheckExit(CliIn(folder.Path(), "--x=y info"), 1);
    BOOST_TEST(!fs::exists(folder / "--x=y"));
}

BOOST_AUTO_TEST_CASE(a_name_on_two_dashes_is_written_with_a_folder_or_in_a_list)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, {});
    WriteText(folder / "--x", "dashes");
    const Ran added = CliIn(folder.Path(), "a.mpq add .\\--x");
    CheckExit(added, 0);
    BOOST_TEST(Stored(archive, "--x") == "dashes");

    WriteText(folder / "list.json", "[ { \"op\": \"rename\", \"old\": \"--x\", \"new\": \"--y\" } ]");
    CheckExit(CliIn(folder.Path(), "a.mpq edit list.json"), 0);
    BOOST_TEST(Stored(archive, "--y") == "dashes");
    CheckVerifies(archive);
}

BOOST_AUTO_TEST_CASE(a_query_may_open_with_a_comment)
{
    TestClient::Get();
    const fs::path work = CaptureFolder() / "comment";
    fs::create_directories(work);
    const ChildProcess run(work, fmt::format("\"{}\" {} -q sql \"-- the first line\nSELECT 41 + 1 AS answer\"", WALKMPQ_CLI_EXE, Root()));
    BOOST_TEST(run.Wait() == 0);
    BOOST_TEST(Has(run.Out(), "42"));

    CheckExit(Cli(Root() + " -q sql --x=y"), 1);
    CheckExit(Cli(Root() + " -q sql \"-- no query after it\""), 1);
    CheckExit(Cli(Root() + " --x=y sql \"SELECT 1\""), 1);
}

BOOST_AUTO_TEST_CASE(commands_without_a_target_take_no_options)
{
    for (const char* command : { "enums aura --bogus", "enums --bogus", "probe x.blp --bogus", "enums --x=y", "probe --x=y" })
        BOOST_TEST_CONTEXT(command)
        {
            const Ran ran = Cli(command);
            CheckExit(ran, 1);
            BOOST_TEST(Has(ran.err, "unexpected option"));
        }
}

BOOST_AUTO_TEST_CASE(a_typo_in_the_command_is_named_without_the_whole_help)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    const Ran ran = OnArchive(archive, "ad new.bin");
    CheckExit(ran, 1);
    BOOST_TEST(ran.out.empty());
    BOOST_TEST(boost::algorithm::trim_copy(ran.err) == "unknown command: ad");

    const Ran onClient = Cli(Root() + " nosuchcommand");
    CheckExit(onClient, 1);
    BOOST_TEST(onClient.out.empty());
    BOOST_TEST(Has(onClient.err, "unknown command: nosuchcommand"));

    BOOST_TEST(Has(Cli("").out, "usage: WalkMPQ"));
    BOOST_TEST(Has(Cli(Quoted(archive)).out, "usage: WalkMPQ"));
}

BOOST_AUTO_TEST_CASE(a_value_option_given_twice_is_refused_and_a_repeating_one_is_not)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("a") } });
    const ByteVector before = ReadDisk(archive);
    const fs::path file = folder / "new.bin";
    WriteText(file, "new");
    const fs::path names = folder / "names.txt";
    WriteText(names, "a.txt\n");

    for (const std::string& command : { fmt::format("add {} b.bin --method zlib --method lzma", Quoted(file)), fmt::format("add {} b.bin --locale ruRU --locale deDE", Quoted(file)), std::string("read a.txt --locale ruRU --locale deDE") })
        BOOST_TEST_CONTEXT(command)
        {
            const Ran ran = OnArchive(archive, command);
            CheckExit(ran, 1);
            BOOST_TEST(Has(ran.err, "is given more than once"));
        }
    BOOST_TEST(Has(OnArchive(archive, fmt::format("add {} --method zlib --method lzma", Quoted(file))).err, "--method is given more than once"));
    CheckExit(OnArchive(archive, "-q create --format 1 --format 2"), 1);
    BOOST_TEST((ReadDisk(archive) == before));

    CheckExit(OnArchive(archive, fmt::format("list --names-file {} --names-file {}", Quoted(names), Quoted(names))), 0);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_big_files)

BOOST_AUTO_TEST_CASE(extract_does_not_hold_the_file_in_memory)
{
    constexpr size_t kFileBytes = 256u << 20;
    constexpr uint64_t kMemoryLimit = 64u << 20;
    TempFolder folder;
    const fs::path archive = folder / "big.mpq";
    ByteVector big(kFileBytes, 0x5A);
    big.front() = 0x11;
    big.back() = 0x22;
    BuildArchive(archive, Room(), [&](mpq::MpqArchive& mpqArchive) { AddBytes(mpqArchive, { "big.bin" }, big, "stored"); });

    const fs::path out = folder / "out.bin";
    const fs::path work = folder / "run";
    fs::create_directories(work);
    const ChildProcess run(work, fmt::format("\"{}\" {} -q extract big.bin {}", WALKMPQ_CLI_EXE, Quoted(archive), Quoted(out)));
    BOOST_TEST(run.Wait() == 0);
    BOOST_TEST(run.PeakCommitBytes() < kMemoryLimit);
    BOOST_REQUIRE(fs::file_size(out) == big.size());
    ByteVector written(big.size());
    std::ifstream(out, std::ios::binary).read((char*)written.data(), (std::streamsize)written.size());
    BOOST_TEST((written == big));
}

BOOST_AUTO_TEST_CASE(read_does_not_hold_the_file_in_memory)
{
    constexpr size_t kFileBytes = 256u << 20;
    constexpr uint64_t kMemoryLimit = 64u << 20;
    TempFolder folder;
    const fs::path archive = folder / "big.mpq";
    ByteVector big(kFileBytes, 0x5A);
    big.front() = 0x11;
    big.back() = 0x22;
    BuildArchive(archive, Room(), [&](mpq::MpqArchive& mpqArchive) { AddBytes(mpqArchive, { "big.bin" }, big, "stored"); });

    const fs::path work = folder / "run";
    fs::create_directories(work);
    const ChildProcess run(work, fmt::format("\"{}\" {} -q read big.bin", WALKMPQ_CLI_EXE, Quoted(archive)));
    BOOST_TEST(run.Wait() == 0);
    BOOST_TEST(run.PeakCommitBytes() < kMemoryLimit);
    BOOST_TEST((ReadDisk(work / "out.txt") == big));
}

BOOST_AUTO_TEST_CASE(a_read_that_breaks_off_gives_what_it_read_and_the_exit_code)
{
    const ByteVector before = HalfNoise(3u << 20);
    TempFolder folder;
    const fs::path archive = folder / "far.mpq";
    WriteArchiveFile(archive, { { "far.bin", before } });
    const uint64_t cut = fs::file_size(archive) - 8192;
    for (uint64_t offset = cut; offset < cut + 64; ++offset)
        FlipDiskByte(archive, offset);
    const Ran ran = OnArchive(archive, "read far.bin");
    CheckExit(ran, 4);
    BOOST_TEST(Has(ran.err, "cannot read far.bin"));
    BOOST_TEST(!ran.out.empty());
    BOOST_TEST(ran.out.size() < before.size());
    BOOST_TEST((ran.out == Text(std::span(before).first(ran.out.size()))));
}

BOOST_AUTO_TEST_CASE(a_failed_extract_keeps_what_was_there)
{
    TempFolder folder;
    const fs::path damaged = folder / "damaged.mpq";
    WriteDamagedArchive(damaged);
    const fs::path out = folder / "out.bin";
    WriteText(out, "what was there");
    const Ran ran = OnArchive(damaged, fmt::format("extract {} {}", kDamagedFile, Quoted(out)));
    CheckExit(ran, 4);
    BOOST_TEST(TextOf(out) == "what was there");
    std::vector<std::string> names;
    for (const fs::directory_entry& entry : fs::directory_iterator(folder.Path()))
        names.push_back(mpq::PathToUtf8(entry.path().filename()));
    std::sort(names.begin(), names.end());
    BOOST_TEST(boost::algorithm::join(names, "|") == "damaged.mpq|out.bin");
}

BOOST_AUTO_TEST_CASE(extract_replaces_a_file_and_refuses_a_folder)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "a.txt", TextBytes("new") }, { "empty.txt", {} } });
    const fs::path out = folder / "out.txt";
    WriteText(out, "old and longer");
    CheckExit(OnArchive(archive, fmt::format("extract a.txt {}", Quoted(out))), 0);
    BOOST_TEST(TextOf(out) == "new");
    CheckExit(OnArchive(archive, fmt::format("extract empty.txt {}", Quoted(out))), 0);
    BOOST_TEST(fs::file_size(out) == 0u);

    fs::create_directories(folder / "a folder");
    CheckExit(OnArchive(archive, fmt::format("extract a.txt {}", Quoted(folder / "a folder"))), 3);
    BOOST_TEST(fs::is_directory(folder / "a folder"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_encrypted_archive)

BOOST_AUTO_TEST_CASE(an_mpqe_file_reads_with_its_flag_and_is_no_target)
{
    const ByteVector inner = CompressibleBytes(5000);
    TempFolder folder;
    ByteVector bytes = ArchiveBytes(folder, { { "dir\\inner.txt", inner } });
    CryptMpqeChunks(bytes, kKnownAuthCodes[0]);
    const fs::path path = folder / "whole.MPQE";
    WriteDisk(path, bytes);

    const Ran info = OnArchive(path, "info --stream-mpqe");
    CheckExit(info, 0);
    BOOST_TEST(Field(info.out, "files") == "1");
    BOOST_TEST(Field(info.out, "read_only") == "true");
    BOOST_TEST((OnArchive(path, "read dir\\inner.txt --stream-mpqe").out == Text(inner)));
    CheckExit(OnArchive(path, "verify --stream-mpqe"), 0);
    const fs::path out = folder / "out";
    CheckExit(OnArchive(path, fmt::format("unpack {} --stream-mpqe", Quoted(out))), 0);
    BOOST_TEST((ReadDisk(out / "dir" / "inner.txt") == inner));

    CheckExit(OnArchive(path, "info"), 4);
    const ByteVector encrypted = ReadDisk(path);
    CheckExit(OnArchive(path, "remove dir\\inner.txt --stream-mpqe"), 1);
    BOOST_TEST((ReadDisk(path) == encrypted));

    const fs::path copied = folder / "copied.mpq";
    CheckExit(OnArchive(copied, "-q create"), 0);
    CheckExit(OnArchive(copied, fmt::format("copy {} --stream-mpqe", Quoted(path))), 0);
    BOOST_TEST((Stored(copied, "dir\\inner.txt") == Text(inner)));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(cli_old_branches)

BOOST_AUTO_TEST_CASE(a_client_without_archives_prints_the_order_and_fails)
{
    TempFolder folder;
    const fs::path client = folder / "client";
    fs::create_directories(client / "Data");
    for (const char* command : { "list", "info" })
        BOOST_TEST_CONTEXT(command)
        {
            const Ran ran = OnArchive(client, command);
            CheckExit(ran, 1);
            BOOST_TEST(Has(ran.out, "prio"));
            BOOST_TEST(Has(ran.out, "missing"));
            BOOST_TEST(Has(ran.err, "no archives could be opened"));
        }
}

BOOST_AUTO_TEST_CASE(spell_by_name)
{
    const Ran none = Cli(Root() + " spell NoSpellIsCalledThis");
    CheckExit(none, 2);
    BOOST_TEST(Has(none.err, "NoSpellIsCalledThis"));
    const Ran many = Cli(Root() + " spell Fireball");
    CheckExit(many, 0);
    BOOST_TEST(Has(many.out, fmt::to_string((int)kFireball)));
    BOOST_TEST(Has(many.out, fmt::to_string((int)kFireballRank2)));
    BOOST_TEST(Has(many.err, "pass an id"));
    CheckExit(Cli(Root() + " spell 999999999"), 2);
}

BOOST_AUTO_TEST_CASE(probe_on_disk_tells_a_missing_file_from_garbage_and_an_unknown_kind)
{
    TempFolder folder;
    CheckExit(Cli(fmt::format("probe {}", Quoted(folder / "no such.blp"))), 2);
    const fs::path garbage = folder / "garbage.blp";
    WriteText(garbage, "this is no image at all");
    const Ran ran = Cli(fmt::format("probe {}", Quoted(garbage)));
    CheckExit(ran, 4);
    BOOST_TEST(Has(ran.err, "garbage.blp: "));
    const fs::path text = folder / "a.txt";
    WriteText(text, "text");
    const Ran unknown = Cli(fmt::format("probe {}", Quoted(text)));
    CheckExit(unknown, 1);
    BOOST_TEST(Has(unknown.err, fmt::format("probe reads blp png tga wav mp3 m2 skin wmo adt wdt wdl dbc db2, not {}", mpq::PathToUtf8(text))));
}

BOOST_AUTO_TEST_CASE(probe_on_a_target_lists_the_named_files_and_those_the_archive_lacks)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    const std::vector<std::string> wmos = { "World\\wmo\\A.wmo", "World\\wmo\\B.wmo" };
    const auto placement = [](uint32_t nameId) { return Concatenated(Words({ nameId }), ByteVector(0x3C, 0)); };
    const ByteVector wdl = Chunked({ { "MVER", Words({ 18 }) },
                                     { "MWMO", NameTable(wmos) },
                                     { "MWID", Words({ 0, (uint32_t)wmos[0].size() + 1 }) },
                                     { "MODF", Concatenated(placement(0), placement(1)) },
                                     { "MAOF", ByteVector(64 * 64 * 4, 0) } });
    WriteArchiveFile(archive, { { "World\\Maps\\T\\T.wdl", wdl }, { "World\\wmo\\A.wmo", TextBytes("a") } });
    const Ran ran = OnArchive(archive, "probe World\\Maps\\T\\T.wdl");
    CheckExit(ran, 0);
    BOOST_TEST(Field(ran.out, "format") == "WDL v18");
    BOOST_TEST(Has(ran.out, "wmos:\r\n  World\\wmo\\A.wmo\r\n  World\\wmo\\B.wmo\r\n"));
    BOOST_TEST(Has(ran.out, "missing:\r\n  World\\wmo\\B.wmo\r\n"));
}

BOOST_AUTO_TEST_CASE(probe_on_a_target_reads_the_file_from_the_archive)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "Textures\\a.blp", mpq::EncodeBlpDxt(mpq::DecodeTexture("png", GreyPng(16), 0), mpq::DxtFormat::Dxt5) } });
    const Ran ran = OnArchive(archive, "probe Textures\\a.blp");
    CheckExit(ran, 0);
    BOOST_TEST(Field(ran.out, "format") == "BLP2 DXT5");
    BOOST_TEST(Field(ran.out, "width") == "16");
    CheckExit(OnArchive(archive, "probe Textures\\b.blp"), 2);
}

BOOST_AUTO_TEST_CASE(probe_and_convert_a_wav_on_disk)
{
    TempFolder folder;
    const fs::path pcm = folder / "a.wav", adpcm = folder / "b.wav";
    WriteDisk(pcm, MonoPcmWav(18));
    const Ran probe = Cli(fmt::format("probe {}", Quoted(pcm)));
    CheckExit(probe, 0);
    BOOST_TEST(Field(probe.out, "format") == "WAVE");
    BOOST_TEST(Field(probe.out, "codec") == "pcm 16-bit");
    BOOST_TEST(Field(probe.out, "channels") == "1");
    BOOST_TEST(Field(probe.out, "rate") == "22050");
    BOOST_TEST(Field(probe.out, "frames") == "18");
    BOOST_TEST(!Has(probe.out, "samples_per_block"));

    CheckWritten(Cli(fmt::format("convert {} {} --codec ima-adpcm --block-samples 9", Quoted(pcm), Quoted(adpcm))), adpcm);
    const Ran converted = Cli(fmt::format("probe {}", Quoted(adpcm)));
    CheckExit(converted, 0);
    BOOST_TEST(Field(converted.out, "codec") == "ima-adpcm");
    BOOST_TEST(Field(converted.out, "frames") == "18");
    BOOST_TEST(Field(converted.out, "samples_per_block") == "9");

    const Ran wrong = Cli(fmt::format("convert {} {} --codec pcm --block-samples 9 --replace", Quoted(pcm), Quoted(adpcm)));
    CheckExit(wrong, 1);
    BOOST_TEST(Has(wrong.err, "a WAV takes --codec pcm, or --codec ima-adpcm with --block-samples N"));
}

BOOST_AUTO_TEST_CASE(probe_a_dbc_on_disk)
{
    TempFolder folder;
    const ByteVector bytes = DbcBuilder("SpellIcon").Row().Set("id", 1).Bytes();
    const fs::path known = folder / "SpellIcon.dbc", unknown = folder / "NoSuchTable.dbc", broken = folder / "Broken.dbc";
    WriteDisk(known, bytes);
    WriteDisk(unknown, bytes);
    WriteText(broken, "this is no dbc");

    const Ran ran = Cli(fmt::format("probe {}", Quoted(known)));
    CheckExit(ran, 0);
    BOOST_TEST(Field(ran.out, "format") == "WDBC");
    BOOST_TEST(Field(ran.out, "records") == "1");
    BOOST_TEST(Field(ran.out, "struct") == mpq::FindSchema(mpq::ClientRelease::Wotlk, "SpellIcon")->structName);
    BOOST_TEST(Field(Cli(fmt::format("probe {}", Quoted(unknown))).out, "struct") == "null");
    const Ran bad = Cli(fmt::format("probe {}", Quoted(broken)));
    CheckExit(bad, 4);
    BOOST_TEST(Has(bad.err, "not a WDBC or WDB2 file"));
}

BOOST_AUTO_TEST_CASE(convert_picks_the_conversion_from_the_extensions)
{
    TempFolder folder;
    const fs::path png = folder / "a.png", blp = folder / "a.blp", tga = folder / "b.tga";
    WriteDisk(png, GreyPng(16));

    CheckWritten(Cli(fmt::format("convert {} {} --codec dxt5", Quoted(png), Quoted(blp))), blp);
    const Ran probe = Cli(fmt::format("probe {}", Quoted(blp)));
    CheckExit(probe, 0);
    BOOST_TEST(Field(probe.out, "format") == "BLP2 DXT5");
    BOOST_TEST(Field(probe.out, "width") == "16");
    BOOST_TEST(Field(probe.out, "mip_levels") == "5");
    BOOST_TEST(Field(probe.out, "alpha") == "true");
    CheckWritten(Cli(fmt::format("convert {} {} --skip-mips 2", Quoted(blp), Quoted(tga))), tga);
    BOOST_TEST(Field(Cli(fmt::format("probe {}", Quoted(tga))).out, "width") == "4");

    const Ran existing = Cli(fmt::format("convert {} {} --codec dxt1", Quoted(png), Quoted(blp)));
    CheckExit(existing, 1);
    BOOST_TEST(Has(existing.err, fmt::format("{} already exists", mpq::PathToUtf8(blp))));
    BOOST_TEST(Field(Cli(fmt::format("probe {}", Quoted(blp))).out, "format") == "BLP2 DXT5");
    CheckWritten(Cli(fmt::format("convert {} {} --codec dxt1 --replace", Quoted(png), Quoted(blp))), blp);
    BOOST_TEST(Field(Cli(fmt::format("probe {}", Quoted(blp))).out, "format") == "BLP2 DXT1");

    const Ran noCodec = Cli(fmt::format("convert {} {} --replace", Quoted(png), Quoted(blp)));
    CheckExit(noCodec, 1);
    BOOST_TEST(Has(noCodec.err, "--codec is missing"));
    const Ran unread = Cli(fmt::format("convert {} {} --codec dxt5 --bogus --replace", Quoted(png), Quoted(blp)));
    CheckExit(unread, 1);
    BOOST_TEST(Has(unread.err, "convert: unexpected option --bogus"));
    const Ran copy = Cli(fmt::format("convert {} {} --codec copy --replace", Quoted(png), Quoted(blp)));
    CheckExit(copy, 1);
    BOOST_TEST(Has(copy.err, "--codec copy takes a BLP"));
    const Ran noConversion = Cli(fmt::format("convert {} {} --codec dxt5", Quoted(png), Quoted(folder / "a.m2")));
    CheckExit(noConversion, 1);
    BOOST_TEST(Has(noConversion.err, "no conversion from .png to .m2"));
    CheckExit(Cli(fmt::format("convert {} {} --codec dxt5", Quoted(folder / "none.png"), Quoted(folder / "none.blp"))), 2);

    const fs::path source = folder / "source.mpq", converted = folder / "converted.mpq";
    std::string text;
    for (int i = 0; i < 40; ++i)
        text += "hello ";
    WriteArchiveFile(source, { { "a.txt", TextBytes(text) } });
    const Ran archive = Cli(fmt::format("-q convert {} {} --format 1 --method bzip2", Quoted(source), Quoted(converted)));
    CheckWritten(archive, converted);
    BOOST_TEST(Field(archive.out, "files") == "1");
    BOOST_TEST(OnArchive(converted, "read a.txt").out == text);
    BOOST_TEST(Has(OnArchive(converted, "entries").out, "bzip2"));
    const Ran again = Cli(fmt::format("convert {} {}", Quoted(source), Quoted(converted)));
    CheckExit(again, 1);
    BOOST_TEST(Has(again.err, fmt::format("{} already exists", mpq::PathToUtf8(converted))));
    CheckWritten(Cli(fmt::format("-q convert {} {} --replace", Quoted(source), Quoted(converted))), converted);
    BOOST_TEST(OnArchive(converted, "read a.txt").out == text);
}

BOOST_AUTO_TEST_CASE(a_broken_dbc_does_not_decode)
{
    TempFolder folder;
    const fs::path archive = folder / "a.mpq";
    WriteArchiveFile(archive, { { "DBFilesClient\\Broken.dbc", TextBytes("this is no dbc") } });
    const Ran dbc = OnArchive(archive, "dbc Broken");
    CheckExit(dbc, 4);
    BOOST_TEST(Has(dbc.err, "Broken"));
    CheckExit(OnArchive(archive, "dbc Missing"), 2);

    const fs::path out = folder / "out";
    const Ran all = OnArchive(archive, fmt::format("dbc-all {}", Quoted(out)));
    CheckExit(all, 4);
    BOOST_TEST(Has(all.err, "0 table(s)"));
    BOOST_TEST(Has(all.err, "1 failed"));
}

BOOST_AUTO_TEST_SUITE_END()
