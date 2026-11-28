#include "ArchiveFixture.h"
#include "Mcp.h"
#include "Session.h"

#include <MpqCore/ArchiveEdit.h>
#include <MpqCore/ArchiveRead.h>
#include <MpqCore/CommandLine.h>
#include <MpqCore/DbcDatabase.h>
#include <MpqCore/DbcSchema.h>
#include <MpqCore/DbcSet.h>
#include <MpqCore/Strings.h>
#include <MpqCore/WdbCache.h>

#include <boost/test/unit_test.hpp>

#include <cstdlib>

namespace fs = std::filesystem;
using mcp::json;

// WALKMPQ_TEST_CLIENT = the folder of a clean 3.3.5a (12340) enUS client, WALKMPQ_TEST_CLIENT_548 = of a 5.4.8 (18414) client
// that has played. Without them these tests are skipped.
namespace
{
    constexpr const wchar_t* kMopClientVariable = L"WALKMPQ_TEST_CLIENT_548";

    fs::path RealClient(const wchar_t* variable = L"WALKMPQ_TEST_CLIENT")
    {
        wchar_t* value = nullptr;
        size_t length = 0;
        if (_wdupenv_s(&value, &length, variable) != 0 || !value)
            return {};
        const fs::path path = value;
        std::free(value);
        return path;
    }

    boost::test_tools::assertion_result HasRealClient(boost::unit_test::test_unit_id)
    {
        boost::test_tools::assertion_result result(!RealClient().empty());
        result.message() << "WALKMPQ_TEST_CLIENT is not set";
        return result;
    }

    boost::test_tools::assertion_result HasMopClient(boost::unit_test::test_unit_id)
    {
        boost::test_tools::assertion_result result(!RealClient(kMopClientVariable).empty());
        result.message() << "WALKMPQ_TEST_CLIENT_548 is not set";
        return result;
    }

    struct RealClientFixture
    {
        Session session;
        mcp::Server server;

        explicit RealClientFixture(const fs::path& root = RealClient()) : session(root, mpq::ClientOptions{}), server("test", "1", "")
        {
            RegisterTools(server, session);
        }

        json Tool(const std::string& name, json args)
        {
            json reply = server.Handle({ { "id", 1 }, { "method", "tools/call" }, { "params", { { "name", name }, { "arguments", std::move(args) } } } });
            BOOST_REQUIRE_MESSAGE(!reply["result"]["isError"].get<bool>(), reply.dump());
            return reply["result"];
        }

        std::string Text(const std::string& name, json args)
        {
            return Tool(name, std::move(args))["content"][0]["text"].get<std::string>();
        }

        json Json(const std::string& name, json args)
        {
            return json::parse(Text(name, std::move(args)));
        }

        json Sql(const std::string& sql)
        {
            return Json("sql", { { "sql", sql } });
        }

        int64_t Number(const std::string& sql)
        {
            const json out = Sql(sql);
            return out["row"].begin().value().get<int64_t>();
        }
    };

    struct MopClientFixture : RealClientFixture
    {
        MopClientFixture() : RealClientFixture(RealClient(kMopClientVariable)) {}
    };

    struct ClientView
    {
        mpq::GameFileSystem view;

        ClientView()
        {
            BOOST_REQUIRE(view.Open(RealClient()));
            view.BuildIndex();
        }

        template <class Check>
        void ForEachOpenedArchive(Check&& check) const
        {
            int opened = 0;
            for (int index = 0; index < (int)view.Archives().size(); ++index)
                if (const mpq::OpenedArchive& archive = view.Archives()[index]; archive.handle)
                {
                    ++opened;
                    BOOST_TEST_CONTEXT(archive.entry.relative)
                    {
                        check(index, archive);
                    }
                }
            BOOST_TEST(opened == 16);
        }

        std::vector<const mpq::FileEntry*> TopFilesOf(int archive) const
        {
            std::vector<const mpq::FileEntry*> top;
            for (const mpq::FileEntry& file : view.Files())
                if (file.archive == archive)
                    top.push_back(&file);
            return top;
        }
    };

    std::vector<mpq::ArchiveRecord> UserEntries(const mpq::MpqArchive& archive)
    {
        std::vector<mpq::ArchiveRecord> records = mpq::ListEntries(archive, "");
        std::erase_if(records, [](const mpq::ArchiveRecord& record) { return mpq::IsServiceName(record.name); });
        return records;
    }

