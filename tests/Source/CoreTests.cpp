#include "ArchiveFixture.h"
#include "TestClient.h"

#include <MpqCore/AdbCache.h>
#include <MpqCore/CommandLine.h>
#include <MpqCore/Convert.h>
#include <MpqCore/Dbc.h>
#include <MpqCore/DbcDatabase.h>
#include <MpqCore/DbcSchema.h>
#include <MpqCore/DbcSet.h>
#include <MpqCore/GameFileSystem.h>
#include <MpqCore/Image.h>
#include <MpqCore/LoadOrder.h>
#include <MpqCore/WdbCache.h>
#include <MpqCore/Json.h>
#include <MpqCore/Strings.h>

#include <functional>

#include <boost/test/unit_test.hpp>
#include <boost/unordered/unordered_flat_set.hpp>

namespace fs = std::filesystem;
using namespace test;

BOOST_AUTO_TEST_SUITE(strings)

BOOST_AUTO_TEST_CASE(case_insensitive_helpers_fold_ascii)
{
    BOOST_TEST(mpq::ContainsI("Interface\\Icons", "ICONS"));
    BOOST_TEST(!mpq::ContainsI("Interface", "Icons"));
    BOOST_TEST(mpq::EqualsI("SPELL", "spell"));
    BOOST_TEST(!mpq::EqualsI("Spell", "Spells"));
    BOOST_TEST(mpq::StartsWithI("DBFilesClient\\Spell.dbc", "dbfilesclient\\"));
    BOOST_TEST(mpq::EndsWithI("Spell.DBC", ".dbc"));
    BOOST_TEST(mpq::ToLower("AbC-1") == "abc-1");
}

BOOST_AUTO_TEST_CASE(game_text_search_folds_any_language)
{
    BOOST_TEST(mpq::ContainsTextI("Огненный шар", "ОГНЕННЫЙ"));
    BOOST_TEST(mpq::ContainsTextI("Огненный шар", "шар"));
    BOOST_TEST(mpq::ContainsTextI("Fireball", "FIRE"));
    BOOST_TEST(!mpq::ContainsTextI("Огненный шар", "лёд"));
}

BOOST_AUTO_TEST_CASE(paths_round_trip_through_utf8)
{
    const std::string text = "D:\\Игры\\World of Warcraft";
    BOOST_TEST(mpq::PathToUtf8(mpq::PathFromUtf8(text)) == text);
    BOOST_TEST((mpq::PathFromUtf8(text).filename().wstring() == L"World of Warcraft"));
    BOOST_TEST((mpq::PathFromUtf8(text).parent_path().filename().wstring() == L"Игры"));
}

BOOST_AUTO_TEST_CASE(name_parts)
{
    BOOST_TEST(mpq::Leaf("a\\b/c.dbc") == "c.dbc");
    BOOST_TEST(mpq::Extension("a.b\\c") == "");
    BOOST_TEST(mpq::Extension("a\\c.blp") == "blp");
    BOOST_TEST(mpq::StripExtension("Spell.dbc") == "Spell");
    BOOST_TEST(mpq::StripExtension("Spell") == "Spell");
    BOOST_TEST(mpq::DbcPath("Spell") == "DBFilesClient\\Spell.dbc");
    BOOST_TEST(mpq::DbcPath("Spell.DBC") == "DBFilesClient\\Spell.DBC");
    BOOST_TEST(mpq::DbcPath("Other\\Path.dbc") == "Other\\Path.dbc");
}

