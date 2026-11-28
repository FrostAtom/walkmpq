#include "ArchiveFixture.h"
#include "ProcessRun.h"
#include "TestClient.h"

#include "Mcp.h"
#include "Session.h"

#include <MpqCore/CommandLine.h>
#include <MpqCore/Image.h>
#include <MpqCore/Json.h>
#include <MpqCore/MpqArchive.h>
#include <MpqCore/Strings.h>

#include <boost/test/unit_test.hpp>
#include <boost/unordered/unordered_flat_map.hpp>

namespace fs = std::filesystem;
using mcp::json;
using namespace test;

namespace
{
    struct ToolCaller
    {
        Session session;
        mcp::Server server;
        int nextId = 1;

        explicit ToolCaller(const fs::path& root) : session(root, mpq::ClientOptions{}), server("test", "1", "instructions")
        {
            RegisterTools(server, session);
        }

        json Request(const std::string& method, json params = json::object())
        {
            return server.Handle({ { "jsonrpc", "2.0" }, { "id", nextId++ }, { "method", method }, { "params", std::move(params) } });
        }

        json Tool(const std::string& name, json args = json::object())
        {
            json reply = Request("tools/call", { { "name", name }, { "arguments", std::move(args) } });
            BOOST_REQUIRE_MESSAGE(reply.contains("result"), mpq::DumpJson(reply));
            return reply["result"];
        }

        std::string Text(const std::string& name, json args = json::object())
        {
            json result = Tool(name, std::move(args));
            BOOST_REQUIRE_MESSAGE(!result["isError"].get<bool>(), result.dump());
            return result["content"][0]["text"].get<std::string>();
        }

        json Json(const std::string& name, json args = json::object())
        {
            return json::parse(Text(name, std::move(args)));
        }

        std::string Failure(const std::string& name, json args = json::object())
        {
            json result = Tool(name, std::move(args));
            BOOST_REQUIRE_MESSAGE(result["isError"].get<bool>(), result.dump());
            return result["content"][0]["text"].get<std::string>();
        }

        std::vector<std::string> ColumnOf(const json& table, size_t column)
        {
            std::vector<std::string> out;
            for (const auto& row : table["rows"])
                out.push_back(row[column].is_string() ? row[column].get<std::string>() : row[column].dump());
            return out;
        }
    };

    struct McpFixture : ToolCaller
    {
        McpFixture() : ToolCaller(TestClient::Get().Root()) {}
    };

    struct MopMcpFixture : ToolCaller
    {
        MopMcpFixture() : ToolCaller(MopTestClient::Get().Root()) {}
    };

    bool Has(const std::vector<std::string>& values, std::string_view value)
    {
        return std::find(values.begin(), values.end(), value) != values.end();
    }

    constexpr std::string_view kLuaText = "-- first\nGetSpellInfo(1)\nthird\n";

    enum EntryColumn : size_t
    {
        kEntryName,
        kEntryLocale,
        kEntrySize,
        kEntryPacked,
        kEntryMethod,
        kEntryPatch,
        kEntryTime,
    };

    constexpr uint32_t kRoomyEntries = 1000;

    struct ArchiveTools : ToolCaller
    {
        TempFolder folder;

        ArchiveTools() : ToolCaller(fs::path()) {}

        std::string At(std::string_view name) const { return mpq::PathToUtf8(folder / name); }

        std::string WriteBytes(std::string_view name, std::span<const uint8_t> bytes) const
        {
            WriteDisk(folder / name, bytes);
            return At(name);
        }

        std::string WriteText(std::string_view name, std::string_view text) const { return WriteBytes(name, TextBytes(text)); }

        template <class Fill>
        std::string Build(std::string_view name, const mpq::ArchiveLayout& layout, Fill&& fill) const
        {
            BuildArchive(folder / name, layout, fill);
            return At(name);
        }

        std::string Sample(std::string_view name = "a.mpq") const
        {
            return Build(name, Room(2, kRoomyEntries), [](mpq::MpqArchive& archive) {
                AddBytes(archive, { "Interface\\a.lua" }, TextBytes(kLuaText));
                AddBytes(archive, { "Interface\\Deep\\b.lua" }, TextBytes("GetSpellInfo(2)\n"));
                AddBytes(archive, { "Textures\\b.blp" }, TextBytes("blp"));
                AddBytes(archive, { "Textures\\old\\c.blp" }, TextBytes("old"));
                AddBytes(archive, { "Binary.bin" }, ByteVector{ 0, 1, 2, 0xFF, 0xFE, 0 });
                archive.AddMarker({ "Textures\\gone.blp" });
            });
        }

        std::string Nameless(std::string_view name = "nameless.mpq") const
        {
            return Build(name, RoomWithoutListfile(2, kRoomyEntries), [](mpq::MpqArchive& archive) {
                AddBytes(archive, { "dir\\one.bin" }, TextBytes("one"));
                AddBytes(archive, { "dir\\two.bin" }, TextBytes("two"));
                AddBytes(archive, { "three.bin" }, TextBytes("three"));
            });
        }

        std::string Variants(std::string_view name = "variants.mpq") const
        {
            return Build(name, Room(2, kRoomyEntries), [](mpq::MpqArchive& archive) {
                AddBytes(archive, { "x.txt" }, TextBytes("neutral"));
                AddBytes(archive, { "x.txt", kRuRu }, TextBytes("русский"));
                AddBytes(archive, { "only.txt", kEnUs }, TextBytes("english"));
            });
        }

        json Entries(const std::string& path, json extra = json::object())
        {
            extra["op"] = "entries";
            extra["mpq"] = path;
            return Json("file", std::move(extra));
        }

        json Info(const std::string& path, json extra = json::object())
        {
            extra["op"] = "info";
            extra["mpq"] = path;
            return Json("file", std::move(extra));
        }

        json EntryRow(const std::string& path, std::string_view name)
        {
            for (const json& row : Entries(path, { { "limit", 1000 } })["rows"])
                if (row[kEntryName].get_ref<const std::string&>() == name)
                    return row;
            BOOST_FAIL("no entry " << name);
            return {};
        }

        json Verify(const std::string& path) { return Json("file", { { "op", "verify" }, { "mpq", path } }); }

        json Edit(const std::string& path, json operations) { return Json("file", { { "op", "edit" }, { "mpq", path }, { "operations", std::move(operations) } }); }

        std::string EditRefused(const std::string& path, json operations) { return Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", std::move(operations) } }); }

        json Create(const std::string& path, json extra = json::object())
        {
            extra["op"] = "create";
            extra["mpq"] = path;
            return Json("file", std::move(extra));
        }

        std::string CreateRefused(const std::string& path, json extra = json::object())
        {
            extra["op"] = "create";
            extra["mpq"] = path;
            return Failure("file", std::move(extra));
        }

        std::string ReadText(const std::string& path, std::string_view name, json extra = json::object())
        {
            extra["mpq"] = path;
            extra["name"] = name;
            const json result = Tool("file", std::move(extra));
            BOOST_REQUIRE_MESSAGE(!result["isError"].get<bool>(), result.dump());
            return result["content"][1]["text"].get<std::string>();
        }

        bool NoWorkFiles(std::string_view name) const
        {
            return test::NoWorkFiles(folder / name);
        }
    };

    std::string Upper(std::string_view text)
    {
        return una::cases::to_uppercase_utf8(text);
    }

    mpq::Image SmallImage()
    {
        mpq::Image image;
        image.width = 2;
        image.height = 2;
        image.rgba = ByteVector(16, 0x7F);
        return image;
    }