    void RequireSameAfterCopy(const fs::path& source)
    {
        const test::TempFolder temp;
        const fs::path rebuilt = temp / "rebuilt.mpq";
        const mpq::ArchiveLayout layout;
        const std::vector<mpq::Operation> operations{ mpq::CopyOperation{ { source } } };
        const mpq::EditReport report = mpq::CreateArchive(rebuilt, layout, mpq::CheckOperations(mpq::TargetForCreate(rebuilt, layout), operations), test::NoProgress);
        BOOST_TEST(report.skippedUnnamed == 0u);
        BOOST_TEST(report.skippedPatch == 0u);
        BOOST_TEST(report.warnings.empty());

        const mpq::MpqArchive before = mpq::MpqArchive::OpenForList({ source });
        const mpq::MpqArchive after = mpq::MpqArchive::OpenForList({ rebuilt });
        const std::vector<mpq::ArchiveRecord> wanted = UserEntries(before);
        const std::vector<mpq::ArchiveRecord> got = UserEntries(after);
        BOOST_REQUIRE_EQUAL(got.size(), wanted.size());
        for (size_t i = 0; i < wanted.size(); ++i)
            BOOST_TEST_CONTEXT(wanted[i].name)
            {
                BOOST_REQUIRE(got[i].name == wanted[i].name);
                BOOST_TEST(got[i].marker == wanted[i].marker);
                BOOST_TEST(got[i].size == wanted[i].size);
                if (!wanted[i].marker)
                    BOOST_TEST((test::ReadEntry(after, got[i].Key()) == test::ReadEntry(before, wanted[i].Key())));
            }

        const mpq::MpqArchive verifier = mpq::MpqArchive::OpenForVerify({ rebuilt });
        for (const mpq::ArchiveRecord& record : mpq::ListEntries(after, ""))
            if (!record.marker)
                BOOST_TEST_CONTEXT(record.name)
                {
                    const mpq::FileVerification verdict = verifier.VerifyFile(record.Key());
                    BOOST_TEST(!verdict.Failed());
                    BOOST_TEST((verdict.Checked() || record.size == 0 || record.name == "(attributes)"));
                }
    }
}

BOOST_AUTO_TEST_SUITE(real_client, *boost::unit_test::precondition(HasRealClient))

BOOST_FIXTURE_TEST_CASE(load_order_matches_the_client, RealClientFixture)
{
    const json archives = Json("client", json::object())["archives"];
    const auto columns = archives["columns"].get<std::vector<std::string>>();
    const size_t priority = std::find(columns.begin(), columns.end(), "priority") - columns.begin();
    const size_t name = std::find(columns.begin(), columns.end(), "archive") - columns.begin();
    const size_t status = std::find(columns.begin(), columns.end(), "status") - columns.begin();
    std::vector<std::pair<std::string, int>> opened;
    for (const auto& row : archives["rows"])
        if (row[status].get<std::string>() == "ok")
            opened.emplace_back(row[name].get<std::string>(), row[priority].get<int>());
    BOOST_REQUIRE(opened.size() >= 2u);
    BOOST_TEST(mpq::ContainsI(opened.front().first, "patch-3"));
    BOOST_TEST(opened.front().second == 69);
    BOOST_TEST(mpq::ContainsI(opened.back().first, "lichking-speech"));
    BOOST_TEST(opened.back().second == 40);
}

BOOST_FIXTURE_TEST_CASE(every_table_matches_its_schema, RealClientFixture)
{
    const auto rows = Sql("SELECT name, record_size, fields FROM dbc_tables WHERE source NOT LIKE '%.wdb' ORDER BY name")["rows"];
    BOOST_TEST(rows.size() == 245u);
    for (const auto& row : rows)
    {
        const std::string table = row[0].get<std::string>();
        BOOST_TEST_CONTEXT(table)
        {
            const mpq::DbcSet::Table* t = session.Db().Set().Get(table);
            BOOST_REQUIRE(t != nullptr);
            BOOST_TEST(t->layout.matched);
            BOOST_TEST(t->layout.note == "");
            BOOST_TEST(t->name == table);
            BOOST_TEST(t->file.RecordSize() == row[1].get<uint32_t>());
        }
    }
}

BOOST_FIXTURE_TEST_CASE(delete_markers_hide_files_like_in_the_client, RealClientFixture)
{
    const json which = Json("file", { { "op", "which" }, { "name", "Interface/FrameXML/CombatLog.lua" } });
    BOOST_TEST(which["deleted_by"]["archive"].get<std::string>() == "Data\\enUS\\patch-enUS.MPQ");
    BOOST_TEST(which["shadowed_copies"].size() >= 1u);
    BOOST_TEST(Number("SELECT COUNT(*) FROM dbc_tables WHERE name = 'CharVariations'") == 0);
    BOOST_TEST(Json("file", { { "filter", "Interface\\FrameXML\\CombatLog.lua" } })["total_matches"].get<int>() == 0);
}

BOOST_FIXTURE_TEST_CASE(spell_texts_expand_like_the_clients_tooltips, RealClientFixture)
{
    const auto text = [&](int id) { return Sql(fmt::format("SELECT spell_desc({}) AS d", id))["row"]["d"].get<std::string>(); };
    BOOST_TEST(text(11069).find("by 0.1 sec") != std::string::npos);
    BOOST_TEST(text(772).find("${1*(($MWB+$mwb)/2+$AP/14*$MWS)}") != std::string::npos);
    BOOST_TEST(text(116).find("18 to 20 Frost damage") != std::string::npos);
    BOOST_TEST(Sql("SELECT school_mask(schoolMask) AS s FROM Spell WHERE id = 116")["row"]["s"].get<std::string>() == "FROST");

    mpq::SqlResult playerSpells;
    std::string error;
    BOOST_REQUIRE(session.Db().Query("SELECT spell_desc(id) AS d FROM Spell WHERE id IN (SELECT spell FROM SkillLineAbility)", playerSpells, error));
    size_t unexpanded = 0;
    for (const auto& row : playerSpells.rows)
    {
        std::string left = row[0];
        for (size_t open = left.find("${"); open != std::string::npos; open = left.find("${"))
            left.erase(open, left.find('}', open) - open + 1);
        unexpanded += left.find('$') != std::string::npos;
    }
    BOOST_TEST(playerSpells.rows.size() > 9000u);
    BOOST_TEST(unexpanded <= 1u);
}

