#include "TestClient.h"

#include <MpqCore/DbcDatabase.h>
#include <MpqCore/Strings.h>

#include <boost/test/unit_test.hpp>

namespace fs = std::filesystem;
using namespace test;

namespace
{
    struct DatabaseFixture
    {
        mpq::GameFileSystem gfs;
        std::unique_ptr<mpq::DbcDatabase> db;

        explicit DatabaseFixture(const fs::path& root = TestClient::Get().Root())
        {
            gfs.Open(root);
            db = std::make_unique<mpq::DbcDatabase>(gfs, fs::path(), mpq::SpellText::Branch::Both);
        }

        mpq::SqlResult Rows(const std::string& sql)
        {
            mpq::SqlResult res;
            std::string error;
            const bool ok = db->Query(sql, res, error);
            BOOST_REQUIRE_MESSAGE(ok, sql + ": " + error);
            return res;
        }

        std::string Value(const std::string& sql)
        {
            const mpq::SqlResult res = Rows(sql);
            BOOST_REQUIRE_MESSAGE(!res.rows.empty() && !res.rows[0].empty(), sql + ": no rows");
            return res.rows[0][0];
        }

        std::string Error(const std::string& sql)
        {
            mpq::SqlResult res;
            std::string error;
            BOOST_TEST_CONTEXT(sql) { BOOST_TEST(!db->Query(sql, res, error)); }
            return error;
        }
    };

    struct MopDatabaseFixture : DatabaseFixture
    {
        MopDatabaseFixture() : DatabaseFixture(MopTestClient::Get().Root()) {}

        void Expect(uint32_t spell, std::initializer_list<std::pair<const char*, const char*>> expected, mpq::SpellText::Branch branch = mpq::SpellText::Branch::Both)
        {
            for (const auto& [text, value] : expected)
                BOOST_TEST_CONTEXT(text)
                    BOOST_TEST(db->Spell().Format(spell, text, branch) == value);
        }
    };
}

BOOST_FIXTURE_TEST_SUITE(database, DatabaseFixture)

BOOST_AUTO_TEST_CASE(tables_import_on_first_reference)
{
    BOOST_TEST(db->LoadedTables().empty());
    const mpq::SqlResult first = Rows("SELECT name FROM Spell WHERE id = 133");
    BOOST_TEST(first.rows[0][0] == "Fireball");
    BOOST_TEST(first.loadedTables.size() == 1u);
    BOOST_TEST(first.loadedTables[0] == "Spell");
    BOOST_TEST(db->IsLoaded("spell"));
    BOOST_TEST(Rows("SELECT id FROM Spell").loadedTables.empty());
}

BOOST_AUTO_TEST_CASE(cells_have_sql_types)
{
    const mpq::SqlResult res = Rows("SELECT id, speed, name, NULL FROM Spell WHERE id = 133");
    BOOST_TEST((res.kinds[0][0] == mpq::CellKind::Integer));
    BOOST_TEST((res.kinds[0][1] == mpq::CellKind::Float));
    BOOST_TEST((res.kinds[0][2] == mpq::CellKind::Text));
    BOOST_TEST((res.kinds[0][3] == mpq::CellKind::Null));
    BOOST_TEST(res.rows[0][1] == "24.5");
}

BOOST_AUTO_TEST_CASE(unsigned_columns_stay_unsigned)
{
    BOOST_TEST(Value("SELECT flags FROM AnimationData WHERE id = 2") == "2147483648");
    BOOST_TEST(Value("SELECT flags FROM AnimationData WHERE id = 1") == "4294967295");
}

BOOST_AUTO_TEST_CASE(byte_packed_records_are_read_by_offset)
{
    BOOST_TEST(Value("SELECT ltOperandType_0 FROM SpellItemEnchantmentCondition") == "5");
    BOOST_TEST(Value("SELECT ltOperand_0 FROM SpellItemEnchantmentCondition") == fmt::to_string(0x12345678));
    BOOST_TEST(Value("SELECT operator_1 FROM SpellItemEnchantmentCondition") == "3");
    BOOST_TEST(Value("SELECT rtOperand_4 FROM SpellItemEnchantmentCondition") == "77");
    BOOST_TEST(Value("SELECT logic_4 FROM SpellItemEnchantmentCondition") == "2");
    BOOST_TEST(Value("SELECT classId FROM CharBaseInfo WHERE raceId = 10") == "8");
}

BOOST_AUTO_TEST_CASE(views_over_spell)
{
    BOOST_TEST(Value("SELECT basePoints FROM SpellEffects WHERE spell = 133 AND idx = 0") == Value("SELECT effectBasePoints_0 FROM Spell WHERE id = 133"));
    BOOST_TEST(Value("SELECT basePoints FROM SpellEffects WHERE spell = 133 AND idx = 0") == "13");
    BOOST_TEST(Rows("SELECT * FROM SpellEffects WHERE spell = 133").rows.size() == 1u);
    BOOST_TEST(Value("SELECT triggered FROM SpellTriggers WHERE spell = 204") == "133");
    BOOST_TEST(Value("SELECT COUNT(*) FROM SpellAffected WHERE spell = 200 AND affected = 133") == "1");
    BOOST_TEST(Value("SELECT spell FROM TalentRanks WHERE talent = 500 AND rank = 1") == "200");
    BOOST_TEST(Value("SELECT tier FROM TalentRanks WHERE talent = 500") == "1");
}