BOOST_AUTO_TEST_CASE(formatting)
{
    BOOST_TEST(mpq::SqlQuoted("it's") == "'it''s'");
    BOOST_TEST(mpq::FormatFloat(3.8f) == "3.8");
    BOOST_TEST(mpq::WidenFloat(3.8f) == 3.8);
    BOOST_TEST(mpq::FormatNumber(5.0) == "5");
    BOOST_TEST(mpq::FormatNumber(1.5) == "1.5");
    BOOST_TEST(mpq::FormatNumber(1.126) == "1.13");
    BOOST_TEST(mpq::FormatNumber(0.001) == "0");
    BOOST_TEST(mpq::WithThousands(1234567) == "1,234,567");
    BOOST_TEST(mpq::WithThousands(12) == "12");
    BOOST_TEST(mpq::HumanSize(10) == "10 B");
    BOOST_TEST(mpq::HumanSize(2048) == "2.0 KB");
    BOOST_TEST(mpq::HumanSize(3 * 1024 * 1024) == "3.00 MB");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(command_line)

BOOST_AUTO_TEST_CASE(flags_are_taken_out_of_the_arguments)
{
    std::vector<std::string> args{ "root", "--json", "cmd" };
    BOOST_TEST(mpq::TakeFlag(args, "--json"));
    BOOST_TEST(!mpq::TakeFlag(args, "--json"));
    BOOST_TEST(args.size() == 2u);
}

BOOST_AUTO_TEST_CASE(client_options)
{
    std::vector<std::string> args{ "root", "--locale", "ruRU", "--cond", "false", "--wdb", "caches", "cmd" };
    const mpq::ClientOptions options = mpq::TakeClientOptions(args);
    BOOST_TEST(options.locale == "ruRU");
    BOOST_TEST((options.branch == mpq::SpellText::Branch::False));
    BOOST_TEST((options.wdbFolder.wstring() == L"caches"));
    BOOST_TEST(args.size() == 2u);
}

BOOST_AUTO_TEST_CASE(a_bad_option_is_an_error_not_a_default)
{
    std::vector<std::string> misspelled{ "--cond", "ture" };
    BOOST_CHECK_THROW(mpq::TakeClientOptions(misspelled), std::invalid_argument);
    std::vector<std::string> noValue{ "root", "--locale" };
    BOOST_CHECK_THROW(mpq::TakeClientOptions(noValue), std::invalid_argument);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(dbc_file)

namespace
{
    std::vector<uint8_t> FileOf(uint32_t magic, uint32_t rows, uint32_t fields, uint32_t size, std::vector<uint8_t> tail, uint32_t stringSize)
    {
        std::vector<uint8_t> out;
        for (uint32_t v : { magic, rows, fields, size, stringSize })
        {
            const auto* p = (const uint8_t*)&v;
            out.insert(out.end(), p, p + 4);
        }
        out.insert(out.end(), tail.begin(), tail.end());
        return out;
    }

    constexpr uint32_t kMagic = 0x43424457;
}

BOOST_AUTO_TEST_CASE(rejects_bad_input_with_a_reason)
{
    mpq::DbcFile f;
    std::string error;
    BOOST_TEST(!f.Load({}, &error));
    BOOST_TEST(error == "file too small");
    BOOST_TEST(!f.Load(FileOf(1, 0, 1, 4, {}, 0), &error));
    BOOST_TEST(error == "not a WDBC or WDB2 file");
    BOOST_TEST(!f.Load(FileOf(kMagic, 0, 0, 0, {}, 0), &error));
    BOOST_TEST(error == "unsupported record layout");
    BOOST_TEST(!f.Load(FileOf(kMagic, 10, 1, 4, { 1, 2, 3, 4 }, 0), &error));
    BOOST_TEST(error == "truncated file");
}

BOOST_AUTO_TEST_CASE(reads_cells_and_stays_inside_the_file)
{
    mpq::DbcFile f;
    // one record: int 7, float 1.5, string at 1; string block "\0hi\0"
    std::vector<uint8_t> records{ 7, 0, 0, 0, 0, 0, 0xC0, 0x3F, 1, 0, 0, 0, 0, 'h', 'i', 0 };
    BOOST_REQUIRE(f.Load(FileOf(kMagic, 1, 3, 12, records, 4)));
    BOOST_TEST(f.GetInt(0, 0) == 7);
    BOOST_TEST(f.GetFloat(0, 1) == 1.5f);
    BOOST_TEST(f.GetString(0, 2) == "hi");
    BOOST_TEST(f.GetUInt(1, 0) == 0u);
    BOOST_TEST(f.GetUInt(0, 3) == 0u);
    BOOST_TEST(f.GetString(0, 0) == "");
    BOOST_TEST(f.IsStringOffset(0));
    BOOST_TEST(f.IsStringOffset(1));
    BOOST_TEST(!f.IsStringOffset(2));
    BOOST_TEST(!f.IsStringOffset(100));
}

BOOST_AUTO_TEST_CASE(string_block_without_terminator_is_safe)
{
    mpq::DbcFile f;
    std::vector<uint8_t> records{ 1, 0, 0, 0, 'a', 'b' };
    BOOST_REQUIRE(f.Load(FileOf(kMagic, 1, 1, 4, records, 2)));
    BOOST_TEST(f.GetString(0, 0) == "");
}

BOOST_AUTO_TEST_CASE(column_types_are_guessed_on_demand)
{
    mpq::DbcFile f;
    std::vector<uint8_t> records{ 7, 0, 0, 0, 0, 0, 0xC0, 0x3F, 1, 0, 0, 0, 0, 'h', 'i', 0 };
    BOOST_REQUIRE(f.Load(FileOf(kMagic, 1, 3, 12, records, 4)));
    BOOST_TEST((f.ColumnTypes()[1] == mpq::DbcColumnType::Float));
    BOOST_TEST((f.ColumnTypes()[2] == mpq::DbcColumnType::String));
    BOOST_TEST(f.FormatCell(0, 1) == "1.5");
    BOOST_TEST(f.ToCsv().find("field_0;field_1;field_2") == 0u);
}

BOOST_AUTO_TEST_CASE(record_size_not_a_multiple_of_four_gives_byte_cells)
{
    mpq::DbcFile f;
    BOOST_REQUIRE(f.Load(FileOf(kMagic, 1, 2, 2, { 3, 200 }, 0)));
    BOOST_TEST(f.CellSize() == 1u);
    BOOST_TEST(f.FieldCount() == 2u);
    BOOST_TEST(f.GetUInt(0, 1) == 200u);
}

namespace
{
    // WDB2 of a build after 12880: table hash, build, timestamp, min id, max id, locale, copy table size.
    std::vector<uint8_t> Wdb2Head(uint32_t build, uint32_t minId, uint32_t maxId)
    {
        std::vector<uint8_t> out;
        for (uint32_t v : { 0x919BE54Eu, build, 0u, minId, maxId, 1u, 0u })
        {
            const auto* p = (const uint8_t*)&v;
            out.insert(out.end(), p, p + 4);
        }
        return out;
    }

    constexpr uint32_t kWdb2 = 0x32424457;
}

BOOST_AUTO_TEST_CASE(wdb2_records_follow_the_id_and_string_length_indexes)
{
    // ids 5..6: two uint32 ids and two uint16 string lengths before the records
    std::vector<uint8_t> tail = Wdb2Head(18273, 5, 6);
    tail.insert(tail.end(), { 5, 0, 0, 0, 6, 0, 0, 0, 3, 0, 0, 0 });
    tail.insert(tail.end(), { 5, 0, 0, 0, 1, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0 });
    tail.insert(tail.end(), { 0, 'h', 'i', 0 });
    mpq::DbcFile f;
    BOOST_REQUIRE(f.Load(FileOf(kWdb2, 2, 2, 8, tail, 4)));
    BOOST_TEST(f.RecordCount() == 2u);
    BOOST_TEST(f.GetInt(0, 0) == 5);
    BOOST_TEST(f.GetString(0, 1) == "hi");
    BOOST_TEST(f.GetInt(1, 0) == 6);
    BOOST_TEST(f.GetString(1, 1) == "");
}

BOOST_AUTO_TEST_CASE(wdb2_without_a_max_id_has_no_indexes_and_an_old_build_a_short_header)
{
    std::vector<uint8_t> tail = Wdb2Head(18273, 0, 0);
    tail.insert(tail.end(), { 9, 0, 0, 0 });
    mpq::DbcFile f;
    BOOST_REQUIRE(f.Load(FileOf(kWdb2, 1, 1, 4, tail, 0)));
    BOOST_TEST(f.GetInt(0, 0) == 9);

    std::vector<uint8_t> old = Wdb2Head(12880, 0, 0);
    old.resize(12);
    old.insert(old.end(), { 7, 0, 0, 0 });
    BOOST_REQUIRE(f.Load(FileOf(kWdb2, 1, 1, 4, old, 0)));
    BOOST_TEST(f.GetInt(0, 0) == 7);
}

BOOST_AUTO_TEST_CASE(wdb2_with_a_damaged_index_is_refused)
{
    mpq::DbcFile f;
    std::string error;
    BOOST_TEST(!f.Load(FileOf(kWdb2, 1, 1, 4, Wdb2Head(18273, 9, 2), 0), &error));
    BOOST_TEST(error == "truncated or damaged WDB2 header");
    BOOST_TEST(!f.Load(FileOf(kWdb2, 1, 1, 4, Wdb2Head(18273, 1, 1000), 0), &error));
    BOOST_TEST(error == "truncated file");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(schema)

BOOST_AUTO_TEST_CASE(every_schema_has_usable_sql_columns)
{
    BOOST_TEST(mpq::AllSchemas(mpq::ClientRelease::Wotlk).size() == 246u);
    BOOST_TEST(std::is_sorted(mpq::AllSchemas(mpq::ClientRelease::Wotlk).begin(), mpq::AllSchemas(mpq::ClientRelease::Wotlk).end(),
                              [](const mpq::DbcSchema* a, const mpq::DbcSchema* b) { return _stricmp(a->table.c_str(), b->table.c_str()) < 0; }));
    for (const mpq::DbcSchema* s : mpq::AllSchemas(mpq::ClientRelease::Wotlk))
    {
        BOOST_TEST_CONTEXT(s->table)
        {
            BOOST_TEST(!s->structName.empty());
            BOOST_TEST((s->structName.find(' ') == std::string::npos));
            boost::unordered_flat_set<std::string> seen;
            for (const mpq::FlatColumn& c : mpq::FlattenSchema(*s))
            {
                BOOST_TEST(seen.insert(mpq::ToLower(c.name)).second);
                BOOST_TEST((std::isalpha((unsigned char)c.name[0]) || c.name[0] == '_'));
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(tables_are_found_by_name_and_path_in_any_case)
{
    BOOST_TEST(mpq::FindSchema(mpq::ClientRelease::Wotlk, "spell") == mpq::FindSchema(mpq::ClientRelease::Wotlk, "Spell"));
    BOOST_TEST(mpq::FindSchema(mpq::ClientRelease::Wotlk, "DBFilesClient\\SPELL.DBC") == mpq::FindSchema(mpq::ClientRelease::Wotlk, "Spell"));
    BOOST_TEST(mpq::FindSchema(mpq::ClientRelease::Wotlk, "NoSuchTable") == (const mpq::DbcSchema*)nullptr);
    BOOST_TEST(mpq::FindSchema(mpq::ClientRelease::Wotlk, "LFGDungeons")->table == "LFGDungeons");
    BOOST_TEST(mpq::FindSchema(mpq::ClientRelease::Wotlk, "LFGDungeons")->structName == "LfgDungeonsRec");
}

BOOST_AUTO_TEST_CASE(client_record_of_spell_matches_the_binary)
{
    const mpq::DbcSchema* spell = mpq::FindSchema(mpq::ClientRelease::Wotlk, "Spell");
    const mpq::DbcLayout layout = mpq::SchemaLayout(*spell);
    BOOST_TEST(layout.memorySize == 0x2A8u);
    const auto offset = [&](std::string_view name) {
        for (const mpq::FlatColumn& c : mpq::FlattenSchema(*spell))
            if (c.name == name)
                return c.memoryOffset;
        BOOST_FAIL("no column");
        return 0u;
    };
    BOOST_TEST(offset("id") == 0u);
    BOOST_TEST(offset("effect_0") == 0x11Cu);
    BOOST_TEST(offset("name") == 0x220u);
    BOOST_TEST(offset("nameSubtext") == 0x224u);
    BOOST_TEST(offset("description") == 0x228u);
    BOOST_TEST(offset("manaCostPct") == 0x230u);
    BOOST_TEST(offset("spellClassMask_0") == 0x244u);
    BOOST_TEST(offset("spellClassMask_2") == 0x24Cu);
    BOOST_TEST(offset("difficulty") == 0x2A4u);
}

BOOST_AUTO_TEST_CASE(byte_members_are_padded_like_the_client_struct)
{
    const mpq::DbcSchema* condition = mpq::FindSchema(mpq::ClientRelease::Wotlk, "SpellItemEnchantmentCondition");
    BOOST_TEST(mpq::SchemaCellSize(*condition) == 1u);
    const mpq::DbcLayout layout = mpq::SchemaLayout(*condition);
    BOOST_TEST(layout.memorySize == 0x48u);
    const auto flat = mpq::FlattenSchema(*condition);
    const auto column = [&](std::string_view name) -> const mpq::FlatColumn& {
        return *std::find_if(flat.begin(), flat.end(), [&](const mpq::FlatColumn& c) { return c.name == name; });
    };
    BOOST_TEST(column("ltOperandType_0").memoryOffset == 0x04u);
    BOOST_TEST(column("ltOperand_0").memoryOffset == 0x0Cu);
    BOOST_TEST(column("ltOperand_0").fileColumn == 0x09u);
    BOOST_TEST(column("operator_0").memoryOffset == 0x20u);
    BOOST_TEST(column("rtOperandType_0").memoryOffset == 0x25u);
    BOOST_TEST(column("rtOperand_0").memoryOffset == 0x2Cu);
    BOOST_TEST(column("logic_0").memoryOffset == 0x40u);
}

BOOST_AUTO_TEST_CASE(generated_id_follows_the_last_column)
{
    const mpq::DbcLayout bytes = mpq::SchemaLayout(*mpq::FindSchema(mpq::ClientRelease::Wotlk, "CharBaseInfo"));
    BOOST_REQUIRE(bytes.generatedIdOffset.has_value());
    BOOST_TEST(*bytes.generatedIdOffset == 4u);
    BOOST_TEST(bytes.memorySize == 8u);
    const mpq::DbcLayout itemClass = mpq::SchemaLayout(*mpq::FindSchema(mpq::ClientRelease::Wotlk, "ItemClass"));
    BOOST_TEST(*itemClass.generatedIdOffset == 0x10u);
    BOOST_TEST(!mpq::SchemaLayout(*mpq::FindSchema(mpq::ClientRelease::Wotlk, "Spell")).generatedIdOffset.has_value());
}

BOOST_AUTO_TEST_CASE(a_file_that_disagrees_with_the_schema_is_partial)
{
    std::vector<uint8_t> bytes = DbcBuilder("SpellDuration").Row().Set("id", 3).Set("duration", 9).Bytes();
    mpq::DbcFile matching;
    BOOST_REQUIRE(matching.Load(bytes));
    const mpq::DbcLayout good = mpq::ResolveLayout(matching, mpq::FindSchema(mpq::ClientRelease::Wotlk, "SpellDuration"));
    BOOST_TEST(good.matched);
    BOOST_TEST(good.note == "");

    mpq::DbcFile longer;
    BOOST_REQUIRE(longer.Load(DbcBuilder("Spell").Row().Set("id", 1).Bytes()));
    const mpq::DbcLayout partial = mpq::ResolveLayout(longer, mpq::FindSchema(mpq::ClientRelease::Wotlk, "SpellDuration"));
    BOOST_TEST(!partial.matched);
    BOOST_TEST(!partial.note.empty());
    const auto flat = mpq::FlattenLayout(longer, partial);
    BOOST_TEST(flat.size() == longer.FieldCount());
    BOOST_TEST(flat[0].name == "id");
    BOOST_TEST(flat.back().name == fmt::format("field_{}", longer.FieldCount() - 1));

    mpq::DbcFile shorter;
    BOOST_REQUIRE(shorter.Load(bytes));
    const mpq::DbcLayout cut = mpq::ResolveLayout(shorter, mpq::FindSchema(mpq::ClientRelease::Wotlk, "Spell"));
    BOOST_TEST(!cut.matched);
    for (const mpq::LayoutColumn& c : cut.columns)
        BOOST_TEST(c.fileColumn + c.span <= shorter.FieldCount());
}

BOOST_AUTO_TEST_CASE(localized_strings_read_the_first_filled_slot)
{
    mpq::DbcFile f;
    BOOST_REQUIRE(f.Load(DbcBuilder("TalentTab").Row().Set("id", 1).SetText("name", "Fire").Bytes()));
    const mpq::DbcLayout layout = mpq::ResolveLayout(f, mpq::FindSchema(mpq::ClientRelease::Wotlk, "TalentTab"));
    BOOST_TEST(layout.matched);
    const auto flat = mpq::FlattenLayout(f, layout);
    BOOST_TEST(mpq::FormatFlatCell(f, flat[1], 0) == "Fire");
    BOOST_TEST(flat[2].fileColumn == 18u);
    BOOST_TEST(flat[2].memoryOffset == 8u);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(file_system)

BOOST_AUTO_TEST_CASE(archives_open_under_a_non_ascii_path_in_client_order)
{
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(TestClient::Get().Root()));
    BOOST_TEST(gfs.IsOpen());
    BOOST_TEST(gfs.Locale() == "enUS");
    std::vector<std::string> opened;
    for (const auto& a : gfs.Archives())
        if (a.handle)
            opened.push_back(a.entry.relative);
    const std::vector<std::string> expected{ "Data\\patch-2.MPQ", "Data\\patch.MPQ", "Data\\enUS\\patch-enUS.MPQ", "Data\\common.MPQ", "Data\\enUS\\locale-enUS.MPQ" };
    BOOST_TEST(opened == expected, boost::test_tools::per_element());
}

BOOST_AUTO_TEST_CASE(highest_priority_copy_wins_and_shadowed_copies_stay_readable)
{
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(TestClient::Get().Root()));
    const std::string name(kShadowedFile);
    const auto top = gfs.Read(name);
    BOOST_REQUIRE(top.has_value());
    BOOST_TEST(std::string(top->begin(), top->end()) == "-- patched copy\n");

    const auto copies = gfs.FindAllArchives(name);
    BOOST_REQUIRE(copies.size() == 2u);
    const auto base = gfs.ReadFrom(copies[1], name);
    BOOST_TEST(std::string(base->begin(), base->end()) == "-- base copy\n");
    BOOST_TEST(gfs.FindArchive(name) == copies[0]);
    BOOST_TEST(gfs.FileSize(copies[1], name).value() == 13u);

    const auto head = gfs.ReadHead(copies[1], name, 4);
    BOOST_TEST(std::string(head->begin(), head->end()) == "-- b");
    BOOST_TEST(gfs.ReadHead(copies[1], name, 1000)->size() == 13u);
}

BOOST_AUTO_TEST_CASE(names_are_case_insensitive_and_missing_files_are_reported)
{
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(TestClient::Get().Root()));
    BOOST_TEST(gfs.Exists("interface\\framexml\\fixture.LUA"));
    BOOST_TEST(!gfs.Exists("Interface\\NoSuchFile.lua"));
    BOOST_TEST(!gfs.Read("Interface\\NoSuchFile.lua").has_value());
    BOOST_TEST(!gfs.ReadFrom(99, std::string(kLuaFile)).has_value());
    BOOST_TEST(!gfs.ReadFrom(-1, std::string(kLuaFile)).has_value());
    BOOST_TEST(!gfs.FileSize(99, std::string(kLuaFile)).has_value());
}

BOOST_AUTO_TEST_CASE(reading_works_before_the_listing_is_built_and_the_listing_is_merged)
{
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(TestClient::Get().Root()));
    BOOST_REQUIRE(gfs.Read(std::string(kLuaFile)).has_value());

    const auto& files = gfs.Files();
    BOOST_TEST(gfs.FindEntry("no\\such\\file") == -1);
    const int entry = gfs.FindEntry(std::string(kShadowedFile));
    BOOST_REQUIRE(entry >= 0);
    BOOST_TEST(files[entry].shadowed == 1);
    BOOST_TEST(gfs.Archives()[files[entry].archive].entry.relative == "Data\\patch-2.MPQ");
    BOOST_TEST(files[entry].size == 16u);
    for (const auto& f : files)
        BOOST_TEST((f.name[0] != '('));
    BOOST_TEST(std::is_sorted(files.begin(), files.end(), [](const mpq::FileEntry& a, const mpq::FileEntry& b) { return _stricmp(a.name.c_str(), b.name.c_str()) < 0; }));
}

BOOST_AUTO_TEST_CASE(a_delete_marker_hides_the_lower_copies_as_in_the_client)
{
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(TestClient::Get().Root()));
    const std::string name(kDeletedFile);
    BOOST_TEST(!gfs.Exists(name));
    BOOST_TEST(gfs.FindArchive(name) == -1);
    BOOST_TEST(!gfs.Read(name).has_value());
    BOOST_TEST(gfs.FindEntry(name) == -1);

    const int marker = gfs.FindDeletion(name);
    BOOST_REQUIRE(marker >= 0);
    BOOST_TEST(gfs.Archives()[marker].entry.relative == "Data\\patch.MPQ");
    BOOST_TEST(!gfs.ReadFrom(marker, name).has_value());
    BOOST_TEST(!gfs.ReadHead(marker, name, 4).has_value());
    BOOST_TEST(!gfs.FileSize(marker, name).has_value());

    const auto copies = gfs.FindAllArchives(name);
    BOOST_REQUIRE(copies.size() == 1u);
    BOOST_TEST(gfs.Archives()[copies[0]].entry.relative == "Data\\common.MPQ");
    const auto below = gfs.ReadFrom(copies[0], name);
    BOOST_TEST(std::string(below->begin(), below->end()) == "-- deleted by a patch\n");

    BOOST_TEST(gfs.NotFoundMessage(name).find("is deleted by Data\\patch.MPQ") != std::string::npos);
    BOOST_TEST(gfs.NotFoundMessage(name).find("a copy remains in Data\\common.MPQ") != std::string::npos);
    BOOST_TEST(gfs.NotFoundMessage(std::string(kDeletedOnlyMarker)).find("a copy remains") == std::string::npos);
    BOOST_TEST(gfs.NotFoundMessage("no\\such") == "not found: no\\such");
}

BOOST_AUTO_TEST_CASE(a_copy_above_the_marker_stays_visible)
{
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(TestClient::Get().Root()));
    const std::string name(kRestoredFile);
    BOOST_TEST(gfs.FindDeletion(name) == -1);
    const auto top = gfs.Read(name);
    BOOST_REQUIRE(top.has_value());
    BOOST_TEST(std::string(top->begin(), top->end()) == "-- restored\n");
    BOOST_TEST(gfs.FindAllArchives(name).size() == 2u);
    const int entry = gfs.FindEntry(name);
    BOOST_REQUIRE(entry >= 0);
    BOOST_TEST(gfs.Files()[entry].shadowed == 1);
}

BOOST_AUTO_TEST_CASE(forward_slashes_find_the_same_files)
{
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(TestClient::Get().Root()));
    const std::string slashes = "interface/framexml/fixture.lua";
    BOOST_TEST(gfs.Exists(slashes));
    BOOST_TEST(gfs.Read(slashes).has_value());
    BOOST_TEST(gfs.FindAllArchives(slashes).size() == 1u);
    BOOST_TEST(gfs.FileSize(gfs.FindArchive(slashes), slashes).has_value());
    BOOST_TEST(gfs.FindEntry(slashes) >= 0);
}

BOOST_AUTO_TEST_CASE(a_locale_that_is_not_installed_is_refused)
{
    mpq::GameFileSystem gfs;
    BOOST_CHECK_EXCEPTION(gfs.Open(TestClient::Get().Root(), "xxXX"), std::invalid_argument, [](const std::invalid_argument& e) {
        return std::string_view(e.what()).find("installed: enUS") != std::string_view::npos;
    });
    BOOST_REQUIRE(gfs.Open(TestClient::Get().Root(), "enus"));
    BOOST_TEST(gfs.Locale() == "enUS");
    BOOST_TEST(gfs.Exists("DBFilesClient\\Spell.dbc"));
}

BOOST_AUTO_TEST_CASE(a_root_without_archives_does_not_open)
{
    const fs::path empty = TestClient::Get().Scratch() / "EmptyClient";
    fs::create_directories(empty / "Data");
    mpq::GameFileSystem gfs;
    BOOST_TEST(!gfs.Open(empty));
    BOOST_TEST(!gfs.IsOpen());
    BOOST_TEST(gfs.Files().empty());
    BOOST_TEST(!gfs.Read("anything").has_value());
}

BOOST_AUTO_TEST_CASE(reopening_replaces_the_view)
{
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(TestClient::Get().Root()));
    BOOST_TEST(!gfs.Files().empty());
    gfs.Close();
    BOOST_TEST(!gfs.IsOpen());
    BOOST_TEST(gfs.Files().empty());
    BOOST_REQUIRE(gfs.Open(TestClient::Get().Root()));
    BOOST_TEST(!gfs.Files().empty());
}