BOOST_FIXTURE_TEST_CASE(a_whole_table_does_not_flood_the_answer, RealClientFixture)
{
    for (const char* sql : { "SELECT * FROM Spell", "SELECT id FROM Spell", "SELECT description FROM Spell WHERE description <> ''" })
        BOOST_TEST_CONTEXT(sql)
        {
            const std::string text = Text("sql", { { "sql", sql }, { "max_rows", 100000 } });
            BOOST_TEST(text.size() <= 40u * 1024);
            BOOST_TEST(text.size() > 35u * 1024);
            const json out = json::parse(text);
            BOOST_TEST(out["truncated"].get<bool>());
            BOOST_TEST(out["total_rows"].get<int>() > 1000);
        }
}

BOOST_FIXTURE_TEST_CASE(a_large_limit_does_not_flood_the_answer, RealClientFixture)
{
    const auto capped = [&](const json& args) {
        const std::string text = Text("file", args);
        BOOST_TEST(text.size() <= 40u * 1024);
        return json::parse(text);
    };
    const json list = capped({ { "limit", 1000000 } });
    BOOST_TEST(list["truncated"].get<bool>());
    BOOST_TEST(list["total_matches"].get<int>() > 100000);
    const size_t listed = list["rows"].size();
    const json nextFiles = capped({ { "limit", 1000000 }, { "offset", listed } });
    BOOST_TEST(nextFiles["rows"][0][0] != list["rows"][listed - 1][0]);

    const json grep = capped({ { "op", "grep" }, { "text", "function" }, { "limit", 1000000 } });
    BOOST_TEST(grep["truncated"].get<bool>());
    BOOST_TEST(grep["matches"].get<int>() > 200);

    const json dirs = capped({ { "op", "dirs" }, { "prefix", "World\\wmo" }, { "limit", 1000000 } });
    BOOST_TEST(dirs["total_dirs"].get<int>() > 0);

    const std::string found = Text("dbc", { { "op", "search" }, { "value", 1 }, { "limit", 1000000 } });
    BOOST_TEST(found.size() <= 40u * 1024);
    const json foundColumns = json::parse(found);
    BOOST_TEST(foundColumns["truncated"].get<bool>() == (foundColumns["rows"].size() < foundColumns["columns_matched"].get<size_t>()));

    const std::string spells = Text("lookup", { { "kind", "spell" }, { "name", "a" }, { "limit", 1000000 } });
    BOOST_TEST(spells.size() <= 40u * 1024);
    BOOST_TEST(json::parse(spells)["truncated"].get<bool>());
}

BOOST_FIXTURE_TEST_CASE(a_read_does_not_flood_the_answer, RealClientFixture)
{
    for (const char* encoding : { "text", "hex", "base64" })
        BOOST_TEST_CONTEXT(encoding)
        {
            const json result = Tool("file", { { "name", "Interface\\FrameXML\\GlobalStrings.lua" }, { "encoding", encoding }, { "length", 99999999 } });
            const std::string meta = result["content"][0]["text"].get<std::string>();
            BOOST_TEST(meta.size() + result["content"][1]["text"].get<std::string>().size() <= 40u * 1024);
            BOOST_TEST(json::parse(meta)["truncated"].get<bool>());
        }
}

BOOST_FIXTURE_TEST_CASE(the_whole_affected_view_answers_in_time, RealClientFixture)
{
    BOOST_TEST(Sql("SELECT count(*) AS n FROM SpellAffected")["row"]["n"].get<int>() == 154936);
    BOOST_TEST(Sql("SELECT count(*) AS n FROM SpellAffected WHERE affected = 133")["row"]["n"].get<int>() == 104);
    BOOST_TEST(Sql("SELECT * FROM SpellAffected")["total_rows"].get<int>() == 154936);
    BOOST_TEST(Sql("SELECT id, spell_desc(id) AS d FROM Spell")["total_rows"].get<int>() == 49839);
}

BOOST_FIXTURE_TEST_CASE(the_schema_of_the_whole_client_is_there_from_the_start, RealClientFixture)
{
    BOOST_TEST(Sql("SELECT count(*) AS n FROM pragma_table_info('Spell')")["row"]["n"].get<int>() == 170);
    const int tables = Sql("SELECT count(*) AS n FROM dbc_tables")["row"]["n"].get<int>();
    BOOST_TEST(tables > 200);
    BOOST_TEST(Sql("SELECT count(*) AS n FROM sqlite_master WHERE type = 'table'")["row"]["n"].get<int>() == tables + 3);
    BOOST_TEST(Text("client", json::object()).size() < 40u * 1024);
}