    json PlanExample(std::string text, std::initializer_list<std::pair<std::string_view, std::string>> paths)
    {
        for (const auto& [written, path] : paths)
        {
            const std::string quoted = mpq::DumpJson(json(path));
            boost::algorithm::replace_all(text, std::string(written), quoted.substr(1, quoted.size() - 2));
        }
        return json::parse(text);
    }
}

BOOST_FIXTURE_TEST_SUITE(mcp_protocol, McpFixture)

BOOST_AUTO_TEST_CASE(initialize_negotiates_the_version)
{
    json reply = Request("initialize", { { "protocolVersion", "2024-11-05" } });
    BOOST_TEST(reply["result"]["protocolVersion"].get<std::string>() == "2024-11-05");
    BOOST_TEST(reply["result"]["serverInfo"]["name"].get<std::string>() == "test");
    reply = Request("initialize", { { "protocolVersion", "1999-01-01" } });
    BOOST_TEST(reply["result"]["protocolVersion"].get<std::string>() == "2025-06-18");
}

BOOST_AUTO_TEST_CASE(tool_list_stays_small)
{
    const json tools = Request("tools/list")["result"]["tools"];
    std::vector<std::string> names;
    for (const auto& t : tools)
        names.push_back(t["name"].get<std::string>());
    const std::vector<std::string> expected{ "client", "file", "sql", "dbc", "lookup" };
    BOOST_TEST(names == expected, boost::test_tools::per_element());
    BOOST_TEST(tools.dump().size() < 11000u);

    const std::string operations = tools[1]["inputSchema"]["properties"]["operations"]["description"].get<std::string>();
    BOOST_TEST(Has(operations, "by default add takes zlib, copy keeps the source's method"));
    BOOST_TEST(!Has(operations, "zlib (default)"));
    BOOST_TEST(Has(operations, "BSD0 at offset 0x40"));
    BOOST_TEST(Has(operations, "skip_unreadable"));
    BOOST_TEST(Has(tools[1]["description"].get<std::string>(), "a patch file shows the patched size, read gives its bytes"));
    BOOST_TEST(Has(tools[1]["description"].get<std::string>(), "patches on top"));
}

BOOST_AUTO_TEST_CASE(requests_that_make_no_sense_get_errors_not_crashes)
{
    BOOST_TEST(Request("ping")["result"].is_object());
    BOOST_TEST(Request("no/such/method")["error"]["code"].get<int>() == -32601);
    BOOST_TEST(Request("resources/list")["error"]["code"].get<int>() == -32601);
    BOOST_TEST(Request("tools/call", { { "name", "nosuchtool" } })["error"]["code"].get<int>() == -32602);
    BOOST_TEST(server.Handle(json::array())["error"]["code"].get<int>() == -32600);
    BOOST_TEST(server.Handle({ { "id", 1 }, { "method", 5 } })["error"]["code"].get<int>() == -32600);
    BOOST_TEST(server.Handle({ { "method", "notifications/initialized" } }).is_null());
    BOOST_TEST(Request("tools/call", { { "name", "dbc" }, { "arguments", "not an object" } })["result"]["isError"].get<bool>());
}

BOOST_AUTO_TEST_CASE(arguments_of_the_wrong_type_are_tool_errors)
{
    BOOST_TEST(Failure("lookup", { { "kind", "spell" }, { "id", "abc" } }).find("must be an integer") != std::string::npos);
    BOOST_TEST(Failure("dbc", { { "table", json::array() } }).find("must be a string") != std::string::npos);
    BOOST_TEST(Failure("sql").find("missing required argument") != std::string::npos);
    BOOST_TEST(Failure("sql", { { "sql", "" } }).find("must not be empty") != std::string::npos);
    BOOST_TEST(Failure("file", { { "op", "nope" } }) == "'nope' is not one of: list, dirs, grep, which, read, extract, unpack, probe, info, entries, verify, create, edit, merge-names, convert");
    BOOST_TEST(Failure("lookup", { { "kind", "nope" } }).find("is not one of") == 7u);
    BOOST_TEST(Json("dbc", { { "table", "Spell" }, { "id", "0x85" } })["values"]["id"].get<int>() == 133);
}

BOOST_AUTO_TEST_CASE(a_negative_count_is_refused)
{
    BOOST_TEST(Failure("sql", { { "sql", "SELECT 1" }, { "max_rows", -1 } }) == "argument 'max_rows' must not be negative");
    BOOST_TEST(Failure("file", { { "offset", -1 } }) == "argument 'offset' must not be negative");
    BOOST_TEST(Failure("file", { { "name", std::string(kLuaFile) }, { "length", -1 } }) == "argument 'length' must not be negative");
    BOOST_TEST(Failure("file", { { "name", std::string(kLuaFile) }, { "archive", -1 } }) == "argument 'archive' must not be negative");
}

BOOST_AUTO_TEST_CASE(a_count_of_entries_starts_at_one)
{
    const std::string out = mpq::PathToUtf8(TestClient::Get().Scratch() / "not_written") + "\\";
    for (const int count : { 0, -1 })
        BOOST_TEST_CONTEXT(count)
        {
            const std::string limit = "argument 'limit' must be at least 1";
            BOOST_TEST(Failure("file", { { "limit", count } }) == limit);
            BOOST_TEST(Failure("file", { { "op", "dirs" }, { "limit", count } }) == limit);
            BOOST_TEST(Failure("file", { { "op", "grep" }, { "text", "x" }, { "limit", count } }) == limit);
            BOOST_TEST(Failure("file", { { "op", "unpack" }, { "prefix", "World" }, { "out_path", out }, { "limit", count } }) == limit);
            BOOST_TEST(Failure("dbc", { { "op", "search" }, { "value", 1 }, { "limit", count } }) == limit);
            BOOST_TEST(Failure("lookup", { { "kind", "spell" }, { "name", "Fireball" }, { "limit", count } }) == limit);
            BOOST_TEST(Failure("lookup", { { "kind", "modifiers" }, { "name", "Fireball" }, { "limit", count } }) == limit);
            BOOST_TEST(Failure("lookup", { { "kind", "item" }, { "name", "Blade of" }, { "limit", count } }) == limit);
            BOOST_TEST(Failure("file", { { "name", std::string(kLuaFile) }, { "line", count } }) == "argument 'line' must be at least 1");
            BOOST_TEST(Failure("file", { { "name", std::string(kLuaFile) }, { "lines", count } }) == "argument 'lines' must be at least 1");
        }
    BOOST_TEST(!fs::exists(TestClient::Get().Scratch() / "not_written"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_client, McpFixture)

BOOST_AUTO_TEST_CASE(reports_the_load_order)
{
    const json info = Json("client");
    BOOST_TEST((mpq::PathFromUtf8(info["root"].get<std::string>()) == TestClient::Get().Root()));
    BOOST_TEST(info["locale"].get<std::string>() == "enUS");
    BOOST_TEST(!info.contains("file_count"));
    BOOST_TEST(Has(ColumnOf(info["archives"], 3), "Data\\patch-2.MPQ"));
    BOOST_TEST(info["archives"]["columns"][3].get<std::string>() == "archive");
}

BOOST_AUTO_TEST_CASE(a_locale_that_is_not_installed_is_refused)
{
    BOOST_TEST(Failure("client", { { "locale", "xxXX" } }).find("no locale xxXX under ") == 0u);
    BOOST_TEST(Failure("client", { { "locale", "xxXX" } }).find("installed: enUS") != std::string::npos);
    BOOST_TEST(Json("sql", { { "sql", "SELECT name FROM Spell WHERE id = 133" } })["row"]["name"].get<std::string>() == "Fireball");
}

BOOST_AUTO_TEST_CASE(a_failed_open_keeps_the_session)
{
    BOOST_TEST(Failure("client", { { "root", mpq::PathToUtf8(TestClient::Get().Scratch() / "no-such-client") } }).find("no Data") == 0u);
    BOOST_TEST(Json("sql", { { "sql", "SELECT 1 AS a" } })["row"]["a"].get<int>() == 1);

    const fs::path empty = TestClient::Get().Scratch() / "EmptyClient2";
    fs::create_directories(empty / "Data");
    BOOST_TEST(Failure("client", { { "root", mpq::PathToUtf8(empty) } }).find("no archives could be opened") == 0u);
    BOOST_TEST(Json("sql", { { "sql", "SELECT name FROM Spell WHERE id = 133" } })["row"]["name"].get<std::string>() == "Fireball");
}

BOOST_AUTO_TEST_CASE(reopening_starts_clean)
{
    Text("sql", { { "sql", "SELECT id FROM Spell LIMIT 1" } });
    const json loaded = Json("client")["loaded_tables"];
    BOOST_TEST(loaded["columns"][0].get<std::string>() == "table");
    BOOST_TEST(Has(ColumnOf(loaded, 0), "Spell"));
    const json reopened = Json("client", { { "root", mpq::PathToUtf8(TestClient::Get().Root()) } });
    BOOST_TEST(reopened["loaded_tables"]["rows"].empty());
}

BOOST_AUTO_TEST_CASE(no_root_is_a_clear_error)
{
    Session noRoot({}, mpq::ClientOptions{});
    mcp::Server local("t", "1", "");
    RegisterTools(local, noRoot);
    const json reply = local.Handle({ { "id", 1 }, { "method", "tools/call" }, { "params", { { "name", "client" } } } });
    BOOST_TEST(reply["result"]["isError"].get<bool>());
    BOOST_TEST(reply["result"]["content"][0]["text"].get<std::string>().find("no game root") == 0u);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_sql_limits, McpFixture)

BOOST_AUTO_TEST_CASE(max_rows_zero_gives_the_columns_only)
{
    const json out = Json("sql", { { "sql", "SELECT id, name FROM Spell" }, { "max_rows", 0 } });
    BOOST_TEST(out["row_count"].get<int>() == 0);
    BOOST_TEST(out["rows"].empty());
    BOOST_TEST(out["columns"].size() == 2u);
    BOOST_TEST(out["truncated"].get<bool>());
    BOOST_TEST(out["total_rows"].get<int>() == Json("sql", { { "sql", "SELECT COUNT(*) AS n FROM Spell" } })["row"]["n"].get<int>());
}

BOOST_AUTO_TEST_CASE(a_cut_result_says_how_many_rows_there_are)
{
    const int total = Json("sql", { { "sql", "SELECT COUNT(*) AS n FROM Spell" } })["row"]["n"].get<int>();
    const json cut = Json("sql", { { "sql", "SELECT id FROM Spell" }, { "max_rows", 2 } });
    BOOST_TEST(cut["row_count"].get<int>() == 2);
    BOOST_TEST(cut["truncated"].get<bool>());
    BOOST_TEST(cut["total_rows"].get<int>() == total);

    const json whole = Json("sql", { { "sql", "SELECT id FROM Spell" } });
    BOOST_TEST(whole["row_count"].get<int>() == total);
    BOOST_TEST(!whole.contains("truncated"));
    BOOST_TEST(!whole.contains("total_rows"));
}

BOOST_AUTO_TEST_CASE(a_misspelled_column_gets_the_right_name_and_no_generic_advice)
{
    const std::string error = Failure("sql", { { "sql", "SELECT stackAmount FROM Spell" } });
    BOOST_TEST(error == "sql error: no such column: stackAmount (did you mean: cumulativeAura?)");
    const std::string unknown = Failure("sql", { { "sql", "SELECT qqqqqqqq FROM Spell" } });
    BOOST_TEST(unknown.find("client's field names") != std::string::npos);
    BOOST_TEST(unknown.find("effect_0") == std::string::npos);
    BOOST_TEST(Failure("sql", { { "sql", "SELECT field_2 FROM SkillLineAbility" } }).find("did you mean") == std::string::npos);
    BOOST_TEST(Failure("dbc", { { "table", "Spel" } }) == "no such DBC: Spel (did you mean: Spell?)");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_file, McpFixture)

BOOST_AUTO_TEST_CASE(list_gives_names_sizes_and_archives)
{
    const json out = Json("file", { { "filter", "*.wdt" } });
    BOOST_TEST(out["total_matches"].get<int>() == 2);
    const std::vector<std::string> columns{ "name", "size", "archive" };
    BOOST_TEST(out["columns"].get<std::vector<std::string>>() == columns, boost::test_tools::per_element());
    BOOST_TEST(out["rows"][1][0].get<std::string>() == "World\\Maps\\Kalimdor\\Kalimdor.wdt");
    BOOST_TEST(out["rows"][1][1].get<int>() == 5);

    const json source = Json("file", { { "op", "which" }, { "name", "World\\Maps\\Kalimdor\\Kalimdor.wdt" } })["read_from"];
    BOOST_TEST(out["rows"][1][2].get<int>() == source["index"].get<int>());
    BOOST_TEST(out["archives"][fmt::to_string(source["index"].get<int>())].get<std::string>() == source["archive"].get<std::string>());
    BOOST_TEST(out["archives"].size() <= 2u);
}

BOOST_AUTO_TEST_CASE(list_filters_and_pages)
{
    BOOST_TEST(Json("file", { { "prefix", "world/maps/" } })["total_matches"].get<int>() == 3);
    BOOST_TEST(Json("file", { { "prefix", "World\\Maps\\Azeroth\\" }, { "extension", "adt" } })["total_matches"].get<int>() == 1);
    BOOST_TEST(Json("file", { { "extension", ".lua" } })["total_matches"].get<int>() == 4);
    BOOST_TEST(Json("file", { { "filter", "fixture" } })["total_matches"].get<int>() == 2);
    const json page = Json("file", { { "prefix", "World" }, { "offset", 1 }, { "limit", 1 } });
    BOOST_TEST(page["total_matches"].get<int>() == 3);
    BOOST_TEST(page["rows"].size() == 1u);
    BOOST_TEST(page["rows"][0][0].get<std::string>() == "World\\Maps\\Azeroth\\Azeroth_1_1.adt");
    BOOST_TEST(page["truncated"].get<bool>());
    BOOST_TEST(!Json("file", { { "prefix", "World" }, { "offset", 2 }, { "limit", 1 } })["truncated"].get<bool>());
}

BOOST_AUTO_TEST_CASE(dirs_summarize_a_folder)
{
    const json root = Json("file", { { "op", "dirs" } });
    const auto names = ColumnOf(root, 0);
    BOOST_TEST(Has(names, "Interface"));
    BOOST_TEST(Has(names, "World"));
    BOOST_TEST(Has(names, "DBFilesClient"));

    const json maps = Json("file", { { "op", "dirs" }, { "prefix", "world\\maps" } });
    BOOST_TEST(maps["total_dirs"].get<int>() == 2);
    BOOST_TEST(maps["files_here"].get<int>() == 0);
    BOOST_TEST(maps["rows"][0][0].get<std::string>() == "Azeroth");
    BOOST_TEST(maps["rows"][0][1].get<int>() == 2);
    BOOST_TEST(maps["rows"][0][2].get<int>() == 12);
    BOOST_TEST(!maps["truncated"].get<bool>());

    const json firstDir = Json("file", { { "op", "dirs" }, { "prefix", "world\\maps" }, { "limit", 1 } });
    BOOST_TEST(firstDir["rows"].size() == 1u);
    BOOST_TEST(firstDir["truncated"].get<bool>());
    const json secondDir = Json("file", { { "op", "dirs" }, { "prefix", "world\\maps" }, { "offset", 1 } });
    BOOST_TEST(secondDir["rows"].size() == 1u);
    BOOST_TEST(secondDir["rows"][0][0].get<std::string>() != "Azeroth");
    BOOST_TEST(!secondDir["truncated"].get<bool>());

    const json leaf = Json("file", { { "op", "dirs" }, { "prefix", "Interface\\Icons\\" } });
    BOOST_TEST(leaf["files_here"].get<int>() == 2);
    BOOST_TEST(leaf["rows"].empty());

    BOOST_TEST(Failure("file", { { "op", "dirs" }, { "prefix", "No\\Such" } }).find("no files under") == 0u);
}

BOOST_AUTO_TEST_CASE(grep_finds_lines_in_text_files)
{
    const json out = Json("file", { { "op", "grep" }, { "text", "getspellinfo" } });
    BOOST_TEST(out["matches"].get<int>() == 2);
    BOOST_TEST(!out["truncated"].get<bool>());
    const json& hits = out["hits"]["Interface\\FrameXML\\Fixture.lua"];
    BOOST_TEST(hits[0][0].get<int>() == 2);
    BOOST_TEST(hits[0][1].get<std::string>() == "function GetSpellInfo(id)");
    BOOST_TEST(hits[1][0].get<int>() == 6);
}

BOOST_AUTO_TEST_CASE(grep_is_filtered_capped_and_regular)
{
    BOOST_TEST(Json("file", { { "op", "grep" }, { "text", "(?-i)GETSPELLINFO" } })["matches"].get<int>() == 1);
    BOOST_TEST(Json("file", { { "op", "grep" }, { "text", "frame name=\"\\w+\"" }, { "extension", "xml" } })["matches"].get<int>() == 1);
    BOOST_TEST(Json("file", { { "op", "grep" }, { "text", "getspellinfo" }, { "extension", "xml" } })["matches"].get<int>() == 0);
    BOOST_TEST(Json("file", { { "op", "grep" }, { "text", "MVER" } })["matches"].get<int>() == 0);
    BOOST_TEST(Json("file", { { "op", "grep" }, { "text", "MVER" }, { "extension", "wdt" } })["matches"].get<int>() == 2);
    const json capped = Json("file", { { "op", "grep" }, { "text", "строка" }, { "filter", "Long.txt" }, { "limit", 3 } });
    BOOST_TEST(capped["matches"].get<int>() == 3);
    BOOST_TEST(capped["truncated"].get<bool>());
    BOOST_TEST(Failure("file", { { "op", "grep" }, { "text", "(" } }).find("bad regular expression") == 0u);
    BOOST_TEST(Failure("file", { { "op", "grep" }, { "text", "(.+)+\\x01" }, { "filter", "Fixture.lua" } }).find("bad regular expression") == 0u);
    BOOST_TEST(Failure("file", { { "op", "grep" } }).find("missing required argument 'text'") == 0u);
}

BOOST_AUTO_TEST_CASE(grep_goes_on_where_a_page_ended)
{
    const auto page = [&](int offset, int limit) { return Json("file", { { "op", "grep" }, { "text", "строка" }, { "filter", "Long.txt" }, { "offset", offset }, { "limit", limit } }); };
    const std::string file = "Interface\\FrameXML\\Long.txt";

    const json first = page(0, 3);
    BOOST_TEST(first["hits"][file][2][0].get<int>() == 3);
    const json next = page(3, 3);
    BOOST_TEST(next["offset"].get<int>() == 3);
    BOOST_TEST(next["hits"][file][0][0].get<int>() == 4);

    const json last = page(1999, 5);
    BOOST_TEST(last["matches"].get<int>() == 1);
    BOOST_TEST(last["hits"][file][0][0].get<int>() == 2000);
    BOOST_TEST(!last["truncated"].get<bool>());
    BOOST_TEST(!page(1999, 1)["truncated"].get<bool>());
    BOOST_TEST(page(5000, 5)["matches"].get<int>() == 0);
}

BOOST_AUTO_TEST_CASE(a_large_limit_does_not_lift_the_byte_limit_of_grep)
{
    const auto page = [&](int offset) { return Text("file", { { "op", "grep" }, { "text", "строка" }, { "filter", "Long.txt" }, { "offset", offset }, { "limit", 100000 } }); };
    int total = 0;
    bool truncated = true;
    while (truncated)
    {
        const std::string text = page(total);
        BOOST_TEST(text.size() <= 40u * 1024);
        const json out = json::parse(text);
        BOOST_REQUIRE(out["matches"].get<int>() > 0);
        total += out["matches"].get<int>();
        truncated = out["truncated"].get<bool>();
    }
    BOOST_TEST(total == 2000);
    BOOST_TEST(json::parse(page(0))["truncated"].get<bool>());
}

BOOST_AUTO_TEST_CASE(which_names_the_archive_and_shadowed_copies)
{
    const json out = Json("file", { { "op", "which" }, { "name", std::string(kShadowedFile) } });
    BOOST_TEST(out["size"].get<int>() == 16);
    BOOST_TEST(out["read_from"]["archive"].get<std::string>() == "Data\\patch-2.MPQ");
    BOOST_TEST(out["shadowed_copies"][0]["archive"].get<std::string>() == "Data\\common.MPQ");
    BOOST_TEST(Failure("file", { { "op", "which" }, { "name", "no\\such" } }) == "not found: no\\such");
}

BOOST_AUTO_TEST_CASE(a_file_deleted_by_a_patch_does_not_exist_for_the_client)
{
    const std::string name(kDeletedFile);
    const json out = Json("file", { { "op", "which" }, { "name", name } });
    BOOST_TEST(out["deleted_by"]["archive"].get<std::string>() == "Data\\patch.MPQ");
    BOOST_TEST(!out.contains("read_from"));
    BOOST_TEST(out["shadowed_copies"][0]["archive"].get<std::string>() == "Data\\common.MPQ");
    BOOST_TEST(Failure("file", { { "name", name } }).find("is deleted by Data\\patch.MPQ") != std::string::npos);
    BOOST_TEST(Json("file", { { "filter", "Removed.lua" } })["total_matches"].get<int>() == 0);

    const json lower = Tool("file", { { "name", name }, { "archive", out["shadowed_copies"][0]["index"] } });
    BOOST_TEST(lower["content"][1]["text"].get<std::string>() == "-- deleted by a patch\n");
    BOOST_TEST(Failure("file", { { "name", name }, { "archive", out["deleted_by"]["index"] } }).find("is deleted by") != std::string::npos);

    BOOST_TEST(Failure("sql", { { "sql", "SELECT * FROM CharVariations" } }).find("is deleted by") != std::string::npos);
    BOOST_TEST(Failure("dbc", { { "table", "CharVariations" } }).find("is deleted by") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(forward_slashes_work_everywhere_a_path_is_taken)
{
    BOOST_TEST(Tool("file", { { "name", "Interface/FrameXML/Fixture.lua" } })["content"][1]["text"].get<std::string>().find("-- line one") == 0u);
    BOOST_TEST(Json("file", { { "op", "which" }, { "name", "Interface/FrameXML/Fixture.lua" } })["read_from"]["archive"].get<std::string>() == "Data\\common.MPQ");
    BOOST_TEST(Json("file", { { "filter", "world/maps/azeroth/*.wdt" } })["total_matches"].get<int>() == 1);
}

BOOST_AUTO_TEST_CASE(read_text_hex_base64)
{
    json result = Tool("file", { { "name", std::string(kShadowedFile) } });
    json meta = json::parse(result["content"][0]["text"].get<std::string>());
    BOOST_TEST(meta["encoding"].get<std::string>() == "text");
    BOOST_TEST(meta["archive"].get<std::string>() == "Data\\patch-2.MPQ");
    BOOST_TEST(result["content"][1]["text"].get<std::string>() == "-- patched copy\n");

    result = Tool("file", { { "name", "Binary\\Data.bin" } });
    meta = json::parse(result["content"][0]["text"].get<std::string>());
    BOOST_TEST(meta["encoding"].get<std::string>() == "hex");
    BOOST_TEST(result["content"][1]["text"].get<std::string>().find("00000000  00 01 02 FF FE 00 41 42") == 0u);

    result = Tool("file", { { "name", "Binary\\Data.bin" }, { "encoding", "base64" } });
    BOOST_TEST(result["content"][1]["text"].get<std::string>() == "AAEC//4AQUI=");

    BOOST_TEST(Failure("file", { { "name", "Binary\\Data.bin" }, { "encoding", "rot13" } }).find("encoding must be") == 0u);
    BOOST_TEST(Failure("file", { { "name", "no\\such" } }) == "not found: no\\such");
    BOOST_TEST(Failure("file", { { "name", std::string(kLuaFile) }, { "archive", 99 } }).find("out of range") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(read_a_shadowed_copy_by_archive)
{
    const auto copies = Json("file", { { "op", "which" }, { "name", std::string(kShadowedFile) } });
    const int base = copies["shadowed_copies"][0]["index"].get<int>();
    const json result = Tool("file", { { "name", std::string(kShadowedFile) }, { "archive", base } });
    BOOST_TEST(result["content"][1]["text"].get<std::string>() == "-- base copy\n");
}

BOOST_AUTO_TEST_CASE(read_by_offset_never_cuts_a_character)
{
    json result = Tool("file", { { "name", "Interface\\FrameXML\\Long.txt" }, { "length", 7 } });
    const std::string first = result["content"][1]["text"].get<std::string>();
    BOOST_TEST(first == "стр");
    const json meta = json::parse(result["content"][0]["text"].get<std::string>());
    BOOST_TEST(meta["length"].get<int>() == 6);
    BOOST_TEST(meta["truncated"].get<bool>());

    result = Tool("file", { { "name", "Interface\\FrameXML\\Long.txt" }, { "offset", 6 }, { "length", 4 } });
    BOOST_TEST(result["content"][1]["text"].get<std::string>() == "ок");
}

BOOST_AUTO_TEST_CASE(read_by_line)
{
    json result = Tool("file", { { "name", "Interface\\FrameXML\\Long.txt" }, { "line", 11 }, { "lines", 2 } });
    BOOST_TEST(result["content"][1]["text"].get<std::string>() == "строка 10\nстрока 11\n");
    json meta = json::parse(result["content"][0]["text"].get<std::string>());
    BOOST_TEST(meta["total_lines"].get<int>() == 2000);
    BOOST_TEST(meta["truncated"].get<bool>());
    BOOST_TEST(meta["next_line"].get<int>() == 13);

    result = Tool("file", { { "name", "Interface\\FrameXML\\Long.txt" }, { "line", 2000 }, { "lines", 50 } });
    BOOST_TEST(result["content"][1]["text"].get<std::string>() == "строка 1999\n");
    meta = json::parse(result["content"][0]["text"].get<std::string>());
    BOOST_TEST(!meta["truncated"].get<bool>());
    BOOST_TEST(!meta.contains("next_line"));

    result = Tool("file", { { "name", "Interface\\FrameXML\\Long.txt" }, { "line", 9999 } });
    BOOST_TEST(result["content"][1]["text"].get<std::string>() == "");

    result = Tool("file", { { "name", "Interface\\FrameXML\\Long.txt" }, { "line", 1 } });
    meta = json::parse(result["content"][0]["text"].get<std::string>());
    BOOST_TEST(meta["length"].get<int>() > 0);
    BOOST_TEST(std::count(result["content"][1]["text"].get_ref<const std::string&>().begin(), result["content"][1]["text"].get_ref<const std::string&>().end(), '\n') == 200);

    BOOST_TEST(meta["next_line"].get<int>() == 201);

    result = Tool("file", { { "name", "Interface\\FrameXML\\Long.txt" }, { "lines", 2 } });
    BOOST_TEST(result["content"][1]["text"].get<std::string>() == "строка 0\nстрока 1\n");
}

BOOST_AUTO_TEST_CASE(read_by_line_refuses_what_it_would_ignore)
{
    const std::string file = "Interface\\FrameXML\\Long.txt";
    const std::string refusal = "line and lines give whole lines of text: they do not go with offset, length or encoding hex or base64";
    for (const char* key : { "line", "lines" })
        BOOST_TEST_CONTEXT(key)
        {
            BOOST_TEST(Failure("file", { { "name", file }, { key, 2 }, { "offset", 0 } }) == refusal);
            BOOST_TEST(Failure("file", { { "name", file }, { key, 2 }, { "length", 10 } }) == refusal);
            BOOST_TEST(Failure("file", { { "name", file }, { key, 2 }, { "encoding", "hex" } }) == refusal);
            BOOST_TEST(Failure("file", { { "name", file }, { key, 2 }, { "encoding", "BASE64" } }) == refusal);
            BOOST_TEST(Failure("file", { { "name", file }, { key, 2 }, { "encoding", "rot13" } }).find("encoding must be") == 0u);

            for (const char* encoding : { "text", "AUTO" })
            {
                const json meta = json::parse(Tool("file", { { "name", file }, { key, 2 }, { "encoding", encoding } })["content"][0]["text"].get<std::string>());
                BOOST_TEST(meta["encoding"].get<std::string>() == "text");
                BOOST_TEST(meta.contains("total_lines"));
            }
        }

    const json binary = json::parse(Tool("file", { { "name", "Binary\\Data.bin" }, { "line", 1 } })["content"][0]["text"].get<std::string>());
    BOOST_TEST(binary["encoding"].get<std::string>() == "text");
}

BOOST_AUTO_TEST_CASE(read_by_line_gives_whole_lines_and_where_to_go_on)
{
    const std::string file = "Interface\\FrameXML\\Wide.txt";
    const auto page = [&](int line) { return Tool("file", { { "name", file }, { "line", line }, { "lines", 1000 } }); };

    json result = page(1);
    json meta = json::parse(result["content"][0]["text"].get<std::string>());
    std::string text = result["content"][1]["text"].get<std::string>();
    BOOST_TEST(meta["next_line"].get<int>() == 390);
    BOOST_TEST(text.size() == 389u * 100);
    BOOST_TEST(meta["length"].get<size_t>() == text.size());
    BOOST_TEST(text.back() == '\n');
    BOOST_TEST(meta["truncated"].get<bool>());

    result = page(390);
    meta = json::parse(result["content"][0]["text"].get<std::string>());
    text = result["content"][1]["text"].get<std::string>();
    BOOST_TEST(meta["next_line"].get<int>() == 501);
    BOOST_TEST(text.size() == 111u * 100);

    BOOST_TEST(Failure("file", { { "name", file }, { "line", 501 } }) == "line 501 alone is over the 40 KB limit: read it with offset and length, from offset 50000");

    result = page(502);
    meta = json::parse(result["content"][0]["text"].get<std::string>());
    BOOST_TEST(result["content"][1]["text"].get<std::string>().size() == 10u * 100);
    BOOST_TEST(!meta.contains("next_line"));
    BOOST_TEST(!meta["truncated"].get<bool>());
}

BOOST_AUTO_TEST_CASE(extract_writes_the_winning_copy)
{
    const fs::path dir = TestClient::Get().Scratch() / mpq::PathFromUtf8("Извлечение");
    json out = Json("file", { { "op", "extract" }, { "name", std::string(kShadowedFile) }, { "out_path", mpq::PathToUtf8(dir) + "\\" } });
    const fs::path written = mpq::PathFromUtf8(out["written"].get<std::string>());
    const auto bytes = mpq::ReadDiskFile(written);
    BOOST_REQUIRE(bytes.has_value());
    BOOST_TEST(std::string(bytes->begin(), bytes->end()) == "-- patched copy\n");
    BOOST_TEST(out["archive"].get<std::string>() == "Data\\patch-2.MPQ");

    const fs::path single = dir / "single.lua";
    Json("file", { { "op", "extract" }, { "name", std::string(kLuaFile) }, { "out_path", mpq::PathToUtf8(single) } });
    BOOST_TEST(fs::is_regular_file(single));

    BOOST_TEST(Failure("file", { { "op", "extract" }, { "name", std::string(kLuaFile) }, { "out_path", mpq::PathToUtf8(single / "under-a-file.lua") } }).find("cannot write") == 0u);
}

BOOST_AUTO_TEST_CASE(extract_never_guesses_where_to_write)
{
    BOOST_TEST(Failure("file", { { "op", "extract" }, { "name", std::string(kLuaFile) } }) == "missing required argument 'out_path'");
    BOOST_TEST(Failure("file", { { "op", "extract" }, { "name", std::string(kLuaFile) }, { "out_path", "relative\\x.lua" } }) == "out_path must be absolute: relative\\x.lua");
    BOOST_TEST(Failure("file", { { "op", "unpack" }, { "filter", "*.wdt" }, { "out_path", "relative" } }) == "out_path must be absolute: relative");
    BOOST_TEST(Failure("file", { { "op", "extract" }, { "out_path", mpq::PathToUtf8(TestClient::Get().Scratch()) } }) == "missing required argument 'name'");
    BOOST_TEST(!fs::exists("relative"));

    const fs::path file = TestClient::Get().Scratch() / "multi.bin";
    BOOST_TEST(Failure("file", { { "op", "unpack" }, { "filter", "*.wdt" }, { "out_path", mpq::PathToUtf8(file) } }).find("filters select many files") == 0u);
    BOOST_TEST(!fs::exists(file));
}

BOOST_AUTO_TEST_CASE(extract_writes_one_file_unpack_writes_a_selection)
{
    const std::string dir = mpq::PathToUtf8(TestClient::Get().Scratch() / "one_or_many") + "\\";
    BOOST_TEST(Failure("file", { { "op", "extract" }, { "name", "world/maps/azeroth/*.adt" }, { "out_path", dir } }) == "extract writes one file; unpack writes the files a 'filter' selects");
    BOOST_TEST(Failure("file", { { "op", "extract" }, { "name", "World\\Maps\\?zeroth\\Azeroth.wdt" }, { "out_path", dir } }) == "extract writes one file; unpack writes the files a 'filter' selects");
    BOOST_TEST(Failure("file", { { "op", "unpack" }, { "name", std::string(kLuaFile) }, { "out_path", dir } }) == "unpack selects files with 'filter', 'prefix' or 'extension'; extract writes the one file 'name' gives");
    BOOST_TEST(Failure("file", { { "op", "unpack" }, { "out_path", dir } }) == "select the files with 'filter', 'prefix' or 'extension'");
    BOOST_TEST(!fs::exists(TestClient::Get().Scratch() / "one_or_many"));
}

BOOST_AUTO_TEST_CASE(unpack_writes_every_matching_file)
{
    const fs::path dir = TestClient::Get().Scratch() / mpq::PathFromUtf8("Массовое");
    json out = Json("file", { { "op", "unpack" }, { "filter", "*.wdt" }, { "out_path", mpq::PathToUtf8(dir) + "\\" } });
    BOOST_TEST(out["matched"].get<int>() == 2);
    BOOST_TEST(out["written"].get<int>() == 2);
    BOOST_TEST(out["bytes"].get<int>() == 9);
    BOOST_TEST(!out["truncated"].get<bool>());
    BOOST_TEST(fs::is_regular_file(dir / "World" / "Maps" / "Azeroth" / "Azeroth.wdt"));
    const auto winner = mpq::ReadDiskFile(dir / "World" / "Maps" / "Kalimdor" / "Kalimdor.wdt");
    BOOST_TEST(std::string(winner->begin(), winner->end()) == "MVER2");

    BOOST_TEST(Json("file", { { "op", "unpack" }, { "filter", "*.wdt" }, { "out_path", mpq::PathToUtf8(dir) } })["written"].get<int>() == 2);

    out = Json("file", { { "op", "unpack" }, { "filter", "world/maps/azeroth/*.adt" }, { "out_path", mpq::PathToUtf8(dir / "byname") + "/" } });
    BOOST_TEST(out["written"].get<int>() == 1);
    BOOST_TEST(fs::is_regular_file(dir / "byname" / "World" / "Maps" / "Azeroth" / "Azeroth_1_1.adt"));

    out = Json("file", { { "op", "unpack" }, { "prefix", "World/Maps/" }, { "extension", "wdt" }, { "limit", 1 }, { "out_path", mpq::PathToUtf8(dir / "limited") + "\\" } });
    BOOST_TEST(out["matched"].get<int>() == 2);
    BOOST_TEST(out["written"].get<int>() == 1);
    BOOST_TEST(out["truncated"].get<bool>());

    out = Json("file", { { "op", "unpack" }, { "filter", "*.wdt" }, { "out_path", mpq::PathToUtf8(TestClient::Get().Scratch() / "Массовое" / "World" / "Maps" / "Azeroth" / "Azeroth.wdt" / "under-a-file") + "\\" } });
    BOOST_TEST(out["written"].get<int>() == 0);
    BOOST_TEST(out["failed"].size() == 2u);

    out = Json("file", { { "op", "unpack" }, { "filter", "Removed.lua" }, { "out_path", mpq::PathToUtf8(dir / "none") + "\\" } });
    BOOST_TEST(out["matched"].get<int>() == 0);
}

BOOST_AUTO_TEST_CASE(probe_gives_texture_facts_and_a_png_on_request)
{
    const json result = Tool("file", { { "op", "probe" }, { "name", "Interface\\Icons\\Spell_Fire.blp" }, { "max_size", 256 } });
    const json meta = json::parse(result["content"][0]["text"].get<std::string>());
    BOOST_TEST(meta["name"].get<std::string>() == "Interface\\Icons\\Spell_Fire.blp");
    BOOST_TEST(meta["size"].get<int>() > 0);
    BOOST_TEST(!meta["archive"].get<std::string>().empty());
    BOOST_TEST(meta["width"].get<int>() == 2);
    BOOST_TEST(meta["format"].get<std::string>() == "BLP2 uncompressed BGRA");
    BOOST_TEST(meta.contains("mip_levels"));
    BOOST_TEST(meta.contains("alpha"));
    BOOST_TEST(result["content"][1]["type"].get<std::string>() == "image");
    BOOST_TEST(result["content"][1]["mimeType"].get<std::string>() == "image/png");
    BOOST_TEST(result["content"][1]["data"].get<std::string>().find("iVBOR") == 0u);

    const json noPreview = Tool("file", { { "op", "probe" }, { "name", "Interface\\Icons\\Spell_Fire.blp" } });
    BOOST_TEST(noPreview["content"].size() == 1u);

    BOOST_TEST(Failure("file", { { "op", "probe" }, { "name", "Interface\\Icons\\Bad.blp" } }).find("Bad.blp: ") != std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_sql, McpFixture)

BOOST_AUTO_TEST_CASE(one_row_is_an_object_many_are_a_table)
{
    json out = Json("sql", { { "sql", "SELECT id, name FROM Spell WHERE id = 133" } });
    BOOST_TEST(out["row_count"].get<int>() == 1);
    BOOST_TEST(out["row"]["name"].get<std::string>() == "Fireball");
    BOOST_TEST(!out.contains("loaded_tables"));

    out = Json("sql", { { "sql", "SELECT id, name FROM Spell WHERE name = 'Fireball'" } });
    BOOST_TEST(out["row_count"].get<int>() == 2);
    BOOST_TEST(out["columns"][1].get<std::string>() == "name");
    BOOST_TEST(out["rows"][1][0].get<int>() == 143);
}

BOOST_AUTO_TEST_CASE(empty_results_and_limits)
{
    json out = Json("sql", { { "sql", "SELECT id FROM Spell WHERE id = -1" } });
    BOOST_TEST(out["row_count"].get<int>() == 0);
    BOOST_TEST(out["rows"].empty());

    out = Json("sql", { { "sql", "SELECT id FROM Spell" }, { "max_rows", 2 } });
    BOOST_TEST(out["row_count"].get<int>() == 2);
    BOOST_TEST(out["truncated"].get<bool>());
}

BOOST_AUTO_TEST_CASE(asking_for_rows_does_not_lift_the_byte_limit)
{
    const std::string sql = "WITH RECURSIVE n(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM n WHERE x < 400) SELECT x, printf('%.1000c', 'y') FROM n";
    for (const json& args : { json{ { "sql", sql } }, json{ { "sql", sql }, { "max_rows", 400 } } })
    {
        const std::string text = Text("sql", args);
        const json cut = json::parse(text);
        BOOST_TEST(text.size() <= 40u * 1024);
        BOOST_TEST(cut["truncated"].get<bool>());
        BOOST_TEST(cut["rows"].size() > 30u);
        BOOST_TEST(cut["total_rows"].get<int>() == 400);
    }
}

BOOST_AUTO_TEST_CASE(the_byte_limit_is_the_size_of_the_answer_for_any_kind_of_cell)
{
    for (const char* cells : { "x", "x, x, x, x, x, x, x, x", "x * 0.5", "NULL, x", "char(10, 34, 92, 9) || x", "printf('%.60c', char(1)) || x", "'строка' || x" })
        BOOST_TEST_CONTEXT(cells)
        {
            const std::string sql = fmt::format("WITH RECURSIVE n(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM n WHERE x < 50000) SELECT {} FROM n", cells);
            const std::string text = Text("sql", { { "sql", sql }, { "max_rows", 100000 } });
            BOOST_TEST(text.size() <= 40u * 1024);
            BOOST_TEST(text.size() > 38u * 1000);
            BOOST_TEST(json::parse(text)["truncated"].get<bool>());
        }
}

BOOST_AUTO_TEST_CASE(a_read_fits_the_byte_limit_in_every_encoding)
{
    for (const char* encoding : { "text", "hex", "base64" })
        BOOST_TEST_CONTEXT(encoding)
        {
            const json result = Tool("file", { { "name", "Interface\\FrameXML\\Long.txt" }, { "encoding", encoding }, { "length", 99999999 } });
            BOOST_TEST(result["content"][0]["text"].get<std::string>().size() + result["content"][1]["text"].get<std::string>().size() <= 40u * 1024);
        }
}

BOOST_AUTO_TEST_CASE(a_row_over_the_byte_limit_is_refused)
{
    BOOST_TEST(Failure("sql", { { "sql", "SELECT hex(zeroblob(50000)) AS x" } }).find("the first row alone is over the 40 KB limit") == 0u);
    const json first = Json("sql", { { "sql", "SELECT 'small' AS x UNION ALL SELECT hex(zeroblob(50000))" } });
    BOOST_TEST(first["row"]["x"].get<std::string>() == "small");
    BOOST_TEST(first["truncated"].get<bool>());
    BOOST_TEST(first["total_rows"].get<int>() == 2);
}

BOOST_AUTO_TEST_CASE(errors_carry_a_hint)
{
    BOOST_TEST(Failure("sql", { { "sql", "SELECT qqqqqqqq FROM Spell" } }).find("field names") != std::string::npos);
    BOOST_TEST(Failure("sql", { { "sql", "SELECT * FROM Qqqqqqqq" } }).find("dbc_tables") != std::string::npos);
    BOOST_TEST(Failure("sql", { { "sql", "DROP TABLE Spell" } }).find("read-only") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(temp_tables_live_between_calls)
{
    Text("sql", { { "sql", "CREATE TEMP TABLE mine AS SELECT 5 AS v" } });
    BOOST_TEST(Json("sql", { { "sql", "SELECT v FROM mine" } })["row"]["v"].get<int>() == 5);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_dbc, McpFixture)

BOOST_AUTO_TEST_CASE(describe_is_compact)
{
    const json out = Json("dbc", { { "table", "SpellDuration" } });
    BOOST_TEST(out["table"].get<std::string>() == "SpellDuration");
    BOOST_TEST(out["struct"].get<std::string>() == "SpellDurationRec");
    BOOST_TEST(out["record_size"].get<int>() == 16);
    BOOST_TEST(out["client_record_size"].get<int>() == 16);
    BOOST_TEST(out["layout_matched"].get<bool>());
    BOOST_TEST(out["columns"][1].get<std::string>() == "duration INTEGER");

    const json spell = Json("dbc", { { "table", "spell.dbc" } });
    BOOST_TEST(spell["table"].get<std::string>() == "Spell");
    BOOST_TEST(spell["record_size"].get<int>() == 936);
    BOOST_TEST(spell["client_record_size"].get<int>() == 680);

    const json cache = Json("dbc", { { "table", "ItemCache" } });
    BOOST_TEST(cache["table"].get<std::string>() == "ItemCache");
    BOOST_TEST(Failure("dbc", { { "table", "Nope" } }).find("no such DBC") == 0u);
    BOOST_TEST(Failure("dbc").find("missing required argument 'table'") == 0u);
}

BOOST_AUTO_TEST_CASE(row_omits_blanks_and_gives_both_offsets)
{
    const json out = Json("dbc", { { "table", "Spell" }, { "id", 143 } });
    BOOST_TEST(out["index"].get<int>() == 1);
    BOOST_TEST(out["file_offset"].get<int>() == 20 + 936);
    BOOST_TEST(out["client_offset"].get<int>() == 680);
    BOOST_TEST(out["values"]["id"].get<int>() == 143);
    BOOST_TEST(out["values"]["name"].get<std::string>() == "Fireball");
    BOOST_TEST(out["values"]["speed"].get<double>() == 24.5);
    BOOST_TEST(!out["values"].contains("mechanic"));
    BOOST_TEST(out["omitted_blank_columns"].get<int>() > 100);

    BOOST_TEST(Json("dbc", { { "table", "Spell" }, { "index", 0 } })["values"]["id"].get<int>() == 133);
    BOOST_TEST(Failure("dbc", { { "table", "Spell" }, { "id", 1 } }) == "no such record in Spell");
    BOOST_TEST(Failure("dbc", { { "table", "Spell" }, { "index", 500 } }) == "no such record in Spell");
    BOOST_TEST(Failure("dbc", { { "table", "Spell" }, { "index", -1 } }) == "no such record in Spell");
    BOOST_TEST(Failure("dbc", { { "table", "ItemCache" }, { "id", 1000 } }).find("no record layout") != std::string::npos);
    BOOST_TEST(Failure("dbc", { { "table", "Spell" }, { "op", "row" } }).find("pass 'id'") == 0u);
}

BOOST_AUTO_TEST_CASE(diff_lists_only_what_differs)
{
    const json out = Json("dbc", { { "op", "diff" }, { "table", "Spell" }, { "id", kFireball }, { "other", kFireballRank2 } });
    const auto columns = ColumnOf(out, 0);
    BOOST_TEST(Has(columns, "id"));
    BOOST_TEST(Has(columns, "nameSubtext"));
    BOOST_TEST(Has(columns, "effectBasePoints_0"));
    BOOST_TEST(Has(columns, "manaCost"));
    BOOST_TEST(!Has(columns, "name"));
    BOOST_TEST(!Has(columns, "schoolMask"));
    BOOST_TEST(out["same_columns"].get<int>() + columns.size() == 170u);
    BOOST_TEST(Failure("dbc", { { "op", "diff" }, { "table", "Spell" }, { "id", 133 } }).find("pass 'id' and 'other'") == 0u);
    BOOST_TEST(Failure("dbc", { { "op", "diff" }, { "table", "Spell" }, { "id", 133 }, { "other", 1 } }) == "no such record in Spell");
}

BOOST_AUTO_TEST_CASE(struct_is_the_clients_memory_layout)
{
    const std::string out = Text("dbc", { { "op", "struct" }, { "table", "Spell" } });
    BOOST_TEST(out.find("struct SpellRec\n{\n") != std::string::npos);
    BOOST_TEST(out.find("/* 0x220 */ const char* name;") != std::string::npos);
    BOOST_TEST(out.find("/* 0x224 */ const char* nameSubtext;") != std::string::npos);
    BOOST_TEST(out.find("/* 0x244 */ uint32_t spellClassMask[3];") != std::string::npos);
    BOOST_TEST(out.find("/* 0x0D0 */ int32_t reagent[8];") != std::string::npos);
    BOOST_TEST(out.find("static_assert(sizeof(SpellRec) == 680);") != std::string::npos);
    BOOST_TEST(out.find("[16]") == std::string::npos);
    BOOST_TEST(out.find("pragma pack") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(struct_of_byte_records_and_generated_ids)
{
    const std::string condition = Text("dbc", { { "op", "struct" }, { "table", "SpellItemEnchantmentCondition" } });
    BOOST_TEST(condition.find("/* 0x004 */ uint8_t ltOperandType[5];") != std::string::npos);
    BOOST_TEST(condition.find("/* 0x00C */ int32_t ltOperand[5];") != std::string::npos);
    BOOST_TEST(condition.find("static_assert(sizeof(SpellItemEnchantmentConditionRec) == 72);") != std::string::npos);

    const std::string base = Text("dbc", { { "op", "struct" }, { "table", "CharBaseInfo" }, { "struct_name", "Mine" } });
    BOOST_TEST(base.find("struct Mine\n") != std::string::npos);
    BOOST_TEST(base.find("/* 0x004 */ int32_t generatedId;") != std::string::npos);
    BOOST_TEST(base.find("static_assert(sizeof(Mine) == 8);") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(search_finds_a_value_in_every_table)
{
    const json out = Json("dbc", { { "op", "search" }, { "value", kGlyphMajor } });
    BOOST_TEST(out["columns_matched"].get<int>() >= 2);
    const auto tables = ColumnOf(out, 0);
    const auto columns = ColumnOf(out, 1);
    BOOST_TEST(Has(columns, "spellId"));
    const size_t glyph = std::find(columns.begin(), columns.end(), "spellId") - columns.begin();
    BOOST_TEST(tables[glyph] == "GlyphProperties");
    BOOST_TEST(out["rows"][glyph][2].get<int>() == 1);
    BOOST_TEST(out["rows"][glyph][3][0].get<int>() == 11);
}

BOOST_AUTO_TEST_CASE(search_covers_unsigned_and_packed_cells_and_filters)
{
    BOOST_TEST(ColumnOf(Json("dbc", { { "op", "search" }, { "value", 4294967295ll } }), 0)[0] == "AnimationData");
    BOOST_TEST(ColumnOf(Json("dbc", { { "op", "search" }, { "value", -1 }, { "table", "AnimationData" } }), 1)[0] == "flags");
    BOOST_TEST(ColumnOf(Json("dbc", { { "op", "search" }, { "value", 0x12345678 } }), 1)[0] == "ltOperand_0");

    const json narrowed = Json("dbc", { { "op", "search" }, { "value", 133 }, { "column", "*trigger*" } });
    BOOST_TEST(narrowed["columns_matched"].get<int>() == 1);
    BOOST_TEST(ColumnOf(narrowed, 1)[0] == "effectTriggerSpell_0");
    BOOST_TEST(Json("dbc", { { "op", "search" }, { "value", 133 }, { "table", "Glyph" } })["columns_matched"].get<int>() == 0);

    const json capped = Json("dbc", { { "op", "search" }, { "value", 1 }, { "limit", 2 } });
    BOOST_TEST(capped["rows"].size() == 2u);
    BOOST_TEST(capped["columns_matched"].get<int>() > 2);
    BOOST_TEST(capped["truncated"].get<bool>());

    const json next = Json("dbc", { { "op", "search" }, { "value", 1 }, { "limit", 2 }, { "offset", 1 } });
    BOOST_TEST(next["offset"].get<int>() == 1);
    BOOST_TEST(next["columns_matched"] == capped["columns_matched"]);
    BOOST_TEST(next["rows"][0] == capped["rows"][1]);

    const json past = Json("dbc", { { "op", "search" }, { "value", 1 }, { "offset", capped["columns_matched"] } });
    BOOST_TEST(past["rows"].empty());
    BOOST_TEST(!past["truncated"].get<bool>());
}

BOOST_AUTO_TEST_CASE(search_finds_text_in_string_cells)
{
    const json out = Json("dbc", { { "op", "search" }, { "text", "SPELL_FIRE" } });
    BOOST_TEST(ColumnOf(out, 0)[0] == "SpellIcon");
    BOOST_TEST(ColumnOf(out, 1)[0] == "textureFilename");
    BOOST_TEST(out["rows"][0][3][0].get<int>() == 185);
    BOOST_TEST(ColumnOf(Json("dbc", { { "op", "search" }, { "text", "огненный" } }), 0)[0] == "Spell");
    BOOST_TEST(Failure("dbc", { { "op", "search" } }).find("pass 'value'") == 0u);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_lookup, McpFixture)

BOOST_AUTO_TEST_CASE(spell_by_id_and_name)
{
    BOOST_TEST(Text("lookup", { { "kind", "spell" }, { "id", 133 } }).find("Spell 133  Fireball") == 0u);
    json many = Json("lookup", { { "kind", "spell" }, { "name", "Fireball" } });
    BOOST_TEST(many["matches"]["rows"].size() == 2u);
    BOOST_TEST(!many["truncated"].get<bool>());
    many = Json("lookup", { { "kind", "spell" }, { "name", "Fireball" }, { "limit", 1 } });
    BOOST_TEST(many["truncated"].get<bool>());
    BOOST_TEST(Text("lookup", { { "kind", "spell" }, { "name", "Огненный" } }).find("Spell 300") == 0u);
    const json rend = Json("lookup", { { "kind", "spell" }, { "name", "Rend" } });
    const std::vector<std::string> columns{ "id", "name", "nameSubtext", "playerSpell" };
    BOOST_TEST(rend["matches"]["columns"].get<std::vector<std::string>>() == columns, boost::test_tools::per_element());
    BOOST_TEST(rend["matches"]["rows"][0][0].get<int>() == kRendPlayer);
    BOOST_TEST(rend["matches"]["rows"][0][3].get<bool>());
    BOOST_TEST(Failure("lookup", { { "kind", "spell" }, { "name", "no such" } }).find("no spell named") == 0u);
    BOOST_TEST(Failure("lookup", { { "kind", "spell" }, { "id", 999 } }) == "no spell 999");
    BOOST_TEST(Failure("lookup", { { "kind", "spell" } }) == "pass 'id' or 'name'");
}

BOOST_AUTO_TEST_CASE(modifiers_name_their_origin)
{
    const json out = Json("lookup", { { "kind", "modifiers" }, { "id", kFireball } });
    BOOST_TEST(out["spell"]["spellClassSetName"].get<std::string>() == "MAGE");
    BOOST_TEST(out["spell"]["nameSubtext"].get<std::string>() == "Rank 1");
    const json& by = out["modified_by"];
    const auto columns = by["columns"].get<std::vector<std::string>>();
    const size_t source = std::find(columns.begin(), columns.end(), "source") - columns.begin();
    const size_t origin = std::find(columns.begin(), columns.end(), "origin") - columns.begin();
    boost::unordered_flat_map<int, std::string> origins;
    for (const auto& row : by["rows"])
        origins[row[source].get<int>()] = row[origin].get<std::string>();
    BOOST_TEST(origins.at(kTalentMod) == "talent 500: Fire tier 1 column 2 rank 1");
    BOOST_TEST(origins.at(kGlyphMajor) == "glyph 11 major");
    BOOST_TEST(origins.at(kGlyphMinor) == "glyph 12 minor");
    BOOST_TEST(origins.at(kSetBonus) == "item set 77: Regalia of Tests, 4 pieces");
    BOOST_TEST(origins.at(kItemMod) == "item 1000: Blade of Tests");

    const json own = Json("lookup", { { "kind", "modifiers" }, { "id", kTalentMod } });
    BOOST_TEST(own.contains("modifies"));
    BOOST_TEST(Failure("lookup", { { "kind", "modifiers" }, { "id", 999 } }) == "spell 999 not found");
    BOOST_TEST(Failure("lookup", { { "kind", "modifiers" } }) == "pass 'id' or 'name'");
}

BOOST_AUTO_TEST_CASE(modifiers_by_name_work_like_the_spell_lookup)
{
    BOOST_TEST(Json("lookup", { { "kind", "modifiers" }, { "name", "Огненный" } })["spell"]["id"].get<int>() == kCyrillicSpell);
    const json many = Json("lookup", { { "kind", "modifiers" }, { "name", "Fireball" } });
    BOOST_TEST(many["matches"]["rows"].size() == 2u);
    BOOST_TEST(Failure("lookup", { { "kind", "modifiers" }, { "name", "no such" } }).find("no spell named") == 0u);
}

BOOST_AUTO_TEST_CASE(a_spell_without_modifiers_does_not_touch_the_item_cache)
{
    const json out = Json("lookup", { { "kind", "modifiers" }, { "id", kCyrillicSpell } });
    BOOST_TEST(out["modified_by"]["columns"].is_array());
    BOOST_TEST(out["modified_by"]["rows"].empty());
    BOOST_TEST(Json("client")["loaded_tables"].dump().find("ItemCache") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(item_with_set_and_spells)
{
    const json item = Json("lookup", { { "kind", "item" }, { "id", kItemWithSet } });
    BOOST_TEST(item["name"].get<std::string>() == "Blade of Tests");
    BOOST_TEST(item["className"].get<std::string>() == "WEAPON");
    BOOST_TEST(item["subClass"].get<int>() == 7);
    BOOST_TEST(item["bondingName"].get<std::string>() == "BIND_WHEN_EQUIPPED");
    BOOST_TEST(item["stats"].size() == 2u);
    BOOST_TEST(item["damageMax_0"].get<double>() == 84.0);
    BOOST_TEST(item["resistances_0"].get<int>() == 120);
    BOOST_TEST(item["resistances_6"].get<int>() == 7);
    BOOST_TEST(!item.contains("resistances_1"));
    BOOST_TEST(item["socketColor_0"].get<int>() == 2);
    BOOST_TEST(item["spells"][0]["spellId"].get<int>() == kItemMod);
    BOOST_TEST(item["spells"][0]["spell"]["name"].get<std::string>() == "Item Effect");
    BOOST_TEST(item["set"]["name"].get<std::string>() == "Regalia of Tests");
    BOOST_TEST(item["set"]["itemId_8"].get<int>() == 2008);
    BOOST_TEST(!item["set"].contains("itemId_9"));
}

BOOST_AUTO_TEST_CASE(item_search_and_errors)
{
    const json many = Json("lookup", { { "kind", "item" }, { "name", "Blade of" } });
    BOOST_TEST(many["matches"]["rows"].size() == 2u);
    BOOST_TEST(Json("lookup", { { "kind", "item" }, { "name", "Tests" } })["entry"].get<int>() == kItemWithSet);
    BOOST_TEST(Failure("lookup", { { "kind", "item" }, { "name", "100%" } }).find("no cached item") == 0u);
    BOOST_TEST(Failure("lookup", { { "kind", "item" }, { "id", 1 } }).find("no cached item") == 0u);
    const json dbcOnly = Json("lookup", { { "kind", "item" }, { "id", 3000 } });
    BOOST_TEST(dbcOnly["source"].get<std::string>().find("Item.dbc") == 0u);
    BOOST_TEST(dbcOnly["item"]["displayInfoId"].get<int>() == 55);
    BOOST_TEST(Failure("lookup", { { "kind", "item" } }).find("pass 'id'") == 0u);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_lookup_mop, MopMcpFixture)

BOOST_AUTO_TEST_CASE(spell_reads_the_548_tables)
{
    BOOST_TEST(Text("lookup", { { "kind", "spell" }, { "id", kMopFireball } }).find("Spell 5001  Fireball\n  description: Hurls a fiery ball that causes 1,500 Fire damage.") == 0u);
    BOOST_TEST(Json("lookup", { { "kind", "spell" }, { "name", "Fireball" } })["matches"]["rows"].size() == 2u);
    BOOST_TEST(Failure("lookup", { { "kind", "spell" }, { "id", 999 } }) == "no spell 999");
}

BOOST_AUTO_TEST_CASE(modifiers_follow_the_class_options)
{
    const json out = Json("lookup", { { "kind", "modifiers" }, { "id", kMopFireball } });
    BOOST_TEST(out["spell"]["spellClassSet"].get<int>() == 3);
    BOOST_TEST(out["spell"]["spellClassSetName"].get<std::string>() == "MAGE");
    const json& by = out["modified_by"];
    BOOST_REQUIRE(by["rows"].size() == 1u);
    const std::vector<std::string> columns = by["columns"].get<std::vector<std::string>>();
    const auto column = [&](std::string_view name) { return (size_t)(std::find(columns.begin(), columns.end(), name) - columns.begin()); };
    BOOST_TEST(by["rows"][0][column("source")].get<int>() == kMopTalentMod);
    BOOST_TEST(by["rows"][0][column("opName")].get<std::string>() == "DAMAGE");
    BOOST_TEST(by["rows"][0][column("origin")].get<std::string>() == "talent 900: Mage tier 1 column 2");
    const json own = Json("lookup", { { "kind", "modifiers" }, { "id", kMopTalentMod } })["modifies"];
    const std::vector<std::string> ownColumns = own["columns"].get<std::vector<std::string>>();
    const size_t affectedNames = std::find(ownColumns.begin(), ownColumns.end(), "affectedNames") - ownColumns.begin();
    BOOST_TEST(ColumnOf(own, affectedNames) == std::vector<std::string>{ "Fireball" });
}

BOOST_AUTO_TEST_CASE(item_reads_item_sparse)
{
    const json item = Json("lookup", { { "kind", "item" }, { "id", kMopItem } });
    BOOST_TEST(item["name"].get<std::string>() == "Staff of Tests");
    BOOST_TEST(item["qualityName"].get<std::string>() == "EPIC");
    BOOST_TEST(item["className"].get<std::string>() == "WEAPON");
    BOOST_TEST(item["subClass"].get<int>() == 10);
    BOOST_TEST(item["inventoryTypeName"].get<std::string>() == "2HWEAPON");
    BOOST_TEST(item["bondingName"].get<std::string>() == "BIND_WHEN_PICKED_UP");
    BOOST_REQUIRE(item["stats"].size() == 1u);
    BOOST_TEST(item["stats"][0]["statTypeName"].get<std::string>() == "INTELLECT");
    BOOST_TEST(item["spells"][0]["spellId"].get<int>() == kMopTalentMod);
    BOOST_TEST(item["spells"][0]["spellTriggerName"].get<std::string>() == "ON_EQUIP");
    BOOST_TEST(item["spells"][0]["spell"]["name"].get<std::string>() == "Improved Fireball");
    BOOST_TEST(item["spells"][0]["spell"]["description"].get<std::string>() == "Your Fireball deals 10 more damage.");
    BOOST_TEST(Json("lookup", { { "kind", "item" }, { "name", "Tests" } })["entry"].get<int>() == kMopItem);
    const json bare = Json("lookup", { { "kind", "item" }, { "id", kMopItem + 1 } });
    BOOST_TEST(bare["source"].get<std::string>().find("Item.db2") == 0u);
    BOOST_TEST(bare["item"]["DisplayId"].get<int>() == 556);
    BOOST_TEST(Failure("lookup", { { "kind", "item" }, { "id", 1 } }).find("no item matches") == 0u);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_archive_plan_examples, ArchiveTools)

BOOST_AUTO_TEST_CASE(create_from_a_folder)
{
    WriteText("work\\Interface\\a.lua", "print(1)\n");
    WriteText("work\\Textures\\b.blp", "texture");
    const json report = Json("file", PlanExample(R"({ "op": "create", "mpq": "D:\\new.mpq", "operations": [{ "op": "add", "file": "D:\\work" }] })", { { R"(D:\\new.mpq)", At("new.mpq") }, { R"(D:\\work)", At("work") } }));
    BOOST_TEST(report["added"].get<int>() == 2);
    BOOST_TEST(report["files"].get<int>() == 2);
    BOOST_TEST(report["bytes"].get<uint64_t>() == fs::file_size(folder / "new.mpq"));
    BOOST_TEST(report["warnings"].empty());
    BOOST_TEST(ReadText(At("new.mpq"), "Interface\\a.lua") == "print(1)\n");
    BOOST_TEST(ReadText(At("new.mpq"), "Textures\\b.blp") == "texture");
}

BOOST_AUTO_TEST_CASE(edit_removes_by_a_mask)
{
    const std::string path = Sample();
    const json report = Json("file", PlanExample(R"({ "op": "edit", "mpq": "D:\\a.mpq", "operations": [{ "op": "remove", "mask": "Textures\\old\\*" }] })", { { R"(D:\\a.mpq)", path } }));
    BOOST_TEST(report["removed"].get<int>() == 1);
    BOOST_TEST(report["files"].get<int>() == 4);
    BOOST_TEST(report["markers"].get<int>() == 1);
    BOOST_TEST(!Has(ColumnOf(Entries(path), kEntryName), "Textures\\old\\c.blp"));
    BOOST_TEST(Has(ColumnOf(Entries(path), kEntryName), "Textures\\b.blp"));
}

BOOST_AUTO_TEST_CASE(list_takes_a_filter)
{
    const std::string path = Sample();
    const json out = Json("file", PlanExample(R"({ "op": "list", "mpq": "D:\\a.mpq", "filter": "*.blp" })", { { R"(D:\\a.mpq)", path } }));
    BOOST_TEST(out["total_matches"].get<int>() == 2);
    BOOST_TEST(out["rows"][0][0].get<std::string>() == "Textures\\b.blp");
    BOOST_TEST(out["rows"][1][0].get<std::string>() == "Textures\\old\\c.blp");
}

BOOST_AUTO_TEST_CASE(read_takes_a_name)
{
    const std::string path = Sample();
    const json result = Tool("file", PlanExample(R"({ "op": "read", "mpq": "D:\\a.mpq", "name": "Interface\\a.lua" })", { { R"(D:\\a.mpq)", path } }));
    BOOST_TEST(!result["isError"].get<bool>());
    BOOST_TEST(result["content"][1]["text"].get<std::string>() == kLuaText);
}

BOOST_AUTO_TEST_CASE(the_operations_file_of_the_plan_works_as_a_list)
{
    WriteText("work\\a.mp3", "sound");
    WriteText("work\\b.dbc", "table table table table table table table table");
    WriteText("work\\c.txt", "text");
    const std::string first = At("first.mpq");
    WriteArchiveFile(folder / "first.mpq", { { "from\\first.txt", TextBytes("first") } });
    const json operations = PlanExample(R"([
        { "op": "add", "file": "D:\\work", "except": "*.mp3;*.dbc" },
        { "op": "add", "file": "D:\\work", "mask": "*.mp3", "method": "stored" },
        { "op": "add", "file": "D:\\work", "mask": "*.dbc", "method": "lzma-single" },
        { "op": "copy", "from": "D:\\old\\first.mpq" }
    ])", { { R"(D:\\work)", At("work") }, { R"(D:\\old\\first.mpq)", first } });
    const std::string path = At("new.mpq");
    const json report = Create(path, { { "sector", 65536 }, { "operations", operations } });
    BOOST_TEST(report["added"].get<int>() == 4);
    BOOST_TEST(Info(path)["sector"].get<int>() == 65536);
    BOOST_TEST(EntryRow(path, "c.txt")[kEntryMethod].get<std::string>() == "uncompressed");
    BOOST_TEST(EntryRow(path, "a.mp3")[kEntryMethod].get<std::string>() == "stored");
    BOOST_TEST(EntryRow(path, "b.dbc")[kEntryMethod].get<std::string>() == "lzma-single");
    BOOST_TEST(ReadText(path, "from\\first.txt") == "first");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_archive_read, ArchiveTools)

BOOST_AUTO_TEST_CASE(list_reads_the_archive_with_the_same_parameters)
{
    const std::string path = Sample();
    const json out = Json("file", { { "op", "list" }, { "mpq", path } });
    BOOST_TEST(out["total_matches"].get<int>() == 5);
    const std::vector<std::string> names{ "Binary.bin", "Interface\\a.lua", "Interface\\Deep\\b.lua", "Textures\\b.blp", "Textures\\old\\c.blp" };
    BOOST_TEST(ColumnOf(out, 0) == names, boost::test_tools::per_element());
    BOOST_TEST(out["rows"][1][1].get<size_t>() == kLuaText.size());
    BOOST_TEST(out["rows"][1][2].get<int>() == 0);
    BOOST_TEST(out["archives"]["0"].get<std::string>() == "a.mpq");

    BOOST_TEST(Json("file", { { "mpq", path } })["total_matches"].get<int>() == 5);
    BOOST_TEST(Json("file", { { "mpq", path }, { "prefix", "interface/" } })["total_matches"].get<int>() == 2);
    BOOST_TEST(Json("file", { { "mpq", path }, { "extension", "blp" } })["total_matches"].get<int>() == 2);
    BOOST_TEST(Json("file", { { "mpq", path }, { "filter", "deep" } })["total_matches"].get<int>() == 1);

    const json page = Json("file", { { "mpq", path }, { "offset", 1 }, { "limit", 2 } });
    BOOST_TEST(page["rows"].size() == 2u);
    BOOST_TEST(page["rows"][0][0].get<std::string>() == "Interface\\a.lua");
    BOOST_TEST(page["truncated"].get<bool>());
}

BOOST_AUTO_TEST_CASE(dirs_reads_the_archive)
{
    const std::string path = Sample();
    const json root = Json("file", { { "op", "dirs" }, { "mpq", path } });
    BOOST_TEST(root["files_here"].get<int>() == 1);
    BOOST_TEST(root["total_dirs"].get<int>() == 2);
    BOOST_TEST(root["rows"][0][0].get<std::string>() == "Interface");
    BOOST_TEST(root["rows"][0][1].get<int>() == 2);
    const json textures = Json("file", { { "op", "dirs" }, { "mpq", path }, { "prefix", "Textures" } });
    BOOST_TEST(textures["files_here"].get<int>() == 1);
    BOOST_TEST(textures["rows"][0][0].get<std::string>() == "old");
    BOOST_TEST(Failure("file", { { "op", "dirs" }, { "mpq", path }, { "prefix", "No\\Such" } }).find("no files under") == 0u);
}

BOOST_AUTO_TEST_CASE(dirs_of_an_archive_without_named_files_is_empty_as_list_is)
{
    const std::string path = Nameless();
    const json dirs = Json("file", { { "op", "dirs" }, { "mpq", path } });
    BOOST_TEST(dirs["prefix"].get<std::string>().empty());
    BOOST_TEST(dirs["files_here"].get<int>() == 0);
    BOOST_TEST(dirs["total_dirs"].get<int>() == 0);
    BOOST_TEST(dirs["rows"].empty());
    BOOST_TEST(Json("file", { { "op", "list" }, { "mpq", path } })["total_matches"].get<int>() == 0);
}

BOOST_AUTO_TEST_CASE(which_names_the_archives_of_a_patch_chain)
{
    const ByteVector before = NoiseBytes(8000);
    ByteVector first = before;
    first[100] ^= 0x7F;
    ByteVector second = first;
    second[200] ^= 0x7F;
    constexpr std::string_view kName = "dir\\a.bin";
    const std::string base = Build("base.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) {
        AddBytes(archive, { kName }, before);
        AddBytes(archive, { "kept.txt" }, TextBytes("kept"));
    });
    const auto patchOf = [&](std::string_view file, std::span<const uint8_t> from, std::span<const uint8_t> to) {
        return Build(file, Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) { archive.AddPatchFile({ kName }, mpq::MemoryContent(BsdiffPatch(from, to)), mpq::ParseMethod("zlib"), 0); });
    };
    const std::string patchOne = patchOf("one.mpq", before, first);
    const std::string patchTwo = patchOf("two.mpq", first, second);
    const std::string marked = Build("marked.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) { archive.AddMarker({ kName }); });
    const auto which = [&](std::string_view name, json patches) { return json{ { "op", "which" }, { "mpq", base }, { "name", name }, { "patches", std::move(patches) } }; };

    const json patched = Json("file", which(kName, json::array({ patchOne, patchTwo })));
    BOOST_TEST(patched["size"].get<size_t>() == second.size());
    BOOST_TEST(patched["read_from"]["archive"].get<std::string>() == "base.mpq");
    BOOST_TEST(patched["read_from"]["priority"].get<int>() == 0);
    BOOST_REQUIRE(patched["patched_by"].size() == 2u);
    BOOST_TEST(patched["patched_by"][0]["archive"].get<std::string>() == "two.mpq");
    BOOST_TEST(patched["patched_by"][0]["priority"].get<int>() == 2);
    BOOST_TEST(patched["patched_by"][1]["archive"].get<std::string>() == "one.mpq");
    BOOST_TEST(patched["shadowed_copies"].empty());

    const json untouched = Json("file", which("kept.txt", json::array({ patchOne })));
    BOOST_TEST(untouched["read_from"]["archive"].get<std::string>() == "base.mpq");
    BOOST_TEST(untouched["patched_by"].empty());

    const json deleted = Json("file", which(kName, json::array({ patchOne, marked })));
    BOOST_TEST(deleted["deleted_by"]["archive"].get<std::string>() == "marked.mpq");
    BOOST_TEST(deleted["deleted_by"]["priority"].get<int>() == 2);
    BOOST_REQUIRE(deleted["shadowed_copies"].size() == 1u);
    BOOST_TEST(deleted["shadowed_copies"][0]["archive"].get<std::string>() == "base.mpq");

    BOOST_TEST(Has(Failure("file", { { "mpq", base }, { "name", kName }, { "patches", json::array({ patchOne, marked }) } }), "is deleted by marked.mpq"));
    BOOST_TEST(Has(Failure("file", which("absent.txt", json::array({ patchOne }))), "not found: absent.txt"));
}

BOOST_AUTO_TEST_CASE(read_says_that_a_patch_does_not_fit)
{
    const ByteVector before = NoiseBytes(8000);
    ByteVector first = before;
    first[100] ^= 0x7F;
    ByteVector second = first;
    second[200] ^= 0x7F;
    constexpr std::string_view kName = "dir\\a.bin";
    const std::string base = Build("base.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) { AddBytes(archive, { kName }, before); });
    const std::string later = Build("later.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) { archive.AddPatchFile({ kName }, mpq::MemoryContent(BsdiffPatch(first, second)), mpq::ParseMethod("zlib"), 0); });
    const std::string refused = Failure("file", { { "mpq", base }, { "name", kName }, { "patches", json::array({ later }) } });
    BOOST_TEST(Has(refused, "does not fit"));
    BOOST_TEST(Has(refused, "missing"));
    BOOST_TEST(Has(Failure("file", { { "op", "extract" }, { "mpq", base }, { "name", kName }, { "patches", json::array({ later }) }, { "out_path", At("out.bin") } }), "does not fit"));
}

BOOST_AUTO_TEST_CASE(grep_reads_the_archive)
{
    const std::string path = Sample();
    const json out = Json("file", { { "op", "grep" }, { "mpq", path }, { "text", "getspellinfo" } });
    BOOST_TEST(out["matches"].get<int>() == 2);
    BOOST_TEST(out["files_scanned"].get<int>() == 2);
    BOOST_TEST(out["hits"]["Interface\\a.lua"][0][0].get<int>() == 2);
    BOOST_TEST(out["hits"]["Interface\\a.lua"][0][1].get<std::string>() == "GetSpellInfo(1)");
    BOOST_TEST(Json("file", { { "op", "grep" }, { "mpq", path }, { "text", "getspellinfo" }, { "prefix", "Interface\\Deep" } })["matches"].get<int>() == 1);
}

BOOST_AUTO_TEST_CASE(which_names_the_archive_and_the_marker)
{
    const std::string path = Sample();
    const json out = Json("file", { { "op", "which" }, { "mpq", path }, { "name", "interface/A.LUA" } });
    BOOST_TEST(out["size"].get<size_t>() == kLuaText.size());
    BOOST_TEST(out["read_from"]["archive"].get<std::string>() == "a.mpq");
    BOOST_TEST(out["shadowed_copies"].empty());

    const json marker = Json("file", { { "op", "which" }, { "mpq", path }, { "name", "Textures\\gone.blp" } });
    BOOST_TEST(marker["deleted_by"]["archive"].get<std::string>() == "a.mpq");
    BOOST_TEST(!marker.contains("read_from"));
    BOOST_TEST(Failure("file", { { "op", "which" }, { "mpq", path }, { "name", "no\\such" } }) == "not found: no\\such");
}

BOOST_AUTO_TEST_CASE(read_gives_text_lines_and_bytes)
{
    const std::string path = Sample();
    const json result = Tool("file", { { "mpq", path }, { "name", "interface/a.lua" } });
    const json meta = json::parse(result["content"][0]["text"].get<std::string>());
    BOOST_TEST(meta["archive"].get<std::string>() == "a.mpq");
    BOOST_TEST(meta["encoding"].get<std::string>() == "text");
    BOOST_TEST(result["content"][1]["text"].get<std::string>() == kLuaText);

    BOOST_TEST(ReadText(path, "Interface\\a.lua", { { "line", 2 }, { "lines", 1 } }) == "GetSpellInfo(1)\n");
    BOOST_TEST(ReadText(path, "Binary.bin").find("00000000  00 01 02 FF FE 00") == 0u);
    BOOST_TEST(ReadText(path, "Binary.bin", { { "encoding", "base64" } }) == "AAEC//4A");
    BOOST_TEST(Failure("file", { { "mpq", path }, { "name", "no\\such" } }) == "not found: no\\such");
}

BOOST_AUTO_TEST_CASE(a_marker_is_not_a_file)
{
    const std::string path = Sample();
    const std::string gone = "Textures\\gone.blp";
    BOOST_TEST(Has(Failure("file", { { "mpq", path }, { "name", gone } }), "is deleted by a.mpq"));
    BOOST_TEST(Has(Failure("file", { { "op", "extract" }, { "mpq", path }, { "name", gone }, { "out_path", At("out.blp") } }), "is deleted by a.mpq"));
    BOOST_TEST(!fs::exists(folder / "out.blp"));
    BOOST_TEST(!Has(ColumnOf(Json("file", { { "mpq", path } }), 0), gone));
    const json row = EntryRow(path, gone);
    BOOST_TEST(row[kEntryMethod].get<std::string>() == "-");
    BOOST_TEST(row[kEntrySize].get<int>() == 0);
}

BOOST_AUTO_TEST_CASE(a_service_file_is_read_by_its_exact_name_only)
{
    const std::string path = Sample();
    BOOST_TEST(Has(ReadText(path, "(listfile)"), "Interface\\a.lua"));
    BOOST_TEST(ReadText(path, "(attributes)", { { "encoding", "base64" } }).size() > 0u);
    BOOST_TEST(!Has(ColumnOf(Json("file", { { "mpq", path } }), 0), "(listfile)"));
    BOOST_TEST(Has(ColumnOf(Entries(path), kEntryName), "(listfile)"));
    BOOST_TEST(Has(ColumnOf(Entries(path), kEntryName), "(attributes)"));

    const fs::path out = folder / "listfile.txt";
    Json("file", { { "op", "extract" }, { "mpq", path }, { "name", "(listfile)" }, { "out_path", mpq::PathToUtf8(out) } });
    BOOST_TEST(Has(std::string_view((const char*)ReadDisk(out).data(), fs::file_size(out)), "Interface\\a.lua"));

    const json all = Json("file", { { "op", "unpack" }, { "mpq", path }, { "filter", "*" }, { "out_path", At("all") + "\\" } });
    BOOST_TEST(all["written"].get<int>() == 5);
    BOOST_TEST(!fs::exists(folder / "all" / "(listfile)"));
}

BOOST_AUTO_TEST_CASE(a_damaged_file_is_a_failed_read_not_a_missing_name)
{
    const ByteVector noise = NoiseBytes(9000);
    const std::string path = Build("damaged.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) { AddBytes(archive, { "noise.bin" }, noise); });
    FlipDiskByte(folder / "damaged.mpq", DiskOffsetOf(folder / "damaged.mpq", std::span(noise).subspan(100, 64)));
    const std::string refused = Failure("file", { { "mpq", path }, { "name", "noise.bin" }, { "open_flags", json::array({ "check-crc" }) } });
    BOOST_TEST(Has(refused, "cannot read noise.bin"));
    BOOST_TEST(Has(refused, "(error "));
    BOOST_TEST(Has(Failure("file", { { "op", "extract" }, { "mpq", path }, { "name", "noise.bin" }, { "open_flags", json::array({ "check-crc" }) }, { "out_path", At("out.bin") } }), "cannot read noise.bin"));
    BOOST_TEST(!fs::exists(folder / "out.bin"));
}

BOOST_AUTO_TEST_CASE(extract_writes_one_name)
{
    const std::string path = Sample();
    const fs::path out = folder / "out" / "copy.lua";
    json report = Json("file", { { "op", "extract" }, { "mpq", path }, { "name", "Interface\\a.lua" }, { "out_path", mpq::PathToUtf8(out) } });
    BOOST_TEST(report["archive"].get<std::string>() == "a.mpq");
    BOOST_TEST(report["size"].get<size_t>() == kLuaText.size());
    BOOST_TEST((ReadDisk(out) == TextBytes(kLuaText)));

    report = Json("file", { { "op", "extract" }, { "mpq", path }, { "name", "Interface\\a.lua" }, { "out_path", At("dir") + "\\" } });
    BOOST_TEST((ReadDisk(folder / "dir" / "Interface" / "a.lua") == TextBytes(kLuaText)));
    BOOST_TEST(Failure("file", { { "op", "extract" }, { "mpq", path }, { "name", "Interface\\a.lua" }, { "out_path", "relative.lua" } }) == "out_path must be absolute: relative.lua");
}

BOOST_AUTO_TEST_CASE(unpack_reports_what_it_left_out)
{
    const std::string path = Sample();
    const json out = Json("file", { { "op", "unpack" }, { "mpq", path }, { "filter", "*" }, { "out_path", At("all") + "\\" } });
    BOOST_TEST(out["matched"].get<int>() == 5);
    BOOST_TEST(out["written"].get<int>() == 5);
    BOOST_TEST(out["skipped_markers"].get<int>() == 1);
    BOOST_TEST(out["skipped_unnamed"].get<int>() == 0);
    BOOST_TEST(out["skipped_other_locales"].get<int>() == 0);
    BOOST_TEST(out["failures"].get<int>() == 0);
    BOOST_TEST(!out.contains("failed"));
    BOOST_TEST(!out["truncated"].get<bool>());
    BOOST_TEST((ReadDisk(folder / "all" / "Interface" / "Deep" / "b.lua") == TextBytes("GetSpellInfo(2)\n")));

    const json limited = Json("file", { { "op", "unpack" }, { "mpq", path }, { "extension", "blp" }, { "limit", 1 }, { "out_path", At("limited") + "\\" } });
    BOOST_TEST(limited["matched"].get<int>() == 2);
    BOOST_TEST(limited["written"].get<int>() == 1);
    BOOST_TEST(limited["truncated"].get<bool>());

    BOOST_TEST(Failure("file", { { "op", "unpack" }, { "mpq", path }, { "filter", "*" }, { "out_path", At("file.bin") } }).find("filters select many files") == 0u);
    BOOST_TEST(Failure("file", { { "op", "unpack" }, { "mpq", path }, { "out_path", At("x") + "\\" } }) == "select the files with 'filter', 'prefix' or 'extension'");
}

BOOST_AUTO_TEST_CASE(extract_never_writes_outside_its_folder)
{
    const std::string path = Build("bad.mpq", Room(2, kRoomyEntries), [](mpq::MpqArchive& archive) {
        AddBytes(archive, { "..\\escape.txt" }, TextBytes("x"));
        AddBytes(archive, { "a:b.txt" }, TextBytes("x"));
        AddBytes(archive, { "fine.txt" }, TextBytes("fine"));
    });
    const json out = Json("file", { { "op", "unpack" }, { "mpq", path }, { "filter", "*" }, { "out_path", At("out\\in") + "\\" } });
    BOOST_TEST(out["matched"].get<int>() == 3);
    BOOST_TEST(out["written"].get<int>() == 1);
    BOOST_TEST(out["failures"].get<int>() == 2);
    BOOST_REQUIRE(out["failed"].size() == 2u);
    BOOST_TEST(out["failed"][0]["name"].get<std::string>() == "..\\escape.txt");
    BOOST_TEST(!out["failed"][0]["reason"].get<std::string>().empty());
    BOOST_TEST(fs::is_regular_file(folder / "out" / "in" / "fine.txt"));
    BOOST_TEST(!fs::exists(folder / "out" / "escape.txt"));

    BOOST_TEST(Has(Failure("file", { { "op", "extract" }, { "mpq", path }, { "name", "..\\escape.txt" }, { "out_path", At("single") + "\\" } }), "..\\escape.txt: "));
    BOOST_TEST(!fs::exists(folder / "escape.txt"));
}

BOOST_AUTO_TEST_CASE(a_long_list_of_failed_names_stays_inside_the_answer_limit)
{
    const std::string longName(200, 'n');
    const std::string path = Build("bad.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) {
        for (int i = 0; i < 300; ++i)
            AddBytes(archive, { fmt::format("{}:{}", longName, i) }, TextBytes("x"));
    });
    const std::string text = Text("file", { { "op", "unpack" }, { "mpq", path }, { "filter", "*" }, { "out_path", At("out") + "\\" } });
    BOOST_TEST(text.size() <= 40u * 1024);
    const json out = json::parse(text);
    BOOST_TEST(out["failures"].get<int>() == 300);
    BOOST_TEST(out["failed"].size() < 300u);
    BOOST_TEST(out["failed"].size() > 100u);
}

BOOST_AUTO_TEST_CASE(probe_previews_a_texture_of_the_archive_or_the_disk)
{
    const ByteVector tga = mpq::EncodeTga(SmallImage());
    const std::string path = Build("i.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) {
        AddBytes(archive, { "Icons\\i.tga" }, tga);
        AddBytes(archive, { "Icons\\bad.blp" }, TextBytes("not an image"));
    });
    const json result = Tool("file", { { "op", "probe" }, { "mpq", path }, { "name", "Icons\\i.tga" }, { "max_size", 64 } });
    const json meta = json::parse(result["content"][0]["text"].get<std::string>());
    BOOST_TEST(meta["name"].get<std::string>() == "Icons\\i.tga");
    BOOST_TEST(meta["size"].get<size_t>() == tga.size());
    BOOST_TEST(meta["archive"].get<std::string>() == "i.mpq");
    BOOST_TEST(meta["width"].get<int>() == 2);
    BOOST_TEST(meta["height"].get<int>() == 2);
    BOOST_TEST(result["content"][1]["mimeType"].get<std::string>() == "image/png");

    const std::string disk = WriteBytes("preview.png", mpq::EncodePng(SmallImage()));
    const json onDisk = Tool("file", { { "op", "probe" }, { "path", disk }, { "max_size", 64 } });
    BOOST_TEST(onDisk["content"][1]["mimeType"].get<std::string>() == "image/png");

    BOOST_TEST(Failure("file", { { "op", "probe" }, { "mpq", path }, { "name", "Icons\\bad.blp" } }).find("Icons\\bad.blp: ") == 0u);
}

BOOST_AUTO_TEST_CASE(probe_reads_a_file_by_name_or_on_disk)
{
    const ByteVector tga = mpq::EncodeTga(SmallImage());
    const std::string path = Build("p.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) {
        AddBytes(archive, { "Icons\\i.tga" }, tga);
        AddBytes(archive, { "Icons\\notes.txt" }, TextBytes("notes"));
    });
    const json named = Json("file", { { "op", "probe" }, { "mpq", path }, { "name", "Icons\\i.tga" } });
    BOOST_TEST(named["name"].get<std::string>() == "Icons\\i.tga");
    BOOST_TEST(named["size"].get<size_t>() == tga.size());
    BOOST_TEST(named["archive"].get<std::string>() == "p.mpq");
    BOOST_TEST(named["width"].get<int>() == 2);
    BOOST_TEST(named["height"].get<int>() == 2);
    BOOST_TEST(named["mip_levels"].get<int>() == 1);
    BOOST_TEST(named.contains("format"));
    BOOST_TEST(named.contains("alpha"));
    BOOST_TEST(!named.contains("missing"));
    BOOST_TEST(!named["truncated"].get<bool>());

    const std::string disk = WriteBytes("disk.png", mpq::EncodePng(SmallImage()));
    const json onDisk = Json("file", { { "op", "probe" }, { "path", disk } });
    BOOST_TEST(onDisk["path"].get<std::string>() == disk);
    BOOST_TEST(onDisk["size"].get<uint64_t>() == fs::file_size(folder / "disk.png"));
    BOOST_TEST(onDisk["width"].get<int>() == 2);
    BOOST_TEST(!onDisk.contains("name"));
    BOOST_TEST(!onDisk.contains("archive"));
    BOOST_TEST(!onDisk.contains("missing"));

    BOOST_TEST(Failure("file", { { "op", "probe" }, { "mpq", path }, { "name", "Icons\\notes.txt" } }) ==
               "probe reads blp png tga wav mp3 m2 skin wmo adt wdt wdl dbc db2, not Icons\\notes.txt");
    BOOST_TEST(Failure("file", { { "op", "probe" }, { "path", "disk.png" } }) == "path must be absolute: disk.png");
    BOOST_TEST(Failure("file", { { "op", "probe" }, { "path", disk }, { "name", "Icons\\i.tga" } }) == "'path' is a file on disk: it goes without 'name' and 'mpq'");
    BOOST_TEST(Failure("file", { { "op", "probe" }, { "path", disk }, { "mpq", path } }) == "'path' is a file on disk: it goes without 'name' and 'mpq'");
}

BOOST_AUTO_TEST_CASE(probe_pages_the_lists_of_a_world_file)
{
    std::vector<std::string> textures;
    for (int i = 0; i < 150; ++i)
        textures.push_back(fmt::format("T{:03}_{}.blp", i, std::string(150, 'x')));
    const ByteVector root = Chunked({ { "MVER", Words({ 17 }) }, { "MOHD", ByteVector(0x40, 0) }, { "MOTX", NameTable(textures) } });
    const std::string path = Build("w.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) {
        AddBytes(archive, { "World\\wmo\\Hall.wmo" }, root);
        AddBytes(archive, { textures[0] }, TextBytes("t"));
    });
    const json first = Json("file", { { "op", "probe" }, { "mpq", path }, { "name", "World\\wmo\\Hall.wmo" } });
    BOOST_TEST(first["name"].get<std::string>() == "World\\wmo\\Hall.wmo");
    BOOST_TEST(first["format"].get<std::string>() == "WMO v17");
    BOOST_TEST(first["textures"].size() == 100u);
    BOOST_TEST(first["missing"].size() == 100u);
    BOOST_TEST(first["missing"][0].get<std::string>() == textures[1]);
    BOOST_TEST(first["truncated"].get<bool>());

    const json second = Json("file", { { "op", "probe" }, { "mpq", path }, { "name", "World\\wmo\\Hall.wmo" }, { "offset", 100 } });
    BOOST_TEST(second["textures"].size() == 50u);
    BOOST_TEST(second["textures"][0].get<std::string>() == textures[100]);
    BOOST_TEST(second["missing"].size() == 49u);
    BOOST_TEST(!second["truncated"].get<bool>());

    BOOST_TEST(Failure("file", { { "op", "probe" }, { "mpq", path }, { "name", "World\\wmo\\Hall.wmo" }, { "limit", 150 } }) ==
               "the facts are over the 40 KB limit: page the lists with a lower limit");
}

BOOST_AUTO_TEST_CASE(info_gives_the_archive_facts)
{
    const std::string path = Sample();
    const json info = Info(path);
    BOOST_TEST(info["files"].get<int>() == 5);
    BOOST_TEST(info["listfile"].get<bool>());
    BOOST_TEST(info["file_size"].get<uint64_t>() == fs::file_size(folder / "a.mpq"));
    BOOST_TEST(!Entries(path).contains("info"));

    BOOST_TEST(Failure("file", { { "op", "info" } }) == "missing required argument 'mpq'");
    BOOST_TEST(Failure("file", { { "op", "info" }, { "mpq", path }, { "filter", "x" } }) == "op info does not take 'filter'");
    BOOST_TEST(Failure("file", { { "op", "info" }, { "mpq", path }, { "unnamed", true } }) == "op info does not take 'unnamed'");
}

BOOST_AUTO_TEST_CASE(convert_writes_a_texture_on_disk)
{
    const std::string input = WriteBytes("icon.png", mpq::EncodePng(SmallImage()));
    const std::string output = At("icon.tga");
    const json args = { { "op", "convert" }, { "path", input }, { "out_path", output } };

    const json first = Json("file", args);
    BOOST_REQUIRE(first["written"].size() == 1u);
    BOOST_TEST(first["written"][0]["path"].get<std::string>() == output);
    BOOST_TEST(first["written"][0]["bytes"].get<uint64_t>() == fs::file_size(folder / "icon.tga"));
    mpq::Image back;
    BOOST_REQUIRE(mpq::DecodeImage("tga", ReadDisk(folder / "icon.tga"), back));
    BOOST_TEST(back.width == 2u);

    BOOST_TEST(Failure("file", args) == output + " already exists");
    json replaced = args;
    replaced["replace"] = true;
    BOOST_TEST(Json("file", replaced)["written"].size() == 1u);

    BOOST_TEST(Failure("file", { { "op", "convert" }, { "path", input }, { "out_path", At("other.tga") }, { "block_samples", 9 } }) == "op convert does not take 'block_samples'");
    BOOST_TEST(!fs::exists(folder / "other.tga"));
    BOOST_TEST(Failure("file", { { "op", "convert" }, { "path", input }, { "out_path", At("icon.blp") } }) == "missing required argument 'codec'");
    BOOST_TEST(Failure("file", { { "op", "convert" }, { "path", input }, { "out_path", At("icon.wav") } }) == "no conversion from .png to .wav");
    BOOST_TEST(Failure("file", { { "op", "convert" }, { "path", input }, { "out_path", At("x.tga") }, { "mpq", At("a.mpq") } }) == "'path' is a file on disk: it goes without 'name' and 'mpq'");
    BOOST_TEST(Failure("file", { { "op", "convert" }, { "path", "icon.png" }, { "out_path", At("x.tga") } }) == "path must be absolute: icon.png");
}

BOOST_AUTO_TEST_CASE(convert_reads_a_file_of_the_view)
{
    const std::string path = Build("c.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) { AddBytes(archive, { "Icons\\i.tga" }, mpq::EncodeTga(SmallImage())); });
    const json written = Json("file", { { "op", "convert" }, { "mpq", path }, { "name", "Icons\\i.tga" }, { "out_path", At("i.png") } });
    BOOST_REQUIRE(written["written"].size() == 1u);
    mpq::Image back;
    BOOST_REQUIRE(mpq::DecodeImage("png", ReadDisk(folder / "i.png"), back));
    BOOST_TEST(back.width == 2u);
    BOOST_TEST(Has(Failure("file", { { "op", "convert" }, { "mpq", path }, { "name", "Icons\\none.tga" }, { "out_path", At("none.png") } }), "none.tga"));
    BOOST_TEST(Failure("file", { { "op", "convert" }, { "mpq", path }, { "out_path", At("none.png") } }) == "missing required argument 'name'");
    BOOST_TEST(Failure("file", { { "op", "convert" }, { "mpq", path }, { "name", "Icons\\i.tga" }, { "out_path", At("i.png") } }) == At("i.png") + " already exists");
}

BOOST_AUTO_TEST_CASE(any_extension_is_an_archive)
{
    const ByteVector bytes = ReadDisk(mpq::PathFromUtf8(Sample()));
    for (const char* name : { "a.dat", "a.w3x", "a.SC2Data", "installer.exe", "no-extension", "архив.данные" })
        BOOST_TEST_CONTEXT(name)
        {
            const std::string path = WriteBytes(name, bytes);
            BOOST_TEST(Json("file", { { "mpq", path } })["total_matches"].get<int>() == 5);
            BOOST_TEST(Info(path)["files"].get<int>() == 5);
            BOOST_TEST(Verify(path)["errors"].empty());
        }
}

BOOST_AUTO_TEST_CASE(a_file_that_is_not_an_archive_is_a_tool_error)
{
    const std::string path = WriteBytes("garbage.mpq", NoiseBytes(4096));
    const std::string names = WriteText("names.txt", "x\n");
    const json calls[] = {
        { { "op", "list" }, { "mpq", path } },
        { { "op", "dirs" }, { "mpq", path } },
        { { "op", "grep" }, { "mpq", path }, { "text", "x" } },
        { { "op", "which" }, { "mpq", path }, { "name", "x" } },
        { { "op", "read" }, { "mpq", path }, { "name", "x" } },
        { { "op", "extract" }, { "mpq", path }, { "name", "x" }, { "out_path", At("x") } },
        { { "op", "unpack" }, { "mpq", path }, { "filter", "*" }, { "out_path", At("x") + "\\" } },
        { { "op", "probe" }, { "mpq", path }, { "name", "x.blp" } },
        { { "op", "info" }, { "mpq", path } },
        { { "op", "entries" }, { "mpq", path } },
        { { "op", "verify" }, { "mpq", path } },
        { { "op", "edit" }, { "mpq", path }, { "operations", json::array() } },
        { { "op", "merge-names" }, { "mpq", path }, { "names_file", names } },
    };
    for (const json& call : calls)
        BOOST_TEST_CONTEXT(call["op"].get<std::string>())
        {
            BOOST_TEST(Has(Failure("file", call), "garbage.mpq"));
        }
}

BOOST_AUTO_TEST_CASE(mpq_must_be_an_absolute_path_of_an_existing_file)
{
    const std::string file = Sample();
    fs::create_directories(folder / "dir");
    const std::string names = WriteText("names.txt", "x\n");
    const json shapes[] = {
        { { "op", "list" } },
        { { "op", "dirs" } },
        { { "op", "grep" }, { "text", "x" } },
        { { "op", "which" }, { "name", "x" } },
        { { "op", "read" }, { "name", "x" } },
        { { "op", "extract" }, { "name", "x" }, { "out_path", At("x") } },
        { { "op", "unpack" }, { "filter", "*" }, { "out_path", At("x") + "\\" } },
        { { "op", "probe" }, { "name", "x.blp" } },
        { { "op", "info" } },
        { { "op", "entries" } },
        { { "op", "verify" } },
        { { "op", "create" } },
        { { "op", "edit" }, { "operations", json::array() } },
        { { "op", "merge-names" }, { "names_file", names } },
    };
    for (json call : shapes)
        BOOST_TEST_CONTEXT(call["op"].get<std::string>())
        {
            call["mpq"] = "relative\\a.mpq";
            BOOST_TEST(Failure("file", call) == "mpq must be absolute: relative\\a.mpq");
            call["mpq"] = "a.mpq";
            BOOST_TEST(Failure("file", call) == "mpq must be absolute: a.mpq");
            call["mpq"] = "\\no-drive\\a.mpq";
            BOOST_TEST(Failure("file", call) == "mpq must be absolute: \\no-drive\\a.mpq");
            call["mpq"] = At("dir");
            BOOST_TEST(Failure("file", call) == "mpq must name a file, not a folder: " + At("dir"));
            call["mpq"] = At("dir") + "\\";
            BOOST_TEST(Failure("file", call) == "mpq must name a file, not a folder: " + At("dir") + "\\");
            call["mpq"] = "";
            BOOST_TEST(Failure("file", call) == "argument 'mpq' must not be empty");
            call["mpq"] = json::array();
            BOOST_TEST(Failure("file", call) == "argument 'mpq' must be a string");
            if (call["op"] != "create")
            {
                call["mpq"] = At("absent.mpq");
                BOOST_TEST(Has(Failure("file", call), "absent.mpq"));
            }
        }
    BOOST_TEST(!fs::exists(folder / "absent.mpq"));
    BOOST_TEST(!fs::exists("relative"));
}

BOOST_AUTO_TEST_CASE(the_new_ops_need_mpq)
{
    const std::string names = WriteText("names.txt", "x\n");
    for (const char* op : { "info", "entries", "verify", "create" })
        BOOST_TEST(Failure("file", { { "op", op } }) == "missing required argument 'mpq'");
    BOOST_TEST(Failure("file", { { "op", "edit" }, { "operations", json::array() } }) == "missing required argument 'mpq'");
    BOOST_TEST(Failure("file", { { "op", "merge-names" }, { "names_file", names } }) == "missing required argument 'mpq'");
}

BOOST_AUTO_TEST_CASE(without_mpq_and_without_a_client_the_read_ops_ask_for_the_client)
{
    BOOST_TEST(Failure("file").find("no game root") == 0u);
    BOOST_TEST(Failure("file", { { "name", "x" } }).find("no game root") == 0u);
}

BOOST_AUTO_TEST_CASE(sql_dbc_and_lookup_stay_with_the_client)
{
    const std::string path = Sample();
    BOOST_TEST(Json("file", { { "mpq", path } })["total_matches"].get<int>() == 5);
    BOOST_TEST(Failure("sql", { { "sql", "SELECT 1" } }).find("no game root") == 0u);
    BOOST_TEST(Failure("dbc", { { "table", "Spell" } }).find("no game root") == 0u);
    BOOST_TEST(Failure("lookup", { { "kind", "spell" }, { "id", 133 } }).find("no game root") == 0u);
    BOOST_TEST(Failure("client").find("no game root") == 0u);
}

BOOST_AUTO_TEST_CASE(archive_does_not_go_with_mpq)
{
    const std::string path = Sample();
    const std::string refusal = "archive picks a copy in the client's merged view: it does not go with mpq";
    BOOST_TEST(Failure("file", { { "mpq", path }, { "name", "Binary.bin" }, { "archive", 0 } }) == refusal);
    BOOST_TEST(Failure("file", { { "op", "list" }, { "mpq", path }, { "archive", 0 } }) == refusal);
    BOOST_TEST(Failure("file", { { "op", "entries" }, { "mpq", path }, { "archive", 0 } }) == refusal);
}

BOOST_AUTO_TEST_CASE(the_source_parameters_need_mpq)
{
    BOOST_TEST(Failure("file", { { "names_files", json::array() } }) == "'names_files' goes with 'mpq'");
    BOOST_TEST(Failure("file", { { "patches", json::array() } }) == "'patches' goes with 'mpq'");
    BOOST_TEST(Failure("file", { { "open_flags", json::array() } }) == "'open_flags' goes with 'mpq'");
    BOOST_TEST(Failure("file", { { "locale", "enUS" } }) == "'locale' goes with 'mpq'");
    BOOST_TEST(Failure("file", { { "unnamed", true } }) == "'unnamed' goes with 'mpq'");
}

BOOST_AUTO_TEST_CASE(a_parameter_that_does_not_fit_the_op_is_refused)
{
    const std::string path = Sample();
    const std::string names = WriteText("names.txt", "x\n");
    const auto refused = [&](const json& call, std::string_view parameter) { return Has(Failure("file", call), fmt::format("does not take '{}'", parameter)); };

    BOOST_TEST(refused({ { "op", "list" }, { "mpq", path }, { "unnamed", true } }, "unnamed"));
    BOOST_TEST(refused({ { "op", "read" }, { "mpq", path }, { "name", "x" }, { "unnamed", true } }, "unnamed"));
    BOOST_TEST(refused({ { "op", "extract" }, { "mpq", path }, { "name", "x" }, { "out_path", At("x") }, { "unnamed", true } }, "unnamed"));
    BOOST_TEST(refused({ { "op", "probe" }, { "mpq", path }, { "name", "x" }, { "unnamed", true } }, "unnamed"));
    BOOST_TEST(refused({ { "op", "convert" }, { "path", At("a.png") }, { "out_path", At("a.tga") }, { "operations", json::array() } }, "operations"));
    BOOST_TEST(refused({ { "op", "convert" }, { "path", At("a.png") }, { "out_path", At("a.tga") }, { "names_file", names } }, "names_file"));
    BOOST_TEST(Failure("file", { { "op", "convert" }, { "path", At("a.png") }, { "out_path", At("a.tga") }, { "names_files", json::array() } }) == "'names_files' goes with 'mpq'");
    for (const char* op : { "list", "dirs", "grep", "which", "read", "extract", "unpack", "probe" })
        BOOST_TEST_CONTEXT(op)
        {
            BOOST_TEST(refused({ { "op", op }, { "mpq", path }, { "format", 2 } }, "format"));
            BOOST_TEST(refused({ { "op", op }, { "mpq", path }, { "sector", 4096 } }, "sector"));
            BOOST_TEST(refused({ { "op", op }, { "mpq", path }, { "max_files", 1 } }, "max_files"));
            BOOST_TEST(refused({ { "op", op }, { "mpq", path }, { "raw_chunk", 1 } }, "raw_chunk"));
            BOOST_TEST(refused({ { "op", op }, { "mpq", path }, { "attributes", "none" } }, "attributes"));
            BOOST_TEST(refused({ { "op", op }, { "mpq", path }, { "no_listfile", true } }, "no_listfile"));
            BOOST_TEST(refused({ { "op", op }, { "mpq", path }, { "replace", true } }, "replace"));
            BOOST_TEST(refused({ { "op", op }, { "mpq", path }, { "operations", json::array() } }, "operations"));
            BOOST_TEST(refused({ { "op", op }, { "mpq", path }, { "allow_unnamed", true } }, "allow_unnamed"));
            BOOST_TEST(refused({ { "op", op }, { "format", 2 } }, "format"));
        }
    BOOST_TEST(refused({ { "op", "entries" }, { "mpq", path }, { "prefix", "x" } }, "prefix"));
    BOOST_TEST(refused({ { "op", "entries" }, { "mpq", path }, { "nosuch", 1 } }, "nosuch"));
    BOOST_TEST(refused({ { "op", "entries" }, { "mpq", path }, { "locale", "enUS" } }, "locale"));
    BOOST_TEST(refused({ { "op", "verify" }, { "mpq", path }, { "filter", "x" } }, "filter"));
    BOOST_TEST(refused({ { "op", "verify" }, { "mpq", path }, { "locale", "enUS" } }, "locale"));
    BOOST_TEST(refused({ { "op", "verify" }, { "mpq", path }, { "patches", json::array() } }, "patches"));
    BOOST_TEST(refused({ { "op", "create" }, { "mpq", path }, { "allow_unnamed", true } }, "allow_unnamed"));
    BOOST_TEST(refused({ { "op", "create" }, { "mpq", path }, { "open_flags", json::array() } }, "open_flags"));
    BOOST_TEST(refused({ { "op", "edit" }, { "mpq", path }, { "operations", json::array() }, { "format", 2 } }, "format"));
    BOOST_TEST(refused({ { "op", "edit" }, { "mpq", path }, { "operations", json::array() }, { "replace", true } }, "replace"));
    BOOST_TEST(refused({ { "op", "edit" }, { "mpq", path }, { "operations", json::array() }, { "names_files", json::array() } }, "names_files"));
    BOOST_TEST(refused({ { "op", "merge-names" }, { "mpq", path }, { "names_file", names }, { "operations", json::array() } }, "operations"));
    BOOST_TEST(refused({ { "op", "list" }, { "names_file", names }, { "mpq", path } }, "names_file"));
    BOOST_TEST(refused({ { "op", "edit" }, { "mpq", path }, { "operations", json::array() }, { "format", nullptr }, { "nosuch", 1 } }, "nosuch"));

    BOOST_TEST(Json("file", { { "op", "list" }, { "mpq", path }, { "name", nullptr } })["total_matches"].get<int>() == 5);
    BOOST_TEST(Failure("file", { { "op", "ENTRIES" } }) == "missing required argument 'mpq'");
}

BOOST_AUTO_TEST_CASE(an_old_op_on_an_archive_ignores_old_parameters_it_does_not_read)
{
    const std::string path = Sample();
    BOOST_TEST(Json("file", { { "op", "list" }, { "mpq", path }, { "name", "x" } })["total_matches"].get<int>() == 5);
    BOOST_TEST(Json("file", { { "op", "list" }, { "mpq", path }, { "nosuch", 1 } })["total_matches"].get<int>() == 5);
    BOOST_TEST(Json("file", { { "op", "dirs" }, { "mpq", path }, { "filter", "x" } })["total_dirs"].get<int>() == 2);
    BOOST_TEST(Json("file", { { "op", "grep" }, { "mpq", path }, { "text", "GetSpellInfo" }, { "name", "x" } })["matches"].get<int>() == 2);
    BOOST_TEST(Json("file", { { "op", "which" }, { "mpq", path }, { "name", "Binary.bin" }, { "limit", 1 } })["size"].get<int>() == 6);
    BOOST_TEST(ReadText(path, "Interface\\a.lua", { { "limit", 1 } }) == kLuaText);
}

BOOST_AUTO_TEST_CASE(archive_parameters_are_strict_about_their_types)
{
    const std::string path = Sample();
    const std::string names = WriteText("names.txt", "x\n");
    const std::string fresh = At("fresh.mpq");

    for (const char* parameter : { "format", "sector", "max_files", "raw_chunk" })
        BOOST_TEST_CONTEXT(parameter)
        {
            const std::string integer = fmt::format("argument '{}' must be an integer", parameter);
            for (const json& bad : { json(2.5), json(2.0), json("4096"), json(true), json::array({ 1 }), json::object() })
                BOOST_TEST(CreateRefused(fresh, { { parameter, bad } }) == integer);
            BOOST_TEST(CreateRefused(fresh, { { parameter, -1 } }) == fmt::format("argument '{}' must not be negative", parameter));
            BOOST_TEST(Has(CreateRefused(fresh, { { parameter, 5000000000ll } }), "must be at most"));
        }

    for (const char* parameter : { "no_listfile", "replace" })
        for (const json& bad : { json(1), json("true"), json::array() })
            BOOST_TEST(CreateRefused(fresh, { { parameter, bad } }) == fmt::format("argument '{}' must be true or false", parameter));
    for (const json& bad : { json(1), json("true") })
    {
        BOOST_TEST(Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", json::array() }, { "allow_unnamed", bad } }) == "argument 'allow_unnamed' must be true or false");
        BOOST_TEST(Failure("file", { { "op", "entries" }, { "mpq", path }, { "unnamed", bad } }) == "argument 'unnamed' must be true or false");
    }

    for (const json& bad : { json(5), json(true), json(1.5), json::array(), json::object() })
    {
        BOOST_TEST(Failure("file", { { "mpq", bad } }) == "argument 'mpq' must be a string");
        BOOST_TEST(Failure("file", { { "mpq", path }, { "locale", bad } }) == "argument 'locale' must be a string");
        BOOST_TEST(Failure("file", { { "op", "merge-names" }, { "mpq", path }, { "names_file", bad } }) == "argument 'names_file' must be a string");
        BOOST_TEST(CreateRefused(fresh, { { "attributes", bad } }) == "argument 'attributes' must be a string");
    }
    BOOST_TEST(Failure("file", { { "mpq", path }, { "locale", "" } }) == "argument 'locale' must not be empty");
    BOOST_TEST(Failure("file", { { "op", "merge-names" }, { "mpq", path }, { "names_file", "" } }) == "argument 'names_file' must not be empty");

    for (const char* parameter : { "names_files", "patches", "open_flags" })
        for (const json& bad : { json(5), json("text"), json(true), json::array({ 5 }), json::array({ json::array() }) })
            BOOST_TEST(Failure("file", { { "mpq", path }, { parameter, bad } }) == fmt::format("argument '{}' must be an array of strings", parameter));

    for (const json& bad : { json(5), json("text"), json(true), json::object() })
    {
        BOOST_TEST(Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", bad } }) == "the operations must be a JSON array");
        BOOST_TEST(CreateRefused(fresh, { { "operations", bad } }) == "the operations must be a JSON array");
    }
    BOOST_TEST(!fs::exists(folder / "fresh.mpq"));
    BOOST_TEST(Json("file", { { "mpq", path }, { "locale", nullptr }, { "names_files", nullptr } })["total_matches"].get<int>() == 5);
}

BOOST_AUTO_TEST_CASE(the_old_parameters_of_old_ops_stay_as_lenient_as_they_were)
{
    const std::string path = Sample();
    BOOST_TEST(Json("file", { { "mpq", path }, { "limit", "2" } })["rows"].size() == 2u);
    BOOST_TEST(Json("file", { { "mpq", path }, { "limit", 2.5 } })["rows"].size() == 2u);
    BOOST_TEST(Json("file", { { "mpq", path }, { "offset", "1" } })["offset"].get<int>() == 1);
    BOOST_TEST(Json("file", { { "op", "which" }, { "mpq", path }, { "name", "Binary.bin" } })["size"].get<int>() == 6);
}

BOOST_AUTO_TEST_CASE(names_files_add_names_without_writing_them)
{
    const std::string path = Nameless();
    const ByteVector disk = ReadDisk(mpq::PathFromUtf8(path));
    const std::string first = WriteText("first.txt", "dir\\one.bin\n");
    const std::string second = WriteText("второй.txt", "dir\\two.bin\r\n");

    BOOST_TEST(Json("file", { { "mpq", path } })["total_matches"].get<int>() == 0);
    json out = Json("file", { { "mpq", path }, { "names_files", json::array({ first }) } });
    BOOST_TEST(out["total_matches"].get<int>() == 1);
    BOOST_TEST(out["rows"][0][0].get<std::string>() == "dir\\one.bin");
    out = Json("file", { { "mpq", path }, { "names_files", json::array({ first, second }) } });
    BOOST_TEST(out["total_matches"].get<int>() == 2);
    BOOST_TEST(ReadText(path, "dir\\one.bin", { { "names_files", json::array({ first }) } }) == "one");

    const json listed = Entries(path, { { "names_files", json::array({ first, second }) } });
    BOOST_TEST(Info(path, { { "names_files", json::array({ first, second }) } })["unnamed"].get<int>() == 1);
    BOOST_TEST(Has(ColumnOf(listed, kEntryName), "dir\\two.bin"));
    BOOST_TEST(Json("file", { { "op", "verify" }, { "mpq", path }, { "names_files", json::array({ first, second }) } })["unnamed"].get<int>() == 1);
    BOOST_TEST((ReadDisk(mpq::PathFromUtf8(path)) == disk));

    BOOST_TEST(Failure("file", { { "mpq", path }, { "names_files", json::array({ "relative.txt" }) } }) == "names_files must be absolute: relative.txt");
    BOOST_TEST(Has(Failure("file", { { "mpq", path }, { "names_files", json::array({ At("absent.txt") }) } }), "no names file"));
    BOOST_TEST(Failure("file", { { "mpq", path }, { "names_files", first } }) == "argument 'names_files' must be an array of strings");
    BOOST_TEST(Failure("file", { { "mpq", path }, { "names_files", json::array({ 5 }) } }) == "argument 'names_files' must be an array of strings");
}

BOOST_AUTO_TEST_CASE(patches_apply_in_order)
{
    const ByteVector before = CompressibleBytes(5000);
    ByteVector after = before;
    after[100] ^= 0x55;
    ByteVector last = after;
    last[200] ^= 0x33;

    WriteArchiveFile(folder / "base.mpq", { { "dir\\a.bin", before }, { "dir\\kept.txt", TextBytes("kept") }, { "dir\\gone.txt", TextBytes("gone") } });
    const std::string base = At("base.mpq");
    const std::string first = Build("first.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) {
        archive.AddPatchFile({ "dir\\a.bin" }, mpq::MemoryContent(BsdiffPatch(before, after)), mpq::ParseMethod("zlib"), 0);
        archive.AddMarker({ "dir\\gone.txt" });
        AddBytes(archive, { "dir\\new.txt" }, TextBytes("new"));
    });
    const std::string second = Build("second.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) { archive.AddPatchFile({ "dir\\a.bin" }, mpq::MemoryContent(BsdiffPatch(after, last)), mpq::ParseMethod("zlib"), 0); });

    const auto extracted = [&](const json& patches) {
        const fs::path out = folder / "out.bin";
        Json("file", { { "op", "extract" }, { "mpq", base }, { "name", "dir\\a.bin" }, { "patches", patches }, { "out_path", mpq::PathToUtf8(out) } });
        return ReadDisk(out);
    };
    BOOST_TEST((extracted(json::array()) == before));
    BOOST_TEST((extracted(json::array({ first })) == after));
    BOOST_TEST((extracted(json::array({ first, second })) == last));

    const std::vector<std::string> patched{ "dir\\a.bin", "dir\\kept.txt", "dir\\new.txt" };
    BOOST_TEST(ColumnOf(Json("file", { { "mpq", base }, { "patches", json::array({ first }) } }), 0) == patched, boost::test_tools::per_element());
    BOOST_TEST(ReadText(base, "dir\\new.txt", { { "patches", json::array({ first }) } }) == "new");
    BOOST_TEST(Failure("file", { { "mpq", base }, { "name", "dir\\gone.txt" }, { "patches", json::array({ first }) } }) == "not found: dir\\gone.txt is deleted by first.mpq, the client does not see it; a copy remains in base.mpq");
    BOOST_TEST(ReadText(base, "dir\\gone.txt") == "gone");
    BOOST_TEST(Has(ColumnOf(Entries(base, { { "patches", json::array({ first }) } }), kEntryName), "dir\\new.txt"));

    BOOST_TEST(Failure("file", { { "mpq", base }, { "patches", json::array({ "first.mpq" }) } }) == "patches must be absolute: first.mpq");
    BOOST_TEST(Has(Failure("file", { { "mpq", base }, { "patches", json::array({ At("absent.mpq") }) } }), "absent.mpq"));
    BOOST_TEST(Failure("file", { { "mpq", base }, { "patches", first } }) == "argument 'patches' must be an array of strings");
}

BOOST_AUTO_TEST_CASE(locale_picks_the_variant_to_read)
{
    const std::string path = Variants();
    BOOST_TEST(ReadText(path, "x.txt") == "neutral");
    BOOST_TEST(ReadText(path, "x.txt", { { "locale", "ruRU" } }) == "русский");
    BOOST_TEST(ReadText(path, "x.txt", { { "locale", "ruru" } }) == "русский");
    BOOST_TEST(ReadText(path, "x.txt", { { "locale", "0x419" } }) == "русский");
    BOOST_TEST(ReadText(path, "x.txt", { { "locale", "deDE" } }) == "neutral");
    BOOST_TEST(ReadText(path, "x.txt", { { "locale", "neutral" } }) == "neutral");
    BOOST_TEST(Failure("file", { { "mpq", path }, { "name", "only.txt" } }) == "not found: only.txt; it is there in enUS, choose with locale");
    BOOST_TEST(Failure("file", { { "op", "which" }, { "mpq", path }, { "name", "only.txt" } }) == "not found: only.txt; it is there in enUS, choose with locale");
    BOOST_TEST(Failure("file", { { "op", "extract" }, { "mpq", path }, { "name", "only.txt" }, { "out_path", At("only.txt") } }) == "not found: only.txt; it is there in enUS, choose with locale");
    BOOST_TEST(Failure("file", { { "mpq", path }, { "name", "nothing.txt" } }) == "not found: nothing.txt");
    BOOST_TEST(ReadText(path, "only.txt", { { "locale", "enUS" } }) == "english");

    const json neutral = Json("file", { { "mpq", path } });
    BOOST_TEST(neutral["total_matches"].get<int>() == 1);
    BOOST_TEST(neutral["rows"][0][1].get<size_t>() == std::string_view("neutral").size());
    const json russian = Json("file", { { "mpq", path }, { "locale", "ruRU" } });
    BOOST_TEST(russian["rows"][0][1].get<size_t>() == std::string_view("русский").size());
    BOOST_TEST(Json("file", { { "mpq", path }, { "locale", "enUS" } })["total_matches"].get<int>() == 2);

    const json skipped = Json("file", { { "op", "unpack" }, { "mpq", path }, { "filter", "*" }, { "out_path", At("out") + "\\" } });
    BOOST_TEST(skipped["written"].get<int>() == 1);
    BOOST_TEST(skipped["skipped_other_locales"].get<int>() == 2);
    Json("file", { { "op", "unpack" }, { "mpq", path }, { "filter", "*" }, { "locale", "ruRU" }, { "out_path", At("ru") + "\\" } });
    BOOST_TEST((ReadDisk(folder / "ru" / "x.txt") == TextBytes("русский")));

    BOOST_TEST(Failure("file", { { "mpq", path }, { "locale", "xxXX" } }) == "unknown locale: xxXX");
}

BOOST_AUTO_TEST_CASE(open_flags_go_to_the_archive)
{
    const std::string plain = Sample();
    for (const char* flag : { "check-crc", "force-v1", "no-header-search" })
        BOOST_TEST_CONTEXT(flag)
        {
            BOOST_TEST(Json("file", { { "mpq", plain }, { "open_flags", json::array({ flag }) } })["total_matches"].get<int>() == 5);
        }
    for (const char* flag : { "stream-part", "stream-mpqe", "stream-block4" })
        BOOST_TEST_CONTEXT(flag)
        {
            BOOST_TEST(Has(Failure("file", { { "mpq", plain }, { "open_flags", json::array({ flag }) } }), "a.mpq"));
        }

    const std::string sfx = WriteBytes("installer.exe", Concatenated(NoiseBytes(1024), ReadDisk(mpq::PathFromUtf8(plain))));
    BOOST_TEST(Json("file", { { "mpq", sfx } })["total_matches"].get<int>() == 5);
    BOOST_TEST(Has(Failure("file", { { "mpq", sfx }, { "open_flags", json::array({ "no-header-search" }) } }), "installer.exe"));

    BOOST_TEST(Failure("file", { { "mpq", plain }, { "open_flags", json::array({ "--check-crc" }) } }) == "unknown open flag: --check-crc");
    BOOST_TEST(Failure("file", { { "mpq", plain }, { "open_flags", json::array({ "stream-part", "stream-mpqe" }) } }) == "only one stream provider can be named");
    BOOST_TEST(Failure("file", { { "mpq", plain }, { "open_flags", "check-crc" } }) == "argument 'open_flags' must be an array of strings");
}

BOOST_AUTO_TEST_CASE(a_stream_container_reads_with_its_flag_and_is_only_a_source)
{
    const ByteVector inner = CompressibleBytes(5000);
    WriteArchiveFile(folder / "flat.mpq", { { "dir\\inner.txt", inner } });
    const ByteVector flat = ReadDisk(folder / "flat.mpq");
    ByteVector encrypted = flat;
    CryptMpqeChunks(encrypted, kKnownAuthCodes[2]);

    struct Container
    {
        std::string flag;
        std::string path;
    };
    const Container containers[] = { { "stream-mpqe", WriteBytes("whole.MPQE", encrypted) }, { "stream-part", WriteBytes("whole.MPQ.part", PartContainer(flat, 0x1000)) } };
    for (const Container& container : containers)
        BOOST_TEST_CONTEXT(container.flag)
        {
            const json flags = json::array({ container.flag });
            const json listed = Json("file", { { "mpq", container.path }, { "open_flags", flags } });
            BOOST_TEST(listed["total_matches"].get<int>() == 1);
            BOOST_TEST(listed["rows"][0][0].get<std::string>() == "dir\\inner.txt");
            BOOST_TEST(listed["rows"][0][1].get<size_t>() == inner.size());

            const json info = Info(container.path, { { "open_flags", flags } });
            BOOST_TEST(info["files"].get<int>() == 1);
            BOOST_TEST(info["read_only"].get<bool>());
            BOOST_TEST(Json("file", { { "op", "verify" }, { "mpq", container.path }, { "open_flags", flags } })["errors"].empty());

            const fs::path out = folder / "out.bin";
            Json("file", { { "op", "extract" }, { "mpq", container.path }, { "open_flags", flags }, { "name", "dir\\inner.txt" }, { "out_path", mpq::PathToUtf8(out) } });
            BOOST_TEST((ReadDisk(out) == inner));

            BOOST_TEST(Has(Failure("file", { { "mpq", container.path } }), container.path.substr(container.path.rfind('\\') + 1)));

            const std::string target = At(container.flag + ".mpq");
            Create(target);
            Edit(target, List(Op("copy", { { "from", container.path }, { "open_flags", flags } })));
            Json("file", { { "op", "extract" }, { "mpq", target }, { "name", "dir\\inner.txt" }, { "out_path", mpq::PathToUtf8(out) } });
            BOOST_TEST((ReadDisk(out) == inner));
        }
}

BOOST_AUTO_TEST_CASE(unnamed_unpack_writes_the_records_without_names)
{
    const std::string path = Nameless();
    const json without = Json("file", { { "op", "unpack" }, { "mpq", path }, { "filter", "*" }, { "out_path", At("named") + "\\" } });
    BOOST_TEST(without["written"].get<int>() == 0);
    BOOST_TEST(without["skipped_unnamed"].get<int>() == 3);

    const json with = Json("file", { { "op", "unpack" }, { "mpq", path }, { "filter", "File*" }, { "unnamed", true }, { "out_path", At("all") + "\\" } });
    BOOST_TEST(with["matched"].get<int>() == 3);
    BOOST_TEST(with["written"].get<int>() == 3);
    BOOST_TEST(with["skipped_unnamed"].get<int>() == 0);

    const json entries = Entries(path, { { "unnamed", true }, { "filter", "File*" } });
    BOOST_REQUIRE(entries["rows"].size() == 3u);
    std::vector<std::string> contents;
    for (const json& row : entries["rows"])
    {
        const std::string alias = row[kEntryName].get<std::string>();
        BOOST_TEST(mpq::IsAliasName(alias));
        BOOST_TEST(fs::is_regular_file(folder / "all" / alias));
        contents.push_back(ReadText(path, alias));
    }
    std::sort(contents.begin(), contents.end());
    const std::vector<std::string> expected{ "one", "three", "two" };
    BOOST_TEST(contents == expected, boost::test_tools::per_element());

    BOOST_TEST(Failure("file", { { "op", "unpack" }, { "mpq", path }, { "filter", "*" }, { "unnamed", "yes" }, { "out_path", At("x") + "\\" } }) == "argument 'unnamed' must be true or false");
}

BOOST_AUTO_TEST_CASE(the_archive_is_closed_after_the_call)
{
    const std::string path = Sample();
    Json("file", { { "mpq", path } });
    Tool("file", { { "mpq", path }, { "name", "Binary.bin" } });
    Entries(path);
    Verify(path);
    fs::remove(mpq::PathFromUtf8(path));
    BOOST_TEST(!fs::exists(mpq::PathFromUtf8(path)));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_archive_entries, ArchiveTools)

BOOST_AUTO_TEST_CASE(every_record_with_its_fields)
{
    const ByteVector packable = CompressibleBytes(20000);
    const ByteVector noise = NoiseBytes(5000);
    const std::string path = Build("a.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) {
        AddBytes(archive, { "packed.bin" }, packable);
        AddBytes(archive, { "stored.bin" }, noise, "stored");
        AddBytes(archive, { "single.bin" }, packable, "lzma-single");
        AddBytes(archive, { "secret.bin" }, packable, "zlib-encrypted");
        archive.AddMarker({ "gone.bin" });
    });
    const json out = Entries(path);
    const std::vector<std::string> columns{ "name", "locale", "size", "packed_size", "method", "patch", "time" };
    BOOST_TEST(out["columns"].get<std::vector<std::string>>() == columns, boost::test_tools::per_element());
    const std::vector<std::string> names{ "(attributes)", "(listfile)", "gone.bin", "packed.bin", "secret.bin", "single.bin", "stored.bin" };
    BOOST_TEST(ColumnOf(out, kEntryName) == names, boost::test_tools::per_element());
    BOOST_TEST(out["total_matches"].get<int>() == 7);
    BOOST_TEST(out["offset"].get<int>() == 0);
    BOOST_TEST(!out["truncated"].get<bool>());

    const json packed = EntryRow(path, "packed.bin");
    BOOST_TEST(packed[kEntryLocale].get<std::string>() == "neutral");
    BOOST_TEST(packed[kEntrySize].get<size_t>() == packable.size());
    BOOST_TEST(packed[kEntryPacked].get<size_t>() < packable.size());
    BOOST_TEST(packed[kEntryMethod].get<std::string>() == "zlib");
    BOOST_TEST(!packed[kEntryPatch].get<bool>());
    BOOST_TEST(packed[kEntryTime].is_null());

    const json stored = EntryRow(path, "stored.bin");
    BOOST_TEST(stored[kEntryMethod].get<std::string>() == "stored");
    BOOST_TEST(stored[kEntryPacked].get<size_t>() == noise.size());
    BOOST_TEST(EntryRow(path, "single.bin")[kEntryMethod].get<std::string>() == "lzma-single");
    BOOST_TEST(EntryRow(path, "secret.bin")[kEntryMethod].get<std::string>() == "zlib-encrypted");
    BOOST_TEST(EntryRow(path, "gone.bin")[kEntryMethod].get<std::string>() == "-");
}

BOOST_AUTO_TEST_CASE(the_order_is_by_name_whatever_the_case)
{
    const std::string path = Build("a.mpq", Room(2, kRoomyEntries), [](mpq::MpqArchive& archive) {
        AddBytes(archive, { "b.txt" }, TextBytes("x"));
        AddBytes(archive, { "C.txt" }, TextBytes("x"));
        AddBytes(archive, { "A\\z.txt" }, TextBytes("x"));
        AddBytes(archive, { "a\\b.txt" }, TextBytes("x"));
    });
    const std::vector<std::string> names{ "a\\b.txt", "A\\z.txt", "b.txt", "C.txt" };
    BOOST_TEST(ColumnOf(Entries(path, { { "filter", "*.txt" } }), kEntryName) == names, boost::test_tools::per_element());
}

BOOST_AUTO_TEST_CASE(pages_go_through_every_record)
{
    const std::string path = Build("a.mpq", Room(2, kRoomyEntries), [](mpq::MpqArchive& archive) {
        for (int i = 0; i < 150; ++i)
            AddBytes(archive, { fmt::format("dir\\{:03}.bin", i) }, TextBytes("x"));
    });
    const json first = Entries(path, { { "filter", "dir\\*" } });
    BOOST_TEST(first["total_matches"].get<int>() == 150);
    BOOST_TEST(first["rows"].size() == 100u);
    BOOST_TEST(first["truncated"].get<bool>());
    BOOST_TEST(first["rows"][99][kEntryName].get<std::string>() == "dir\\099.bin");

    const json next = Entries(path, { { "filter", "dir\\*" }, { "offset", 100 } });
    BOOST_TEST(next["offset"].get<int>() == 100);
    BOOST_TEST(next["rows"].size() == 50u);
    BOOST_TEST(next["rows"][0][kEntryName].get<std::string>() == "dir\\100.bin");
    BOOST_TEST(!next["truncated"].get<bool>());

    const json small = Entries(path, { { "filter", "dir\\*" }, { "offset", 149 }, { "limit", 5 } });
    BOOST_TEST(small["rows"].size() == 1u);
    BOOST_TEST(!small["truncated"].get<bool>());
    BOOST_TEST(Entries(path, { { "filter", "dir\\*" }, { "offset", 148 }, { "limit", 2 } })["truncated"].get<bool>() == false);
    BOOST_TEST(Entries(path, { { "filter", "dir\\*" }, { "offset", 147 }, { "limit", 2 } })["truncated"].get<bool>());

    const json past = Entries(path, { { "filter", "dir\\*" }, { "offset", 5000 } });
    BOOST_TEST(past["rows"].empty());
    BOOST_TEST(!past["truncated"].get<bool>());
    BOOST_TEST(past["total_matches"].get<int>() == 150);

    BOOST_TEST(Failure("file", { { "op", "entries" }, { "mpq", path }, { "limit", 0 } }) == "argument 'limit' must be at least 1");
    BOOST_TEST(Failure("file", { { "op", "entries" }, { "mpq", path }, { "offset", -1 } }) == "argument 'offset' must not be negative");
}

BOOST_AUTO_TEST_CASE(the_byte_limit_holds_and_the_pages_lose_nothing)
{
    const std::string prefix(200, 'n');
    const std::string path = Build("a.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) {
        for (int i = 0; i < 400; ++i)
            AddBytes(archive, { fmt::format("{}{:04}.bin", prefix, i) }, TextBytes("x"));
    });
    int taken = 0;
    bool truncated = true;
    int pages = 0;
    while (truncated)
    {
        const std::string text = Text("file", { { "op", "entries" }, { "mpq", path }, { "filter", "n*" }, { "offset", taken }, { "limit", 100000 } });
        BOOST_TEST(text.size() <= 40u * 1024);
        const json page = json::parse(text);
        BOOST_REQUIRE(!page["rows"].empty());
        BOOST_TEST(page["rows"][0][kEntryName].get<std::string>() == fmt::format("{}{:04}.bin", prefix, taken));
        BOOST_TEST(page["total_matches"].get<int>() == 400);
        taken += (int)page["rows"].size();
        truncated = page["truncated"].get<bool>();
        ++pages;
    }
    BOOST_TEST(taken == 400);
    BOOST_TEST(pages > 1);

    const std::string list = Text("file", { { "mpq", path }, { "limit", 100000 } });
    BOOST_TEST(list.size() <= 40u * 1024);
    BOOST_TEST(json::parse(list)["truncated"].get<bool>());
}

BOOST_AUTO_TEST_CASE(filter_selects_like_list)
{
    const std::string path = Sample();
    const auto names = [&](std::string_view filter) { return ColumnOf(Entries(path, { { "filter", filter } }), kEntryName); };
    const std::vector<std::string> blp{ "Textures\\b.blp", "Textures\\gone.blp", "Textures\\old\\c.blp" };
    BOOST_TEST(names("*.blp") == blp, boost::test_tools::per_element());
    BOOST_TEST(names("textures/") == blp, boost::test_tools::per_element());
    const std::vector<std::string> one{ "Binary.bin" };
    BOOST_TEST(names("BINARY") == one, boost::test_tools::per_element());
    BOOST_TEST(names("no such").empty());
    BOOST_TEST(Entries(path, { { "filter", "no such" } })["total_matches"].get<int>() == 0);
}

BOOST_AUTO_TEST_CASE(unnamed_records_are_counted_and_shown_on_request)
{
    const std::string path = Nameless();
    const json without = Entries(path);
    const json info = Info(path);
    BOOST_TEST(info["unnamed"].get<int>() == 3);
    BOOST_TEST(info["files"].get<int>() == 0);
    BOOST_TEST(!info["listfile"].get<bool>());
    for (const std::string& name : ColumnOf(without, kEntryName))
        BOOST_TEST(!mpq::IsAliasName(name));

    const json with = Entries(path, { { "unnamed", true } });
    int aliases = 0;
    for (const json& row : with["rows"])
        if (mpq::IsAliasName(row[kEntryName].get<std::string>()))
        {
            ++aliases;
            BOOST_TEST(row[kEntryMethod].get<std::string>() == "uncompressed");
            BOOST_TEST(row[kEntryLocale].get<std::string>() == "neutral");
        }
    BOOST_TEST(aliases == 3);
    BOOST_TEST(with["total_matches"].get<int>() == without["total_matches"].get<int>() + 3);
    BOOST_TEST(Failure("file", { { "op", "entries" }, { "mpq", path }, { "unnamed", 1 } }) == "argument 'unnamed' must be true or false");
}

BOOST_AUTO_TEST_CASE(every_locale_variant_is_a_row_of_its_own)
{
    const std::string path = Variants();
    const json out = Entries(path, { { "filter", "*.txt" } });
    const std::vector<std::string> names{ "only.txt", "x.txt", "x.txt" };
    const std::vector<std::string> locales{ "enUS", "neutral", "ruRU" };
    BOOST_TEST(ColumnOf(out, kEntryName) == names, boost::test_tools::per_element());
    BOOST_TEST(ColumnOf(out, kEntryLocale) == locales, boost::test_tools::per_element());
    BOOST_TEST(out["rows"][1][kEntrySize].get<size_t>() == std::string_view("neutral").size());
    BOOST_TEST(out["rows"][2][kEntrySize].get<size_t>() == std::string_view("русский").size());
    BOOST_TEST(out["rows"][2][kEntryMethod].get<std::string>() == "uncompressed");

    const std::string unknown = Build("other.mpq", Room(2, kRoomyEntries), [](mpq::MpqArchive& archive) { AddBytes(archive, { "x.txt", 0x0123 }, TextBytes("x")); });
    BOOST_TEST(EntryRow(unknown, "x.txt")[kEntryLocale].get<std::string>() == "0x0123");
}

BOOST_AUTO_TEST_CASE(the_patch_flag_and_the_date_are_shown)
{
    const std::string patch = WriteBytes("p.bin", BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600)));
    const std::string file = WriteText("dated.txt", "dated");
    constexpr uint64_t kSecondsFrom1601To2020_01_02_03_04_05 = 11644473600ull + 1577934245ull;
    fs::last_write_time(folder / "dated.txt", fs::file_time_type(fs::file_time_type::duration(kSecondsFrom1601To2020_01_02_03_04_05 * 10000000)));
    const std::string path = At("a.mpq");
    Create(path, { { "operations", List(Op("add-patch", { { "file", patch }, { "name", "p.bin" } }), Op("add", { { "file", file }, { "keep_time", true } }), Op("add", { { "file", file }, { "name", "undated.txt" } })) } });

    const json patched = EntryRow(path, "p.bin");
    BOOST_TEST(patched[kEntryPatch].get<bool>());
    BOOST_TEST(patched[kEntryMethod].get<std::string>() == "uncompressed");
    BOOST_TEST(!EntryRow(path, "dated.txt")[kEntryPatch].get<bool>());

    BOOST_TEST(EntryRow(path, "dated.txt")[kEntryTime].get<std::string>() == "2020-01-02T03:04:05Z");
    BOOST_TEST(EntryRow(path, "undated.txt")[kEntryTime].is_null());

    BOOST_TEST(mpq::FileTimeToken(116444736000000000ull) == "1970-01-01T00:00:00Z");
    BOOST_TEST(mpq::FileTimeToken(1) == "1601-01-01T00:00:00Z");
    BOOST_TEST(!mpq::FileTimeToken(UINT64_MAX).empty());
}

BOOST_AUTO_TEST_CASE(info_tells_everything_about_a_plain_archive)
{
    const std::string path = Sample();
    const json info = Info(path);
    BOOST_TEST(info["format"].get<int>() == 2);
    BOOST_TEST(info["sector"].get<int>() == 4096);
    BOOST_TEST(info["hash_entries"].get<int>() > 0);
    BOOST_TEST(info["block_entries"].get<int>() > 0);
    BOOST_TEST(info["max_files"].get<int>() >= 1000);
    BOOST_TEST(info["files"].get<int>() == 5);
    BOOST_TEST(info["markers"].get<int>() == 1);
    BOOST_TEST(info["unnamed"].get<int>() == 0);
    BOOST_TEST(info["file_size"].get<uint64_t>() == fs::file_size(folder / "a.mpq"));
    BOOST_TEST(info["header_offset"].get<uint64_t>() == 0u);
    BOOST_TEST(info["user_data_size"].get<int>() == 0);
    BOOST_TEST(info["raw_chunk"].get<int>() == 0);
    BOOST_TEST(!info["het"].get<bool>());
    BOOST_TEST(!info["bet"].get<bool>());
    BOOST_TEST(info["attributes"].get<std::string>() == "crc32,filetime,md5");
    BOOST_TEST(info["listfile"].get<bool>());
    BOOST_TEST(info["signature"].get<std::string>() == "none");
    BOOST_TEST(!info["read_only"].get<bool>());
    BOOST_TEST(info.contains("user_data_offset"));
    BOOST_TEST(!info["map"].get<bool>());
    BOOST_TEST(info["other_sector"].get<int>() == 0);
    BOOST_TEST(info["files_in_other_sector"].get<int>() == 0);
    BOOST_TEST(info["missing_names"].get<int>() == 0);
    BOOST_TEST(info["orphan_blocks"].get<int>() == 0);
    BOOST_TEST(info["entries_past_end"].get<int>() == 0);
}

BOOST_AUTO_TEST_CASE(a_map_is_named_as_one_and_its_sums_are_checked)
{
    const std::string map = WriteBytes("m.w3x", ReadDisk(mpq::PathFromUtf8(Sample())));
    const json info = Info(map);
    BOOST_TEST(info["map"].get<bool>());
    BOOST_TEST(info["format"].get<int>() == 2);
    BOOST_TEST(!info["read_only"].get<bool>());
    const json report = Verify(map);
    BOOST_TEST(report["errors"].empty());
    BOOST_TEST(report["note"].get<std::string>().empty());
    BOOST_TEST(report["checked"].get<int>() > 0);
}

BOOST_AUTO_TEST_CASE(info_tells_about_a_prefix_and_user_data)
{
    const ByteVector plain = ReadDisk(mpq::PathFromUtf8(Sample()));
    const std::string sfx = WriteBytes("installer.exe", Concatenated(NoiseBytes(1024), plain));
    BOOST_TEST(Info(sfx)["header_offset"].get<uint64_t>() == 1024u);
    BOOST_TEST(Info(sfx)["user_data_size"].get<int>() == 0);

    constexpr uint32_t kUserDataTotal = 0x200;
    ByteVector head;
    PutText(head, "MPQ\x1B");
    PutLe(head, kUserDataTotal - 16, 4);
    PutLe(head, kUserDataTotal, 4);
    PutLe(head, 16, 4);
    head.resize(kUserDataTotal, 0x77);
    const std::string user = WriteBytes("user.mpq", Concatenated(head, plain));
    const json info = Info(user);
    BOOST_TEST(info["header_offset"].get<uint64_t>() == kUserDataTotal);
    BOOST_TEST(info["user_data_offset"].get<uint64_t>() == 0u);
    BOOST_TEST(info["user_data_size"].get<uint32_t>() == kUserDataTotal - 16);
}

BOOST_AUTO_TEST_CASE(info_tells_what_keeps_an_edit_away)
{
    const std::string path = Sample();
    BOOST_TEST(!Info(path)["read_only"].get<bool>());
    BOOST_TEST(Info(path, { { "open_flags", json::array({ "force-v1" }) } })["read_only"].get<bool>());

    const fs::path file = mpq::PathFromUtf8(path);
    fs::permissions(file, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
    BOOST_TEST(Info(path)["read_only"].get<bool>());
    fs::permissions(file, fs::perms::owner_write, fs::perm_options::add);
    BOOST_TEST(!Info(path)["read_only"].get<bool>());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_archive_verify, ArchiveTools)

BOOST_AUTO_TEST_CASE(a_clean_archive_has_no_errors)
{
    const json out = Verify(Sample());
    BOOST_TEST(out["checked"].get<int>() == 6);
    BOOST_TEST(out["unchecked"].get<int>() == 1);
    BOOST_TEST(out["unnamed"].get<int>() == 0);
    BOOST_TEST(out["signature"].get<std::string>() == "none");
    BOOST_TEST(out["errors"].empty());
    BOOST_TEST(!out["truncated"].get<bool>());
}

BOOST_AUTO_TEST_CASE(damage_is_a_result_not_a_tool_error)
{
    const ByteVector noise = NoiseBytes(5000);
    const std::string path = Build("a.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) {
        AddBytes(archive, { "noise.bin" }, noise, "stored");
        AddBytes(archive, { "other.bin", kEnUs }, NoiseBytes(5000, 7), "stored");
        AddBytes(archive, { "fine.txt" }, TextBytes("fine"));
    });
    FlipDiskByte(folder / "a.mpq", DiskOffsetOf(folder / "a.mpq", std::span(noise).subspan(100, 64)));
    const ByteVector other = NoiseBytes(5000, 7);
    FlipDiskByte(folder / "a.mpq", DiskOffsetOf(folder / "a.mpq", std::span(other).subspan(100, 64)));

    const json out = Verify(path);
    BOOST_REQUIRE(out["errors"].size() == 2u);
    const auto named = [&](std::string_view name) {
        for (const json& error : out["errors"])
            if (error["name"].get_ref<const std::string&>() == name)
                return error;
        BOOST_FAIL("no error about " << name);
        return json();
    };
    BOOST_TEST(named("noise.bin")["locale"].get<std::string>() == "neutral");
    BOOST_TEST(Has(named("noise.bin")["reason"].get<std::string>(), "CRC32 mismatch"));
    BOOST_TEST(Has(named("noise.bin")["reason"].get<std::string>(), "MD5 mismatch"));
    BOOST_TEST(named("other.bin")["locale"].get<std::string>() == "enUS");
    BOOST_TEST(!out["truncated"].get<bool>());
    BOOST_TEST(out["checked"].get<int>() > 0);
}

BOOST_AUTO_TEST_CASE(records_without_names_are_counted)
{
    const json out = Verify(Nameless());
    BOOST_TEST(out["unnamed"].get<int>() == 3);
    BOOST_TEST(out["errors"].empty());
}

BOOST_AUTO_TEST_CASE(names_files_name_the_records_that_are_checked)
{
    const std::string path = Nameless();
    const std::string names = WriteText("names.txt", "dir\\one.bin\ndir\\two.bin\nthree.bin\n");
    const json out = Json("file", { { "op", "verify" }, { "mpq", path }, { "names_files", json::array({ names }) } });
    BOOST_TEST(out["unnamed"].get<int>() == 0);
    BOOST_TEST(out["checked"].get<int>() >= 3);
}

BOOST_AUTO_TEST_CASE(a_signature_is_checked)
{
    const std::string file = WriteBytes("noise.bin", NoiseBytes(5000));
    const std::string path = At("a.mpq");
    Create(path, { { "operations", List(Op("add", { { "file", file }, { "method", "stored" } }), Op("sign")) } });
    BOOST_TEST(Info(path)["signature"].get<std::string>() == "weak");
    json out = Verify(path);
    BOOST_TEST(out["signature"].get<std::string>() == "weak-valid");
    BOOST_TEST(out["errors"].empty());

    const ByteVector noise = NoiseBytes(5000);
    FlipDiskByte(mpq::PathFromUtf8(path), DiskOffsetOf(mpq::PathFromUtf8(path), std::span(noise).subspan(100, 64)));
    out = Verify(path);
    BOOST_TEST(out["signature"].get<std::string>() == "weak-invalid");
    bool signatureError = false;
    for (const json& error : out["errors"])
        signatureError = signatureError || error["name"] == "(signature)";
    BOOST_TEST(signatureError);
}

BOOST_AUTO_TEST_CASE(a_tail_of_a_strong_signature_that_does_not_match_is_an_error)
{
    const std::string file = WriteBytes("noise.bin", NoiseBytes(5000));
    const std::string path = At("a.mpq");
    Create(path, { { "operations", List(Op("add", { { "file", file }, { "method", "stored" } })) } });
    WriteDisk(mpq::PathFromUtf8(path), Concatenated(ReadDisk(mpq::PathFromUtf8(path)), StrongSignatureTail()));

    BOOST_TEST(Info(path)["signature"].get<std::string>() == "strong");
    const json out = Verify(path);
    BOOST_TEST(out["signature"].get<std::string>() == "strong-invalid");
    bool signatureError = false;
    for (const json& error : out["errors"])
        signatureError = signatureError || error["name"] == "(signature)";
    BOOST_TEST(signatureError);
}

BOOST_AUTO_TEST_CASE(a_raw_md5_is_checked_on_format_4)
{
    const std::string file = WriteBytes("noise.bin", NoiseBytes(50000));
    const std::string path = At("a.mpq");
    Create(path, { { "format", 4 }, { "raw_chunk", 4096 }, { "operations", List(Op("add", { { "file", file }, { "method", "stored" } })) } });
    BOOST_TEST(Verify(path)["errors"].empty());
    const ByteVector noise = NoiseBytes(50000);
    FlipDiskByte(mpq::PathFromUtf8(path), DiskOffsetOf(mpq::PathFromUtf8(path), std::span(noise).subspan(100, 64)));
    const json out = Verify(path);
    BOOST_REQUIRE(!out["errors"].empty());
    BOOST_TEST(Has(out["errors"].dump(), "raw MD5 mismatch"));
}

BOOST_AUTO_TEST_CASE(a_long_list_of_errors_is_cut_with_truncated)
{
    constexpr int kFiles = 400;
    const std::string prefix(200, 'n');
    const auto noiseOf = [](int file) { return NoiseBytes(64, (uint64_t)file + 100); };
    const std::string path = Build("a.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) {
        for (int i = 0; i < kFiles; ++i)
            AddBytes(archive, { fmt::format("{}{:04}.bin", prefix, i) }, noiseOf(i), "stored");
    });
    ByteVector bytes = ReadDisk(mpq::PathFromUtf8(path));
    for (int i = 0; i < kFiles; ++i)
    {
        const ByteVector noise = noiseOf(i);
        const auto found = std::search(bytes.begin(), bytes.end(), noise.begin(), noise.end());
        BOOST_REQUIRE(found != bytes.end());
        *found = (uint8_t)~*found;
    }
    WriteBytes("a.mpq", bytes);

    const std::string text = Text("file", { { "op", "verify" }, { "mpq", path } });
    BOOST_TEST(text.size() <= 40u * 1024);
    const json out = json::parse(text);
    BOOST_TEST(out["truncated"].get<bool>());
    BOOST_TEST(out["errors"].size() > 50u);
    BOOST_TEST(out["errors"].size() < (size_t)kFiles);
    BOOST_TEST(out["checked"].get<int>() >= kFiles);
}

BOOST_AUTO_TEST_CASE(an_archive_that_does_not_open_is_a_tool_error)
{
    const std::string garbage = WriteBytes("garbage.mpq", NoiseBytes(4096));
    BOOST_TEST(Has(Failure("file", { { "op", "verify" }, { "mpq", garbage } }), "garbage.mpq"));
    BOOST_TEST(Has(Failure("file", { { "op", "verify" }, { "mpq", At("absent.mpq") } }), "absent.mpq"));
}

BOOST_AUTO_TEST_CASE(open_flags_go_to_the_check)
{
    const std::string plain = Sample();
    const std::string sfx = WriteBytes("installer.exe", Concatenated(NoiseBytes(1024), ReadDisk(mpq::PathFromUtf8(plain))));
    BOOST_TEST(Verify(sfx)["errors"].empty());
    BOOST_TEST(Has(Failure("file", { { "op", "verify" }, { "mpq", sfx }, { "open_flags", json::array({ "no-header-search" }) } }), "installer.exe"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_archive_create, ArchiveTools)

BOOST_AUTO_TEST_CASE(without_operations_an_empty_archive)
{
    const std::string path = At("new folder\\empty.mpq");
    const json report = Create(path);
    BOOST_TEST(report["files"].get<int>() == 0);
    BOOST_TEST(report["markers"].get<int>() == 0);
    BOOST_TEST(report["added"].get<int>() == 0);
    BOOST_TEST(report["bytes"].get<uint64_t>() == fs::file_size(mpq::PathFromUtf8(path)));
    BOOST_TEST(Info(path)["format"].get<int>() == 2);
    BOOST_TEST(Create(At("list.mpq"), { { "operations", json::array() } })["files"].get<int>() == 0);
}

BOOST_AUTO_TEST_CASE(the_format_is_chosen)
{
    const std::string file = WriteText("x.txt", "x");
    for (const int format : { 1, 2, 3, 4 })
        BOOST_TEST_CONTEXT(format)
        {
            const std::string path = At(fmt::format("f{}.mpq", format));
            const json report = Create(path, { { "format", format }, { "operations", List(Op("add", { { "file", file } })) } });
            BOOST_TEST(Info(path)["format"].get<int>() == format);
            BOOST_TEST(ReadText(path, "x.txt") == "x");
            BOOST_TEST(Verify(path)["errors"].empty());
            BOOST_TEST(Info(path)["het"].get<bool>() == (format >= 3));
            BOOST_TEST(report["warnings"].empty());
        }
    BOOST_TEST(CreateRefused(At("bad.mpq"), { { "format", 5 } }) == "format must be 1, 2, 3 or 4, not 5");
    BOOST_TEST(CreateRefused(At("bad.mpq"), { { "format", 0 } }) == "format must be 1, 2, 3 or 4, not 0");
    BOOST_TEST(CreateRefused(At("bad.mpq"), { { "format", -1 } }) == "argument 'format' must not be negative");
    BOOST_TEST(CreateRefused(At("bad.mpq"), { { "format", "abc" } }) == "argument 'format' must be an integer");
    BOOST_TEST(Has(CreateRefused(At("bad.mpq"), { { "format", 5000000000ll } }), "must be at most"));
    BOOST_TEST(Has(CreateRefused(At("bad.mpq"), { { "format", 1 }, { "operations", List(Op("add", { { "file", file }, { "method", "lzma" } })) } }), "lzma"));
    BOOST_TEST(!fs::exists(folder / "bad.mpq"));
}

BOOST_AUTO_TEST_CASE(the_sector_is_chosen)
{
    for (const int sector : { 1024, 4096, 65536, 1 << 20 })
        BOOST_TEST_CONTEXT(sector)
        {
            const std::string path = At(fmt::format("s{}.mpq", sector));
            Create(path, { { "sector", sector } });
            BOOST_TEST(Info(path)["sector"].get<int>() == sector);
        }
    for (const int bad : { 512, 3000, 1 << 21 })
        BOOST_TEST_CONTEXT(bad)
        {
            BOOST_TEST(Has(CreateRefused(At("bad.mpq"), { { "sector", bad } }), "sector must be a power of two"));
        }
    BOOST_TEST(!fs::exists(folder / "bad.mpq"));
}

BOOST_AUTO_TEST_CASE(max_files_is_a_lower_bound)
{
    const std::string path = At("a.mpq");
    Create(path, { { "max_files", 5000 } });
    BOOST_TEST(Info(path)["max_files"].get<int>() >= 5000);
    WriteText("work\\a.txt", "a");
    WriteText("work\\b.txt", "b");
    WriteText("work\\c.txt", "c");
    const std::string small = At("small.mpq");
    BOOST_TEST(Create(small, { { "max_files", 1 }, { "operations", List(Op("add", { { "file", At("work") } })) } })["files"].get<int>() == 3);
    BOOST_TEST(CreateRefused(At("bad.mpq"), { { "max_files", 0 } }).find("max files must be") == 0u);
    BOOST_TEST(CreateRefused(At("bad.mpq"), { { "max_files", (int64_t)mpq::kMaxEntries + 1 } }).find("max files must be") == 0u);
}

BOOST_AUTO_TEST_CASE(raw_chunk_needs_format_4)
{
    const std::string path = At("a.mpq");
    Create(path, { { "format", 4 }, { "raw_chunk", 16384 } });
    BOOST_TEST(Info(path)["raw_chunk"].get<int>() == 16384);
    BOOST_TEST(Info(path)["het"].get<bool>());
    BOOST_TEST(Info(path)["bet"].get<bool>());
    BOOST_TEST(CreateRefused(At("bad.mpq"), { { "raw_chunk", 16384 } }).find("raw chunk size needs format 4") == 0u);
    BOOST_TEST(CreateRefused(At("bad.mpq"), { { "format", 4 }, { "raw_chunk", 3000 } }).find("raw chunk size needs") == 0u);
    BOOST_TEST(!fs::exists(folder / "bad.mpq"));
}

BOOST_AUTO_TEST_CASE(attributes_choose_the_columns)
{
    const struct
    {
        const char* given;
        const char* shown;
    } kCases[] = { { "crc32", "crc32" }, { "md5,crc32", "crc32,md5" }, { "crc32,filetime,md5,patch-bit", "crc32,filetime,md5,patch-bit" }, { "none", "none" } };
    for (const auto& test : kCases)
        BOOST_TEST_CONTEXT(test.given)
        {
            const std::string path = At(fmt::format("{}.mpq", test.shown));
            Create(path, { { "attributes", test.given } });
            BOOST_TEST(Info(path)["attributes"].get<std::string>() == test.shown);
        }
    BOOST_TEST(!Has(ColumnOf(Entries(At("none.mpq")), kEntryName), "(attributes)"));
    BOOST_TEST(CreateRefused(At("bad.mpq"), { { "attributes", "sha1" } }) == "unknown attributes column: sha1");
}

BOOST_AUTO_TEST_CASE(no_listfile_leaves_the_names_out)
{
    const std::string file = WriteText("x.txt", "x");
    const std::string path = At("a.mpq");
    const json report = Create(path, { { "no_listfile", true }, { "operations", List(Op("add", { { "file", file } })) } });
    BOOST_TEST(report["warnings"].empty());
    const json info = Info(path);
    BOOST_TEST(!info["listfile"].get<bool>());
    BOOST_TEST(info["unnamed"].get<int>() == 1);
    BOOST_TEST(Info(At("a.mpq"))["attributes"].get<std::string>() == "crc32,filetime,md5");

    Create(At("b.mpq"), { { "no_listfile", false } });
    BOOST_TEST(Info(At("b.mpq"))["listfile"].get<bool>());
    BOOST_TEST(CreateRefused(At("c.mpq"), { { "no_listfile", "yes" } }) == "argument 'no_listfile' must be true or false");
}

BOOST_AUTO_TEST_CASE(an_existing_file_needs_replace)
{
    const std::string file = WriteText("new.txt", "new");
    const std::string path = Sample();
    const ByteVector before = ReadDisk(mpq::PathFromUtf8(path));
    const json list = List(Op("add", { { "file", file } }));

    BOOST_TEST(CreateRefused(path, { { "operations", list } }) == path + " already exists");
    BOOST_TEST(CreateRefused(path, { { "operations", list }, { "replace", false } }) == path + " already exists");
    BOOST_TEST((ReadDisk(mpq::PathFromUtf8(path)) == before));
    BOOST_TEST(CreateRefused(path, { { "replace", "true" } }) == "argument 'replace' must be true or false");

    const json report = Create(path, { { "replace", true }, { "operations", list } });
    BOOST_TEST(report["added"].get<int>() == 1);
    BOOST_TEST(report["files"].get<int>() == 1);
    BOOST_TEST(ReadText(path, "new.txt") == "new");
    BOOST_TEST(Failure("file", { { "mpq", path }, { "name", "Binary.bin" } }) == "not found: Binary.bin");
    BOOST_TEST(NoWorkFiles("a.mpq"));

    const std::string other = WriteText("plain.txt", "not an archive");
    BOOST_TEST(Create(other, { { "replace", true } })["files"].get<int>() == 0);
    BOOST_TEST(Info(other)["format"].get<int>() == 2);
    BOOST_TEST(Create(At("fresh.mpq"), { { "replace", true } })["files"].get<int>() == 0);
}

BOOST_AUTO_TEST_CASE(a_failed_create_leaves_nothing_and_a_failed_replace_leaves_the_old_file)
{
    const std::string file = WriteText("x.txt", "x");
    const json failing = List(Op("add", { { "file", file } }), Op("remove", { { "mask", "no\\such" } }));

    const std::string path = At("a.mpq");
    BOOST_TEST(Has(CreateRefused(path, { { "operations", failing } }), "operation 2: nothing matches: no\\such"));
    BOOST_TEST(!fs::exists(folder / "a.mpq"));
    BOOST_TEST(NoWorkFiles("a.mpq"));

    const std::string old = Sample("old.mpq");
    const ByteVector before = ReadDisk(mpq::PathFromUtf8(old));
    BOOST_TEST(Has(CreateRefused(old, { { "replace", true }, { "operations", failing } }), "operation 2:"));
    BOOST_TEST((ReadDisk(mpq::PathFromUtf8(old)) == before));
    BOOST_TEST(NoWorkFiles("old.mpq"));
}

BOOST_AUTO_TEST_CASE(any_extension_is_a_target)
{
    const std::string file = WriteText("x.txt", "x");
    for (const char* name : { "a.dat", "a.exe", "no-extension", "архив.данные" })
        BOOST_TEST_CONTEXT(name)
        {
            const std::string path = At(name);
            BOOST_TEST(Create(path, { { "operations", List(Op("add", { { "file", file } })) } })["files"].get<int>() == 1);
            BOOST_TEST(ReadText(path, "x.txt") == "x");
        }
}

BOOST_AUTO_TEST_CASE(paths_in_operations_must_be_absolute)
{
    const std::string file = WriteText("x.txt", "x");
    const std::string source = Sample("source.mpq");
    const auto refused = [&](const json& operation) { return CreateRefused(At("new.mpq"), { { "operations", List(operation) } }); };
    BOOST_TEST(refused(Op("add", { { "file", "relative.txt" } })) == "operation 1: the path must be absolute: relative.txt");
    BOOST_TEST(refused(Op("add-patch", { { "file", "p.bin" }, { "name", "p" } })) == "operation 1: the path must be absolute: p.bin");
    BOOST_TEST(refused(Op("copy", { { "from", "source.mpq" } })) == "operation 1: the path must be absolute: source.mpq");
    BOOST_TEST(refused(Op("copy", { { "from", source }, { "names_files", json::array({ "names.txt" }) } })) == "operation 1: the path must be absolute: names.txt");
    BOOST_TEST(refused(Op("copy", { { "from", source }, { "patches", json::array({ "patch.mpq" }) } })) == "operation 1: the path must be absolute: patch.mpq");
    const std::string second = CreateRefused(At("new.mpq"), { { "operations", List(Op("add", { { "file", file } }), Op("add", { { "file", "x.txt" } })) } });
    BOOST_TEST(second == "operation 2: the path must be absolute: x.txt");
    BOOST_TEST(!fs::exists(folder / "new.mpq"));
}

BOOST_AUTO_TEST_CASE(a_bad_list_is_refused_before_any_work)
{
    const std::string file = WriteText("x.txt", "x");
    const std::string path = At("new.mpq");
    BOOST_TEST(CreateRefused(path, { { "operations", "add" } }) == "the operations must be a JSON array");
    BOOST_TEST(CreateRefused(path, { { "operations", json::array({ 1 }) } }) == "operation 1: an operation must be a JSON object");
    BOOST_TEST(CreateRefused(path, { { "operations", List(Op("nope")) } }) == "operation 1: unknown operation: nope");
    BOOST_TEST(CreateRefused(path, { { "operations", List(Op("add", { { "file", file }, { "nope", 1 } })) } }) == "operation 1: operation add has no field nope");
    BOOST_TEST(CreateRefused(path, { { "operations", List(Op("add")) } }) == "operation 1: field file is required");
    BOOST_TEST(Has(CreateRefused(path, { { "operations", List(Op("add", { { "file", file }, { "method", "rot13" } })) } }), "rot13"));
    BOOST_TEST(Has(CreateRefused(path, { { "operations", List(Op("add", { { "file", file }, { "locale", "xxXX" } })) } }), "unknown locale: xxXX"));
    BOOST_TEST(Has(CreateRefused(path, { { "operations", List(Op("add", { { "file", At("absent.txt") } })) } }), "absent.txt"));
    BOOST_TEST(Has(CreateRefused(path, { { "operations", List(Op("add", { { "file", file }, { "name", "bad:name" } })) } }), "bad:name"));
    BOOST_TEST(!fs::exists(folder / "new.mpq"));
    BOOST_TEST(NoWorkFiles("new.mpq"));
}

BOOST_AUTO_TEST_CASE(warnings_come_as_an_array)
{
    const std::string file = WriteText("x.txt", "x");
    const std::string path = At("a.mpq");
    json report = Create(path, { { "operations", List(Op("add", { { "file", file }, { "locale", "enUS" } })) } });
    BOOST_REQUIRE(report["warnings"].is_array());
    BOOST_TEST(report["warnings"].size() == 1u);
    BOOST_TEST(report["warnings"][0].is_string());

    report = Create(At("b.mpq"), { { "operations", List(Op("add", { { "file", file }, { "method", "stored-encrypted" } })) } });
    BOOST_TEST(report["warnings"].size() == 1u);

    report = Create(At("c.mpq"), { { "operations", List(Op("add", { { "file", file }, { "locale", "enUS" }, { "method", "stored-encrypted" } })) } });
    BOOST_TEST(report["warnings"].size() == 2u);

    report = Create(At("d.mpq"), { { "operations", List(Op("add", { { "file", file } })) } });
    BOOST_REQUIRE(report["warnings"].is_array());
    BOOST_TEST(report["warnings"].empty());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_archive_edit, ArchiveTools)

BOOST_AUTO_TEST_CASE(add_writes_and_replaces)
{
    const std::string path = Sample();
    std::string text;
    for (int i = 0; i < 200; ++i)
        text += "new texture ";
    const std::string file = WriteText("new.blp", text);
    json report = Edit(path, List(Op("add", { { "file", file }, { "name", "Textures\\n.blp" }, { "method", "lzma" } })));
    BOOST_TEST(report["added"].get<int>() == 1);
    BOOST_TEST(report["replaced"].get<int>() == 0);
    BOOST_TEST(report["files"].get<int>() == 6);
    BOOST_TEST(report["bytes"].get<uint64_t>() == fs::file_size(folder / "a.mpq"));
    BOOST_TEST(EntryRow(path, "Textures\\n.blp")[kEntryMethod].get<std::string>() == "lzma");
    BOOST_TEST(ReadText(path, "Textures\\n.blp") == text);

    report = Edit(path, List(Op("add", { { "file", file }, { "name", "Textures\\n.blp" } })));
    BOOST_TEST(report["replaced"].get<int>() == 1);
    BOOST_TEST(report["added"].get<int>() == 0);
    BOOST_TEST(EntryRow(path, "Textures\\n.blp")[kEntryMethod].get<std::string>() == "zlib");

    report = Edit(path, List(Op("add", { { "file", file } })));
    BOOST_TEST(report["added"].get<int>() == 1);
    BOOST_TEST(ReadText(path, "new.blp") == text);

    report = Edit(path, List(Op("add", { { "file", file }, { "name", "prefix\\" } })));
    BOOST_TEST(ReadText(path, "prefix\\new.blp") == text);
}

BOOST_AUTO_TEST_CASE(add_of_a_folder_takes_masks)
{
    const std::string path = Sample();
    WriteText("work\\a.mp3", "sound");
    WriteText("work\\sub\\b.dbc", "table");
    WriteText("work\\sub\\c.txt", "text");
    json report = Edit(path, List(Op("add", { { "file", At("work") }, { "name", "Added\\" }, { "except", "*.mp3;*.dbc" } })));
    BOOST_TEST(report["added"].get<int>() == 1);
    BOOST_TEST(ReadText(path, "Added\\sub\\c.txt") == "text");
    report = Edit(path, List(Op("add", { { "file", At("work") }, { "mask", "*.mp3" }, { "method", "stored" } })));
    BOOST_TEST(report["added"].get<int>() == 1);
    BOOST_TEST(EntryRow(path, "a.mp3")[kEntryMethod].get<std::string>() == "stored");
}

BOOST_AUTO_TEST_CASE(add_takes_a_locale_and_warns)
{
    const std::string path = Sample();
    const std::string file = WriteText("x.txt", "по-русски");
    const json report = Edit(path, List(Op("add", { { "file", file }, { "locale", "ruRU" } })));
    BOOST_TEST(report["warnings"].size() == 1u);
    BOOST_TEST(EntryRow(path, "x.txt")[kEntryLocale].get<std::string>() == "ruRU");
    BOOST_TEST(ReadText(path, "x.txt", { { "locale", "ruRU" } }) == "по-русски");
}

BOOST_AUTO_TEST_CASE(add_patch_stores_a_patch_file)
{
    const std::string path = Sample();
    const std::string patch = WriteBytes("p.bin", BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600)));
    const json report = Edit(path, List(Op("add-patch", { { "file", patch }, { "name", "dir\\p.bin" } })));
    BOOST_TEST(report["added"].get<int>() == 1);
    BOOST_TEST(EntryRow(path, "dir\\p.bin")[kEntryPatch].get<bool>());

    const std::string plain = WriteText("plain.bin", "not a patch");
    const ByteVector before = ReadDisk(mpq::PathFromUtf8(path));
    BOOST_TEST(Has(EditRefused(path, List(Op("add-patch", { { "file", plain }, { "name", "x" } }))), "operation 1:"));
    BOOST_TEST((ReadDisk(mpq::PathFromUtf8(path)) == before));
}

BOOST_AUTO_TEST_CASE(copy_takes_files_and_markers)
{
    const std::string source = Sample("source.mpq");
    const std::string path = Build("t.mpq", Room(2, kRoomyEntries), [](mpq::MpqArchive& archive) { AddBytes(archive, { "own.txt" }, TextBytes("own")); });
    json report = Edit(path, List(Op("copy", { { "from", source }, { "mask", "Textures\\*" }, { "except", "*c.blp" } })));
    BOOST_TEST(report["added"].get<int>() == 2);
    BOOST_TEST(report["files"].get<int>() == 2);
    BOOST_TEST(report["markers"].get<int>() == 1);
    BOOST_TEST(ReadText(path, "Textures\\b.blp") == "blp");
    BOOST_TEST(EntryRow(path, "Textures\\gone.blp")[kEntryMethod].get<std::string>() == "-");

    report = Edit(path, List(Op("copy", { { "from", source }, { "mask", "Binary.bin" }, { "method", "stored" } })));
    BOOST_TEST(EntryRow(path, "Binary.bin")[kEntryMethod].get<std::string>() == "stored");

    BOOST_TEST(Has(EditRefused(path, List(Op("copy", { { "from", path } }))), "operation 1:"));
    BOOST_TEST(Has(EditRefused(path, List(Op("copy", { { "from", At("absent.mpq") } }))), "absent.mpq"));
}

BOOST_AUTO_TEST_CASE(copy_reports_conversions_and_skipped_records)
{
    const std::string lzma = Build("lzma.mpq", Room(2, kRoomyEntries), [](mpq::MpqArchive& archive) { AddBytes(archive, { "l.bin" }, CompressibleBytes(5000), "lzma"); });
    WriteArchiveFile(folder / "old.mpq", { { "own.txt", TextBytes("own") } }, 1);
    const std::string old = At("old.mpq");
    json report = Edit(old, List(Op("copy", { { "from", lzma } })));
    BOOST_TEST(report["converted"].get<int>() == 1);
    BOOST_TEST(EntryRow(old, "l.bin")[kEntryMethod].get<std::string>() == "zlib");

    const std::string nameless = Nameless();
    const std::string names = WriteText("names.txt", "dir\\one.bin\n");
    const std::string path = At("t.mpq");
    report = Create(path, { { "operations", List(Op("copy", { { "from", nameless }, { "names_files", json::array({ names }) } })) } });
    BOOST_TEST(report["added"].get<int>() == 1);
    BOOST_TEST(report["skipped_unnamed"].get<int>() == 2);
    BOOST_TEST(ReadText(path, "dir\\one.bin") == "one");

    const std::string plain = Sample("plain.mpq");
    const std::string sfx = WriteBytes("installer.exe", Concatenated(NoiseBytes(1024), ReadDisk(mpq::PathFromUtf8(plain))));
    BOOST_TEST(Create(At("from-sfx.mpq"), { { "operations", List(Op("copy", { { "from", sfx } })) } })["files"].get<int>() == 5);
    BOOST_TEST(Has(CreateRefused(At("refused.mpq"), { { "operations", List(Op("copy", { { "from", sfx }, { "open_flags", json::array({ "no-header-search" }) } })) } }), "installer.exe"));
}

BOOST_AUTO_TEST_CASE(copy_takes_every_variant_or_the_named_one)
{
    const std::string source = Variants("source.mpq");
    const std::string all = At("all.mpq");
    BOOST_TEST(Create(all, { { "operations", List(Op("copy", { { "from", source } })) } })["added"].get<int>() == 3);
    BOOST_TEST(ReadText(all, "x.txt", { { "locale", "ruRU" } }) == "русский");
    const std::string one = At("one.mpq");
    BOOST_TEST(Create(one, { { "operations", List(Op("copy", { { "from", source }, { "locale", "ruRU" } })) } })["added"].get<int>() == 1);
    BOOST_TEST(EntryRow(one, "x.txt")[kEntryLocale].get<std::string>() == "ruRU");
}

BOOST_AUTO_TEST_CASE(remove_takes_a_mask_and_a_locale)
{
    const std::string path = Sample();
    json report = Edit(path, List(Op("remove", { { "mask", "Textures\\" } })));
    BOOST_TEST(report["removed"].get<int>() == 3);
    BOOST_TEST(report["files"].get<int>() == 3);
    BOOST_TEST(report["markers"].get<int>() == 0);
    BOOST_TEST(Has(EditRefused(path, List(Op("remove", { { "mask", "no\\such" } }))), "nothing matches"));

    const std::string variants = Variants();
    BOOST_TEST(Edit(variants, List(Op("remove", { { "mask", "x.txt" }, { "locale", "ruRU" } })))["removed"].get<int>() == 1);
    BOOST_TEST(EntryRow(variants, "x.txt")[kEntryLocale].get<std::string>() == "neutral");
    BOOST_TEST(Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", List(Op("remove", { { "mask", "(listfile)" } })) } }).find("operation 1:") == 0u);
}

BOOST_AUTO_TEST_CASE(rename_moves_a_record_and_a_folder)
{
    const std::string path = Sample();
    json report = Edit(path, List(Op("rename", { { "old", "Binary.bin" }, { "new", "Bin\\new.bin" } })));
    BOOST_TEST(report["renamed"].get<int>() == 1);
    BOOST_TEST(Failure("file", { { "mpq", path }, { "name", "Binary.bin" } }) == "not found: Binary.bin");
    BOOST_TEST(Has(ColumnOf(Entries(path), kEntryName), "Bin\\new.bin"));

    report = Edit(path, List(Op("rename", { { "old", "Textures\\" }, { "new", "Art\\" } })));
    BOOST_TEST(report["renamed"].get<int>() == 3);
    BOOST_TEST(ReadText(path, "Art\\old\\c.blp") == "old");
    BOOST_TEST(EntryRow(path, "Art\\gone.blp")[kEntryMethod].get<std::string>() == "-");

    BOOST_TEST(Has(EditRefused(path, List(Op("rename", { { "old", "Art\\b.blp" }, { "new", "ART\\OLD\\C.BLP" } }))), "operation 1:"));
    BOOST_TEST(Has(EditRefused(path, List(Op("rename", { { "old", "no\\such" }, { "new", "x" } }))), "operation 1:"));
}

BOOST_AUTO_TEST_CASE(mark_deleted_writes_a_marker)
{
    const std::string path = Sample();
    json report = Edit(path, List(Op("mark-deleted", { { "name", "Interface\\a.lua" } })));
    BOOST_TEST(report["replaced"].get<int>() == 1);
    BOOST_TEST(report["markers"].get<int>() == 2);
    BOOST_TEST(report["files"].get<int>() == 4);
    BOOST_TEST(Has(Failure("file", { { "mpq", path }, { "name", "Interface\\a.lua" } }), "is deleted by"));

    report = Edit(path, List(Op("mark-deleted", { { "name", "New\\gone.txt" } })));
    BOOST_TEST(report["added"].get<int>() == 1);
    BOOST_TEST(report["markers"].get<int>() == 3);
}

BOOST_AUTO_TEST_CASE(set_method_compresses_again)
{
    const std::string path = Sample();
    const json report = Edit(path, List(Op("set-method", { { "mask", "*.blp" }, { "method", "stored" } })));
    BOOST_TEST(report["recompressed"].get<int>() == 2);
    BOOST_TEST(EntryRow(path, "Textures\\b.blp")[kEntryMethod].get<std::string>() == "stored");
    BOOST_TEST(EntryRow(path, "Textures\\gone.blp")[kEntryMethod].get<std::string>() == "-");
    BOOST_TEST(ReadText(path, "Textures\\b.blp") == "blp");
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "*.blp" }, { "method", "stored" } })))["recompressed"].get<int>() == 0);
}

BOOST_AUTO_TEST_CASE(set_locale_moves_a_variant)
{
    const std::string path = Variants();
    Edit(path, List(Op("set-locale", { { "name", "x.txt" }, { "from", "ruRU" }, { "to", "deDE" } })));
    BOOST_TEST(ReadText(path, "x.txt", { { "locale", "deDE" } }) == "русский");
    const std::vector<std::string> locales{ "enUS", "neutral", "deDE" };
    BOOST_TEST(ColumnOf(Entries(path, { { "filter", "*.txt" } }), kEntryLocale) == locales, boost::test_tools::per_element());
    BOOST_TEST(Has(EditRefused(path, List(Op("set-locale", { { "name", "no.txt" }, { "from", "ruRU" }, { "to", "deDE" } }))), "operation 1:"));
}

BOOST_AUTO_TEST_CASE(set_attributes_changes_the_columns)
{
    const std::string path = Sample();
    Edit(path, List(Op("set-attributes", { { "columns", "crc32" } })));
    BOOST_TEST(Info(path)["attributes"].get<std::string>() == "crc32");
    BOOST_TEST(Verify(path)["errors"].empty());
    Edit(path, List(Op("set-attributes", { { "columns", "crc32,md5,filetime" } })));
    BOOST_TEST(Info(path)["attributes"].get<std::string>() == "crc32,filetime,md5");
    BOOST_TEST(Has(EditRefused(path, List(Op("set-attributes", { { "columns", "sha1" } }))), "unknown attributes column: sha1"));
}

BOOST_AUTO_TEST_CASE(set_max_files_grows_the_table)
{
    const std::string path = Sample();
    const int before = Info(path)["max_files"].get<int>();
    Edit(path, List(Op("set-max-files", { { "count", before + 2000 } })));
    BOOST_TEST(Info(path)["max_files"].get<int>() >= before + 2000);
    BOOST_TEST(Has(EditRefused(path, List(Op("set-max-files", { { "count", 1 } }))), "operation 1:"));
    BOOST_TEST(Has(EditRefused(path, List(Op("set-max-files", { { "count", "many" } }))), "field count must be a number"));
}

BOOST_AUTO_TEST_CASE(sign_signs_and_a_later_edit_signs_again)
{
    const std::string path = Sample();
    Edit(path, List(Op("sign")));
    BOOST_TEST(Info(path)["signature"].get<std::string>() == "weak");
    BOOST_TEST(Verify(path)["signature"].get<std::string>() == "weak-valid");
    const std::string file = WriteText("x.txt", "x");
    Edit(path, List(Op("add", { { "file", file } })));
    BOOST_TEST(Verify(path)["signature"].get<std::string>() == "weak-valid");
    BOOST_TEST(Verify(path)["errors"].empty());
}

BOOST_AUTO_TEST_CASE(compact_drops_the_leftovers)
{
    const std::string path = Build("a.mpq", Room(2, kRoomyEntries), [](mpq::MpqArchive& archive) {
        AddBytes(archive, { "big.bin" }, NoiseBytes(200000), "stored");
        AddBytes(archive, { "small.txt" }, TextBytes("small"));
    });
    const uint64_t removed = Edit(path, List(Op("remove", { { "mask", "big.bin" } })))["bytes"].get<uint64_t>();
    const uint64_t compacted = Edit(path, List(Op("compact")))["bytes"].get<uint64_t>();
    BOOST_TEST(compacted < removed);
    BOOST_TEST(compacted == fs::file_size(folder / "a.mpq"));
    BOOST_TEST(ReadText(path, "small.txt") == "small");
}

BOOST_AUTO_TEST_CASE(every_operation_runs_in_one_list)
{
    const std::string path = Sample();
    const std::string source = Variants("source.mpq");
    const std::string file = WriteText("x.bin", "x");
    const std::string patch = WriteBytes("p.bin", BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600)));
    const json report = Edit(path, List(
        Op("add", { { "file", file } }),
        Op("add-patch", { { "file", patch }, { "name", "p.bin" } }),
        Op("copy", { { "from", source }, { "mask", "x.txt" } }),
        Op("remove", { { "mask", "Textures\\old\\" } }),
        Op("rename", { { "old", "Binary.bin" }, { "new", "Renamed.bin" } }),
        Op("mark-deleted", { { "name", "Interface\\a.lua" } }),
        Op("set-method", { { "mask", "Textures\\b.blp" }, { "method", "stored" } }),
        Op("set-locale", { { "name", "x.txt" }, { "from", "ruRU" }, { "to", "deDE" } }),
        Op("set-attributes", { { "columns", "crc32,md5" } }),
        Op("set-max-files", { { "count", 5000 } }),
        Op("sign"),
        Op("compact")));
    BOOST_TEST(report["added"].get<int>() == 4);
    BOOST_TEST(report["replaced"].get<int>() == 1);
    BOOST_TEST(report["removed"].get<int>() == 1);
    BOOST_TEST(report["renamed"].get<int>() == 1);
    BOOST_TEST(report["recompressed"].get<int>() == 1);
    BOOST_TEST(report["bytes"].get<uint64_t>() == fs::file_size(folder / "a.mpq"));
    const json info = Info(path);
    BOOST_TEST(info["attributes"].get<std::string>() == "crc32,md5,patch-bit");
    BOOST_TEST(info["signature"].get<std::string>() == "weak");
    BOOST_TEST(info["max_files"].get<int>() >= 5000);
    BOOST_TEST(Verify(path)["errors"].empty());
    BOOST_TEST(NoWorkFiles("a.mpq"));
}

BOOST_AUTO_TEST_CASE(an_empty_list_changes_nothing)
{
    const std::string path = Sample();
    const ByteVector before = ReadDisk(mpq::PathFromUtf8(path));
    const json report = Edit(path, json::array());
    BOOST_TEST(report["added"].get<int>() == 0);
    BOOST_TEST(report["files"].get<int>() == 5);
    BOOST_TEST(report["markers"].get<int>() == 1);
    BOOST_TEST(report["bytes"].get<size_t>() == before.size());
    BOOST_TEST((ReadDisk(mpq::PathFromUtf8(path)) == before));
    BOOST_TEST(NoWorkFiles("a.mpq"));
}

BOOST_AUTO_TEST_CASE(a_failure_leaves_the_archive_as_it_was)
{
    const std::string path = Sample();
    const ByteVector before = ReadDisk(mpq::PathFromUtf8(path));
    const std::string file = WriteText("x.txt", "x");
    BOOST_TEST(Has(EditRefused(path, List(Op("add", { { "file", file } }), Op("remove", { { "mask", "no\\such" } }))), "operation 2: nothing matches: no\\such"));
    BOOST_TEST((ReadDisk(mpq::PathFromUtf8(path)) == before));
    BOOST_TEST(NoWorkFiles("a.mpq"));
}

BOOST_AUTO_TEST_CASE(operations_are_required_and_checked)
{
    const std::string path = Sample();
    BOOST_TEST(Failure("file", { { "op", "edit" }, { "mpq", path } }) == "missing required argument 'operations'");
    BOOST_TEST(Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", nullptr } }) == "missing required argument 'operations'");
    BOOST_TEST(EditRefused(path, "remove") == "the operations must be a JSON array");
    BOOST_TEST(EditRefused(path, List(Op("add", { { "file", "relative.txt" } }))) == "operation 1: the path must be absolute: relative.txt");
    BOOST_TEST(Has(EditRefused(At("absent.mpq"), json::array()), "no archive: "));
}

BOOST_AUTO_TEST_CASE(a_busy_archive_is_refused_before_any_work)
{
    const std::string path = Sample();
    const std::string file = WriteText("x.txt", "x");
    {
        const HeldFile held(mpq::PathFromUtf8(path));
        BOOST_TEST(Has(EditRefused(path, List(Op("add", { { "file", file } }))), "in use"));
    }
    {
        const HeldFile lock(folder / "a.mpq.lock");
        BOOST_TEST(Has(EditRefused(path, List(Op("add", { { "file", file } }))), "another run works on this archive"));
    }
    BOOST_TEST(Edit(path, List(Op("add", { { "file", file } })))["added"].get<int>() == 1);
    BOOST_TEST(NoWorkFiles("a.mpq"));
}

BOOST_AUTO_TEST_CASE(an_edit_keeps_the_spelling_of_the_file_on_the_disk)
{
    Create(At("MixedCase.MPQ"));
    Edit(At("mixedcase.mpq"), List(Op("add", { { "file", WriteText("x.txt", "x") } })));
    BOOST_TEST(ReadText(At("MixedCase.MPQ"), "x.txt") == "x");
    std::vector<std::string> names;
    for (const fs::directory_entry& entry : fs::directory_iterator(folder.Path()))
        if (mpq::EndsWithI(mpq::PathToUtf8(entry.path().filename()), ".mpq"))
            names.push_back(mpq::PathToUtf8(entry.path().filename()));
    BOOST_TEST(names == std::vector<std::string>{ "MixedCase.MPQ" }, boost::test_tools::per_element());
}

BOOST_AUTO_TEST_CASE(formats_3_and_4_can_be_edited_with_a_warning)
{
    const std::string file = WriteText("x.txt", "x");
    for (const int format : { 3, 4 })
        BOOST_TEST_CONTEXT(format)
        {
            const std::string path = At(fmt::format("f{}.mpq", format));
            Create(path, { { "format", format } });
            const json report = Edit(path, List(Op("add", { { "file", file } })));
            BOOST_TEST(report["added"].get<int>() == 1);
            BOOST_TEST(report["warnings"].empty());
            BOOST_TEST(ReadText(path, "x.txt") == "x");
        }
}

BOOST_AUTO_TEST_CASE(allow_unnamed_lets_an_edit_through_with_a_warning)
{
    const std::string path = Nameless();
    const std::string file = WriteText("x.txt", "x");
    const json list = List(Op("add", { { "file", file } }));
    const ByteVector before = ReadDisk(mpq::PathFromUtf8(path));
    BOOST_TEST(Has(EditRefused(path, list), "have no name"));
    BOOST_TEST(Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", list }, { "allow_unnamed", false } }) == EditRefused(path, list));
    BOOST_TEST(Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", list }, { "allow_unnamed", "yes" } }) == "argument 'allow_unnamed' must be true or false");
    BOOST_TEST((ReadDisk(mpq::PathFromUtf8(path)) == before));

    const json report = Json("file", { { "op", "edit" }, { "mpq", path }, { "operations", list }, { "allow_unnamed", true } });
    BOOST_TEST(report["added"].get<int>() == 1);
    BOOST_REQUIRE(report["warnings"].size() == 2u);
    BOOST_TEST(Has(report["warnings"][0].get<std::string>(), "has no (listfile): a new name stays out of any list"));
    BOOST_TEST(Has(report["warnings"][1].get<std::string>(), "saving renumbers the aliases"));

    const std::string names = WriteText("names.txt", "dir\\one.bin\ndir\\two.bin\nthree.bin\n");
    BOOST_TEST(ReadText(path, "dir\\one.bin", { { "names_files", json::array({ names }) } }) == "one");

    const ByteVector kept = ReadDisk(mpq::PathFromUtf8(path));
    BOOST_TEST(Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", List(Op("compact")) }, { "allow_unnamed", true } }).find("operation 1:") == 0u);
    BOOST_TEST((ReadDisk(mpq::PathFromUtf8(path)) == kept));
}

BOOST_AUTO_TEST_CASE(copy_can_leave_out_what_does_not_read)
{
    constexpr size_t kFileBytes = 20000;
    ByteVector bytes = NoiseBytes(kFileBytes);
    for (size_t i = 0; i < bytes.size(); i += 2)
        bytes[i] = 0;
    const std::string source = Build("source.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) {
        AddBytes(archive, { "bad.bin" }, bytes);
        AddBytes(archive, { "good.txt" }, TextBytes("good"));
    });
    constexpr uint64_t kInFirstFile = 0x2C + 1000;
    FlipDiskByte(folder / "source.mpq", kInFirstFile);
    const std::string target = Build("target.mpq", Room(2, kRoomyEntries), [&](mpq::MpqArchive& archive) { AddBytes(archive, { "bad.bin" }, TextBytes("what was there")); });
    const ByteVector kept = ReadDisk(folder / "target.mpq");

    BOOST_TEST(Has(EditRefused(target, List(Op("copy", { { "from", source } }))), "cannot read bad.bin"));
    BOOST_TEST((ReadDisk(folder / "target.mpq") == kept));

    const json report = Edit(target, List(Op("copy", { { "from", source }, { "skip_unreadable", true } })));
    BOOST_TEST(report["skipped_unreadable"].get<int>() == 1);
    BOOST_TEST(report["added"].get<int>() == 1);
    BOOST_REQUIRE(report["warnings"].size() == 1u);
    BOOST_TEST(Has(report["warnings"][0].get<std::string>(), "bad.bin"));
    BOOST_TEST(!report["truncated"].get<bool>());
    BOOST_TEST(ReadText(target, "bad.bin") == "what was there");
    BOOST_TEST(ReadText(target, "good.txt") == "good");
}

BOOST_AUTO_TEST_CASE(warnings_of_many_files_stay_within_the_answer)
{
    constexpr int kFiles = 1500;
    constexpr size_t kHeaderBytes = 0x2C;
    const auto nameOf = [](int i) { return fmt::format("dir\\a long enough name of a file number {:04} that adds up to a lot of text.bin", i); };
    uint64_t dataBytes = 0;
    const std::string source = Build("source.mpq", Room(2, kRoomyEntries * 2), [&](mpq::MpqArchive& archive) {
        for (int i = 0; i < kFiles; ++i)
            AddBytes(archive, { nameOf(i) }, CompressibleBytes(2000));
    });
    for (const json& row : Entries(source, { { "limit", kFiles + 10 } })["rows"])
        dataBytes += row[kEntryPacked].get<uint64_t>();
    ByteVector bytes = ReadDisk(folder / "source.mpq");
    std::fill_n(bytes.begin() + kHeaderBytes, std::min<uint64_t>(kFiles * 64, dataBytes), 0xFF);
    WriteDisk(folder / "source.mpq", bytes);

    const std::string target = At("target.mpq");
    Create(target);
    const std::string text = Text("file", { { "op", "edit" }, { "mpq", target }, { "operations", List(Op("copy", { { "from", source }, { "skip_unreadable", true } })) } });
    BOOST_TEST(text.size() < 40u * 1024u);
    const json report = json::parse(text);
    BOOST_TEST(report["skipped_unreadable"].get<int>() > 300);
    BOOST_TEST(report["warnings"].size() < report["skipped_unreadable"].get<size_t>());
    BOOST_TEST(report["truncated"].get<bool>());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(mcp_archive_merge_names, ArchiveTools)

BOOST_AUTO_TEST_CASE(names_go_into_the_listfile)
{
    const std::string path = Nameless();
    const auto merge = [&](std::string_view text) { return Json("file", { { "op", "merge-names" }, { "mpq", path }, { "names_file", WriteText("names.txt", text) } }); };

    json report = merge("dir/one.bin\nnot\\there.bin\n");
    BOOST_TEST(report["accepted"].get<int>() == 1);
    BOOST_TEST(report["dropped"].get<int>() == 1);
    BOOST_TEST(report["left_unnamed"].get<int>() == 2);
    BOOST_TEST(report["changed"].get<bool>());
    BOOST_REQUIRE(report["warnings"].size() == 1u);
    BOOST_TEST(Has(report["warnings"][0].get<std::string>(), "stops seeing 2 entries"));
    BOOST_TEST(Info(path)["listfile"].get<bool>());
    BOOST_TEST(Json("file", { { "mpq", path } })["total_matches"].get<int>() == 1);
    BOOST_TEST(ReadText(path, "dir\\one.bin") == "one");

    report = merge("dir\\two.bin\r\nthree.bin\r\n");
    BOOST_TEST(report["accepted"].get<int>() == 2);
    BOOST_TEST(report["left_unnamed"].get<int>() == 0);
    BOOST_TEST(report["warnings"].empty());
    BOOST_TEST(Verify(path)["unnamed"].get<int>() == 0);

    const ByteVector before = ReadDisk(mpq::PathFromUtf8(path));
    report = merge("three.bin\n");
    BOOST_TEST(!report["changed"].get<bool>());
    BOOST_TEST((ReadDisk(mpq::PathFromUtf8(path)) == before));
    BOOST_TEST(NoWorkFiles("nameless.mpq"));
}

BOOST_AUTO_TEST_CASE(what_is_refused)
{
    const std::string path = Nameless();
    const std::string names = WriteText("names.txt", "dir\\one.bin\n");
    const ByteVector before = ReadDisk(mpq::PathFromUtf8(path));

    BOOST_TEST(Failure("file", { { "op", "merge-names" }, { "mpq", path } }) == "missing required argument 'names_file'");
    BOOST_TEST(Failure("file", { { "op", "merge-names" }, { "mpq", path }, { "names_file", "names.txt" } }) == "names_file must be absolute: names.txt");
    BOOST_TEST(Has(Failure("file", { { "op", "merge-names" }, { "mpq", path }, { "names_file", At("absent.txt") } }), "no names file"));
    BOOST_TEST(Has(Failure("file", { { "op", "merge-names" }, { "mpq", At("absent.mpq") }, { "names_file", names } }), "no archive: "));
    const std::string foreign = WriteText("foreign.txt", "no\\such\n");
    BOOST_TEST(!Failure("file", { { "op", "merge-names" }, { "mpq", path }, { "names_file", foreign } }).empty());
    BOOST_TEST((ReadDisk(mpq::PathFromUtf8(path)) == before));
    BOOST_TEST(NoWorkFiles("nameless.mpq"));
}

BOOST_AUTO_TEST_SUITE_END()

namespace
{
    struct ClientCopy
    {
        TempFolder folder;
        fs::path root;

        ClientCopy() : root(folder / "Клиент WoW") { fs::copy(TestClient::Get().Root(), root, fs::copy_options::recursive); }
    };

    struct OwnClient : ClientCopy, ToolCaller
    {
        OwnClient() : ToolCaller(root) {}

        std::string InData(std::string_view name) const { return mpq::PathToUtf8(root / "Data" / mpq::PathFromUtf8(name)); }

        std::string AddedFile() const
        {
            const fs::path file = folder / "added.lua";
            BOOST_REQUIRE(mpq::WriteDiskFile(file, TextBytes("-- added\n")));
            return mpq::PathToUtf8(file);
        }

        json AddOperations() const { return List(Op("add", { { "file", AddedFile() }, { "name", "Interface\\Added.lua" } })); }

        void OpenClientWithTempTable()
        {
            Text("sql", { { "sql", "CREATE TEMP TABLE mine AS SELECT 5 AS v" } });
            BOOST_REQUIRE(ClientStayedOpen());
        }

        bool ClientStayedOpen() { return !Tool("sql", { { "sql", "SELECT v FROM mine" } })["isError"].get<bool>(); }
    };
}

BOOST_FIXTURE_TEST_SUITE(mcp_client_closing, OwnClient)

BOOST_AUTO_TEST_CASE(an_edit_in_data_closes_the_client_and_the_next_request_opens_it)
{
    OpenClientWithTempTable();
    const json report = Json("file", { { "op", "edit" }, { "mpq", InData("patch-2.MPQ") }, { "operations", AddOperations() } });
    BOOST_TEST(report["added"].get<int>() == 1);
    BOOST_TEST(Json("client")["loaded_tables"]["rows"].empty());
    BOOST_TEST(!ClientStayedOpen());
    BOOST_TEST(Tool("file", { { "name", "Interface\\Added.lua" } })["content"][1]["text"].get<std::string>() == "-- added\n");
    BOOST_TEST(Json("sql", { { "sql", "SELECT name FROM Spell WHERE id = 133" } })["row"]["name"].get<std::string>() == "Fireball");
}

BOOST_AUTO_TEST_CASE(a_failed_edit_in_data_closes_it_as_well)
{
    OpenClientWithTempTable();
    const std::string path = InData("patch-2.MPQ");
    const ByteVector before = ReadDisk(mpq::PathFromUtf8(path));
    const std::string refused = Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", List(Op("remove", { { "mask", "no\\such" } })) } });
    BOOST_TEST(Has(refused, "nothing matches"));
    BOOST_TEST(!ClientStayedOpen());
    BOOST_TEST((ReadDisk(mpq::PathFromUtf8(path)) == before));
    BOOST_TEST(Json("client")["locale"].get<std::string>() == "enUS");
}

BOOST_AUTO_TEST_CASE(a_list_that_fails_the_check_keeps_it_open)
{
    OpenClientWithTempTable();
    const std::string path = InData("patch-2.MPQ");
    Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", List(Op("add", { { "file", "relative.txt" } })) } });
    BOOST_TEST(ClientStayedOpen());
    Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", List(Op("add", { { "file", mpq::PathToUtf8(folder / "absent.txt") } })) } });
    BOOST_TEST(ClientStayedOpen());
    Failure("file", { { "op", "edit" }, { "mpq", path }, { "operations", "add" } });
    BOOST_TEST(ClientStayedOpen());
    Failure("file", { { "op", "create" }, { "mpq", path } });
    BOOST_TEST(ClientStayedOpen());
    Failure("file", { { "op", "create" }, { "mpq", InData("new.mpq") }, { "sector", 3000 } });
    BOOST_TEST(ClientStayedOpen());
    Failure("file", { { "op", "merge-names" }, { "mpq", path }, { "names_file", "relative.txt" } });
    BOOST_TEST(ClientStayedOpen());
}

BOOST_AUTO_TEST_CASE(a_create_in_data_closes_it)
{
    OpenClientWithTempTable();
    Json("file", { { "op", "create" }, { "mpq", InData("custom.mpq") } });
    BOOST_TEST(!ClientStayedOpen());
    BOOST_TEST(fs::is_regular_file(mpq::PathFromUtf8(InData("custom.mpq"))));

    OpenClientWithTempTable();
    Json("file", { { "op", "create" }, { "mpq", InData("patch-2.MPQ") }, { "replace", true } });
    BOOST_TEST(!ClientStayedOpen());
    BOOST_TEST(Tool("file", { { "name", std::string(kShadowedFile) } })["content"][1]["text"].get<std::string>() == "-- base copy\n");
}

BOOST_AUTO_TEST_CASE(merge_names_in_data_closes_it)
{
    OpenClientWithTempTable();
    const fs::path names = folder / "names.txt";
    BOOST_REQUIRE(mpq::WriteDiskFile(names, TextBytes(std::string(kShadowedFile) + "\n")));
    const json report = Json("file", { { "op", "merge-names" }, { "mpq", InData("patch-2.MPQ") }, { "names_file", mpq::PathToUtf8(names) } });
    BOOST_TEST(report["accepted"].get<int>() == 1);
    BOOST_TEST(!ClientStayedOpen());
}

BOOST_AUTO_TEST_CASE(a_subfolder_of_data_counts)
{
    OpenClientWithTempTable();
    Json("file", { { "op", "edit" }, { "mpq", InData("enUS\\patch-enUS.MPQ") }, { "operations", AddOperations() } });
    BOOST_TEST(!ClientStayedOpen());
    BOOST_TEST(Tool("file", { { "name", "Interface\\Added.lua" } })["content"][1]["text"].get<std::string>() == "-- added\n");

    OpenClientWithTempTable();
    Json("file", { { "op", "create" }, { "mpq", InData("enUS\\deep\\new.mpq") } });
    BOOST_TEST(!ClientStayedOpen());
    BOOST_TEST(fs::is_regular_file(mpq::PathFromUtf8(InData("enUS\\deep\\new.mpq"))));
}

BOOST_AUTO_TEST_CASE(the_comparison_takes_any_case_and_any_spelling_of_the_path)
{
    const auto closedBy = [&](const std::string& spelled) {
        OpenClientWithTempTable();
        BOOST_TEST(Json("file", { { "op", "edit" }, { "mpq", spelled }, { "operations", AddOperations() } })["files"].get<int>() > 0);
        return !ClientStayedOpen();
    };
    BOOST_TEST(closedBy(Upper(InData("patch-2.MPQ"))));
    BOOST_TEST(closedBy(mpq::ToLower(InData("patch-2.MPQ"))));
    BOOST_TEST(closedBy(boost::algorithm::replace_all_copy(InData("patch-2.MPQ"), "\\", "/")));
    BOOST_TEST(closedBy(mpq::PathToUtf8(root / "Data" / "enUS" / ".." / "patch-2.MPQ")));

    OpenClientWithTempTable();
    Json("file", { { "op", "create" }, { "mpq", Upper(InData("Новый Архив.mpq")) } });
    BOOST_TEST(!ClientStayedOpen());
}

BOOST_AUTO_TEST_CASE(a_client_root_given_in_another_spelling_still_counts)
{
    Session session(fs::path(mpq::PathFromUtf8(Upper(mpq::PathToUtf8(root)))), mpq::ClientOptions{});
    mcp::Server server("t", "1", "");
    RegisterTools(server, session);
    const auto call = [&](const char* tool, const json& args) { return server.Handle({ { "id", 1 }, { "method", "tools/call" }, { "params", { { "name", tool }, { "arguments", args } } } })["result"]; };
    BOOST_TEST(!call("sql", { { "sql", "CREATE TEMP TABLE mine AS SELECT 5 AS v" } })["isError"].get<bool>());
    BOOST_TEST(!call("file", { { "op", "edit" }, { "mpq", InData("patch-2.MPQ") }, { "operations", AddOperations() } })["isError"].get<bool>());
    BOOST_TEST(call("sql", { { "sql", "SELECT v FROM mine" } })["isError"].get<bool>());
}

BOOST_AUTO_TEST_CASE(a_target_outside_data_keeps_it_open)
{
    OpenClientWithTempTable();
    const auto keptOpenBy = [&](const fs::path& target) {
        const std::string path = mpq::PathToUtf8(target);
        Json("file", { { "op", "create" }, { "mpq", path }, { "operations", AddOperations() } });
        BOOST_TEST(Json("file", { { "op", "edit" }, { "mpq", path }, { "operations", AddOperations() } })["replaced"].get<int>() == 1);
        return ClientStayedOpen();
    };
    BOOST_TEST(keptOpenBy(folder / "outside.mpq"));
    BOOST_TEST(keptOpenBy(root / "beside.mpq"));
    BOOST_TEST(keptOpenBy(root / "Database" / "x.mpq"));
    BOOST_TEST(keptOpenBy(root / "Data.old" / "x.mpq"));
    BOOST_TEST(keptOpenBy(root / "Interface" / "Data" / "x.mpq"));
}

BOOST_AUTO_TEST_CASE(a_source_in_data_keeps_it_open)
{
    OpenClientWithTempTable();
    const fs::path target = folder / "outside.mpq";
    const std::string path = mpq::PathToUtf8(target);
    const json report = Json("file", { { "op", "create" }, { "mpq", path }, { "operations", List(Op("copy", { { "from", InData("patch-2.MPQ") } })) } });
    BOOST_TEST(report["added"].get<int>() == 2);
    BOOST_TEST(ClientStayedOpen());
    BOOST_TEST(Json("file", { { "op", "edit" }, { "mpq", path }, { "operations", List(Op("copy", { { "from", InData("enUS\\locale-enUS.MPQ") }, { "mask", "no-match" } })) } })["added"].get<int>() == 0);
    BOOST_TEST(ClientStayedOpen());
}

BOOST_AUTO_TEST_CASE(reading_an_archive_in_data_keeps_it_open)
{
    OpenClientWithTempTable();
    const std::string path = InData("patch-2.MPQ");
    BOOST_TEST(Json("file", { { "mpq", path } })["total_matches"].get<int>() == 2);
    BOOST_TEST(Json("file", { { "op", "info" }, { "mpq", path } })["files"].get<int>() == 2);
    BOOST_TEST(Json("file", { { "op", "verify" }, { "mpq", path } })["errors"].empty());
    BOOST_TEST(ClientStayedOpen());
    BOOST_TEST(Json("client")["archives"]["rows"].size() > 2u);
}

BOOST_AUTO_TEST_CASE(the_view_with_mpq_leaves_the_client_view_alone)
{
    OpenClientWithTempTable();
    const fs::path other = folder / "other.mpq";
    WriteArchiveFile(other, { { "Only\\Here.txt", TextBytes("here") } });
    const std::string path = mpq::PathToUtf8(other);
    BOOST_TEST(Json("file", { { "mpq", path } })["total_matches"].get<int>() == 1);
    BOOST_TEST(Json("file", { { "filter", "Here.txt" } })["total_matches"].get<int>() == 0);
    BOOST_TEST(Json("file", { { "filter", "Fixture.lua" } })["total_matches"].get<int>() > 0);
    BOOST_TEST(Failure("file", { { "mpq", path }, { "name", std::string(kLuaFile) } }) == fmt::format("not found: {}", kLuaFile));
    BOOST_TEST(ClientStayedOpen());
}

BOOST_AUTO_TEST_CASE(the_client_comes_back_with_the_same_locale)
{
    fs::copy_file(root / "Data" / "enUS" / "locale-enUS.MPQ", (fs::create_directories(root / "Data" / "deDE"), root / "Data" / "deDE" / "locale-deDE.MPQ"));
    for (const char* locale : { "deDE", "enUS", "deDE" })
        BOOST_TEST_CONTEXT(locale)
        {
            BOOST_TEST(Json("client", { { "locale", locale } })["locale"].get<std::string>() == locale);
            OpenClientWithTempTable();
            Json("file", { { "op", "edit" }, { "mpq", InData("patch-2.MPQ") }, { "operations", AddOperations() } });
            BOOST_TEST(Json("client")["locale"].get<std::string>() == locale);
            BOOST_TEST(!ClientStayedOpen());
        }
    Json("client", { { "locale", "enUS" } });
    Json("file", { { "op", "edit" }, { "mpq", InData("patch-2.MPQ") }, { "operations", AddOperations() } });
    BOOST_TEST(Json("sql", { { "sql", "SELECT name FROM Spell WHERE id = 133" } })["row"]["name"].get<std::string>() == "Fireball");
    BOOST_TEST(Json("client")["locale"].get<std::string>() == "enUS");
}

BOOST_AUTO_TEST_CASE(a_client_that_is_not_open_is_not_opened)
{
    const fs::path empty = folder / "Пустой клиент";
    fs::create_directories(empty / "Data");
    Session session(empty, mpq::ClientOptions{});
    mcp::Server server("t", "1", "");
    RegisterTools(server, session);
    const auto call = [&](const char* tool, const json& args) { return server.Handle({ { "id", 1 }, { "method", "tools/call" }, { "params", { { "name", tool }, { "arguments", args } } } })["result"]; };

    const std::string path = mpq::PathToUtf8(empty / "Data" / "custom.mpq");
    BOOST_TEST(!call("file", { { "op", "create" }, { "mpq", path } })["isError"].get<bool>());
    BOOST_TEST(!call("file", { { "op", "edit" }, { "mpq", path }, { "operations", AddOperations() } })["isError"].get<bool>());
    const std::string names = mpq::PathToUtf8(folder / "names.txt");
    BOOST_REQUIRE(mpq::WriteDiskFile(mpq::PathFromUtf8(names), TextBytes("Interface\\Added.lua\n")));
    BOOST_TEST(!call("file", { { "op", "merge-names" }, { "mpq", path }, { "names_file", names } })["isError"].get<bool>());
    BOOST_TEST(call("client", json::object())["content"][0]["text"].get<std::string>().find("no archives could be opened") == 0u);
}

BOOST_AUTO_TEST_CASE(a_new_root_after_closing_still_starts_from_its_own_locale)
{
    fs::copy_file(root / "Data" / "enUS" / "locale-enUS.MPQ", (fs::create_directories(root / "Data" / "deDE"), root / "Data" / "deDE" / "locale-deDE.MPQ"));
    Json("client", { { "locale", "deDE" } });
    Json("file", { { "op", "edit" }, { "mpq", InData("patch-2.MPQ") }, { "operations", AddOperations() } });
    BOOST_TEST(Json("client", { { "root", mpq::PathToUtf8(TestClient::Get().Root()) } })["locale"].get<std::string>() == "enUS");
}

BOOST_AUTO_TEST_SUITE_END()

namespace
{
    std::vector<json> RunServer(const TempFolder& folder, std::string_view input)
    {
        const Ran ran = RunCommand(folder.Path(), fmt::format("\"{}\"", WALKMPQ_MCP_EXE), input);
        BOOST_REQUIRE_MESSAGE(ran.exitCode == 0, ran.err);
        std::vector<std::string> lines;
        boost::algorithm::split(lines, ran.out, boost::algorithm::is_any_of("\n"), boost::algorithm::token_compress_on);
        std::vector<json> replies;
        for (const std::string& line : lines)
            if (!line.empty())
                replies.push_back(json::parse(line));
        return replies;
    }

    json ResultJson(const json& reply)
    {
        BOOST_REQUIRE_MESSAGE(!reply["result"]["isError"].get<bool>(), reply.dump());
        return json::parse(reply["result"]["content"][0]["text"].get<std::string>());
    }
}

BOOST_AUTO_TEST_SUITE(mcp_archive_process)

BOOST_AUTO_TEST_CASE(extract_does_not_hold_the_file_in_memory)
{
    constexpr size_t kFileBytes = 256u << 20;
    constexpr uint64_t kMemoryLimit = 64u << 20;
    TempFolder folder;
    const fs::path archive = folder / "big.mpq";
    ByteVector big(kFileBytes, 0x5A);
    big.back() = 0x22;
    mpq::ArchiveLayout layout;
    layout.maxFiles = mpq::MaxFilesFor(8);
    {
        mpq::MpqArchive writer = mpq::MpqArchive::Create(archive, layout);
        AddBytes(writer, { "big.bin" }, big, "stored");
        writer.Finish();
    }

    const fs::path out = folder / "out.bin";
    const fs::path work = folder / "run";
    fs::create_directories(work);
    const std::string input = RequestLine(1, "initialize", { { "protocolVersion", "2025-06-18" } }) +
                              ToolLine(2, "file", { { "op", "extract" }, { "mpq", mpq::PathToUtf8(archive) }, { "name", "big.bin" }, { "out_path", mpq::PathToUtf8(out) } });
    const ChildProcess server(work, fmt::format("\"{}\"", WALKMPQ_MCP_EXE), input);
    BOOST_TEST(server.Wait() == 0);
    BOOST_TEST(server.PeakCommitBytes() < kMemoryLimit);
    BOOST_TEST(Has(server.Out(), fmt::to_string(kFileBytes)));
    BOOST_REQUIRE(fs::file_size(out) == big.size());
}

BOOST_AUTO_TEST_CASE(the_real_server_works_on_an_archive_without_a_client)
{
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "work" / "Файл.txt", TextBytes("текст")));
    const std::string path = mpq::PathToUtf8(folder / "Новый архив.mpq");

    std::string input;
    input += RequestLine(1, "initialize", { { "protocolVersion", "2025-06-18" } });
    input += RequestLine(2, "tools/list", json::object());
    input += ToolLine(3, "file", { { "op", "create" }, { "mpq", path }, { "operations", List(Op("add", { { "file", mpq::PathToUtf8(folder / "work") } })) } });
    input += ToolLine(4, "file", { { "op", "entries" }, { "mpq", path } });
    input += ToolLine(5, "file", { { "mpq", path }, { "name", "Файл.txt" } });
    input += ToolLine(6, "file", { { "op", "verify" }, { "mpq", path } });
    input += ToolLine(7, "file", { { "op", "edit" }, { "mpq", path }, { "operations", List(Op("remove", { { "mask", "no\\such" } })) } });
    input += ToolLine(8, "file", { { "name", "x" } });
    input += ToolLine(9, "file", { { "op", "info" }, { "mpq", path } });

    const std::vector<json> replies = RunServer(folder, input);
    BOOST_REQUIRE(replies.size() == 9u);

    const json& tools = replies[1]["result"]["tools"];
    std::vector<std::string> names;
    for (const json& tool : tools)
        names.push_back(tool["name"].get<std::string>());
    const std::vector<std::string> expected{ "client", "file", "sql", "dbc", "lookup" };
    BOOST_TEST(names == expected, boost::test_tools::per_element());
    const json& file = tools[1];
    const json& properties = file["inputSchema"]["properties"];
    for (const char* parameter : { "mpq", "names_files", "patches", "open_flags", "locale", "unnamed", "format", "sector", "max_files", "raw_chunk", "attributes", "no_listfile", "replace", "operations", "allow_unnamed", "names_file" })
        BOOST_TEST_CONTEXT(parameter)
        {
            BOOST_TEST(properties.contains(parameter));
        }
    BOOST_TEST(properties["operations"]["type"].get<std::string>() == "array");
    const std::vector<std::string> ops = properties["op"]["enum"].get<std::vector<std::string>>();
    for (const char* op : { "list", "dirs", "grep", "which", "read", "extract", "unpack", "probe", "info", "entries", "verify", "create", "edit", "merge-names", "convert" })
        BOOST_TEST(Has(ops, op));
    const std::string description = file["description"].get<std::string>();
    BOOST_TEST(Has(description, "one archive"));
    BOOST_TEST(Has(description, "atomically"));

    const json created = ResultJson(replies[2]);
    BOOST_TEST(created["added"].get<int>() == 1);
    BOOST_TEST(created["bytes"].get<uint64_t>() == fs::file_size(mpq::PathFromUtf8(path)));
    const json entries = ResultJson(replies[3]);
    BOOST_TEST(!entries.contains("info"));
    BOOST_TEST(entries["rows"][2][kEntryName].get<std::string>() == "Файл.txt");
    BOOST_TEST(replies[4]["result"]["content"][1]["text"].get<std::string>() == "текст");
    BOOST_TEST(ResultJson(replies[5])["errors"].empty());
    BOOST_TEST(replies[6]["result"]["isError"].get<bool>());
    BOOST_TEST(Has(replies[6]["result"]["content"][0]["text"].get<std::string>(), "nothing matches"));
    BOOST_TEST(replies[7]["result"]["isError"].get<bool>());
    BOOST_TEST(Has(replies[7]["result"]["content"][0]["text"].get<std::string>(), "no game root"));
    BOOST_TEST(ResultJson(replies[8])["files"].get<int>() == 1);
}

BOOST_AUTO_TEST_SUITE_END()