BOOST_AUTO_TEST_CASE(disk_files)
{
    const fs::path dir = TestClient::Get().Scratch() / mpq::PathFromUtf8("Папка") / "nested";
    const std::vector<uint8_t> bytes{ 1, 2, 3 };
    BOOST_TEST(mpq::WriteDiskFile(dir / "x.bin", bytes));
    BOOST_TEST(mpq::ReadDiskFile(dir / "x.bin").value() == bytes, boost::test_tools::per_element());
    BOOST_TEST(!mpq::ReadDiskFile(dir / "missing.bin").has_value());
    BOOST_TEST(!mpq::WriteDiskFile(dir / "x.bin" / "under-a-file.bin", bytes));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(mop_file_system)

namespace
{
    constexpr std::string_view kTable = "DBFilesClient\\Table.dbc";

    ByteVector Version(int n)
    {
        ByteVector bytes = CompressibleBytes(4000);
        for (int i = 0; i < 64; ++i)
            bytes[100 + i * 7] = (uint8_t)(n * 31 + i);
        return bytes;
    }

    using Contents = std::vector<std::pair<std::string_view, std::function<void(mpq::MpqArchive&)>>>;

    // A 5.4.8 layout: archives named as Wow-64.exe opens them, each filled by its function.
    struct MopClient
    {
        TempFolder folder;

        explicit MopClient(const Contents& archives)
        {
            for (const auto& [relative, fill] : archives)
            {
                const fs::path path = folder / relative;
                fs::create_directories(path.parent_path());
                BuildArchive(path, Room(4), fill);
            }
        }

        fs::path Root() const { return folder.Path(); }
    };

    std::function<void(mpq::MpqArchive&)> Whole(const ByteVector& bytes)
    {
        return [bytes](mpq::MpqArchive& archive) { archive.AddFile({ kTable }, mpq::MemoryContent(bytes), mpq::ParseMethod("zlib"), 0); };
    }

    std::function<void(mpq::MpqArchive&)> Patch(const ByteVector& from, const ByteVector& to)
    {
        return [patch = BsdiffPatch(from, to)](mpq::MpqArchive& archive) { archive.AddPatchFile({ kTable }, mpq::MemoryContent(patch), mpq::ParseMethod("zlib"), 0); };
    }

    void Nothing(mpq::MpqArchive&) {}

    std::string Order(const mpq::GameFileSystem& gfs)
    {
        std::string out;
        for (const mpq::OpenedArchive& a : gfs.Archives())
            out += fmt::format("{}{} {} {}{}", out.empty() ? "" : "|", a.entry.priority, mpq::ToString(a.entry.kind), a.entry.relative, a.entry.exists ? "" : " -");
        return out;
    }

    std::string Chain(const mpq::GameFileSystem& gfs, std::string_view name)
    {
        std::string out;
        for (const mpq::ChainEntry& entry : gfs.ChainEntries(std::string(name)))
            out += fmt::format("{}{}{}", out.empty() ? "" : "|", entry.archive, entry.marker ? " (deleted)" : entry.patch ? " (patch)" : "");
        return out;
    }
}

BOOST_AUTO_TEST_CASE(world_mpq_tells_a_548_client)
{
    const MopClient client({ { "Data\\world.MPQ", Nothing }, { "Data\\enUS\\locale-enUS.MPQ", Nothing } });
    BOOST_TEST((mpq::DetectRelease(client.Root()) == mpq::ClientRelease::Mop));
    BOOST_TEST((mpq::DetectRelease(TestClient::Get().Root()) == mpq::ClientRelease::Wotlk));
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(client.Root()));
    BOOST_TEST((gfs.Release() == mpq::ClientRelease::Mop));
    BOOST_TEST(std::string(mpq::ToString(gfs.Release())) == "5.4.8 (18414)");
}