BOOST_FIXTURE_TEST_CASE(pages_of_lines_add_up_to_the_file, RealClientFixture)
{
    const std::string name = "Interface\\FrameXML\\GlobalStrings.lua";
    const uint64_t size = Json("file", { { "op", "which" }, { "name", name } })["size"].get<uint64_t>();
    uint64_t read = 0;
    int line = 1, pages = 0;
    for (bool more = true; more; ++pages)
    {
        const json result = Tool("file", { { "name", name }, { "line", line }, { "lines", 1000 } });
        const json meta = json::parse(result["content"][0]["text"].get<std::string>());
        BOOST_REQUIRE(meta["offset"].get<uint64_t>() == read);
        read += meta["length"].get<uint64_t>();
        more = meta.contains("next_line");
        BOOST_TEST(more == meta["truncated"].get<bool>());
        if (more)
        {
            BOOST_TEST(result["content"][1]["text"].get<std::string>().back() == '\n');
            line = meta["next_line"].get<int>();
        }
    }
    BOOST_TEST(read == size);
    BOOST_TEST(pages > 1);
}

BOOST_FIXTURE_TEST_CASE(pages_of_a_search_add_up_to_the_columns, RealClientFixture)
{
    size_t listed = 0, total = 0;
    for (bool more = true; more;)
    {
        const json page = Json("dbc", { { "op", "search" }, { "value", 0 }, { "offset", listed }, { "limit", 1000000 } });
        BOOST_REQUIRE(!page["rows"].empty());
        listed += page["rows"].size();
        total = page["columns_matched"].get<size_t>();
        more = page["truncated"].get<bool>();
    }
    BOOST_TEST(listed == total);
    BOOST_TEST(total > 1000u);
}

BOOST_FIXTURE_TEST_CASE(name_search_finds_the_player_ranks, RealClientFixture)
{
    for (const char* name : { "Frostbolt", "Rend", "Heal" })
        BOOST_TEST_CONTEXT(name)
        {
            const json out = Json("lookup", { { "kind", "spell" }, { "name", name }, { "limit", 5 } });
            for (const auto& row : out["matches"]["rows"])
                BOOST_TEST(row[1].get<std::string>() == name);
            BOOST_TEST(out["matches"]["rows"][0][3].get<bool>());
        }
}

BOOST_FIXTURE_TEST_CASE(spell_table_is_the_clients, RealClientFixture)
{
    BOOST_TEST(Number("SELECT rows FROM dbc_tables WHERE name = 'Spell'") == 49839);
    BOOST_TEST(Number("SELECT record_size FROM dbc_tables WHERE name = 'Spell'") == 936);
    BOOST_TEST(Number("SELECT COUNT(*) FROM Spell") == 49839);
    BOOST_TEST(Json("dbc", { { "table", "Spell" } })["client_record_size"].get<int>() == 680);
    BOOST_TEST(Sql("SELECT name FROM Spell WHERE id = 133")["row"]["name"].get<std::string>() == "Fireball");
    BOOST_TEST(Sql("SELECT name FROM dbc_columns WHERE tbl = 'Spell' AND mem_offset = 0x244")["row"]["name"].get<std::string>() == "spellClassMask_0");
}

BOOST_FIXTURE_TEST_CASE(columns_read_with_their_declared_types, RealClientFixture)
{
    BOOST_TEST(Number("SELECT COUNT(*) FROM Map WHERE typeof(pvp) <> 'integer'") == 0);
    BOOST_TEST(Number("SELECT COUNT(*) FROM Map WHERE pvp = 1") > 0);
    BOOST_TEST(Number("SELECT COUNT(*) FROM SkillLine WHERE typeof(canLink) <> 'integer'") == 0);
    BOOST_TEST(Number("SELECT COUNT(*) FROM Spell WHERE typeof(effectAmplitude_0) <> 'real'") == 0);
    BOOST_TEST(Number("SELECT COUNT(*) FROM GameObjectDisplayInfo WHERE typeof(geoBoxMin_0) <> 'real'") == 0);
    BOOST_TEST(Number("SELECT COUNT(*) FROM CharacterFacialHairStyles WHERE typeof(geoset_3) <> 'integer'") == 0);
}

BOOST_FIXTURE_TEST_CASE(glyph_slots_follow_the_client_tooltip, RealClientFixture)
{
    BOOST_TEST(Number("SELECT COUNT(*) FROM GlyphProperties WHERE glyphSlotFlags = 0") == 284);
    BOOST_TEST(Number("SELECT COUNT(*) FROM GlyphProperties WHERE glyphSlotFlags = 1") == 73);
}