BOOST_AUTO_TEST_CASE(sql_functions)
{
    BOOST_TEST(Value("SELECT effect_name(6)") == "APPLY_AURA");
    BOOST_TEST(Value("SELECT aura_name(107)") == "ADD_FLAT_MODIFIER");
    BOOST_TEST(Value("SELECT school_mask(4)") == "FIRE");
    BOOST_TEST(Value("SELECT enum_name('aura', 108)") == "ADD_PCT_MODIFIER");
    BOOST_TEST(Value("SELECT mask_hits(1, 0, 0, 3, 0, 0)") == "1");
    BOOST_TEST(Value("SELECT mask_hits(1, 0, 0, 2, 0, 0)") == "0");
    BOOST_TEST(Value("SELECT spell_desc(133)") == "Hurls a fiery ball that causes 14 Fire damage over 8 sec.");
    BOOST_TEST(Value("SELECT spell_text(133, '$s1 of it')") == "14 of it");
    BOOST_TEST((Rows("SELECT spell_desc(999999)").kinds[0][0] == mpq::CellKind::Null));
    BOOST_TEST(Error("SELECT enum_name('nosuchset', 1)").find("unknown enum set") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(catalog_is_complete_without_importing_anything)
{
    const std::string tables = Value("SELECT COUNT(*) FROM dbc_tables");
    BOOST_TEST(tables == "17");   // 16 DBC files + ItemCache; CharVariations is deleted by a patch
    BOOST_TEST(db->LoadedTables().empty());
    const mpq::SqlResult spell = Rows("SELECT struct, rows, fields, record_size, source FROM dbc_tables WHERE name = 'spell'");
    BOOST_TEST(spell.rows[0][0] == "SpellRec");
    BOOST_TEST(spell.rows[0][1] == "15");
    BOOST_TEST(spell.rows[0][2] == "234");
    BOOST_TEST(spell.rows[0][3] == "936");
    BOOST_TEST(spell.rows[0][4] == "Data\\enUS\\locale-enUS.MPQ");

    BOOST_TEST(Value("SELECT type FROM dbc_columns WHERE tbl = 'Spell' AND name = 'speed'") == "REAL");
    BOOST_TEST(Value("SELECT name FROM dbc_columns WHERE tbl = 'Spell' AND mem_offset = 0x244") == "spellClassMask_0");
    BOOST_TEST(Value("SELECT name FROM dbc_columns WHERE tbl = 'Spell' AND mem_offset = 0x220") == "name");
    BOOST_TEST(Value("SELECT file_offset FROM dbc_columns WHERE tbl = 'Spell' AND name = 'nameSubtext'") != Value("SELECT mem_offset FROM dbc_columns WHERE tbl = 'Spell' AND name = 'nameSubtext'"));
    BOOST_TEST(Value("SELECT name FROM dbc_columns WHERE tbl = 'SpellItemEnchantmentCondition' AND file_offset = 9") == "ltOperand_0");
    BOOST_TEST(Value("SELECT COUNT(*) FROM dbc_columns WHERE tbl = 'ItemCache' AND name = 'sheatheType'") == "1");
    BOOST_TEST(db->LoadedTables().empty());

    BOOST_TEST(Value("SELECT name FROM dbc_enums WHERE enum = 'aura' AND value = 107") == "ADD_FLAT_MODIFIER");
    BOOST_TEST(Value("SELECT bit FROM dbc_enums WHERE enum = 'schoolMask' AND name = 'FIRE'") == "2");
    BOOST_TEST(Value("SELECT value FROM dbc_enums WHERE enum = 'schoolMask' AND name = 'FIRE'") == "4");
}

BOOST_AUTO_TEST_CASE(available_tables_lists_client_files)
{
    const std::vector<std::string> tables = db->AvailableTables();
    BOOST_TEST((std::find(tables.begin(), tables.end(), "Spell") != tables.end()));
    BOOST_TEST((std::find(tables.begin(), tables.end(), "ItemCache") != tables.end()));
    BOOST_TEST((std::find(tables.begin(), tables.end(), "Map") == tables.end()));
    BOOST_TEST(std::is_sorted(tables.begin(), tables.end() - 1, [](const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) < 0; }));
}

BOOST_AUTO_TEST_CASE(item_cache_is_a_table)
{
    BOOST_TEST(Value("SELECT name FROM ItemCache WHERE entry = 1000") == "Blade of Tests");
    BOOST_TEST(Value("SELECT damageMin_0 FROM ItemCache WHERE entry = 1000") == "44");
    BOOST_TEST(Value("SELECT resistances_0 FROM ItemCache WHERE entry = 1000") == "120");
    BOOST_TEST(Value("SELECT resistances_6 FROM ItemCache WHERE entry = 1000") == "7");
    BOOST_TEST(Value("SELECT itemSet FROM ItemCache WHERE entry = 1000") == "77");
    BOOST_TEST(Value("SELECT statValue_1 FROM ItemCache WHERE entry = 1000") == "20");
    BOOST_TEST(Value("SELECT holidayId FROM ItemCache WHERE entry = 1000") == "0");
}

BOOST_AUTO_TEST_CASE(unknown_names_keep_the_sqlite_message)
{
    BOOST_TEST(Error("SELECT * FROM NoSuchTable").find("no such table: NoSuchTable") == 0u);
    BOOST_TEST(Error("SELECT nosuchcolumn FROM Spell").find("no such column") != std::string::npos);
    BOOST_TEST(Error("SELEC 1").find("syntax error") != std::string::npos);
    BOOST_TEST(Error("SELECT * FROM temp.Spell").find("no such table") != std::string::npos);
    BOOST_TEST(Value("SELECT COUNT(*) FROM Spell") == "15");
}

BOOST_AUTO_TEST_CASE(a_wrong_name_gets_the_likely_right_one)
{
    BOOST_TEST(Error("SELECT stackAmount FROM Spell") == "no such column: stackAmount (did you mean: cumulativeAura?)");
    BOOST_TEST(Error("SELECT s.procFlags FROM Spell s") == "no such column: s.procFlags (did you mean: procTypeMask?)");
    BOOST_TEST(Error("SELECT tooltip, subText FROM Spell").find("auraDescription") != std::string::npos);
    BOOST_TEST(Error("SELECT effectImplicitTarget_1_2 FROM Spell").find("implicitTargetB_2") != std::string::npos);
    BOOST_TEST(Error("SELECT dmgMax_1 FROM ItemCache").find("damageMax_1") != std::string::npos);
    BOOST_TEST(Error("SELECT cumulativAura FROM Spell").find("did you mean: cumulativeAura") != std::string::npos);
    BOOST_TEST(Error("SELECT effectAuraa_2 FROM Spell").find("did you mean: effectAura_2") != std::string::npos);
    BOOST_TEST(Error("SELECT auraa FROM SpellEffects").find("aura") != std::string::npos);
    BOOST_TEST(Error("SELECT field_2 FROM SkillLineAbility") == "no such column: field_2");
    BOOST_TEST(Error("SELECT field_1 FROM SpellDuration") == "no such column: field_1");
    BOOST_TEST(Error("SELECT * FROM Spel").find("did you mean: Spell") != std::string::npos);
    BOOST_TEST(Error("SELECT school_name(4)").find("did you mean: school_mask") != std::string::npos);
    BOOST_TEST(Error("SELECT proc_flags(4)").find("proc_type_mask") != std::string::npos);
    BOOST_TEST(Error("SELECT proc_flags(4)").find("attr_flags") == std::string::npos);
    BOOST_TEST(Error("SELECT enum_name('SpellAttr0', 1)").find("sets: effect, aura, ") != std::string::npos);
    BOOST_TEST(Error("SELECT * FROM CharVariations").find("is deleted by Data\\enUS\\patch-enUS.MPQ") != std::string::npos);
    BOOST_TEST(Value("SELECT COUNT(*) FROM dbc_tables WHERE name = 'CharVariations'") == "0");
}

BOOST_AUTO_TEST_CASE(enum_names_match_what_the_values_do)
{
    BOOST_TEST(Value("SELECT target_name(3)") == "UNIT_NEARBY_ALLY");
    BOOST_TEST(Value("SELECT target_name(4)") == "UNIT_NEARBY_PARTY");
    BOOST_TEST(Value("SELECT flag_names('attributesExG', 0x800000)") == "CANT_DODGE");
    BOOST_TEST(Value("SELECT flag_names('procTypeMask', 4)") == "DONE_MELEE_AUTO_ATTACK");
    BOOST_TEST(Value("SELECT proc_type_mask(4)") == "DONE_MELEE_AUTO_ATTACK");
    BOOST_TEST(Value("SELECT flag_names('shapeshiftMask', 1)") == "CAT");
    BOOST_TEST(Value("SELECT school_mask(schoolMask) FROM Spell WHERE id = 133") == "FIRE");
    BOOST_TEST(Value("SELECT enum_name('school', 4)") == "FROST");
}

BOOST_AUTO_TEST_CASE(writes_are_refused)
{
    const std::string file = mpq::PathToUtf8(TestClient::Get().Scratch() / "vacuum.db");
    for (const std::string& sql : std::vector<std::string>{
             "DROP TABLE Spell",
             "DELETE FROM Spell",
             "UPDATE Spell SET name = 'x'",
             "INSERT INTO Spell(id) VALUES (1)",
             "CREATE TABLE t(a)",
             "CREATE VIEW v AS SELECT 1",
             "CREATE INDEX i ON Spell(name)",
             "CREATE TRIGGER tr AFTER INSERT ON Spell BEGIN SELECT 1; END",
             "ALTER TABLE Spell ADD COLUMN x",
             "DROP VIEW SpellEffects",
             "REINDEX",
             "ANALYZE",
             "ATTACH DATABASE '" + file + "' AS other",
             "PRAGMA writable_schema = 1",
             "PRAGMA journal_mode = WAL",
             "BEGIN",
             "COMMIT",
             "ROLLBACK",
             "SAVEPOINT x",
             "INSERT INTO dbc_enums VALUES ('a', 1, 'b', NULL)",
         })
    {
        Value("SELECT COUNT(*) FROM Spell");
        BOOST_TEST_CONTEXT(sql) { BOOST_TEST(Error(sql).find("read-only") == 0u); }
    }
    BOOST_TEST(Value("SELECT COUNT(*) FROM Spell") == "15");
    BOOST_TEST(Value("SELECT name FROM Spell WHERE id = 133") == "Fireball");
}

BOOST_AUTO_TEST_CASE(vacuum_cannot_write_a_file)
{
    const fs::path file = TestClient::Get().Scratch() / "vacuum-into.db";
    Error("VACUUM INTO '" + mpq::PathToUtf8(file) + "'");
    BOOST_TEST(!fs::exists(file));
    BOOST_TEST(Value("SELECT COUNT(*) FROM Spell") == "15");
}

BOOST_AUTO_TEST_CASE(temp_objects_and_batches_work)
{
    const mpq::SqlResult batch = Rows("CREATE TEMP TABLE fire AS SELECT id, name FROM Spell WHERE schoolMask = 4;"
                                      "INSERT INTO fire VALUES (1, 'x');"
                                      "UPDATE fire SET name = 'y' WHERE id = 1;"
                                      "DELETE FROM fire WHERE id = 143;"
                                      "CREATE INDEX temp.fire_id ON fire(id);"
                                      "CREATE TEMP VIEW fire2 AS SELECT id FROM fire WHERE id > 1;"
                                      "SELECT id FROM fire2");
    BOOST_REQUIRE(batch.rows.size() == 1u);
    BOOST_TEST(batch.rows[0][0] == "133");
    Rows("DROP VIEW fire2; DROP TABLE fire");
    BOOST_TEST(Error("SELECT * FROM fire").find("no such table") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(informational_pragmas_work)
{
    const mpq::SqlResult described = Rows("PRAGMA table_info(Spell)");
    BOOST_TEST(described.rows.size() > 100u);
    BOOST_TEST(described.loadedTables.size() == 1u);
    BOOST_TEST(Rows("PRAGMA table_info(dbc_enums)").rows.size() == 4u);
    BOOST_TEST(Rows("PRAGMA table_info(NoSuchTable)").rows.empty());
    BOOST_TEST(Value("SELECT COUNT(*) FROM pragma_table_info('Spell') WHERE name = 'name'") == "1");
    BOOST_TEST(Value("SELECT name FROM sqlite_master WHERE type = 'view' AND name = 'SpellEffects'") == "SpellEffects");
    BOOST_TEST(Rows("EXPLAIN QUERY PLAN SELECT * FROM Spell WHERE id = 133").rows.size() >= 1u);
}

BOOST_AUTO_TEST_CASE(the_schema_is_whole_on_a_cold_database)
{
    const auto cold = [&] { db = std::make_unique<mpq::DbcDatabase>(gfs, fs::path(), mpq::SpellText::Branch::Both); };

    const std::pair<const char*, const char*> answers[] = {
        { "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table'", "20" },   // 16 DBC files, ItemCache, 3 catalogs
        { "SELECT COUNT(*) FROM sqlite_schema WHERE type = 'table'", "20" },
        { "SELECT COUNT(*) FROM main.sqlite_master WHERE name = 'Spell'", "1" },
        { "SELECT COUNT(*) FROM pragma_table_info('Spell') WHERE name = 'name'", "1" },
        { "SELECT COUNT(*) FROM PRAGMA_TABLE_XINFO('Spell') WHERE name = 'name'", "1" },
        { "SELECT COUNT(*) FROM pragma_table_info('spell')", "170" },
        { "SELECT COUNT(*) FROM pragma_table_info('dbc_enums')", "4" },
        { "SELECT COUNT(*) FROM pragma_table_info('SpellEffects') WHERE name = 'spell'", "1" },
        { "SELECT COUNT(*) FROM pragma_table_list WHERE name = 'Spell'", "1" },
        { "SELECT COUNT(*) FROM pragma_index_list('Spell')", "3" },
        { "SELECT COUNT(*) FROM pragma_index_info('Spell_id')", "1" },
        { "SELECT COUNT(*) FROM pragma_index_xinfo('Spell_id') WHERE name = 'id'", "1" },
        { "CREATE TEMP VIEW names AS SELECT name FROM sqlite_schema; SELECT COUNT(*) FROM names WHERE name = 'Spell'", "1" },
    };
    for (const auto& [sql, answer] : answers)
        BOOST_TEST_CONTEXT(sql)
        {
            cold();
            BOOST_TEST(Value(sql) == answer);
        }

    for (const char* sql : { "SELECT COUNT(*) FROM sqlite_schema", "SELECT 1 FROM pragma_table_list LIMIT 1", "PRAGMA table_list" })
        BOOST_TEST_CONTEXT(sql)
        {
            cold();
            BOOST_TEST(Rows(sql).loadedTables.size() == 17u);
            BOOST_TEST(db->IsLoaded("Spell"));
            BOOST_TEST(Rows(sql).loadedTables.empty());
        }

    cold();
    const mpq::SqlResult listed = Rows("PRAGMA table_list");
    BOOST_TEST((std::any_of(listed.rows.begin(), listed.rows.end(), [](const std::vector<std::string>& row) { return row[1] == "Spell"; })));
    cold();
    BOOST_TEST(Rows("PRAGMA index_info(Spell_id)").rows.size() == 1u);
}

BOOST_AUTO_TEST_CASE(a_pragma_on_one_table_imports_that_table)
{
    const std::pair<const char*, size_t> answers[] = { { "PRAGMA index_list(Spell)", 3 }, { "PRAGMA table_xinfo(spell)", 170 }, { "PRAGMA table_list(Spell)", 1 }, { "PRAGMA main.index_list(Spell)", 3 }, { "PRAGMA foreign_key_list(Spell)", 0 } };
    for (const auto& [sql, rows] : answers)
        BOOST_TEST_CONTEXT(sql)
        {
            db = std::make_unique<mpq::DbcDatabase>(gfs, fs::path(), mpq::SpellText::Branch::Both);
            BOOST_TEST(Rows(sql).rows.size() == rows);
            BOOST_TEST(db->LoadedTables().size() == 1u);
        }
}

BOOST_AUTO_TEST_CASE(what_does_not_read_the_schema_imports_nothing)
{
    for (const char* sql : { "SELECT 1", "SELECT COUNT(*) FROM temp.sqlite_master", "SELECT COUNT(*) FROM temp.sqlite_schema", "SELECT COUNT(*) FROM sqlite_temp_schema",
                             "SELECT name FROM sqlite_temp_master", "PRAGMA function_list", "SELECT COUNT(*) FROM pragma_function_list", "PRAGMA database_list", "PRAGMA table_info(NoSuchTable)",
                             "PRAGMA index_list(NoSuchTable)", "PRAGMA table_info(dbc_enums)", "CREATE TEMP TABLE scratch(a); INSERT INTO scratch VALUES (1); DROP TABLE scratch" })
        BOOST_TEST_CONTEXT(sql)
        {
            Rows(sql);
            BOOST_TEST(db->LoadedTables().empty());
        }
}

BOOST_AUTO_TEST_CASE(id_lookups_use_an_index)
{
    Rows("SELECT id FROM Spell LIMIT 1");
    const mpq::SqlResult plan = Rows("EXPLAIN QUERY PLAN SELECT * FROM Spell WHERE id = 133");
    BOOST_TEST(plan.rows[0].back().find("USING INDEX") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(row_cap_truncates)
{
    const mpq::SqlResult all = Rows("SELECT id FROM Spell");
    BOOST_TEST(!all.truncated);
    mpq::SqlResult capped;
    std::string error;
    BOOST_REQUIRE(db->Query("SELECT id FROM Spell", capped, error, 3));
    BOOST_TEST(capped.rows.size() == 3u);
    BOOST_TEST(capped.truncated);
    BOOST_REQUIRE(capped.totalRows.has_value());
    BOOST_TEST(*capped.totalRows == all.rows.size());
    BOOST_TEST(!all.totalRows.has_value());
}

BOOST_AUTO_TEST_CASE(total_rows_counts_every_kind_of_statement)
{
    const auto total = [&](const std::string& sql) {
        mpq::SqlResult capped;
        std::string error;
        BOOST_REQUIRE_MESSAGE(db->Query(sql, capped, error, 1), error);
        BOOST_REQUIRE_MESSAGE(capped.totalRows.has_value(), sql);
        return *capped.totalRows;
    };
    const uint64_t spells = Rows("SELECT id FROM Spell").rows.size();
    for (const char* sql : { "SELECT id FROM Spell", "SELECT id FROM Spell;", "SELECT id FROM Spell ; \n", "SELECT id FROM Spell -- all of them",
                             "SELECT id FROM Spell /* left open", "SELECT 1; SELECT id FROM Spell ORDER BY name;", "WITH r AS (SELECT id FROM Spell) SELECT id, id FROM r" })
        BOOST_TEST_CONTEXT(sql) { BOOST_TEST(total(sql) == spells); }
    BOOST_TEST(total("SELECT id FROM Spell LIMIT 2") == 2u);
    BOOST_TEST(total("VALUES (1), (2), (3)") == 3u);

    for (const char* sql : { "PRAGMA table_info(Spell)", "EXPLAIN QUERY PLAN SELECT id FROM Spell UNION SELECT 1" })
        BOOST_TEST_CONTEXT(sql) { BOOST_TEST(total(sql) == Rows(sql).rows.size()); }

    BOOST_TEST(total("CREATE TEMP TABLE once(a); INSERT INTO once VALUES (1), (2), (3) RETURNING a") == 3u);
    BOOST_TEST(Value("SELECT COUNT(*) FROM once") == "3");
}

BOOST_AUTO_TEST_CASE(byte_cap_truncates_before_the_row_that_does_not_fit)
{
    const std::string sql = "SELECT 'x' AS a UNION ALL SELECT 'y' UNION ALL SELECT 'z'";
    mpq::SqlResult capped;
    std::string error;
    BOOST_REQUIRE(db->Query(sql, capped, error, 1000, 10));
    BOOST_TEST(capped.rows.size() == 1u);
    BOOST_TEST(capped.truncated);
    BOOST_TEST(*capped.totalRows == 3u);
    BOOST_REQUIRE(db->Query(sql, capped, error, 1000, 9));
    BOOST_TEST(capped.rows.empty());
    BOOST_TEST(capped.truncated);
    BOOST_REQUIRE(db->Query(sql, capped, error, 1000, 22));
    BOOST_TEST(capped.rows.size() == 3u);
    BOOST_TEST(!capped.truncated);
}

BOOST_AUTO_TEST_CASE(a_double_quoted_name_is_a_name_and_never_a_string)
{
    BOOST_TEST(Value("SELECT \"id\" FROM Spell WHERE id = 133") == "133");
    BOOST_TEST(Error("SELECT \"stackAmount\" FROM Spell").find("did you mean: cumulativeAura") != std::string::npos);
    BOOST_TEST(Error("SELECT id FROM Spell WHERE name = \"Fireball\"").find("should this be a string literal") != std::string::npos);
    BOOST_TEST(Value("SELECT 'stackAmount'") == "stackAmount");
}

BOOST_AUTO_TEST_CASE(rows_that_take_too_long_to_count_stay_uncounted)
{
    mpq::SqlResult endless;
    std::string error;
    BOOST_REQUIRE(db->Query("WITH RECURSIVE n(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM n) SELECT x FROM n", endless, error, 1));
    BOOST_TEST(endless.rows.size() == 1u);
    BOOST_TEST(endless.truncated);
    BOOST_TEST(!endless.totalRows.has_value());
    BOOST_TEST(Value("SELECT 1") == "1");
}

BOOST_AUTO_TEST_CASE(a_runaway_statement_is_interrupted)
{
    db->SetQueryTimeout(std::chrono::seconds(1));
    const auto start = std::chrono::steady_clock::now();
    BOOST_TEST(Error("WITH RECURSIVE n(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM n) SELECT MAX(x) FROM n").find("stopped after the 1 s limit") == 0u);
    BOOST_TEST((std::chrono::steady_clock::now() - start < std::chrono::seconds(30)));
    BOOST_TEST(Value("SELECT 1") == "1");
}

BOOST_AUTO_TEST_CASE(describe_gives_columns_and_rows)
{
    mpq::DbTableInfo info;
    std::string error;
    BOOST_REQUIRE(db->Describe("SpellDuration.dbc", info, error));
    BOOST_TEST(info.name == "SpellDuration");
    BOOST_TEST(info.structName == "SpellDurationRec");
    BOOST_TEST(info.rows == 6u);
    BOOST_TEST(info.columns.size() == 4u);
    BOOST_TEST(!db->Describe("NoSuchTable", info, error));
    BOOST_TEST(error.find("no such DBC") == 0u);
}

BOOST_AUTO_TEST_CASE(csv_quotes_what_needs_it)
{
    const mpq::SqlResult res = Rows("SELECT 'a,b;c' AS x, 1 AS y");
    const std::string csv = mpq::ToCsv(res);
    BOOST_TEST(csv.find("x") == 0u);
    BOOST_TEST(csv.find('1') != std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(spell_text)

BOOST_FIXTURE_TEST_CASE(tokens_expand, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    BOOST_TEST(text.Format(kFireball, "$s1") == "14");
    BOOST_TEST(text.Format(kFireballRank2, "$s1") == "31 to 35");
    BOOST_TEST(text.Format(kGlyphMajor, "${$m1*2}") == "10");
    BOOST_TEST(text.Format(kFireball, "$d") == "8 sec");
    BOOST_TEST(text.Format(kFireball, "$133s1 and $143s1") == "14 and 31 to 35");
    BOOST_TEST(text.Format(kFireball, "plain $ text") == "plain $ text");
    BOOST_TEST(text.Format(kFireball, "cond $?s133[a][b]", mpq::SpellText::Branch::True) == "cond a");
    BOOST_TEST(text.Format(kFireball, "cond $?s133[a][b]", mpq::SpellText::Branch::False) == "cond b");
}

BOOST_FIXTURE_TEST_CASE(points_follow_the_clients_rules, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    BOOST_TEST(text.Format(kTokens, "$s1") == "1500");
    BOOST_TEST(text.Format(kTokens, "$S1") == "1500");
    BOOST_TEST(text.Format(kTokens, "$/1000;S1") == "1.5");
    BOOST_TEST(text.Format(kTokens, "$/1000;s1") == "1");
    BOOST_TEST(text.Format(kTokens, "$*2;s1") == "3000");
    BOOST_TEST(text.Format(kTokens, "$m2") == "10");
    BOOST_TEST(text.Format(kTokens, "$M2") == "20");
    BOOST_TEST(text.Format(kTokens, "$s2") == "10 to 20");
    BOOST_TEST(text.Format(kTokens, "$/10;S2") == "1 to 2");
    BOOST_TEST(text.Format(kTokens, "$/3;S2") == "3.3 to 6.7");
    BOOST_TEST(text.Format(kTokens, "$/3;s2") == "3 to 7");
    BOOST_TEST(text.Format(kTokens, "$s3") == "10");
    BOOST_TEST(text.Format(kTokens, "$s4") == "1500");
    BOOST_TEST(text.Format(kTokens, "$s0") == "15000");
    BOOST_TEST(text.Format(kTokens, "$o1") == "4000");
    BOOST_TEST(text.Format(kTokens, "$O1") == "4000");
    BOOST_TEST(text.Format(kTokens, "$o3") == "16");
    BOOST_TEST(text.Format(kTokensOther, "$o2") == "50");
    BOOST_TEST(text.Format(kTokens, "$401s1 and $401O2") == "42 and 50");
    BOOST_TEST(text.Format(kTokens, "$99999s1") == "$s1");
    BOOST_TEST(text.Format(kTalentMod, "$s2") == "1 to 0");
    BOOST_TEST(text.Describe(kProcAura).find("value: 0 ") != std::string::npos);
}

BOOST_FIXTURE_TEST_CASE(every_letter_reads_the_clients_field, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    const std::pair<const char*, const char*> expected[] = {
        { "$t1", "3" }, { "$T1", "3" }, { "$t2", "1.50" }, { "$a1", "10" }, { "$A1", "10" }, { "$e1", "2.5" }, { "$E1", "2.5" }, { "$*2;e1", "5.0" },
        { "$f1", "0.5" }, { "$*4;F1", "2" }, { "$b1", "3" }, { "$B1", "3" }, { "$x1", "4" }, { "$X1", "4" }, { "$q1", "77" }, { "$Q1", "77" },
        { "$h", "15" }, { "$H", "15" }, { "$n", "3" }, { "$N", "3" }, { "$i", "5" }, { "$I", "5" }, { "$u", "2" }, { "$U", "2" }, { "$v", "60" }, { "$V", "60" },
        { "$c", "30" }, { "$C", "30" }, { "$p", "6" }, { "$P", "6" }, { "$r", "35" }, { "$R", "35" }, { "$r1", "35" }, { "$d", "8 sec" }, { "$D", "8 sec" }, { "$d1", "8 sec" }, { "$z", "<home>" },
        { "$k", "$k" }, { "$", "$" }, { "$$s1", "$1500" }, { "$%.", "$%." },
    };
    for (const auto& [token, value] : expected)
        BOOST_TEST_CONTEXT(token)
            BOOST_TEST(text.Format(kTokens, token) == value);
}

BOOST_FIXTURE_TEST_CASE(durations_read_as_the_client_prints_them, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    BOOST_TEST(text.Format(kFireball, "$d") == "8 sec");
    BOOST_TEST(text.Format(kRendFlesh, "$d") == "1.50 min");
    BOOST_TEST(text.Format(kHardRend, "$d") == "1 hour");
    BOOST_TEST(text.Format(kRendNpc, "$d") == "2 hrs");
    BOOST_TEST(text.Format(kRendPlayer, "$d") == "2 days");
    BOOST_TEST(text.Format(kCyrillicSpell, "$d") == "until cancelled");
    BOOST_TEST(text.Format(kRendFlesh, "${$d}") == "90");
}

BOOST_FIXTURE_TEST_CASE(plural_and_gender_choose_a_form, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    BOOST_TEST(text.Format(kTokens, "$h $lday:days;") == "15 days");
    BOOST_TEST(text.Format(kTokens, "${1} $lday:days;") == "1 day");
    BOOST_TEST(text.Format(kTokens, "$h$lonly;") == "15");
    BOOST_TEST(text.Format(kTokens, "${1} $Lday:days;") == "1 day");
    BOOST_TEST(text.Format(kTokens, "$ghis:her; and $Ghim:her;") == "his and him");
    BOOST_TEST(text.Format(kTokens, "$gno semicolon") == "$gno semicolon");
}

BOOST_FIXTURE_TEST_CASE(expressions_compute_like_the_client, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    const std::pair<const char*, const char*> expected[] = {
        { "${$m1*2}", "3000" }, { "${$m1/7}.2", "214.29" }, { "${1/3}.1", "0.3" }, { "${$M2-$m2}", "10" }, { "${$h+$n}", "18" }, { "${$i-1}", "4" }, { "${$401m1+1}", "43" },
        { "${$d}", "8" }, { "${$t1}", "3000" }, { "${$a1}.1", "10.5" }, { "${$e1}.1", "2.5" }, { "${$f1}.1", "0.5" }, { "${$b1}", "3" }, { "${$bc1}.2", "0.25" },
        { "${$x1}", "4" }, { "${$q1}", "77" }, { "${$u}", "2" }, { "${$v}", "60" }, { "${$A1}.1", "10.5" }, { "${$T1}", "3000" },
        { "${$max(1,$m2)}", "10" }, { "${$MIN(1,2)}", "1" }, { "${$cond($gt($m2,5),7,8)}", "7" }, { "${$COND($eq(1,2),7,8)}", "8" }, { "${$clamp(5,1,3)}", "3" }, { "${$clamp(0,1,3)}", "1" }, { "${$clamp(2,1,3)}", "2" },
        { "${$floor(2.7)}", "2" }, { "${$ceil(2.1)}", "3" }, { "${$abs(-2)}", "2" }, { "${$lte(1,1)}", "1" }, { "${$gte(1,2)}", "0" }, { "${$lt(1,2)}", "1" },
        { "${2^3}", "8" }, { "${-$m2}", "-10" }, { "${(1+2)*3}", "9" }, { "${7%4}", "4" }, { "${.5*4}", "2" },
    };
    for (const auto& [expression, value] : expected)
        BOOST_TEST_CONTEXT(expression)
            BOOST_TEST(text.Format(kTokens, expression) == value);
}

BOOST_FIXTURE_TEST_CASE(a_formula_over_the_character_stays_a_formula, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    BOOST_TEST(text.Format(kTokens, "${$AP*2}") == "${$AP*2}");
    BOOST_TEST(text.Format(kTokens, "${0.2*5*(($mwb+$MWB)/2+$AP/14*$mws)}") == "${1*(($mwb+$MWB)/2+$AP/14*$mws)}");
    BOOST_TEST(text.Format(kTokens, "${$cond($eq($HND,1),$m2,2)}") == "${$cond($eq($HND,1),10,2)}");
    BOOST_TEST(text.Format(kTokens, "${$m2+$SPH}.2 left") == "${10+$SPH} left");
    BOOST_TEST(text.Format(kTokens, "${-$AP}") == "${-$AP}");
    BOOST_TEST(text.Format(kTokens, "${$s1*2}") == "${$s1*2}");
    BOOST_TEST(text.Format(kTokens, "${$nosuch(1)}") == "${$nosuch(1)}");
    BOOST_TEST(text.Format(kTokens, "${$99999m1}") == "${$99999m1}");
    BOOST_TEST(text.Format(kTokens, "${1+}") == "${1+}");
    BOOST_TEST(text.Format(kTokens, "${$max(1)}") == "${$max(1)}");
}

BOOST_FIXTURE_TEST_CASE(description_variables_expand_and_compute, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    BOOST_TEST(text.Format(kTokens, "$<double>") == "3000");
    BOOST_TEST(text.Format(kTokens, "${$<double>/2}") == "1500");
    BOOST_TEST(text.Format(kTokens, "$<pick>") == "[100 | 200]");
    BOOST_TEST(text.Format(kTokens, "$<pick>", mpq::SpellText::Branch::True) == "100");
    BOOST_TEST(text.Format(kTokens, "$<pick>", mpq::SpellText::Branch::False) == "200");
    BOOST_TEST(text.Format(kTokens, "${$<pick>+1}") == "201");
    BOOST_TEST(text.Format(kTokens, "${$<pick>+1}", mpq::SpellText::Branch::True) == "101");
    BOOST_TEST(text.Format(kTokens, "$<scaled>") == "${3000+$AP}");
    BOOST_TEST(text.Format(kTokens, "$<junk>") == "$<junk>");
    BOOST_TEST(text.Format(kTokens, "$<nosuch>") == "$<nosuch>");
    BOOST_TEST(text.Format(kTokens, "${$<nosuch>+1}") == "1");
}

BOOST_FIXTURE_TEST_CASE(long_and_hostile_texts_do_not_break, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    const std::string longText(2000, 'x');
    BOOST_TEST(text.Format(kFireball, longText) == longText);
    std::string deep = "${";
    for (int i = 0; i < 5000; ++i)
        deep += "(";
    BOOST_TEST(!text.Format(kFireball, deep + "}").empty());
}

BOOST_FIXTURE_TEST_CASE(find_by_name_folds_case_in_any_language, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    BOOST_TEST(text.FindByName("FIREBALL").size() == 2u);
    BOOST_TEST(text.FindByName("fireball", 1).size() == 1u);
    BOOST_REQUIRE(text.FindByName("ОГНЕННЫЙ").size() == 1u);
    BOOST_TEST(text.FindByName("ОГНЕННЫЙ")[0].id == (uint32_t)kCyrillicSpell);
    BOOST_TEST(text.FindByName("no such spell").empty());
}

BOOST_FIXTURE_TEST_CASE(find_by_name_puts_the_closest_names_and_player_spells_first, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    const auto hits = text.FindByName("rend");
    BOOST_REQUIRE(hits.size() == 4u);
    BOOST_TEST(hits[0].id == (uint32_t)kRendPlayer);
    BOOST_TEST(hits[0].playerSpell);
    BOOST_TEST(hits[1].id == (uint32_t)kRendNpc);
    BOOST_TEST(!hits[1].playerSpell);
    BOOST_TEST(hits[2].id == (uint32_t)kRendFlesh);
    BOOST_TEST(hits[3].id == (uint32_t)kHardRend);
    BOOST_TEST(text.FindByName("rend", 1)[0].id == (uint32_t)kRendPlayer);
}

BOOST_FIXTURE_TEST_CASE(describe_names_the_values, DatabaseFixture)
{
    mpq::SpellText& text = db->Spell();
    const std::string out = text.Describe(kFireball);
    BOOST_TEST(out.find("Spell 133  Fireball  [Rank 1]") == 0u);
    BOOST_TEST(out.find("causes 14 Fire damage") != std::string::npos);
    BOOST_TEST(out.find("FIRE") != std::string::npos);
    BOOST_TEST(out.find("SCHOOL_DAMAGE") != std::string::npos);
    BOOST_TEST(out.find("Long Range") != std::string::npos);
    BOOST_TEST(out.find("Interface\\Icons\\Spell_Fire") != std::string::npos);
    BOOST_TEST(out.find("Proc Aura") != std::string::npos);
    for (const char* label : { "schoolMask: FIRE", "spellClassSet: MAGE (3)", "powerType: MANA", "effect_0: SCHOOL_DAMAGE (2)", "effectBasePoints_0: 13", "implicitTargetA_0: UNIT_TARGET_ENEMY (6)" })
        BOOST_TEST_CONTEXT(label)
            BOOST_TEST(out.find(label) != std::string::npos);
    for (const char* retired : { "stackAmount", "procFlags", "subText", "stances", "family:" })
        BOOST_TEST_CONTEXT(retired)
            BOOST_TEST(out.find(retired) == std::string::npos);

    std::string error;
    BOOST_TEST(text.Describe(424242, mpq::SpellText::Branch::Both, &error).empty());
    BOOST_TEST(error == "no spell 424242");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(spell_text_mop, MopDatabaseFixture)

BOOST_AUTO_TEST_CASE(scaling_spells_show_at_level_90_and_a_range_its_average)
{
    Expect(kMopFireball, { { "$s1", "1,500" }, { "$S1", "1,500" }, { "$m1", "1,320" }, { "$M1", "1,680" }, { "${$m1}", "1,320" }, { "${$M1-$m1}", "360" } });
    Expect(kMopCapped, { { "$s1", "1,000" } });
    Expect(kMopClassless, { { "$s1", "300" } });
    Expect(kMopItemLevel, { { "$s1", "200" } });
    Expect(kMopCombo, { { "$b1", "100" }, { "${$b1}", "100" } });
    Expect(kMopLevelPoints, { { "$s1", "41" }, { "$s2", "15" }, { "$m2", "10" }, { "$M2", "20" }, { "$/3;s2", "5.17" }, { "$/3;S2", "5.0" }, { "$/10;S2", "1.50" } });
    BOOST_TEST(*db->Spell().DescriptionText(kMopFireball, false) == "Hurls a fiery ball that causes 1,500 Fire damage.");
}

BOOST_AUTO_TEST_CASE(over_time_counts_whole_ticks_of_a_default_period)
{
    Expect(kMopDot, { { "$o1", "297" }, { "${$o1}", "297" }, { "$d", "10 sec" }, { "$t1", "3" }, { "$t2", "5.20" }, { "$o2", "49" } });
    Expect(kMopDotAtApply, { { "$o1", "396" } });
    BOOST_TEST(*db->Spell().DescriptionText(kMopDot, true) == "99 every 3 sec.");
}

BOOST_AUTO_TEST_CASE(an_effect_index_has_two_digits)
{
    Expect(kMopTokens, { { "$s1", "10" }, { "$s10", "100" }, { "$s11", "110" }, { "$s12", "10" }, { "$s1x", "10x" }, { "$s0", "100" },
                         { "${$m11}", "110" }, { "${$m}", "10" }, { "${$M3}", "30" } });
}

BOOST_AUTO_TEST_CASE(every_letter_reads_the_548_records)
{
    Expect(kMopTokens, { { "$a1", "10" }, { "$A1", "30" }, { "$e1", "2.5" }, { "$f1", "0.5" }, { "$*4;F1", "2" }, { "$x1", "4" }, { "$q1", "77" },
                         { "$h", "15" }, { "$n", "3" }, { "$u", "2" }, { "$i", "5" }, { "$v", "60" }, { "$r", "35" }, { "$d", "8 sec" }, { "$b1", "3" },
                         { "$c", "30" }, { "$p", "6" }, { "$t1", "5.20" }, { "$t2", "1.50" }, { "$k", "Frostfire" }, { "$K", "Frostfire" },
                         { "$w1", "10" }, { "$W2", "20" }, { "$j1f", "f" }, { "$z", "<home>" }, { "$y", "$y" } });
    Expect(kMopNoAuraOptions, { { "$h", "101" }, { "$k", "Unknown" }, { "$r", "0" }, { "$f1", "1.0" }, { "$s1", "0" }, { "$t1", "5.20" } });
    Expect(kMopFireball, { { "$c", "1,234" } });
}

BOOST_AUTO_TEST_CASE(expressions_follow_the_548_rules)
{
    Expect(kMopTokens, { { "${$m1*200}", "2,000" }, { "${$m1*200}.2", "2,000" }, { "${$m1/3}.2", "3.33" }, { "${-$m1*200}", "-2000" },
                         { "${$m11*11223}", "1,234,530" }, { "${1/0}", "${1/0}" }, { "${$basehp(8,90)}", "12,345" }, { "${$BASEHP(12,90)}", "0" },
                         { "${$basemp(8,90)}", "0" }, { "${$o2}", "100" }, { "${$bap}.2", "0.25" }, { "${$proccooldown}", "2" }, { "${$h}", "15" },
                         { "${$t1}", "5,200" }, { "${$d}", "8" }, { "${$a1}.1", "10.5" }, { "${$A1}", "30" }, { "${$f13}.1", "0.5" },
                         { "${$AP*2}", "${$AP*2}" }, { "${$spec+1}", "${$spec+1}" }, { "${$pctH}", "${$pctH}" }, { "${$nosuch}", "${$nosuch}" },
                         { "$<double>", "20" }, { "${$<double>+1}", "21" }, { "$<triple>", "30" } });
    Expect(kMopNoAuraOptions, { { "${$f1}", "0" } });
}

BOOST_AUTO_TEST_CASE(conditions_compare_numbers_and_leave_the_character_open)
{
    Expect(kMopTokens, { { "$?5>3[yes][no]", "yes" }, { "$?$m1=0[a][b]", "b" }, { "$?$w1>0[a][b]", "a" }, { "$?$W2=20[a][b]", "a" },
                         { "$?$w12!=0[a][b]", "b" }, { "$?s123[a][b]", "[a | b]" },
                         { "$?s123&2<1[a][b]", "b" }, { "$?s123|1<2[a][b]", "a" }, { "$?!(1>2)[a][b]", "a" }, { "$?j1f[a][b]", "b" },
                         { "$?1>2[a]?s5[b][c]", "[b | c]" }, { "$?2<>3[a][b]", "a" }, { "$?2==2[a][b]", "a" }, { "$?2!=2[a][b]", "b" },
                         { "$?3>=3[a][b]", "a" }, { "$?2<=1[a][b]", "b" }, { "$?s123[x[y]z][w]", "[x[y | w]" }, { "$?s123[a] end", "s123[a] end" },
                         { "$<pick>", "[100 | 200]" }, { "${$<pick>+1}", "201" } });
    Expect(kMopTokens, { { "$?5>3[yes][no]", "yes" }, { "$?s123[a][b]", "b" } }, mpq::SpellText::Branch::False);
    Expect(kMopTokens, { { "$?s123[a][b]", "a" }, { "${$<pick>+1}", "101" } }, mpq::SpellText::Branch::True);
}

BOOST_AUTO_TEST_CASE(links_reach_other_spells_and_drop_the_variables)
{
    Expect(kMopTokens, { { "$@spellname5001", "|cffffffffFireball|r" }, { "$@SpellName5001", "|cffffffffFireball|r" },
                         { "$@spelldesc5001", "Hurls a fiery ball that causes 1,500 Fire damage." }, { "$@spelldesc5005", "" },
                         { "$@spellaura5003", "99 every 3 sec." }, { "$@spellaura5001", "Hurls a fiery ball that causes 1,500 Fire damage." },
                         { "$@spellicon5001", "|TInterface\\Icons\\Spell_Fire:24|t" }, { "$@spelltooltip5001", "" }, { "$@class", "<class>" },
                         { "$@classspec", "<spec>" }, { "$@lootspec", "<loot spec>" }, { "$@foo", "foo" }, { "$@spellname", "" }, { "$@spellname99999", "" },
                         { "$<double> $@spelldesc5001 $<double>", "20 Hurls a fiery ball that causes 1,500 Fire damage. $<double>" } });
}

BOOST_AUTO_TEST_CASE(plural_follows_the_last_number)
{
    Expect(kMopTokens, { { "$s10 $lpoint:points;", "100 points" }, { "${1} $lday:days;", "1 day" } });
}

BOOST_AUTO_TEST_CASE(describe_names_the_548_values)
{
    mpq::SpellText& text = db->Spell();
    const std::string fireball = text.Describe(kMopFireball);
    BOOST_TEST(fireball.find("Spell 5001  Fireball\n") == 0u);
    for (const char* label : { "description: Hurls a fiery ball that causes 1,500 Fire damage.", "SchoolMask: FIRE", "SpellFamilyName: MAGE (3)", "baseLevel: 12",
                               "CastingTimeIndex: 1 (1.5 sec)", "rangeIndex: 4 \"Long Range\" 0-35 yd hostile", "SpellIconID: 185 Interface\\Icons\\Spell_Fire",
                               "ScalingClass: 8", "shown at level: 90", "Effect 0 (SpellEffect 1): SCHOOL_DAMAGE (2)", "value: 1320 to 1680",
                               "Multiplier: 1.5   RandomPointsMultiplier: 0.24", "EffectImplicitTargetA: UNIT_TARGET_ENEMY (6)",
                               "triggered by: 5005 Token Sheet (effect 2)", "SkillLineAbility: skillId 6" })
        BOOST_TEST_CONTEXT(label)
            BOOST_TEST(fireball.find(label) != std::string::npos);
    const std::string talent = text.Describe(kMopTalentMod);
    for (const char* label : { "EffectApplyAuraName: ADD_FLAT_MODIFIER (107)", "EffectMiscValue: 0 (modOp DAMAGE (0))", "affects: 1 spell(s): 5001 Fireball",
                               "Talent: TalentID 900  playerClass 8 (Mage)  Row 0  Col 1" })
        BOOST_TEST_CONTEXT(label)
            BOOST_TEST(talent.find(label) != std::string::npos);
    BOOST_TEST(text.Describe(kMopTokens).find("spellDescriptionVariableID: 5\n    $double=${$m1*2}") != std::string::npos);
    std::string error;
    BOOST_TEST(text.Describe(424242, mpq::SpellText::Branch::Both, &error).empty());
    BOOST_TEST(error == "no spell 424242");
}

BOOST_AUTO_TEST_CASE(find_by_name_reads_the_548_columns)
{
    const auto hits = db->Spell().FindByName("fireball");
    BOOST_REQUIRE(hits.size() == 2u);
    BOOST_TEST(hits[0].id == (uint32_t)kMopFireball);
    BOOST_TEST(hits[0].playerSpell);
    BOOST_TEST(hits[1].id == (uint32_t)kMopTalentMod);
    BOOST_TEST(hits[1].playerSpell);
    const auto dots = db->Spell().FindByName("Searing Dot");
    BOOST_REQUIRE(dots.size() == 2u);
    BOOST_TEST(dots[1].rank == "Instant");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_FIXTURE_TEST_SUITE(database_mop, MopDatabaseFixture)

BOOST_AUTO_TEST_CASE(views_take_difficulty_0_and_the_class_options)
{
    BOOST_TEST(Value("SELECT COUNT(*) FROM SpellEffects WHERE spell = 5005") == "11");
    BOOST_TEST(Value("SELECT basePoints FROM SpellEffects WHERE spell = 5005 AND idx = 0") == "10");
    BOOST_TEST(Value("SELECT period FROM SpellEffects WHERE spell = 5005 AND idx = 1") == "1500");
    BOOST_TEST(Value("SELECT triggered FROM SpellTriggers WHERE spell = 5005") == "5001");
    BOOST_TEST(Value("SELECT affected FROM SpellAffected WHERE spell = 5011") == "5001");
    BOOST_TEST(Value("SELECT mask3 FROM SpellEffects WHERE spell = 5011") == "0");
    BOOST_TEST(Value("SELECT COUNT(*) FROM sqlite_master WHERE name = 'TalentRanks'") == "0");
}

BOOST_AUTO_TEST_CASE(sql_functions_name_the_548_values)
{
    BOOST_TEST(Value("SELECT effect_name(179)") == "CREATE_AREATRIGGER");
    BOOST_TEST(Value("SELECT aura_name(318)") == "MASTERY");
    BOOST_TEST(Value("SELECT power_name(12)") == "CHI");
    BOOST_TEST(Value("SELECT class_mask(512)") == "MONK");
    BOOST_TEST(Value("SELECT flag_names('attr10', 128)") == "TELEPORT_PLAYER");
    BOOST_TEST(Value("SELECT flag_names('attributesExJ', 128)") == "TELEPORT_PLAYER");
    BOOST_TEST(Error("SELECT enum_name('attr11', 1)").find("attributesExJ") != std::string::npos);
    BOOST_TEST(Value("SELECT mask_hits(0, 0, 0, 4, 0, 0, 0, 6)") == "1");
    BOOST_TEST(Value("SELECT mask_hits(0, 0, 0, 4, 0, 0, 0, 2)") == "0");
    BOOST_TEST(Value("SELECT spell_desc(5001)") == "Hurls a fiery ball that causes 1,500 Fire damage.");
    BOOST_TEST(Value("SELECT spell_tooltip(5003)") == "99 every 3 sec.");
    BOOST_TEST((Rows("SELECT spell_desc(1)").kinds[0][0] == mpq::CellKind::Null));
    BOOST_TEST(Value("SELECT COUNT(*) FROM dbc_enums WHERE enum = 'attributesExJ'") == "32");
    BOOST_TEST(Value("SELECT name FROM dbc_enums WHERE enum = 'effect' AND value = 179") == "CREATE_AREATRIGGER");
}

BOOST_AUTO_TEST_SUITE_END()