// OpenArchives @ 0x140009680: locale updates newest first with their caches above them, the locale archives, the base updates, the base archives.
BOOST_AUTO_TEST_CASE(load_order_of_548)
{
    const MopClient client({
        { "Data\\world.MPQ", Nothing },
        { "Data\\misc.MPQ", Nothing },
        { "Data\\enUS\\locale-enUS.MPQ", Nothing },
        { "Data\\enUS\\wow-update-enUS-16016.MPQ", Nothing },
        { "Data\\wow-update-base-16016.MPQ", Nothing },
        { "Data\\wow-update-base-16048.MPQ", Nothing },
        { "Data\\wow-update-base-99999.MPQ", Nothing },
        { "Data\\wow-update-base-x1.MPQ", Nothing },
        { "Data\\Cache\\patch-base-16048.MPQ", Nothing },
    });
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(client.Root()));
    BOOST_TEST(Order(gfs) ==
               "256 update-cache Data\\Cache\\enUS\\patch-enUS-16016.MPQ -|255 update Data\\enUS\\wow-update-enUS-16016.MPQ|"
               "254 locale Data\\enUS\\locale-enUS.MPQ|253 locale Data\\enUS\\speech-enUS.MPQ -|252 locale Data\\enUS\\expansion1-speech-enUS.MPQ -|"
               "251 locale Data\\enUS\\expansion2-speech-enUS.MPQ -|250 locale Data\\enUS\\expansion3-speech-enUS.MPQ -|"
               "249 locale Data\\enUS\\expansion4-speech-enUS.MPQ -|"
               "248 update-cache Data\\Cache\\patch-base-16048.MPQ|247 update Data\\wow-update-base-16048.MPQ|"
               "246 update-cache Data\\Cache\\patch-base-16016.MPQ -|245 update Data\\wow-update-base-16016.MPQ|"
               "244 base Data\\misc.MPQ|243 base Data\\texture.MPQ -|242 base Data\\itemtexture.MPQ -|241 base Data\\model.MPQ -|"
               "240 base Data\\world.MPQ|239 base Data\\interface.MPQ -|238 base Data\\sound.MPQ -|237 base Data\\expansion1.MPQ -|"
               "236 base Data\\expansion2.MPQ -|235 base Data\\expansion3.MPQ -|234 base Data\\expansion4.MPQ -|233 base Data\\signaturefile.MPQ -");
}

BOOST_AUTO_TEST_CASE(a_patch_reads_through_the_versions_below_it)
{
    const MopClient client({
        { "Data\\world.MPQ", Nothing },
        { "Data\\misc.MPQ", Whole(Version(0)) },
        { "Data\\enUS\\locale-enUS.MPQ", Nothing },
        { "Data\\wow-update-base-16016.MPQ", Patch(Version(0), Version(1)) },
        { "Data\\wow-update-base-16048.MPQ", Patch(Version(1), Version(2)) },
    });
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(client.Root()));
    BOOST_TEST(gfs.Read(std::string(kTable)).value() == Version(2), boost::test_tools::per_element());
    BOOST_TEST(gfs.Archives()[gfs.FindArchive(std::string(kTable))].entry.relative == "Data\\wow-update-base-16048.MPQ");
    BOOST_TEST(Chain(gfs, kTable) == "Data\\wow-update-base-16048.MPQ (patch)|Data\\wow-update-base-16016.MPQ (patch)|Data\\misc.MPQ");
    const int listed = gfs.FindEntry(std::string(kTable));
    BOOST_REQUIRE(listed >= 0);
    BOOST_TEST(gfs.Files()[listed].size == Version(2).size());
}

BOOST_AUTO_TEST_CASE(the_cache_of_a_build_is_read_before_its_update)
{
    ByteVector cached = Version(2);
    cached[0] = 0x55;
    const MopClient client({
        { "Data\\world.MPQ", Nothing },
        { "Data\\misc.MPQ", Whole(Version(0)) },
        { "Data\\enUS\\locale-enUS.MPQ", Nothing },
        { "Data\\wow-update-base-16016.MPQ", Patch(Version(0), Version(1)) },
        { "Data\\Cache\\patch-base-16016.MPQ", Whole(cached) },
    });
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(client.Root()));
    BOOST_TEST(gfs.Read(std::string(kTable)).value() == cached, boost::test_tools::per_element());
    BOOST_TEST(gfs.ChainEntries(std::string(kTable)).empty());
}

// ProbeArchiveForFile @ 0x14006DBF0: the base of a patch is looked for with its MD5, an archive with another version is passed over.
BOOST_AUTO_TEST_CASE(a_version_the_patch_does_not_start_from_is_passed_over)
{
    const MopClient client({
        { "Data\\world.MPQ", Nothing },
        { "Data\\misc.MPQ", Whole(Version(0)) },
        { "Data\\enUS\\locale-enUS.MPQ", Whole(Version(9)) },
        { "Data\\enUS\\wow-update-enUS-16016.MPQ", Patch(Version(0), Version(1)) },
    });
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(client.Root()));
    BOOST_TEST(gfs.Read(std::string(kTable)).value() == Version(1), boost::test_tools::per_element());
    BOOST_TEST(Chain(gfs, kTable) == "Data\\enUS\\wow-update-enUS-16016.MPQ (patch)|Data\\misc.MPQ");
}

BOOST_AUTO_TEST_CASE(a_marker_under_a_patch_deletes_the_file)
{
    const MopClient client({
        { "Data\\world.MPQ", Nothing },
        { "Data\\misc.MPQ", Whole(Version(0)) },
        { "Data\\enUS\\locale-enUS.MPQ", Nothing },
        { "Data\\wow-update-base-16016.MPQ", [](mpq::MpqArchive& archive) { archive.AddMarker({ kTable }); } },
        { "Data\\wow-update-base-16048.MPQ", Patch(Version(0), Version(1)) },
    });
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(client.Root()));
    BOOST_TEST(!gfs.Read(std::string(kTable)).has_value());
    BOOST_TEST(gfs.Archives()[gfs.FindDeletion(std::string(kTable))].entry.relative == "Data\\wow-update-base-16016.MPQ");
    BOOST_TEST(Has(gfs.NotFoundMessage(std::string(kTable)), "is deleted by Data\\wow-update-base-16016.MPQ"));
}

BOOST_AUTO_TEST_CASE(models_and_maps_of_548_are_refused)
{
    const MopClient client({ { "Data\\world.MPQ", Nothing }, { "Data\\enUS\\locale-enUS.MPQ", Nothing } });
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(client.Root()));
    for (const char* name : { "Creature\\Tiger\\Tiger.m2", "World\\Maps\\X\\X_1_1.adt", "World\\wmo\\a.wmo" })
        BOOST_CHECK_EXCEPTION(mpq::ProbeClientFile(gfs, name, ByteVector(64, 0)), mpq::ArchiveError, [&](const mpq::ArchiveError& e) {
            return std::string(e.what()) == fmt::format("{}: models and maps are read from a 3.3.5a client only, this client is 5.4.8 (18414)", name);
        });
}