BOOST_FIXTURE_TEST_CASE(spell_decode_and_modifiers, RealClientFixture)
{
    const std::string fireball = Text("lookup", { { "kind", "spell" }, { "id", 133 } });
    BOOST_TEST(fireball.find("Spell 133  Fireball  [Rank 1]") == 0u);
    BOOST_TEST(fireball.find("SCHOOL_DAMAGE") != std::string::npos);
    const json modifiers = Json("lookup", { { "kind", "modifiers" }, { "id", 133 } });
    BOOST_TEST(modifiers["modified_by"]["rows"].size() > 10u);
    BOOST_TEST(modifiers.dump().find("glyph ") != std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(file_ops_on_real_archives, RealClientFixture)
{
    const json which = Json("file", { { "op", "which" }, { "name", "DBFilesClient\\Spell.dbc" } });
    BOOST_TEST(which["size"].get<uint64_t>() > 40000000u);

    const auto dirs = Json("file", { { "op", "dirs" }, { "prefix", "Interface" } });
    BOOST_TEST(dirs["total_dirs"].get<int>() > 5);

    const json grep = Json("file", { { "op", "grep" }, { "text", "function UIParent_OnLoad" }, { "prefix", "Interface\\FrameXML" } });
    BOOST_TEST(grep["matches"].get<int>() >= 1);

    const json read = Tool("file", { { "name", "Interface\\FrameXML\\UIParent.lua" }, { "line", 1 }, { "lines", 10 } });
    BOOST_TEST(std::count(read["content"][1]["text"].get_ref<const std::string&>().begin(), read["content"][1]["text"].get_ref<const std::string&>().end(), '\n') == 10);

    const json image = Tool("file", { { "op", "probe" }, { "name", "Interface\\Icons\\INV_Sword_04.blp" }, { "max_size", 256 } });
    BOOST_TEST(image["content"][1]["data"].get<std::string>().size() < 64u * 1024);
}

BOOST_FIXTURE_TEST_CASE(world_files_load_only_what_the_client_has, RealClientFixture)
{
    const auto probe = [&](const char* name) { return Json("file", { { "op", "probe" }, { "name", name } }); };

    const json model = probe("Creature\\Ragnaros\\Ragnaros.m2");
    BOOST_TEST(model["name"].get<std::string>() == "Creature\\Ragnaros\\Ragnaros.m2");
    BOOST_TEST(model["model_name"].get<std::string>() == "Ragnaros");
    BOOST_TEST(model["skins"].get<int>() == 2);
    BOOST_TEST(model["textures"].size() == 7u);
    BOOST_TEST(model["particle_emitters"].get<int>() == 24);
    BOOST_TEST(model["missing"] == json::array());

    const json skin = probe("Creature\\Ragnaros\\Ragnaros00.skin");
    BOOST_TEST(skin["vertices"].get<int>() == 2172);
    BOOST_TEST(skin["triangles"].get<int>() == 2886);
    BOOST_TEST(skin["max_bones"].get<int>() == 53);

    const json wmo = probe("World\\wmo\\Azeroth\\Buildings\\Stormwind\\Stormwind.wmo");
    BOOST_TEST(wmo["wmo_id"].get<int>() == 61);
    BOOST_TEST(wmo["groups"].get<int>() == 286);
    BOOST_TEST(wmo["doodad_models"].size() == 100u);
    BOOST_TEST(wmo["truncated"].get<bool>());
    BOOST_TEST(wmo["missing"] == json::array());
    const json lastModels = Json("file", { { "op", "probe" }, { "name", "World\\wmo\\Azeroth\\Buildings\\Stormwind\\Stormwind.wmo" }, { "offset", 300 } });
    BOOST_TEST(lastModels["doodad_models"].size() == 70u);
    BOOST_TEST(probe("World\\wmo\\Northrend\\Dalaran\\ND_Dalaran.wmo")["truncated"].get<bool>());
    BOOST_TEST(probe("World\\wmo\\Azeroth\\Buildings\\Stormwind\\Stormwind_000.wmo")["format"].get<std::string>() == "WMO v17 group");

    const json adt = probe("World\\Maps\\Azeroth\\Azeroth_32_48.adt");
    BOOST_TEST(adt["chunks"].get<int>() == 256);
    BOOST_TEST(adt["model_placements"].get<int>() == 785);
    BOOST_TEST(adt["wmo_placements"].get<int>() == 8);
    BOOST_TEST(adt["missing"] == json::array());

    const json wdt = probe("World\\Maps\\Azeroth\\Azeroth.wdt");
    BOOST_TEST(wdt["tiles"].get<int>() == 687);
    BOOST_TEST(wdt["missing"] == json::array());
    BOOST_TEST(probe("World\\Maps\\Azeroth\\Azeroth.wdl")["tiles"].get<int>() == 687);
}

BOOST_FIXTURE_TEST_CASE(search_across_all_tables, RealClientFixture)
{
    const json out = Json("dbc", { { "op", "search" }, { "value", 133 }, { "column", "*spell*" } });
    BOOST_TEST(out.dump().find("SkillLineAbility") != std::string::npos);
    const json text = Json("dbc", { { "op", "search" }, { "text", "Hurls a fiery ball" } });
    BOOST_TEST(text.dump().find("description") != std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(items_from_the_cache, RealClientFixture)
{
    if (!fs::is_regular_file(session.Db().WdbFolder() / "itemcache.wdb"))
        return;
    BOOST_TEST(Number("SELECT COUNT(*) FROM ItemCache") > 0);
    BOOST_TEST(Number("SELECT COUNT(*) FROM ItemCache WHERE damageMax_0 > 0") > 0);
}

BOOST_FIXTURE_TEST_CASE(every_cache_the_client_wrote_is_a_table, RealClientFixture)
{
    for (const mpq::WdbCache& cache : mpq::WdbCaches(session.Fs().Release()))
        BOOST_TEST_CONTEXT(cache.table)
        {
            if (!fs::is_regular_file(session.Db().WdbFolder() / cache.file))
                continue;
            BOOST_TEST(Number(fmt::format("SELECT COUNT(*) FROM {}", cache.table)) >= 0);
        }
    if (fs::is_regular_file(session.Db().WdbFolder() / "creaturecache.wdb"))
        BOOST_TEST(Number("SELECT COUNT(*) FROM CreatureCache WHERE name_0 <> '' AND creatureDisplayId_0 > 0") > 0);
    if (fs::is_regular_file(session.Db().WdbFolder() / "gameobjectcache.wdb"))
        BOOST_TEST(Number("SELECT COUNT(*) FROM GameObjectCache WHERE name_0 <> '' AND displayId > 0") > 0);
}

BOOST_FIXTURE_TEST_CASE(summaries_and_entries_agree_with_the_client_view, ClientView)
{
    ForEachOpenedArchive([&](int index, const mpq::OpenedArchive& archive) {
        const mpq::ArchiveSource source{ archive.entry.path };
        const mpq::ArchiveSummary summary = mpq::ReadArchiveSummary(source);
        BOOST_TEST(summary.unnamed == 0u);
        BOOST_TEST(summary.facts.format == 2);
        BOOST_TEST(summary.facts.sectorSize == 4096u);
        BOOST_TEST(summary.fileSize == fs::file_size(archive.entry.path));

        const std::vector<mpq::ArchiveRecord> records = mpq::ListEntries(mpq::MpqArchive::OpenForList(source), "");
        BOOST_TEST(archive.fileCount == records.size());
        uint32_t files = 0, markers = 0;
        boost::unordered_flat_map<std::string, const mpq::ArchiveRecord*> byName;
        std::vector<std::string> outOfPlace;
        for (const mpq::ArchiveRecord& record : records)
        {
            if (mpq::IsServiceName(record.name))
                continue;
            ++(record.marker ? markers : files);
            byName.emplace(mpq::GameFileSystem::NormalizeName(record.name), &record);
            const int entry = view.FindEntry(record.name);
            const int top = entry >= 0 ? view.Files()[entry].archive : view.FindDeletion(record.name);
            if (top < 0 || top > index || (record.marker && entry >= 0 && top == index))
                outOfPlace.push_back(record.name);
        }
        BOOST_TEST(summary.files == files);
        BOOST_TEST(summary.markers == markers);
        BOOST_TEST(outOfPlace.empty(), fmt::format("{} entries out of place, the first is {}", outOfPlace.size(), outOfPlace.empty() ? "" : outOfPlace.front()));

        const auto recordOf = [&](const std::string& name) {
            const auto found = byName.find(mpq::GameFileSystem::NormalizeName(name));
            return found == byName.end() ? nullptr : found->second;
        };
        for (const mpq::FileEntry* file : TopFilesOf(index))
        {
            const mpq::ArchiveRecord* record = recordOf(file->name);
            if (!record || record->marker || record->size != file->size)
                BOOST_ERROR(file->name + " is on top in the client but not such in the entries of its archive");
        }
        for (const std::string& name : view.DeletedNames())
            if (view.FindDeletion(name) == index)
                if (const mpq::ArchiveRecord* record = recordOf(name); !record || !record->marker)
                    BOOST_ERROR(name + " is deleted in the client but has no marker in the archive that deletes it");
    });
}

BOOST_FIXTURE_TEST_CASE(one_archive_reads_what_the_client_reads_from_it, ClientView)
{
    constexpr size_t kComparedFilesPerArchive = 64;
    ForEachOpenedArchive([&](int index, const mpq::OpenedArchive& archive) {
        mpq::GameFileSystem single;
        single.OpenArchive({ archive.entry.path });
        BOOST_TEST(single.Archives().size() == 1u);
        BOOST_TEST(single.Locale().empty());
        BOOST_TEST(single.Root() == archive.entry.path.parent_path());
        BOOST_TEST(single.UnnamedRecords().empty());

        const std::vector<const mpq::FileEntry*> top = TopFilesOf(index);
        for (const mpq::FileEntry* file : top)
            if (single.FileSize(0, file->name) != file->size)
                BOOST_ERROR(file->name + " has another size in the view of one archive");

        const size_t stride = std::max<size_t>(1, top.size() / kComparedFilesPerArchive);
        for (size_t at = 0; at < top.size(); at += stride)
            BOOST_TEST_CONTEXT(top[at]->name)
            {
                const std::optional<std::vector<uint8_t>> alone = single.Read(top[at]->name);
                const std::optional<std::vector<uint8_t>> merged = view.Read(top[at]->name);
                BOOST_REQUIRE(alone.has_value());
                BOOST_REQUIRE(merged.has_value());
                BOOST_TEST((*alone == *merged));
            }
    });
}

BOOST_FIXTURE_TEST_CASE(no_archive_of_the_client_looks_damaged, ClientView)
{
    ForEachOpenedArchive([&](int, const mpq::OpenedArchive& archive) {
        const mpq::ArchiveFacts facts = mpq::ReadArchiveSummary({ archive.entry.path }).facts;
        BOOST_TEST(mpq::DamageText(facts) == "");
        BOOST_TEST(facts.filesInOtherSectors == 0u);
        BOOST_TEST(!facts.readOnly);
    });
}

BOOST_FIXTURE_TEST_CASE(every_name_in_the_client_is_a_name_an_edit_takes, ClientView)
{
    ForEachOpenedArchive([&](int, const mpq::OpenedArchive& archive) {
        const mpq::MpqArchive reader = mpq::MpqArchive::OpenForList({ archive.entry.path });
        for (const mpq::ArchiveRecord& record : UserEntries(reader))
            if (const std::optional<std::string> problem = mpq::NameProblem(record.name); problem || !una::is_valid_utf8(record.name))
                BOOST_ERROR(fmt::format("{}: {}", mpq::DisplayText(record.name), problem.value_or("not UTF-8")));
    });
}

BOOST_AUTO_TEST_CASE(the_backup_archive_reads_though_its_header_gives_another_sector_size)
{
    const fs::path path = RealClient() / "Data" / "enUS" / "backup-enUS.MPQ";
    const mpq::ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
    BOOST_TEST(summary.facts.sectorSize == 16384u);
    BOOST_TEST(summary.facts.otherSectorSize == 4096u);
    BOOST_TEST(summary.facts.filesInOtherSectors == 83u);
    BOOST_TEST(summary.facts.readOnly);
    BOOST_TEST(!mpq::IsDamaged(summary.facts));

    const mpq::VerifyReport report = mpq::VerifyArchive({ path }, test::NoProgress);
    BOOST_TEST(report.errors.empty());
    BOOST_TEST(report.unnamed == 0u);
    BOOST_TEST(report.checked > 180u);

    const fs::path onDisk = RealClient() / "Data" / "enUS" / "connection-help.html";
    if (fs::exists(onDisk))
        BOOST_TEST((test::ReadEntry(mpq::MpqArchive::OpenForList({ path }), { "Data\\enUS\\connection-help.html" }) == test::ReadDisk(onDisk)));

    BOOST_TEST((test::FailureOf([&] { mpq::TargetForEdit(path); }) == mpq::Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(the_backup_archive_is_a_source_of_copy)
{
    const fs::path source = RealClient() / "Data" / "enUS" / "backup-enUS.MPQ";
    const test::TempFolder temp;
    const fs::path rebuilt = temp / "rebuilt.mpq";
    const mpq::ArchiveLayout layout;
    mpq::CopyOperation copy{ { source } };
    copy.mask = "Data\\enUS\\*";
    const std::vector<mpq::Operation> operations{ copy };
    mpq::CreateArchive(rebuilt, layout, mpq::CheckOperations(mpq::TargetForCreate(rebuilt, layout), operations), test::NoProgress);
    const mpq::MpqArchive before = mpq::MpqArchive::OpenForList({ source });
    const mpq::MpqArchive after = mpq::MpqArchive::OpenForList({ rebuilt });
    for (const mpq::ArchiveRecord& record : UserEntries(after))
        BOOST_TEST_CONTEXT(record.name)
        {
            BOOST_TEST((test::ReadEntry(after, record.Key()) == test::ReadEntry(before, record.Key())));
        }
    BOOST_TEST(mpq::VerifyArchive({ rebuilt }, test::NoProgress).errors.empty());
}

BOOST_AUTO_TEST_CASE(the_wild_patch_stays_the_same_through_create_and_copy)
{
    RequireSameAfterCopy(RealClient() / "Data" / "patch-3.MPQ");
}

BOOST_AUTO_TEST_CASE(the_locale_wild_patch_stays_the_same_through_create_and_copy)
{
    RequireSameAfterCopy(RealClient() / "Data" / "enUS" / "patch-enUS-3.MPQ");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(real_client_548, *boost::unit_test::precondition(HasMopClient))

BOOST_AUTO_TEST_CASE(every_cache_reads_and_a_hotfixed_table_has_the_rows_it_lists)
{
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(RealClient(kMopClientVariable)));
    BOOST_REQUIRE((gfs.Release() == mpq::ClientRelease::Mop));
    mpq::DbcDatabase db(gfs, fs::path(), mpq::SpellText::Branch::Both);
    const auto query = [&](const std::string& sql) {
        mpq::SqlResult res;
        std::string error;
        BOOST_REQUIRE_MESSAGE(db.Query(sql, res, error), sql + ": " + error);
        return res;
    };
    for (const mpq::WdbCache& cache : mpq::WdbCaches(mpq::ClientRelease::Mop))
        if (fs::is_regular_file(db.WdbFolder() / cache.file))
            for (const mpq::CacheTable& table : mpq::CacheTables(cache))
                BOOST_TEST_CONTEXT(table.name) { query(fmt::format("SELECT COUNT(*) FROM {}", table.name)); }
    for (const std::vector<std::string>& hotfixed : query("SELECT name, rows FROM dbc_tables WHERE source LIKE '% + Cache\\ADB\\%'").rows)
        BOOST_TEST_CONTEXT(hotfixed[0]) { BOOST_TEST(query(fmt::format("SELECT COUNT(*) FROM \"{}\"", hotfixed[0])).rows.at(0).at(0) == hotfixed[1]); }
}

BOOST_FIXTURE_TEST_CASE(every_table_matches_its_schema, MopClientFixture)
{
    const auto rows = Sql("SELECT name FROM dbc_tables WHERE source NOT LIKE '%.wdb' ORDER BY name")["rows"];
    BOOST_TEST(rows.size() == 417u);
    for (const auto& row : rows)
    {
        const std::string table = row[0].get<std::string>();
        BOOST_TEST_CONTEXT(table)
        {
            const mpq::DbcSet::Table* t = session.Db().Set().Get(table);
            BOOST_REQUIRE(t != nullptr);
            BOOST_REQUIRE(t->layout.schema != nullptr);
            BOOST_TEST(t->layout.matched);
            BOOST_TEST(t->layout.note == "");
            BOOST_TEST((t->layout.schema->release == mpq::ClientRelease::Mop));
        }
    }
    BOOST_TEST(Sql("SELECT TextureFilename FROM SpellIcon WHERE ID = 188")["row"]["TextureFilename"].get<std::string>() == "Interface\\Icons\\Spell_Frost_FrostBolt02");
    BOOST_TEST(Number("SELECT COUNT(*) FROM GuildColorBackground WHERE Red > 0 AND typeof(Blue) = 'integer'") > 0);
}

BOOST_FIXTURE_TEST_CASE(spell_texts_expand_like_the_clients_tooltips_at_level_90, MopClientFixture)
{
    const auto text = [&](const char* function, int id) { return Sql(fmt::format("SELECT {}({}) AS d", function, id))["row"]["d"].get<std::string>(); };
    BOOST_TEST(text("spell_desc", 116) == "Launches a bolt of frost at the enemy, causing 1,561 Frost damage and slowing movement speed by 50% for 15 sec.");
    BOOST_TEST(text("spell_tooltip", 116) == "Movement slowed by 50%.");
    const std::string zenSphere = text("spell_desc", 124081);
    BOOST_TEST(zenSphere.find("$<") == std::string::npos);
    BOOST_TEST(zenSphere.find("periodic=") == std::string::npos);

    mpq::SqlResult playerSpells;
    std::string error;
    BOOST_REQUIRE(session.Db().Query("SELECT spell_desc(Id) || spell_tooltip(Id) FROM Spell WHERE Id IN "
                                     "(SELECT spellId FROM SkillLineAbility UNION SELECT SpellId FROM SpecializationSpells UNION SELECT SpellId FROM Talent)",
                                     playerSpells, error));
    size_t unexpanded = 0;
    for (const auto& row : playerSpells.rows)
    {
        std::string left = row[0];
        for (size_t open = left.find("${"); open != std::string::npos; open = left.find("${"))
            left.erase(open, left.find('}', open) - open + 1);
        unexpanded += left.find('$') != std::string::npos;
    }
    BOOST_TEST(playerSpells.rows.size() > 8000u);
    // Prayer of Healing, Hamstring and Power Word: Barrier name glyphs and talents 5.4.8 no longer has (55680, 12289, 55689).
    BOOST_TEST(unexpanded <= 3u);
}

BOOST_FIXTURE_TEST_CASE(name_search_finds_the_spell_a_specialization_teaches_first, MopClientFixture)
{
    for (const auto& [name, id] : { std::pair{ "Frostbolt", 116 }, std::pair{ "Mortal Strike", 12294 } })
        BOOST_TEST_CONTEXT(name)
        {
            const json first = Json("lookup", { { "kind", "spell" }, { "name", name }, { "limit", 5 } })["matches"]["rows"][0];
            BOOST_TEST(first[0].get<int>() == id);
            BOOST_TEST(first[3].get<bool>());
        }
}

BOOST_FIXTURE_TEST_CASE(textures_preview_and_tables_probe, MopClientFixture)
{
    const json image = Tool("file", { { "op", "probe" }, { "name", "Interface\\Icons\\INV_Sword_04.blp" }, { "max_size", 64 } });
    BOOST_TEST(json::parse(image["content"][0]["text"].get<std::string>())["format"].get<std::string>() == "BLP2 DXT1");
    BOOST_TEST(!image["content"][1]["data"].get<std::string>().empty());
    BOOST_TEST(Json("file", { { "op", "probe" }, { "name", "DBFilesClient\\Item-sparse.db2" } })["format"].get<std::string>() == "WDB2");
}

BOOST_AUTO_TEST_SUITE_END()