BOOST_AUTO_TEST_CASE(a_patch_without_a_whole_file_below_does_not_read)
{
    const MopClient client({
        { "Data\\world.MPQ", Nothing },
        { "Data\\enUS\\locale-enUS.MPQ", Nothing },
        { "Data\\wow-update-base-16016.MPQ", Patch(Version(0), Version(1)) },
    });
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(client.Root()));
    BOOST_TEST(gfs.FindArchive(std::string(kTable)) == -1);
    BOOST_TEST(gfs.FindDeletion(std::string(kTable)) == -1);
    BOOST_TEST(Has(gfs.NotFoundMessage(std::string(kTable)), "Data\\wow-update-base-16016.MPQ has only a patch of it"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(image)

namespace
{
    mpq::Image Checker()
    {
        mpq::Image img;
        img.width = 4;
        img.height = 2;
        img.rgba = { 255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 255, 9, 9, 9, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
        img.hasAlpha = true;
        return img;
    }

    std::vector<uint8_t> ClientFile(std::string_view name)
    {
        mpq::GameFileSystem gfs;
        gfs.Open(TestClient::Get().Root());
        return gfs.Read(std::string(name)).value();
    }
}

BOOST_AUTO_TEST_CASE(tga_round_trip_keeps_pixels_and_origin)
{
    const mpq::Image img = Checker();
    const std::vector<uint8_t> tga = mpq::EncodeTga(img);
    BOOST_REQUIRE(!tga.empty());
    mpq::Image back;
    std::string error;
    BOOST_REQUIRE(mpq::DecodeImage("tga", tga, back, &error));
    BOOST_TEST(back.width == img.width);
    BOOST_TEST(back.height == img.height);
    BOOST_TEST(back.rgba == img.rgba, boost::test_tools::per_element());
    BOOST_TEST(back.hasAlpha);
    BOOST_TEST(back.format.find("TGA truecolor 32-bit") == 0u);
}

BOOST_AUTO_TEST_CASE(png_is_compressed)
{
    mpq::Image flat;
    flat.width = flat.height = 256;
    flat.rgba.assign(256u * 256 * 4, 200);
    const std::vector<uint8_t> png = mpq::EncodePng(flat);
    const uint8_t signature[] = { 0x89, 'P', 'N', 'G' };
    BOOST_REQUIRE(png.size() > 8u);
    BOOST_TEST(std::equal(std::begin(signature), std::end(signature), png.begin()));
    BOOST_TEST(png.size() < 64u * 1024);
    BOOST_TEST(mpq::EncodePng(mpq::Image()).empty());
}

BOOST_AUTO_TEST_CASE(shrinking_keeps_the_aspect_and_a_valid_image)
{
    mpq::Image big;
    big.width = 512;
    big.height = 128;
    big.rgba.assign(512u * 128 * 4, 100);
    const mpq::Image small = mpq::Shrunk(big, 256);
    BOOST_TEST(small.width == 256u);
    BOOST_TEST(small.height == 64u);
    BOOST_TEST(small.Valid());
    BOOST_TEST((int)small.rgba[0] == 100);
    const mpq::Image same = mpq::Shrunk(big, 1024);
    BOOST_TEST(same.width == 512u);
}

BOOST_AUTO_TEST_CASE(blp_uncompressed)
{
    mpq::Image img;
    std::string error;
    const bool decoded = mpq::DecodeImage("BLP", ClientFile("Interface\\Icons\\Spell_Fire.blp"), img, &error);
    BOOST_REQUIRE_MESSAGE(decoded, error);
    BOOST_TEST(img.width == 2u);
    BOOST_TEST(img.height == 2u);
    BOOST_TEST(img.format == "BLP2 uncompressed BGRA");
    BOOST_TEST((int)img.rgba[0] == 30);
    BOOST_TEST((int)img.rgba[2] == 10);
    BOOST_TEST((int)img.rgba[3] == 40);
}

BOOST_AUTO_TEST_CASE(bad_input_fails_with_a_reason)
{
    mpq::Image img;
    std::string error;
    BOOST_TEST(!mpq::DecodeImage("blp", ClientFile("Interface\\Icons\\Bad.blp"), img, &error));
    BOOST_TEST(!error.empty());
    BOOST_TEST(!mpq::DecodeImage("tga", { 1, 2, 3 }, img, &error));
    BOOST_TEST(!mpq::DecodeImage("tga", std::vector<uint8_t>(64, 0xFF), img, &error));
    BOOST_TEST(!mpq::DecodeImage("png", { 1 }, img, &error));
    BOOST_TEST(!error.empty());
    BOOST_TEST(!mpq::DecodeImage("jpg", { 1 }, img, &error));
    BOOST_TEST(error == "not an image extension");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(wdb_caches)

namespace
{
    const mpq::WdbCache& ItemCache()
    {
        return *mpq::FindWdbCache(mpq::ClientRelease::Wotlk, "itemcache");
    }

    const mpq::WdbCache& MopCache(std::string_view table)
    {
        return *mpq::FindWdbCache(mpq::ClientRelease::Mop, table);
    }

    std::vector<uint8_t> TestItemCache()
    {
        return mpq::ReadDiskFile(TestClient::Get().Root() / "Cache" / "WDB" / "enUS" / "itemcache.wdb").value();
    }

    std::span<const mpq::CacheColumn> ColumnsOf(const mpq::WdbCache& cache, size_t table = 0)
    {
        return mpq::CacheTables(cache).at(table).columns;
    }

    size_t ColumnOf(const mpq::WdbCache& cache, std::string_view name, size_t table = 0)
    {
        const std::span<const mpq::CacheColumn> columns = ColumnsOf(cache, table);
        const size_t found = std::find_if(columns.begin(), columns.end(), [&](const mpq::CacheColumn& column) { return column.name == name; }) - columns.begin();
        BOOST_REQUIRE_MESSAGE(found < columns.size(), name);
        return found;
    }

    std::string DecodeError(const mpq::WdbCache& cache, std::span<const uint8_t> bytes)
    {
        try
        {
            mpq::ReadWdbCache(cache, bytes);
        }
        catch (const mpq::ArchiveError& error)
        {
            return error.what();
        }
        return {};
    }

    std::vector<uint8_t> OneRecord(uint32_t magic, uint32_t recordSize, uint32_t version, uint32_t entry, std::span<const uint8_t> payload, uint32_t build = 12340)
    {
        std::vector<uint8_t> out = test::Words({ magic, build, 0x656E5553u, recordSize, version, 0u, entry, (uint32_t)payload.size() });
        out.insert(out.end(), payload.begin(), payload.end());
        const std::vector<uint8_t> end = test::Words({ 0u, 0u });
        out.insert(out.end(), end.begin(), end.end());
        return out;
    }

    // A file as Wow-64.exe 5.4.8 writes it, with one record.
    std::vector<uint8_t> MopFile(const mpq::WdbCache& cache, uint64_t entry, std::span<const uint8_t> body, uint32_t build = mpq::kMopBuild)
    {
        std::vector<uint8_t> out = test::Words({ cache.magic, build, 0x656E5553u, cache.recordSize, cache.version, 5u });
        test::PutLe(out, entry, cache.keyBytes);
        test::PutLe(out, body.size(), 4);
        out.insert(out.end(), body.begin(), body.end());
        test::PutLe(out, 0, cache.keyBytes + 4);
        return out;
    }

    // { value, bits } packed most significant bit first into whole bytes.
    std::vector<uint8_t> PackedBits(const std::vector<std::pair<uint32_t, uint32_t>>& fields)
    {
        std::vector<uint8_t> out;
        uint64_t bit = 0;
        for (const auto& [value, bits] : fields)
            for (uint32_t i = bits; i-- > 0; ++bit)
            {
                if (bit % 8 == 0)
                    out.push_back(0);
                out.back() |= (uint8_t)(((value >> i) & 1) << (7 - bit % 8));
            }
        return out;
    }

    void PutFloat(std::vector<uint8_t>& bytes, float value)
    {
        test::PutLe(bytes, std::bit_cast<uint32_t>(value), 4);
    }

    template <class T>
    T Cell(const mpq::CacheRows& read, const mpq::WdbCache& cache, std::string_view column, size_t row = 0, size_t table = 0)
    {
        return std::get<T>(read.tables.at(table).at(row).at(ColumnOf(cache, column, table)));
    }
}

BOOST_AUTO_TEST_CASE(every_cache_names_its_columns_once_with_the_entry_first)
{
    for (const mpq::ClientRelease release : { mpq::ClientRelease::Wotlk, mpq::ClientRelease::Mop })
        for (const mpq::WdbCache& cache : mpq::WdbCaches(release))
            for (const mpq::CacheTable& table : mpq::CacheTables(cache))
                BOOST_TEST_CONTEXT(table.name)
                {
                    boost::unordered_flat_set<std::string> names;
                    for (const mpq::CacheColumn& column : table.columns)
                        BOOST_TEST(names.insert(column.name).second);
                    BOOST_TEST(table.columns.front().name == "entry");
                    BOOST_TEST(mpq::FindWdbCache(release, table.name) == &cache);
                }
    BOOST_TEST(mpq::WdbCaches(mpq::ClientRelease::Wotlk).size() == 8u);
    BOOST_TEST(mpq::WdbCaches(mpq::ClientRelease::Mop).size() == 6u);
    BOOST_TEST(!mpq::FindWdbCache(mpq::ClientRelease::Mop, mpq::kItemCacheTable));
    BOOST_TEST(!mpq::FindWdbCache(mpq::ClientRelease::Wotlk, "QuestObjectiveCache"));
    BOOST_TEST(mpq::FindWdbCache(mpq::ClientRelease::Mop, "questobjectivecache") == &MopCache("QuestCache"));
}

BOOST_AUTO_TEST_CASE(item_columns_are_the_clients_field_names)
{
    boost::unordered_flat_set<std::string> names;
    for (const mpq::CacheColumn& column : ColumnsOf(ItemCache()))
        names.insert(column.name);
    for (const char* expected : { "entry", "name", "name4", "subClass", "flags_0", "flags_1", "statType_9", "damageMin_0", "damageMax_1", "damageType_0", "resistances_0", "resistances_6",
                                  "sheatheType", "description", "holidayId", "socketContent_2" })
        BOOST_TEST_CONTEXT(expected) { BOOST_TEST(names.contains(expected)); }
    for (const char* removed : { "subclass", "flags2", "dmgMin_0", "armor", "holyRes", "sheath" })
        BOOST_TEST_CONTEXT(removed) { BOOST_TEST(!names.contains(removed)); }
}

BOOST_AUTO_TEST_CASE(reads_the_items_of_a_wdb_with_absent_stats_as_zero)
{
    const mpq::CacheRows read = mpq::ReadWdbCache(ItemCache(), TestItemCache());
    BOOST_TEST(read.build == 12340u);
    BOOST_REQUIRE(read.tables.size() == 1u);
    BOOST_REQUIRE(read.tables[0].size() == 2u);
    const mpq::CacheRow& first = read.tables[0][0];
    BOOST_TEST(first.size() == ColumnsOf(ItemCache()).size());
    BOOST_TEST(std::get<std::string>(first[ColumnOf(ItemCache(), "name")]) == "Blade of Tests");
    BOOST_TEST(std::get<std::string>(first[ColumnOf(ItemCache(), "description")]) == "An item for tests.");
    BOOST_TEST(std::get<int64_t>(first[ColumnOf(ItemCache(), "statType_9")]) == 0);
}

BOOST_AUTO_TEST_CASE(a_file_the_client_would_not_load_fails_with_a_reason)
{
    BOOST_TEST(DecodeError(ItemCache(), std::vector<uint8_t>(64, 1)) == "the file does not start with the magic of itemcache.wdb");
    BOOST_TEST(DecodeError(ItemCache(), test::Words({ ItemCache().magic, 12340u })) == "the file is cut short");
    BOOST_TEST(DecodeError(ItemCache(), OneRecord(ItemCache().magic, 0, 0, 1, {})) == "record size 0 and version 0, the client loads 516 and 5");

    const mpq::WdbCache& pages = *mpq::FindWdbCache(mpq::ClientRelease::Wotlk, "PageTextCache");
    const std::vector<uint8_t> page{ 'H', 'i', 0, 7, 0, 0, 0 };
    const mpq::CacheRows read = mpq::ReadWdbCache(pages, OneRecord(pages.magic, pages.recordSize, pages.version, 5, page));
    BOOST_REQUIRE(read.tables[0].size() == 1u);
    BOOST_TEST(std::get<std::string>(read.tables[0][0][1]) == "Hi");
    BOOST_TEST(std::get<int64_t>(read.tables[0][0][2]) == 7);
    BOOST_TEST(mpq::ReadWdbCache(pages, OneRecord(pages.magic, pages.recordSize, pages.version, 5, page, 11159)).tables[0].size() == 1u);

    const std::vector<uint8_t> longer{ 'H', 'i', 0, 7, 0, 0, 0, 9 };
    BOOST_TEST(DecodeError(pages, OneRecord(pages.magic, pages.recordSize, pages.version, 5, longer)) == "the record of entry 5 has 8 bytes, its fields take 7");
    const std::vector<uint8_t> unended{ 'H', 'i' };
    BOOST_TEST(DecodeError(pages, OneRecord(pages.magic, pages.recordSize, pages.version, 5, unended)) == "a string runs past the end of its record");
    std::vector<uint8_t> cut = OneRecord(pages.magic, pages.recordSize, pages.version, 5, page);
    cut.resize(cut.size() - 12);
    BOOST_TEST(DecodeError(pages, cut) == "the record of entry 5 points past the end of the file");
}

BOOST_AUTO_TEST_CASE(more_stats_than_the_client_keeps_fail)
{
    constexpr size_t kFirstPayload = 24 + 8;
    constexpr size_t kStatsCount = 3 * 4 + sizeof("Blade of Tests") + 3 + 21 * 4;
    std::vector<uint8_t> bytes = TestItemCache();
    BOOST_REQUIRE(bytes[kFirstPayload + kStatsCount] == 2);
    bytes[kFirstPayload + kStatsCount] = 11;
    BOOST_TEST(DecodeError(ItemCache(), bytes) == "11 statType of entry 1000, at most 10");
}

namespace
{
    // Bit lengths of title, titleAlt, cursorName with the leader bit, then of name_i and nameAlt_i; each length counts the NUL.
    std::vector<uint8_t> MopCreature(uint32_t titleLength, std::string_view title)
    {
        std::vector<std::pair<uint32_t, uint32_t>> bits{ { titleLength, 11 }, { 1, 11 }, { 0, 6 }, { 1, 1 }, { 6, 11 }, { 0, 11 } };
        for (int i = 1; i < 4; ++i)
            bits.insert(bits.end(), { { 1, 11 }, { 0, 11 } });
        std::vector<uint8_t> body = PackedBits(bits);
        test::PutText(body, std::string_view("Roach", 6));
        for (const uint32_t value : { 1u, 2u, 8u, 0u, 1u, 0u, 0u, 2177u, 0u, 0u, 0u })
            test::PutLe(body, value, 4);
        PutFloat(body, 0.25f);
        PutFloat(body, 1.0f);
        for (const uint32_t value : { 2u, 100u, 3u })
            test::PutLe(body, value, 4);
        test::PutText(body, title);
        for (const uint32_t value : { 57987u, 12u })
            test::PutLe(body, value, 4);
        return body;
    }
}

BOOST_AUTO_TEST_CASE(a_548_creature_measures_its_strings_in_bits_and_counts_their_nul)
{
    const mpq::WdbCache& creatures = MopCache("CreatureCache");
    BOOST_TEST(PackedBits({ { 1, 1 }, { 0x401, 11 } }) == std::vector<uint8_t>({ 0xC0, 0x10 }), boost::test_tools::per_element());
    BOOST_REQUIRE(MopCreature(6, std::string_view("Chief", 6)).size() == 15u + 6 + 11 * 4 + 2 * 4 + 3 * 4 + 6 + 2 * 4);

    const mpq::CacheRows read = mpq::ReadWdbCache(creatures, MopFile(creatures, 48956, MopCreature(6, std::string_view("Chief", 6))));
    BOOST_TEST(read.build == mpq::kMopBuild);
    BOOST_REQUIRE(read.tables.size() == 1u);
    BOOST_REQUIRE(read.tables[0].size() == 1u);
    BOOST_TEST(Cell<int64_t>(read, creatures, "entry") == 48956);
    BOOST_TEST(Cell<std::string>(read, creatures, "name_0") == "Roach");
    BOOST_TEST(Cell<std::string>(read, creatures, "name_3") == "");
    BOOST_TEST(Cell<std::string>(read, creatures, "title") == "Chief");
    BOOST_TEST(Cell<std::string>(read, creatures, "titleAlt") == "");
    BOOST_TEST(Cell<int64_t>(read, creatures, "racialLeader") == 1);
    BOOST_TEST(Cell<int64_t>(read, creatures, "typeFlags_1") == 2);
    BOOST_TEST(Cell<int64_t>(read, creatures, "creatureType") == 8);
    BOOST_TEST(Cell<int64_t>(read, creatures, "classification") == 1);
    BOOST_TEST(Cell<int64_t>(read, creatures, "creatureDisplayId_0") == 2177);
    BOOST_TEST(Cell<float>(read, creatures, "hpMulti") == 0.25f);
    BOOST_TEST(Cell<int64_t>(read, creatures, "movementInfoId") == 100);
    BOOST_TEST(Cell<int64_t>(read, creatures, "requiredExpansion") == 3);
    BOOST_TEST(Cell<std::string>(read, creatures, "questItems") == "[57987,12]");

    BOOST_TEST(mpq::ReadWdbCache(creatures, MopFile(creatures, 1, MopCreature(0, ""))).tables[0].size() == 1u);
    BOOST_TEST(DecodeError(creatures, MopFile(creatures, 1, MopCreature(6, "Chiefs"))) == "a string does not end with the NUL its length counts");
    BOOST_TEST(DecodeError(creatures, MopFile(creatures, 1, MopCreature(0x401, ""))) == "title of entry 1 takes 1025 bytes, at most 1024");
}

BOOST_AUTO_TEST_CASE(a_548_game_object_counts_its_quest_items_in_a_byte)
{
    const mpq::WdbCache& objects = MopCache("GameObjectCache");
    const auto body = [](uint8_t questItems) {
        std::vector<uint8_t> out = test::Words({ 3u, 269u });
        test::PutText(out, std::string_view("Peacebloom\0\0\0\0\0\0\0", 17));
        std::vector<uint32_t> data(32);
        data[1] = 1415;
        const std::vector<uint8_t> dwords = test::Words(data);
        out.insert(out.end(), dwords.begin(), dwords.end());
        PutFloat(out, 0.5f);
        out.push_back(questItems);
        for (uint8_t i = 0; i < questItems; ++i)
            test::PutLe(out, 57764u + i, 4);
        test::PutLe(out, 7, 4);
        return out;
    };
    const mpq::CacheRows read = mpq::ReadWdbCache(objects, MopFile(objects, 1618, body(1)));
    BOOST_TEST(Cell<int64_t>(read, objects, "type") == 3);
    BOOST_TEST(Cell<std::string>(read, objects, "name_0") == "Peacebloom");
    BOOST_TEST(Cell<std::string>(read, objects, "field_18") == "");
    BOOST_TEST(Cell<int64_t>(read, objects, "data_1") == 1415);
    BOOST_TEST(Cell<float>(read, objects, "size") == 0.5f);
    BOOST_TEST(Cell<std::string>(read, objects, "questItems") == "[57764]");
    BOOST_TEST(Cell<int64_t>(read, objects, "requiredLevel") == 7);
    BOOST_TEST(Cell<std::string>(mpq::ReadWdbCache(objects, MopFile(objects, 1618, body(7))), objects, "questItems") == "[57764,57765,57766,57767,57768,57769,57770]");
}

BOOST_AUTO_TEST_CASE(a_548_npc_text_page_and_item_text)
{
    const mpq::WdbCache& npcs = MopCache("NpcCache");
    std::vector<uint8_t> npc;
    PutFloat(npc, 1.0f);
    for (int i = 1; i < 8; ++i)
        PutFloat(npc, 0.0f);
    const std::vector<uint8_t> broadcast = test::Words({ 5000u, 0u, 0u, 0u, 0u, 0u, 0u, 5007u });
    npc.insert(npc.end(), broadcast.begin(), broadcast.end());
    const mpq::CacheRows texts = mpq::ReadWdbCache(npcs, MopFile(npcs, 1, npc));
    BOOST_TEST(Cell<float>(texts, npcs, "probability_0") == 1.0f);
    BOOST_TEST(Cell<int64_t>(texts, npcs, "broadcastTextId_7") == 5007);

    const mpq::WdbCache& pages = MopCache("PageTextCache");
    const auto page = [](uint32_t length, std::string_view text) {
        std::vector<uint8_t> out = test::Words({ 5u, 6u });
        const std::vector<uint8_t> bits = PackedBits({ { length, 12 } });
        out.insert(out.end(), bits.begin(), bits.end());
        test::PutText(out, text);
        return out;
    };
    BOOST_TEST(page(2, "Hi") == std::vector<uint8_t>({ 5, 0, 0, 0, 6, 0, 0, 0, 0x00, 0x20, 'H', 'i' }), boost::test_tools::per_element());
    const mpq::CacheRows read = mpq::ReadWdbCache(pages, MopFile(pages, 5, page(2, "Hi")));
    BOOST_TEST(Cell<int64_t>(read, pages, "pageTextId") == 5);
    BOOST_TEST(Cell<int64_t>(read, pages, "nextPageId") == 6);
    BOOST_TEST(Cell<std::string>(read, pages, "text") == "Hi");
    BOOST_TEST(mpq::ReadWdbCache(pages, MopFile(pages, 5, page(0xFA0, std::string(0xFA0, 'x')))).tables[0].size() == 1u);
    BOOST_TEST(DecodeError(pages, MopFile(pages, 5, page(0xFA1, std::string(0xFA1, 'x')))) == "text of entry 5 takes 4001 bytes, at most 4000");
    BOOST_TEST(DecodeError(pages, MopFile(pages, 5, page(3, "Hi"))) == "a string runs past the end of its record");

    const mpq::WdbCache& letters = MopCache("ItemTextCache");
    const mpq::CacheRows letter = mpq::ReadWdbCache(letters, MopFile(letters, 0x100000002ull, test::TextBytes(std::string_view("Letter", 7))));
    BOOST_TEST(Cell<int64_t>(letter, letters, "entry") == 0x100000002ll);
    BOOST_TEST(Cell<std::string>(letter, letters, "text") == "Letter");
}

BOOST_AUTO_TEST_CASE(a_548_quest_puts_its_objectives_in_a_table_of_their_own)
{
    const mpq::WdbCache& quests = MopCache("QuestCache");
    std::vector<uint32_t> dwords(91);
    dwords[0] = 27670;
    dwords[6] = 2;
    dwords[10] = 15;
    dwords[16] = std::bit_cast<uint32_t>(1.5f);
    dwords[18] = 8;
    dwords[36] = 5000;
    dwords[38] = 77;
    dwords[63] = 9;
    dwords[90] = 4;
    std::vector<uint8_t> body = test::Words(dwords);
    test::PutLe(body, 2, 4);
    const std::vector<uint8_t> first = test::Words({ 100u });
    body.insert(body.end(), first.begin(), first.end());
    body.insert(body.end(), { 0, 1 });
    const std::vector<uint8_t> firstRest = test::Words({ 46363u, 6u, 0u, 0u });
    body.insert(body.end(), firstRest.begin(), firstRest.end());
    body.push_back(0);
    const std::vector<uint8_t> second = test::Words({ 101u });
    body.insert(body.end(), second.begin(), second.end());
    body.insert(body.end(), { 1, 2 });
    const std::vector<uint8_t> secondRest = test::Words({ 9u, 1u, 4u, 2u, 3045u, 3046u });
    body.insert(body.end(), secondRest.begin(), secondRest.end());
    body.push_back(4);
    test::PutText(body, "Kill");
    const std::vector<uint8_t> lengths = PackedBits({ { 11, 9 }, { 4, 12 }, { 0, 12 }, { 0, 9 }, { 0, 10 }, { 0, 8 }, { 0, 10 }, { 0, 8 }, { 5, 11 } });
    BOOST_REQUIRE(lengths.size() == 12u);
    body.insert(body.end(), lengths.begin(), lengths.end());
    test::PutText(body, "Pinned DownKillSpeak");

    const mpq::CacheRows read = mpq::ReadWdbCache(quests, MopFile(quests, 27670, body));
    BOOST_REQUIRE(read.tables.size() == 2u);
    BOOST_TEST(mpq::CacheTables(quests)[1].name == "QuestObjectiveCache");
    BOOST_REQUIRE(read.tables[0].size() == 1u);
    BOOST_TEST(Cell<int64_t>(read, quests, "questId") == 27670);
    BOOST_TEST(Cell<int64_t>(read, quests, "questType") == 2);
    BOOST_TEST(Cell<int64_t>(read, quests, "rewardMoney") == 15);
    BOOST_TEST(Cell<float>(read, quests, "field_2C_5") == 1.5f);
    BOOST_TEST(Cell<int64_t>(read, quests, "flags") == 8);
    BOOST_TEST(Cell<int64_t>(read, quests, "choiceItemId_0") == 5000);
    BOOST_TEST(Cell<int64_t>(read, quests, "choiceDisplayId_0") == 77);
    BOOST_TEST(Cell<int64_t>(read, quests, "portraitGiver") == 9);
    BOOST_TEST(Cell<int64_t>(read, quests, "field_2DEC_2") == 4);
    BOOST_TEST(Cell<int64_t>(read, quests, "objectiveCount") == 2);
    BOOST_TEST(Cell<std::string>(read, quests, "logTitle") == "Pinned Down");
    BOOST_TEST(Cell<std::string>(read, quests, "logDescription") == "Kill");
    BOOST_TEST(Cell<std::string>(read, quests, "questDescription") == "");
    BOOST_TEST(Cell<std::string>(read, quests, "completionLog") == "Speak");

    BOOST_REQUIRE(read.tables[1].size() == 2u);
    BOOST_TEST(Cell<int64_t>(read, quests, "entry", 1, 1) == 27670);
    BOOST_TEST(Cell<int64_t>(read, quests, "id", 0, 1) == 100);
    BOOST_TEST(Cell<int64_t>(read, quests, "storageIndex", 0, 1) == 1);
    BOOST_TEST(Cell<int64_t>(read, quests, "objectId", 0, 1) == 46363);
    BOOST_TEST(Cell<std::string>(read, quests, "visualEffects", 0, 1) == "[]");
    BOOST_TEST(Cell<std::string>(read, quests, "description", 0, 1) == "");
    BOOST_TEST(Cell<int64_t>(read, quests, "type", 1, 1) == 1);
    BOOST_TEST(Cell<int64_t>(read, quests, "flags", 1, 1) == 4);
    BOOST_TEST(Cell<std::string>(read, quests, "visualEffects", 1, 1) == "[3045,3046]");
    BOOST_TEST(Cell<std::string>(read, quests, "description", 1, 1) == "Kill");
}

BOOST_AUTO_TEST_CASE(a_548_cache_of_another_build_or_struct_is_dropped)
{
    const mpq::WdbCache& quests = MopCache("QuestCache");
    BOOST_TEST(DecodeError(quests, MopFile(quests, 1, {}, 18273)) == "build 18273, the client loads 18414");
    BOOST_TEST(DecodeError(quests, OneRecord(quests.magic, 10468, 3, 1, {}, mpq::kMopBuild)) == "record size 10468 and version 3, the client loads 12040 and 5");
    BOOST_TEST(DecodeError(quests, OneRecord(mpq::FourCC("WNPC"), 12040, 5, 1, {}, mpq::kMopBuild)) == "the file does not start with the magic of questcache.wdb");
    BOOST_TEST(mpq::ReadWdbCache(quests, OneRecord(quests.magic, 12040, 5, 0, {}, mpq::kMopBuild)).tables[1].empty());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(adb_caches)

namespace
{
    constexpr uint32_t kTableHash = 0x5EED1234;
    constexpr uint32_t kHotfixTime = 0x6A9106A9;
    constexpr uint32_t kAdbMagic = 0x32484357;
    constexpr std::string_view kDb2 = "DBFilesClient\\Hotfixed.db2";

    // Records of `dwords` each, without the id indexes.
    std::vector<uint8_t> Db2(uint32_t dwords, const std::vector<uint32_t>& records, std::string_view strings)
    {
        std::vector<uint8_t> out = test::Words({ mpq::kWdb2Magic, (uint32_t)records.size() / dwords, dwords, dwords * 4, (uint32_t)strings.size(), kTableHash, 18273u, 0u, 0u, 0u, 1u, 0u });
        const std::vector<uint8_t> body = test::Words(records);
        out.insert(out.end(), body.begin(), body.end());
        test::PutText(out, strings);
        return out;
    }

    using AdbHead = std::array<uint32_t, 12>;

    AdbHead HeadOf(uint32_t rows, uint32_t recordSize, size_t stringSize)
    {
        return { kAdbMagic, rows, 2u, recordSize, (uint32_t)stringSize, kTableHash, 18273u, kHotfixTime, 0u, 0u, 1u, 0u };
    }

    std::vector<uint8_t> AdbOf(const AdbHead& head, const std::vector<uint32_t>& records, std::string_view strings)
    {
        std::vector<uint8_t> out = test::Words(std::vector<uint32_t>(head.begin(), head.end()));
        const std::vector<uint8_t> body = test::Words(records);
        out.insert(out.end(), body.begin(), body.end());
        test::PutText(out, strings);
        return out;
    }

    constexpr std::string_view kAdbStrings{ "\0deux\0five\0", 11 };
    const std::vector<uint32_t> kAdbRecords{ 2, 1, 5, 6 };

    std::function<void(mpq::MpqArchive&)> WithTable()
    {
        return [](mpq::MpqArchive& archive) {
            archive.AddFile({ kDb2 }, mpq::MemoryContent(Db2(2, { 1, 1, 2, 5 }, std::string_view("\0one\0two\0", 9))), mpq::ParseMethod("zlib"), 0);
        };
    }

    // A 5.4.8 client whose misc.MPQ has Hotfixed.db2 with "one" and "two", its Hotfix.tbl stamped kHotfixTime.
    struct HotfixedClient
    {
        mop_file_system::MopClient client{ { { "Data\\world.MPQ", mop_file_system::Nothing }, { "Data\\misc.MPQ", WithTable() }, { "Data\\enUS\\locale-enUS.MPQ", mop_file_system::Nothing } } };

        HotfixedClient()
        {
            fs::create_directories(Adb().parent_path());
            test::WriteDisk(Hotfix(), test::Words({ 0x48544658u, 1u, kHotfixTime, mpq::kMopBuild }));
        }

        fs::path Root() const { return client.Root(); }
        fs::path Hotfix() const { return Root() / "Cache" / "ADB" / "Hotfix.tbl"; }
        fs::path Adb() const { return Root() / "Cache" / "ADB" / "enUS" / "Hotfixed.adb"; }
    };

    // id:name of each row of Hotfixed as DbcSet loads it.
    std::string Rows(const mpq::GameFileSystem& gfs)
    {
        mpq::DbcSet set(gfs);
        std::string error;
        const mpq::DbcSet::Table* table = set.Get("Hotfixed", &error);
        BOOST_REQUIRE_MESSAGE(table, error);
        std::string out;
        for (uint32_t row = 0; row < table->file.RecordCount(); ++row)
            out += fmt::format("{}{}:{}", out.empty() ? "" : "|", table->Int(row, 0), table->Text(row, 1));
        return out;
    }

    std::string Rows(const fs::path& root)
    {
        mpq::GameFileSystem gfs;
        BOOST_REQUIRE(gfs.Open(root));
        return Rows(gfs);
    }
}

BOOST_AUTO_TEST_CASE(a_row_of_a_known_id_takes_its_place_the_others_are_added_with_their_strings)
{
    const HotfixedClient hotfixed;
    BOOST_TEST(Rows(hotfixed.Root()) == "1:one|2:two");
    test::WriteDisk(hotfixed.Adb(), AdbOf(HeadOf(2, 8, kAdbStrings.size()), kAdbRecords, kAdbStrings));
    BOOST_TEST(Rows(hotfixed.Root()) == "1:one|2:deux|5:five");

    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(hotfixed.Root()));
    mpq::DbcSet set(gfs);
    const mpq::DbcSet::Table* table = set.Get("Hotfixed");
    BOOST_REQUIRE(table);
    BOOST_TEST(table->Row(5).value_or(0) == 2u);
    BOOST_TEST(table->file.StringBlockSize() == 9u + 11u);

    mpq::DbcDatabase db(gfs, fs::path(), mpq::SpellText::Branch::Both);
    mpq::SqlResult res;
    std::string error;
    BOOST_REQUIRE_MESSAGE(db.Query("SELECT rows, source FROM dbc_tables WHERE name = 'Hotfixed'", res, error), error);
    BOOST_REQUIRE(res.rows.size() == 1u);
    BOOST_TEST(res.rows[0][0] == "3");
    BOOST_TEST(res.rows[0][1] == "Data\\misc.MPQ + Cache\\ADB\\enUS\\Hotfixed.adb (2 rows)");
    BOOST_REQUIRE_MESSAGE(db.Query("SELECT field_1 FROM Hotfixed WHERE field_0 = 5", res, error), error);
    BOOST_TEST(res.rows.at(0).at(0) == "five");
}

BOOST_AUTO_TEST_CASE(the_layout_tells_which_cells_point_into_the_adb_strings)
{
    mpq::DbcFile file;
    BOOST_REQUIRE(file.Load(Db2(2, { 1, 0 }, std::string_view("\0", 1))));
    const mpq::AdbCache adb{ "Cache\\ADB\\enUS\\Hotfixed.adb", 1, test::Words({ 7, 1 }), test::TextBytes(std::string_view("\0seven\0", 7)) };
    const std::vector<mpq::FlatColumn> columns{ { "id", mpq::ColType::Int, 0, 0 }, { "name", mpq::ColType::String, 1, 4 } };
    mpq::MergeAdbCache(adb, file, columns);
    BOOST_REQUIRE(file.RecordCount() == 2u);
    BOOST_TEST(file.GetInt(1, 0) == 7);
    BOOST_TEST(file.GetString(1, 1) == "seven");
    BOOST_TEST(file.GetString(0, 1) == "");

    mpq::DbcFile guessed;
    BOOST_REQUIRE(guessed.Load(Db2(2, { 1, 0 }, std::string_view("\0", 1))));
    mpq::MergeAdbCache(adb, guessed, mpq::FlattenLayout(guessed, {}));
    BOOST_TEST(guessed.GetUInt(1, 1) == 1u);
    BOOST_TEST(mpq::WithAdbSource("Data\\misc.MPQ", adb) == "Data\\misc.MPQ + Cache\\ADB\\enUS\\Hotfixed.adb (1 row)");
    BOOST_TEST(mpq::WithAdbSource("Data\\misc.MPQ", std::nullopt) == "Data\\misc.MPQ");
}

BOOST_AUTO_TEST_CASE(an_adb_the_client_would_drop_changes_nothing)
{
    const HotfixedClient hotfixed;
    const auto dropped = [&](const char* why, const std::vector<uint8_t>& adb) {
        BOOST_TEST_CONTEXT(why)
        {
            test::WriteDisk(hotfixed.Adb(), adb);
            BOOST_TEST(Rows(hotfixed.Root()) == "1:one|2:two");
        }
    };
    const auto withHead = [&](size_t field, uint32_t value) {
        AdbHead head = HeadOf(2, 8, kAdbStrings.size());
        head[field] = value;
        return AdbOf(head, kAdbRecords, kAdbStrings);
    };
    dropped("magic", withHead(0, mpq::kWdb2Magic));
    dropped("no rows", AdbOf(HeadOf(0, 8, kAdbStrings.size()), {}, kAdbStrings));
    dropped("record size", AdbOf(HeadOf(2, 12, kAdbStrings.size()), { 2, 1, 0, 5, 6, 0 }, kAdbStrings));
    dropped("table hash", withHead(5, kTableHash + 1));
    dropped("build", withHead(6, mpq::kMopBuild));
    dropped("timestamp", withHead(7, kHotfixTime + 1));
    dropped("locale", withHead(10, 1u << 8));
    std::vector<uint8_t> longer = AdbOf(HeadOf(2, 8, kAdbStrings.size()), kAdbRecords, kAdbStrings);
    longer.push_back(0);
    dropped("file size", longer);
}

BOOST_AUTO_TEST_CASE(a_hotfix_table_without_a_timestamp_takes_any)
{
    const HotfixedClient hotfixed;
    AdbHead head = HeadOf(2, 8, kAdbStrings.size());
    head[7] = 1;
    head[10] = 1u << 8 | 1;
    test::WriteDisk(hotfixed.Adb(), AdbOf(head, kAdbRecords, kAdbStrings));
    test::WriteDisk(hotfixed.Hotfix(), test::Words({ 0x48544658u, 1u, 0u, mpq::kMopBuild }));
    BOOST_TEST(Rows(hotfixed.Root()) == "1:one|2:deux|5:five");
}

// DBClient__LoadAll keeps 0xFFFFFFFF as the timestamp without a Hotfix.tbl of version 1 and build 18414.
BOOST_AUTO_TEST_CASE(without_a_hotfix_table_only_an_unstamped_adb_is_taken)
{
    const HotfixedClient hotfixed;
    test::WriteDisk(hotfixed.Adb(), AdbOf(HeadOf(2, 8, kAdbStrings.size()), kAdbRecords, kAdbStrings));
    for (const std::vector<uint8_t>& table : { test::Words({ 0x48544658u, 2u, kHotfixTime, mpq::kMopBuild }), test::Words({ 0x48544658u, 1u, kHotfixTime, 18273u }) })
    {
        test::WriteDisk(hotfixed.Hotfix(), table);
        BOOST_TEST(Rows(hotfixed.Root()) == "1:one|2:two");
    }
    fs::remove(hotfixed.Hotfix());
    BOOST_TEST(Rows(hotfixed.Root()) == "1:one|2:two");
    AdbHead unstamped = HeadOf(2, 8, kAdbStrings.size());
    unstamped[7] = 0xFFFFFFFF;
    test::WriteDisk(hotfixed.Adb(), AdbOf(unstamped, kAdbRecords, kAdbStrings));
    BOOST_TEST(Rows(hotfixed.Root()) == "1:one|2:deux|5:five");
}

BOOST_AUTO_TEST_CASE(an_archive_alone_and_a_335_client_never_read_adb)
{
    const HotfixedClient hotfixed;
    test::WriteDisk(hotfixed.Adb(), AdbOf(HeadOf(2, 8, kAdbStrings.size()), kAdbRecords, kAdbStrings));
    mpq::GameFileSystem alone;
    alone.OpenArchive({ hotfixed.Root() / "Data" / "misc.MPQ" });
    BOOST_TEST(Rows(alone) == "1:one|2:two");

    const mop_file_system::MopClient wotlk({ { "Data\\common.MPQ", WithTable() }, { "Data\\enUS\\locale-enUS.MPQ", mop_file_system::Nothing } });
    fs::create_directories(wotlk.Root() / "Cache" / "ADB" / "enUS");
    test::WriteDisk(wotlk.Root() / "Cache" / "ADB" / "enUS" / "Hotfixed.adb", AdbOf(HeadOf(2, 8, kAdbStrings.size()), kAdbRecords, kAdbStrings));
    mpq::GameFileSystem gfs;
    BOOST_REQUIRE(gfs.Open(wotlk.Root()));
    BOOST_REQUIRE((gfs.Release() == mpq::ClientRelease::Wotlk));
    BOOST_TEST(Rows(gfs) == "1:one|2:two");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(json_values)

BOOST_AUTO_TEST_CASE(sql_cells_keep_their_type)
{
    BOOST_TEST(mpq::SqlCellJson("12", mpq::CellKind::Integer).get<int>() == 12);
    BOOST_TEST(mpq::SqlCellJson("1.5", mpq::CellKind::Float).get<double>() == 1.5);
    BOOST_TEST(mpq::SqlCellJson("x", mpq::CellKind::Text).get<std::string>() == "x");
    BOOST_TEST(mpq::SqlCellJson("NULL", mpq::CellKind::Null).is_null());
    BOOST_TEST(mpq::SqlCellJson("inf", mpq::CellKind::Float).is_string());
}

BOOST_AUTO_TEST_CASE(repeated_columns_are_not_lost)
{
    mpq::SqlResult res;
    res.columns = { "id", "id" };
    res.rows = { { "1", "2" } };
    res.kinds = { { mpq::CellKind::Integer, mpq::CellKind::Integer } };
    const mpq::json row = mpq::SqlRowJson(res, 0);
    BOOST_TEST(row["id"].get<int>() == 1);
    BOOST_TEST(row["id_1"].get<int>() == 2);
}

BOOST_AUTO_TEST_CASE(dump_survives_invalid_utf8)
{
    const mpq::json value = { { "text", std::string("a\xFF") } };
    BOOST_TEST(mpq::DumpJson(value).find("\"text\"") != std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()
