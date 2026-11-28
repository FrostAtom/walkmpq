#include "MpqCore/DbcDatabase.h"

#include "MpqCore/AdbCache.h"
#include "MpqCore/Csv.h"
#include "MpqCore/Dbc.h"
#include "MpqCore/DbcSchema.h"
#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/DbcSet.h"
#include "MpqCore/Json.h"
#include "MpqCore/SpellEnums.h"
#include "MpqCore/SpellText.h"
#include "MpqCore/Strings.h"

#include <sqlite3.h>

namespace mpq
{
    namespace
    {
        constexpr std::string_view kNoSuchTable = "no such table: ";
        constexpr std::string_view kNoSuchColumn = "no such column: ";
        constexpr std::string_view kNoSuchFunction = "no such function: ";
        constexpr int kOpsPerDeadlineCheck = 100000;
        constexpr std::chrono::seconds kRowCountBudget{ 2 };
        constexpr size_t kJsonBytesAroundARow = 2;
        constexpr const char* kReadOnlyError = "read-only: only SELECT, informational PRAGMA and TEMP tables or views are allowed";

        constexpr std::string_view kSchemaPragmas[] = { "table_info", "table_xinfo", "table_list", "index_list", "index_info", "index_xinfo", "foreign_key_list" };
        constexpr std::string_view kOtherInformationalPragmas[] = { "function_list", "pragma_list", "collation_list", "module_list", "compile_options", "database_list" };

        bool Listed(std::span<const std::string_view> names, std::string_view name)
        {
            return std::any_of(names.begin(), names.end(), [&](std::string_view listed) { return EqualsI(listed, name); });
        }

        bool IsTempDatabase(const char* name)
        {
            return name && EqualsI(name, "temp");
        }

        bool NamesAnIndex(std::string_view pragma)
        {
            return EqualsI(pragma, "index_info") || EqualsI(pragma, "index_xinfo");
        }

        // SQLite reports the table-valued form of a PRAGMA as a read of pragma_<name>; its argument shows only while the statement runs.
        bool ReadsTheSchema(std::string_view table)
        {
            constexpr std::string_view kPragmaTable = "pragma_";
            return EqualsI(table, "sqlite_master") || EqualsI(table, "sqlite_schema") ||
                   (StartsWithI(table, kPragmaTable) && Listed(kSchemaPragmas, table.substr(kPragmaTable.size())));
        }

        int ReadOnlyAuthorizer(void* sqlGuard, int action, const char* arg1, const char* arg2, const char* database, const char*)
        {
            auto& guard = *(DbcDatabase::SqlGuard*)sqlGuard;
            if (guard.internalSql)
                return SQLITE_OK;
            switch (action)
            {
            case SQLITE_READ:
                guard.readsWholeSchema |= !IsTempDatabase(database) && ReadsTheSchema(arg1);
                return SQLITE_OK;
            case SQLITE_SELECT:
            case SQLITE_FUNCTION:
            case SQLITE_RECURSIVE:
            case SQLITE_CREATE_TEMP_TABLE:
            case SQLITE_CREATE_TEMP_VIEW:
            case SQLITE_CREATE_TEMP_INDEX:
            case SQLITE_CREATE_TEMP_TRIGGER:
            case SQLITE_DROP_TEMP_TABLE:
            case SQLITE_DROP_TEMP_VIEW:
            case SQLITE_DROP_TEMP_INDEX:
            case SQLITE_DROP_TEMP_TRIGGER:
                return SQLITE_OK;
            case SQLITE_INSERT:
            case SQLITE_UPDATE:
            case SQLITE_DELETE:
            case SQLITE_REINDEX:
                return IsTempDatabase(database) ? SQLITE_OK : SQLITE_DENY;
            case SQLITE_ALTER_TABLE:
                return IsTempDatabase(arg1) ? SQLITE_OK : SQLITE_DENY;
            case SQLITE_PRAGMA:
                if (!Listed(kSchemaPragmas, arg1))
                    return Listed(kOtherInformationalPragmas, arg1) ? SQLITE_OK : SQLITE_DENY;
                if (arg2 && !NamesAnIndex(arg1))
                    guard.describedTable = arg2;
                else
                    guard.readsWholeSchema = true;
                return SQLITE_OK;
            default:
                return SQLITE_DENY;
            }
        }

        struct InternalSql
        {
            bool& flag;
            bool previous;

            explicit InternalSql(bool& internalSql) : flag(internalSql), previous(internalSql) { flag = true; }
            ~InternalSql() { flag = previous; }
        };

        struct StmtFinalizer
        {
            void operator()(sqlite3_stmt* stmt) const { sqlite3_finalize(stmt); }
        };

        int DeadlinePassed(void* deadline)
        {
            return std::chrono::steady_clock::now() > *(const std::chrono::steady_clock::time_point*)deadline;
        }

        // Wrapped, a SELECT skips the columns and the sorting a count does not need; PRAGMA, EXPLAIN and RETURNING do not wrap.
        std::optional<uint64_t> TotalRows(sqlite3* db, sqlite3_stmt* stmt, uint64_t alreadyStepped)
        {
            const std::string_view text = sqlite3_sql(stmt);
            const std::string counting = fmt::format("SELECT count(*) FROM ({}\n)", text.substr(0, text.find_last_not_of("; \t\r\n") + 1));
            sqlite3_stmt* wrapped = nullptr;
            if (sqlite3_stmt_readonly(stmt) && sqlite3_prepare_v2(db, counting.c_str(), -1, &wrapped, nullptr) == SQLITE_OK)
            {
                const std::unique_ptr<sqlite3_stmt, StmtFinalizer> finalizeWrapped(wrapped);
                return sqlite3_step(wrapped) == SQLITE_ROW ? std::optional<uint64_t>(sqlite3_column_int64(wrapped, 0)) : std::nullopt;
            }
            uint64_t rows = alreadyStepped;
            int rc;
            while ((rc = sqlite3_step(stmt)) == SQLITE_ROW)
                ++rows;
            return rc == SQLITE_DONE ? std::optional(rows) : std::nullopt;
        }

        size_t RowJsonBytes(const std::vector<std::string>& row, const std::vector<CellKind>& kinds)
        {
            size_t bytes = kJsonBytesAroundARow;
            for (size_t c = 0; c < row.size(); ++c)
                bytes += JsonBytesWithSeparator(SqlCellJson(row[c], kinds[c]));
            return bytes;
        }

        const char* SqlType(ColType t)
        {
            switch (t)
            {
            case ColType::Float: return "REAL";
            case ColType::String:
            case ColType::LocString: return "TEXT";
            default: return "INTEGER";
            }
        }

        const char* SqlType(CacheKind k)
        {
            switch (k)
            {
            case CacheKind::Float: return "REAL";
            case CacheKind::Text:  return "TEXT";
            default:               return "INTEGER";
            }
        }

        struct CacheValueBinder
        {
            sqlite3_stmt* stmt;
            int idx;

            void operator()(int64_t value) const { sqlite3_bind_int64(stmt, idx, value); }
            void operator()(float value) const { sqlite3_bind_double(stmt, idx, WidenFloat(value)); }
            void operator()(const std::string& value) const { sqlite3_bind_text(stmt, idx, value.c_str(), (int)value.size(), SQLITE_TRANSIENT); }
        };

        struct CellBinder
        {
            sqlite3_stmt* stmt;
            int idx;

            void operator()(uint32_t v) const { sqlite3_bind_int64(stmt, idx, (sqlite3_int64)v); }
            void operator()(int32_t v) const { sqlite3_bind_int(stmt, idx, v); }
            void operator()(float v) const { sqlite3_bind_double(stmt, idx, WidenFloat(v)); }
            void operator()(std::string_view v) const { sqlite3_bind_text(stmt, idx, v.data(), (int)v.size(), SQLITE_TRANSIENT); }
        };

        struct ImportSql
        {
            std::string create;
            std::string insert;
        };

        template <class Columns, class SqlTypeOf>
        ImportSql BuildImportSql(const std::string& tableInSql, const Columns& cols, SqlTypeOf sqlType)
        {
            ImportSql sql{ "CREATE TABLE " + tableInSql + " (", "INSERT INTO " + tableInSql + " VALUES (" };
            for (size_t i = 0; i < cols.size(); ++i)
            {
                sql.create += fmt::format("{}\"{}\" {}", i ? ", " : "", cols[i].name, sqlType(cols[i]));
                sql.insert += i ? ",?" : "?";
            }
            sql.create += ")";
            sql.insert += ")";
            return sql;
        }

        std::string MissingTable(const std::string& sqliteError)
        {
            size_t pos = sqliteError.find(kNoSuchTable);
            if (pos == std::string::npos)
                return {};
            std::string table = sqliteError.substr(pos + kNoSuchTable.size());
            if (size_t dot = table.find('.'); dot != std::string::npos)
                table.erase(0, dot + 1);
            while (!table.empty() && !(std::isalnum((unsigned char)table.back()) || table.back() == '_'))
                table.pop_back();
            return table;
        }

        // ---- SQL functions ----------------------------------------------------------------------------------------

        // SQLite is C: a C++ exception must not unwind through sqlite3_step.
        template <void (*Function)(sqlite3_context*, int, sqlite3_value**)>
        void Guarded(sqlite3_context* ctx, int argc, sqlite3_value** argv)
        {
            try
            {
                Function(ctx, argc, argv);
            }
            catch (const std::exception& e)
            {
                sqlite3_result_error(ctx, e.what(), -1);
            }
        }

        const EnumSet* SetArg(sqlite3_context* ctx, ClientRelease release, sqlite3_value* v)
        {
            const char* name = (const char*)sqlite3_value_text(v);
            const EnumSet* set = name ? FindEnumSet(release, name) : nullptr;
            if (!set)
            {
                std::string sets;
                for (const EnumSet& known : AllEnumSets(release))
                    fmt::format_to(std::back_inserter(sets), "{}{}", sets.empty() ? "" : ", ", known.name);
                sqlite3_result_error(ctx, fmt::format("unknown enum set: {} (sets: {})", name ? name : "NULL", sets).c_str(), -1);
            }
            return set;
        }

        void ResultText(sqlite3_context* ctx, const std::string& s)
        {
            sqlite3_result_text(ctx, s.c_str(), (int)s.size(), SQLITE_TRANSIENT);
        }

        void ResultEnumName(sqlite3_context* ctx, const EnumSet* set, sqlite3_value* v)
        {
            if (!set)
                return;
            if (sqlite3_value_type(v) == SQLITE_NULL)
                return sqlite3_result_null(ctx);
            ResultText(ctx, set->flags ? FlagNames(*set, (uint32_t)sqlite3_value_int64(v)) : EnumNameOr(*set, sqlite3_value_int(v)));
        }

        // enum_name(set, v), flag_names(set, v): the set by name among those of the opened client.
        void FnEnumNameOf(sqlite3_context* ctx, int, sqlite3_value** argv)
        {
            const auto* db = (const DbcDatabase*)sqlite3_user_data(ctx);
            ResultEnumName(ctx, SetArg(ctx, db->Release(), argv[0]), argv[1]);
        }

        // effect_name(v) and the other one-set functions.
        void FnEnumName(sqlite3_context* ctx, int, sqlite3_value** argv)
        {
            ResultEnumName(ctx, (const EnumSet*)sqlite3_user_data(ctx), argv[0]);
        }

        // mask_hits(a0, a1, a2, b0, b1, b2) of 3.3.5a, mask_hits(a0, a1, a2, a3, b0, b1, b2, b3) of 5.4.8: any word shares a bit.
        void FnMaskHits(sqlite3_context* ctx, int argc, sqlite3_value** argv)
        {
            const int words = argc / 2;
            bool hit = false;
            for (int i = 0; i < words; ++i)
                hit |= ((uint32_t)sqlite3_value_int64(argv[i]) & (uint32_t)sqlite3_value_int64(argv[i + words])) != 0;
            sqlite3_result_int(ctx, hit);
        }

        template <bool Aura>
        void FnSpellDescription(sqlite3_context* ctx, int, sqlite3_value** argv)
        {
            auto* db = (DbcDatabase*)sqlite3_user_data(ctx);
            if (sqlite3_value_type(argv[0]) == SQLITE_NULL)
                return sqlite3_result_null(ctx);
            const std::optional<std::string> text = db->Spell().DescriptionText((uint32_t)sqlite3_value_int64(argv[0]), Aura, db->SpellBranch());
            if (!text)
                return sqlite3_result_null(ctx);
            ResultText(ctx, *text);
        }

        void FnSpellText(sqlite3_context* ctx, int, sqlite3_value** argv)
        {
            auto* db = (DbcDatabase*)sqlite3_user_data(ctx);
            if (sqlite3_value_type(argv[0]) == SQLITE_NULL)
                return sqlite3_result_null(ctx);
            const unsigned char* text = sqlite3_value_text(argv[1]);
            ResultText(ctx, db->Spell().Format((uint32_t)sqlite3_value_int64(argv[0]), text ? (const char*)text : "", db->SpellBranch()));
        }

        // SpellEffects lists the effects as rows with the same columns in both releases (5.4.8 adds mask3, the fourth mask word),
        // SpellAffected the spells an effect's class mask hits; TalentRanks has no 5.4.8 counterpart, its talents have no ranks.
        constexpr std::string_view kSpellTriggersView = "CREATE VIEW SpellTriggers AS SELECT spell, idx, triggerSpell AS triggered FROM SpellEffects WHERE triggerSpell <> 0;";

        std::string WotlkSpellViews()
        {
            std::string effects;
            for (int e = 0; e < 3; ++e)
            {
                const std::string i = fmt::to_string(e);
                const std::string mask = std::string("effectSpellClassMask") + (char)('A' + e);
                effects += std::string(e ? " UNION ALL " : "") +
                    "SELECT id AS spell, " + i + " AS idx, effect_" + i + " AS effect, effectAura_" + i + " AS aura, "
                    "effectBasePoints_" + i + " AS basePoints, effectDieSides_" + i + " AS dieSides, effectRealPointsPerLevel_" + i + " AS pointsPerLevel, "
                    "effectMechanic_" + i + " AS mechanic, implicitTargetA_" + i + " AS targetA, implicitTargetB_" + i + " AS targetB, "
                    "effectRadiusIndex_" + i + " AS radiusIndex, effectAuraPeriod_" + i + " AS period, effectAmplitude_" + i + " AS amplitude, "
                    "effectChainTargets_" + i + " AS chainTarget, effectItemType_" + i + " AS itemType, effectMiscValue_" + i + " AS miscValue, "
                    "effectMiscValueB_" + i + " AS miscValueB, effectTriggerSpell_" + i + " AS triggerSpell, effectPointsPerCombo_" + i + " AS pointsPerCombo, " +
                    mask + "_0 AS mask0, " + mask + "_1 AS mask1, " + mask + "_2 AS mask2, "
                    "effectChainAmplitude_" + i + " AS chainAmplitude, effectBonusCoefficient_" + i + " AS bonusMultiplier FROM Spell WHERE effect_" + i + " <> 0";
            }
            std::string ranks;
            for (int k = 0; k < 9; ++k)
                ranks += fmt::format("{0}SELECT id AS talent, tabId AS tab, tierId + 1 AS tier, columnIndex + 1 AS col, {1} AS rank, spellRank_{2} AS spell "
                                     "FROM Talent WHERE spellRank_{2} <> 0", k ? " UNION ALL " : "", k + 1, k);
            return "CREATE VIEW SpellEffects AS " + effects + ";" + std::string(kSpellTriggersView) +
                   "CREATE VIEW SpellAffected AS "
                   "SELECT e.spell, e.idx, t.id AS affected FROM SpellEffects e JOIN Spell s ON s.id = e.spell "
                   "JOIN Spell t ON t.spellClassSet = s.spellClassSet "
                   "WHERE (e.mask0 | e.mask1 | e.mask2) <> 0 AND (t.spellClassMask_0 | t.spellClassMask_1 | t.spellClassMask_2) <> 0 "
                   "AND mask_hits(e.mask0, e.mask1, e.mask2, t.spellClassMask_0, t.spellClassMask_1, t.spellClassMask_2);"
                   "CREATE VIEW TalentRanks AS " + ranks;
        }

        // The rows of difficulty 0, as the client takes them outside an instance; the class masks live in SpellClassOptions.
        std::string MopSpellViews()
        {
            return "CREATE VIEW SpellEffects AS SELECT EffectSpellId AS spell, EffectIndex AS idx, Effect AS effect, EffectApplyAuraName AS aura, "
                   "EffectBasePoints AS basePoints, EffectDieSides AS dieSides, EffectRealPointsPerLevel AS pointsPerLevel, EffectMechanic AS mechanic, "
                   "EffectImplicitTargetA AS targetA, EffectImplicitTargetB AS targetB, EffectRadiusIndex AS radiusIndex, EffectAuraTickCount AS period, "
                   "EffectValueMultiplier AS amplitude, EffectChainTarget AS chainTarget, EffectItemType AS itemType, EffectMiscValue AS miscValue, "
                   "EffectMiscValueB AS miscValueB, EffectTriggerSpell AS triggerSpell, EffectPointsPerComboPoint AS pointsPerCombo, "
                   "EffectSpellClassMask_0 AS mask0, EffectSpellClassMask_1 AS mask1, EffectSpellClassMask_2 AS mask2, EffectSpellClassMask_3 AS mask3, "
                   "EffectDamageMultiplier AS chainAmplitude, EffectBonusMultiplier AS bonusMultiplier FROM SpellEffect "
                   "WHERE EffectDifficulty = 0 AND Effect <> 0;" +
                   std::string(kSpellTriggersView) +
                   "CREATE VIEW SpellAffected AS "
                   "SELECT e.spell, e.idx, t.Id AS affected FROM SpellEffects e JOIN Spell s ON s.Id = e.spell "
                   "JOIN SpellClassOptions so ON so.Id = s.SpellClassOptionsId JOIN SpellClassOptions tco ON tco.SpellFamilyName = so.SpellFamilyName "
                   "JOIN Spell t ON t.SpellClassOptionsId = tco.Id "
                   "WHERE (e.mask0 | e.mask1 | e.mask2 | e.mask3) <> 0 "
                   "AND (tco.SpellFamilyFlags_0 | tco.SpellFamilyFlags_1 | tco.SpellFamilyFlags_2 | tco.SpellFamilyFlags_3) <> 0 "
                   "AND mask_hits(e.mask0, e.mask1, e.mask2, e.mask3, tco.SpellFamilyFlags_0, tco.SpellFamilyFlags_1, tco.SpellFamilyFlags_2, tco.SpellFamilyFlags_3)";
        }

        // The indexes the views and the lookups join on, made when their table loads.
        struct TableIndexes
        {
            std::string_view table;
            std::string_view sql;
        };

        constexpr TableIndexes kWotlkIndexes[] = {
            { "Spell", "CREATE INDEX Spell_spellClassSet ON Spell(spellClassSet);"
                       "CREATE INDEX Spell_classMasks ON Spell(spellClassSet, id, spellClassMask_0, spellClassMask_1, spellClassMask_2) "
                       "WHERE (spellClassMask_0 | spellClassMask_1 | spellClassMask_2) <> 0;" },
        };

        constexpr TableIndexes kMopIndexes[] = {
            { "Spell", "CREATE INDEX Spell_SpellClassOptionsId ON Spell(SpellClassOptionsId);" },
            { "SpellEffect", "CREATE INDEX SpellEffect_EffectSpellId ON SpellEffect(EffectSpellId, EffectIndex);"
                             "CREATE INDEX SpellEffect_EffectTriggerSpell ON SpellEffect(EffectTriggerSpell) WHERE EffectTriggerSpell <> 0;" },
            { "SpellClassOptions", "CREATE INDEX SpellClassOptions_familyMasks ON SpellClassOptions(SpellFamilyName, Id, SpellFamilyFlags_0, SpellFamilyFlags_1, "
                                   "SpellFamilyFlags_2, SpellFamilyFlags_3) WHERE (SpellFamilyFlags_0 | SpellFamilyFlags_1 | SpellFamilyFlags_2 | SpellFamilyFlags_3) <> 0;" },
        };

        struct ReleaseSql
        {
            std::string (*views)();
            std::span<const TableIndexes> indexes;
        };

        const ReleaseSql& SqlOf(ClientRelease release)
        {
            static const ReleaseSql wotlk{ WotlkSpellViews, kWotlkIndexes };
            static const ReleaseSql mop{ MopSpellViews, kMopIndexes };
            return release == ClientRelease::Mop ? mop : wotlk;
        }
    }

    std::string ToCsv(const SqlResult& result)
    {
        CsvWriter csv;
        for (const auto& c : result.columns)
            csv.Cell(c);
        csv.EndRow();
        for (const auto& row : result.rows)
        {
            for (const auto& cell : row)
                csv.Cell(cell);
            csv.EndRow();
        }
        return csv.Take();
    }

    DbcDatabase::DbcDatabase(const GameFileSystem& fs, std::filesystem::path wdbFolderOverride, SpellText::Branch branch)
        : m_fs(fs), m_wdbFolderOverride(std::move(wdbFolderOverride)), m_branch(branch), m_set(fs), m_spell(m_set, fs.Release())
    {
        if (sqlite3_open_v2(":memory:", &m_db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK)
        {
            std::string reason = m_db ? sqlite3_errmsg(m_db) : "out of memory";
            sqlite3_close(m_db);
            throw std::runtime_error("cannot create the database: " + reason);
        }
        Exec("PRAGMA journal_mode=MEMORY; PRAGMA synchronous=OFF; PRAGMA temp_store=MEMORY");
        // By default SQLite turns an unknown name in double quotes into a string instead of reporting it.
        sqlite3_db_config(m_db, SQLITE_DBCONFIG_DQS_DML, 0, nullptr);
        sqlite3_db_config(m_db, SQLITE_DBCONFIG_DQS_DDL, 0, nullptr);
        RegisterFunctions();
        CreateViews();
        sqlite3_progress_handler(m_db, kOpsPerDeadlineCheck, DeadlinePassed, &m_deadline);
        // VACUUM INTO has no authorizer action of its own: it attaches its output file.
        sqlite3_limit(m_db, SQLITE_LIMIT_ATTACHED, 0);
        sqlite3_set_authorizer(m_db, ReadOnlyAuthorizer, &m_guard);
    }

    DbcDatabase::~DbcDatabase()
    {
        if (m_db)
            sqlite3_close(m_db);
    }

    bool DbcDatabase::Exec(const std::string& sql, std::string* error)
    {
        const InternalSql internal(m_guard.internalSql);
        char* err = nullptr;
        if (sqlite3_exec(m_db, sql.c_str(), nullptr, nullptr, &err) == SQLITE_OK)
            return true;
        if (error)
            *error = err ? err : "sqlite error";
        sqlite3_free(err);
        return false;
    }

    void DbcDatabase::RegisterFunctions()
    {
        constexpr int flags = SQLITE_UTF8 | SQLITE_DETERMINISTIC;
        sqlite3_create_function(m_db, "enum_name", 2, flags, this, Guarded<FnEnumNameOf>, nullptr, nullptr);
        sqlite3_create_function(m_db, "flag_names", 2, flags, this, Guarded<FnEnumNameOf>, nullptr, nullptr);
        const std::pair<const char*, const char*> aliases[] = {
            { "effect_name", "effect" }, { "aura_name", "aura" }, { "target_name", "target" }, { "mod_op", "modOp" },
            { "aura_state", "auraState" }, { "mechanic_name", "mechanic" }, { "school_mask", "schoolMask" },
            { "power_name", "power" }, { "dispel_name", "dispel" }, { "family_name", "family" }, { "proc_type_mask", "procTypeMask" },
            { "class_mask", "classMask" }, { "race_mask", "raceMask" }, { "item_class", "itemClass" },
            { "inventory_type", "inventoryType" }, { "item_quality", "itemQuality" }, { "item_stat", "itemStat" },
        };
        for (const auto& [fn, set] : aliases)
            sqlite3_create_function(m_db, fn, 1, flags, (void*)FindEnumSet(m_fs.Release(), set), Guarded<FnEnumName>, nullptr, nullptr);
        for (const int words : { 3, 4 })
            sqlite3_create_function(m_db, "mask_hits", 2 * words, flags, nullptr, FnMaskHits, nullptr, nullptr);

        sqlite3_create_function(m_db, "spell_desc", 1, SQLITE_UTF8, this, Guarded<FnSpellDescription<false>>, nullptr, nullptr);
        sqlite3_create_function(m_db, "spell_tooltip", 1, SQLITE_UTF8, this, Guarded<FnSpellDescription<true>>, nullptr, nullptr);
        sqlite3_create_function(m_db, "spell_text", 2, SQLITE_UTF8, this, Guarded<FnSpellText>, nullptr, nullptr);
    }

    // Every DBFilesClient\*.dbc and *.db2 the client lists, and the tables of known layout it has under a name no (listfile) gives.
    std::vector<DbcDatabase::ClientTable> DbcDatabase::TablesInClient() const
    {
        std::vector<ClientTable> out;
        boost::unordered_flat_set<std::string, HashI, EqualToI> seen;
        for (const FileEntry& file : m_fs.Files())
        {
            const std::string_view name = file.name;
            if (!StartsWithI(name, kDbcDir) || !IsTableFileName(name) || name.find_first_of("\\/", kDbcDir.size()) != std::string_view::npos)
                continue;
            const DbcSchema* schema = FindSchema(m_fs.Release(), name);
            std::string table = schema ? schema->table : std::string(StripExtension(Leaf(name)));
            if (seen.insert(table).second)
                out.push_back({ std::move(table), file.name, schema });
        }
        for (const DbcSchema* schema : AllSchemas(m_fs.Release()))
            if (!seen.contains(schema->table))
                if (std::string path = TablePath(m_fs, schema->table); m_fs.Exists(path))
                    out.push_back({ schema->table, std::move(path), schema });
        std::sort(out.begin(), out.end(), [](const ClientTable& a, const ClientTable& b) { return _stricmp(a.name.c_str(), b.name.c_str()) < 0; });
        return out;
    }

    std::vector<const WdbCache*> DbcDatabase::CachesInClient() const
    {
        std::vector<const WdbCache*> out;
        std::error_code ec;
        for (const WdbCache& cache : WdbCaches(m_fs.Release()))
            if (std::filesystem::is_regular_file(WdbFolder() / cache.file, ec))
                out.push_back(&cache);
        return out;
    }

    bool DbcDatabase::CreateCatalogTable(std::string_view name)
    {
        if (EqualsI(name, "dbc_tables"))
            CreateTablesCatalog();
        else if (EqualsI(name, "dbc_columns"))
            CreateColumnsCatalog();
        else if (EqualsI(name, "dbc_enums"))
            CreateEnumsCatalog();
        else
            return false;
        return true;
    }

    void DbcDatabase::CreateTablesCatalog()
    {
        std::string sql = "BEGIN;CREATE TABLE dbc_tables(name TEXT PRIMARY KEY COLLATE NOCASE, struct TEXT, rows INTEGER, fields INTEGER, record_size INTEGER, source TEXT);";
        for (const ClientTable& table : TablesInClient())
        {
            const int archive = m_fs.FindArchive(table.path);
            const auto head = m_fs.ReadHead(archive, table.path, kAdbTableHead);
            const std::optional<DbcHeader> header = head ? ParseDbcHeader(*head) : std::nullopt;
            const std::optional<AdbCache> adb = header ? ReadAdbCache(m_fs, table.path, *head) : std::nullopt;
            // The rows of an .adb either replace rows or add some: only the merged table tells how many there are.
            const DbcSet::Table* merged = adb ? m_set.Get(table.name) : nullptr;
            const std::optional<uint32_t> rows = merged ? std::optional(merged->file.RecordCount()) : header ? std::optional(header->recordCount) : std::nullopt;
            sql += fmt::format("INSERT INTO dbc_tables VALUES({},{},{},{},{},{});", SqlQuoted(table.name), table.schema ? SqlQuoted(table.schema->structName) : "NULL",
                               rows ? fmt::to_string(*rows) : "NULL", header ? fmt::to_string(header->fieldCount) : "NULL",
                               header ? fmt::to_string(header->recordSize) : "NULL", archive >= 0 ? SqlQuoted(WithAdbSource(m_fs.Archives()[archive].entry.relative, adb)) : "NULL");
        }
        for (const WdbCache* cache : CachesInClient())
            for (const CacheTable& filled : CacheTables(*cache))
                sql += fmt::format("INSERT INTO dbc_tables VALUES({},{},NULL,NULL,NULL,{});", SqlQuoted(filled.name),
                                   cache->structName.empty() ? "NULL" : SqlQuoted(cache->structName), SqlQuoted(PathToUtf8(WdbFolder() / cache->file)));
        Exec(sql + "COMMIT");
    }

    void DbcDatabase::CreateColumnsCatalog()
    {
        std::string sql = "BEGIN;CREATE TABLE dbc_columns(tbl TEXT COLLATE NOCASE, ordinal INTEGER, name TEXT COLLATE NOCASE, type TEXT, file_offset INTEGER, mem_offset INTEGER, PRIMARY KEY(tbl, ordinal));";
        for (const ClientTable& table : TablesInClient())
        {
            if (!table.schema)
                continue;
            const uint32_t cell = SchemaCellSize(*table.schema);
            const std::vector<FlatColumn> cols = FlattenSchema(*table.schema);
            for (size_t i = 0; i < cols.size(); ++i)
                sql += fmt::format("INSERT INTO dbc_columns VALUES({},{},{},'{}',{},{});", SqlQuoted(table.name), i, SqlQuoted(cols[i].name), SqlType(cols[i].type),
                                   cols[i].fileColumn * cell + (cols[i].packedByte >= 0 ? cols[i].packedByte : 0), cols[i].memoryOffset);
        }
        for (const WdbCache* cache : CachesInClient())
            for (const CacheTable& filled : CacheTables(*cache))
                for (size_t i = 0; i < filled.columns.size(); ++i)
                    sql += fmt::format("INSERT INTO dbc_columns VALUES({},{},{},'{}',NULL,NULL);", SqlQuoted(filled.name), i, SqlQuoted(filled.columns[i].name),
                                       SqlType(filled.columns[i].kind));
        Exec(sql + "COMMIT");
    }

    void DbcDatabase::CreateEnumsCatalog()
    {
        std::string sql = "BEGIN;CREATE TABLE dbc_enums(enum TEXT, value INTEGER, name TEXT, bit INTEGER, PRIMARY KEY(enum, value));";
        for (const auto& set : AllEnumSets(m_fs.Release()))
            for (const auto& e : set.entries)
                sql += fmt::format("INSERT OR IGNORE INTO dbc_enums VALUES({},{},{},{});", SqlQuoted(set.name),
                                   set.flags ? (int64_t)1 << e.value : e.value, SqlQuoted(e.name), set.flags ? fmt::to_string(e.value) : "NULL");
        Exec(sql + "COMMIT");
    }

    void DbcDatabase::CreateViews()
    {
        Exec(SqlOf(m_fs.Release()).views());
    }

    const DbTableInfo* DbcDatabase::FindLoaded(std::string_view name) const
    {
        const std::string_view key = StripExtension(Leaf(name));
        auto it = std::find_if(m_loaded.begin(), m_loaded.end(), [&](const DbTableInfo& t) { return EqualsI(t.name, key); });
        return it == m_loaded.end() ? nullptr : &*it;
    }

    bool DbcDatabase::TableExists(const std::string& name) const
    {
        return sqlite3_table_column_metadata(m_db, "main", name.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == SQLITE_OK;
    }

    std::vector<std::string> DbcDatabase::AvailableTables() const
    {
        std::vector<std::string> out;
        for (ClientTable& table : TablesInClient())
            out.push_back(std::move(table.name));
        for (const WdbCache* cache : CachesInClient())
            for (const CacheTable& filled : CacheTables(*cache))
                out.emplace_back(filled.name);
        return out;
    }

    std::filesystem::path DbcDatabase::WdbFolder() const
    {
        if (!m_wdbFolderOverride.empty())
            return m_wdbFolderOverride;
        const std::filesystem::path caches = m_fs.Root() / "Cache" / "WDB";
        return m_fs.Locale().empty() ? caches : caches / m_fs.Locale();
    }

    bool DbcDatabase::Describe(const std::string& name, DbTableInfo& out, std::string& error)
    {
        if (!LoadTable(name, error))
            return false;
        out = *FindLoaded(name);
        return true;
    }

    bool DbcDatabase::LoadTable(const std::string& name, std::string& error)
    {
        if (FindLoaded(name))
            return true;
        const InternalSql internal(m_guard.internalSql);
        const WdbCache* cache = FindWdbCache(m_fs.Release(), name);
        return cache ? LoadCache(*cache, error) : LoadDbc(name, error);
    }

    void DbcDatabase::RegisterLoaded(DbTableInfo info)
    {
        std::string sql;
        if (!info.columns.empty())
            sql += fmt::format("CREATE INDEX \"{0}_{1}\" ON \"{0}\"(\"{1}\");", info.name, info.columns[0]);
        for (const TableIndexes& indexes : SqlOf(m_fs.Release()).indexes)
            if (EqualsI(info.name, indexes.table))
                sql += indexes.sql;
        Exec(sql);
        m_loaded.push_back(std::move(info));
    }

    sqlite3_stmt* DbcDatabase::BeginImport(const std::string& createSql, const std::string& insertSql, std::string& error)
    {
        if (!Exec("BEGIN;" + createSql, &error))
        {
            Exec("ROLLBACK");
            return nullptr;
        }
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(m_db, insertSql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
        {
            error = sqlite3_errmsg(m_db);
            Exec("ROLLBACK");
            return nullptr;
        }
        return stmt;
    }

    bool DbcDatabase::InsertRow(sqlite3_stmt* insert, std::string& error)
    {
        const int rc = sqlite3_step(insert);
        if (rc != SQLITE_DONE)
            error = sqlite3_errmsg(m_db);
        sqlite3_reset(insert);
        return rc == SQLITE_DONE;
    }

    bool DbcDatabase::FinishImport(sqlite3_stmt* insert, bool rowsWritten)
    {
        sqlite3_finalize(insert);
        Exec(rowsWritten ? "COMMIT" : "ROLLBACK");
        return rowsWritten;
    }

    bool DbcDatabase::LoadDbc(const std::string& name, std::string& error)
    {
        const DbcSet::Table* table = m_set.Get(name, &error);
        if (!table)
            return false;
        const DbcFile& dbc = table->file;
        const DbcLayout& layout = table->layout;
        const std::vector<FlatColumn>& cols = table->columns;
        const std::string& tableName = table->name;

        const ImportSql sql = BuildImportSql("\"" + tableName + "\"", cols, [](const FlatColumn& c) { return SqlType(c.type); });
        sqlite3_stmt* stmt = BeginImport(sql.create, sql.insert, error);
        if (!stmt)
            return false;
        bool written = true;
        for (uint32_t r = 0; r < dbc.RecordCount() && written; ++r)
        {
            for (size_t i = 0; i < cols.size(); ++i)
                VisitFlatCell(dbc, cols[i], r, CellBinder{ stmt, (int)i + 1 });
            written = InsertRow(stmt, error);
        }
        if (!FinishImport(stmt, written))
            return false;

        DbTableInfo info{ tableName, layout.schema ? layout.schema->structName : "", {}, dbc.RecordCount() };
        for (const auto& c : cols)
            info.columns.push_back(c.name);
        RegisterLoaded(std::move(info));
        return true;
    }

    bool DbcDatabase::LoadCache(const WdbCache& cache, std::string& error)
    {
        const std::filesystem::path path = WdbFolder() / cache.file;
        const std::optional<std::vector<uint8_t>> bytes = ReadDiskFile(path);
        if (!bytes)
        {
            error = "cannot open " + PathToUtf8(path);
            return false;
        }
        CacheRows rows;
        try
        {
            rows = ReadWdbCache(cache, *bytes);
        }
        catch (const ArchiveError& e)
        {
            error = fmt::format("{}: {}", cache.file, e.what());
            return false;
        }
        const std::vector<CacheTable> tables = CacheTables(cache);
        for (size_t t = 0; t < tables.size(); ++t)
        {
            const std::string table(tables[t].name);
            const std::vector<CacheRow>& tableRows = rows.tables[t];
            const ImportSql sql = BuildImportSql(table, tables[t].columns, [](const CacheColumn& c) { return SqlType(c.kind); });
            sqlite3_stmt* stmt = BeginImport(sql.create, sql.insert, error);
            if (!stmt)
                return false;
            bool written = true;
            for (size_t r = 0; r < tableRows.size() && written; ++r)
            {
                for (size_t i = 0; i < tableRows[r].size(); ++i)
                    std::visit(CacheValueBinder{ stmt, (int)i + 1 }, tableRows[r][i]);
                written = InsertRow(stmt, error);
            }
            if (!FinishImport(stmt, written))
                return false;

            DbTableInfo info{ table, fmt::format("{} build {}", cache.file, rows.build), {}, (uint32_t)tableRows.size() };
            for (const CacheColumn& c : tables[t].columns)
                info.columns.push_back(c.name);
            RegisterLoaded(std::move(info));
        }
        return true;
    }

    bool DbcDatabase::Import(const std::string& table, SqlResult& out, std::string& error)
    {
        if (CreateCatalogTable(table))
            return true;
        if (!LoadTable(table, error))
            return false;
        out.loadedTables.push_back(table);
        return true;
    }

    bool DbcDatabase::ImportForSchemaRead(SqlResult& out)
    {
        std::vector<std::string> tables;
        if (m_guard.readsWholeSchema)
        {
            tables = AvailableTables();
            tables.insert(tables.end(), { "dbc_tables", "dbc_columns", "dbc_enums" });
        }
        else if (!m_guard.describedTable.empty())
            tables.push_back(m_guard.describedTable);

        bool imported = false;
        std::string ignored;
        for (const std::string& table : tables)
            imported |= !TableExists(table) && Import(table, out, ignored);
        return imported;
    }

    bool DbcDatabase::PrepareLoading(const char* sql, sqlite3_stmt*& stmt, const char*& tail, SqlResult& out, std::string& error)
    {
        for (int attempt = 0; attempt < 64; ++attempt)
        {
            m_guard.describedTable.clear();
            m_guard.readsWholeSchema = false;
            if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, &tail) == SQLITE_OK)
            {
                if (!ImportForSchemaRead(out))
                    return true;
                sqlite3_finalize(stmt);
                continue;
            }
            const std::string msg = sqlite3_errmsg(m_db);
            if (sqlite3_errcode(m_db) == SQLITE_AUTH)
            {
                error = kReadOnlyError;
                return false;
            }
            const std::string table = MissingTable(msg);
            if (table.empty() || TableExists(table))
            {
                error = msg + NameHint(sql, msg);
                return false;
            }
            std::string loadErr;
            if (!Import(table, out, loadErr))
            {
                error = msg + " (" + loadErr + ")";
                return false;
            }
        }
        error = "statement could not be prepared";
        return false;
    }

    std::vector<std::string> DbcDatabase::FirstColumnOf(const std::string& sql, std::string_view argument)
    {
        const InternalSql internal(m_guard.internalSql);
        std::vector<std::string> values;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
            return values;
        const std::unique_ptr<sqlite3_stmt, StmtFinalizer> finalizeStmt(stmt);
        sqlite3_bind_text(stmt, 1, argument.data(), (int)argument.size(), SQLITE_TRANSIENT);
        while (sqlite3_step(stmt) == SQLITE_ROW)
            if (const unsigned char* text = sqlite3_column_text(stmt, 0))
                values.emplace_back((const char*)text);
        return values;
    }

    std::string DbcDatabase::NameHint(std::string_view sql, std::string_view sqliteError)
    {
        if (const size_t at = sqliteError.find(kNoSuchFunction); at != std::string_view::npos)
            return DidYouMean(ClosestNames(sqliteError.substr(at + kNoSuchFunction.size()), FirstColumnOf("SELECT DISTINCT name FROM pragma_function_list", {})));

        const size_t at = sqliteError.find(kNoSuchColumn);
        if (at == std::string_view::npos)
            return {};
        std::string_view missing = sqliteError.substr(at + kNoSuchColumn.size());
        // SQLite words a double-quoted name differently: "name" - should this be a string literal in single-quotes?
        if (missing.starts_with('"'))
            missing = missing.substr(1, missing.find('"', 1) - 1);
        missing = missing.substr(missing.find_last_of('.') + 1);

        // The statement did not prepare, so nothing says which of its words are tables: every word that names one counts.
        boost::unordered_flat_set<std::string, HashI, EqualToI> seen;
        std::vector<std::string> columns, renamed;
        for (size_t pos = 0; pos < sql.size();)
        {
            const size_t start = sql.find_first_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_", pos);
            if (start == std::string_view::npos)
                break;
            size_t end = start;
            while (end < sql.size() && (std::isalnum((unsigned char)sql[end]) || sql[end] == '_'))
                ++end;
            const std::string_view word = sql.substr(start, end - start);
            pos = end;
            if (!seen.emplace(word).second)
                continue;
            std::vector<std::string> ofTable = FirstColumnOf("SELECT name FROM pragma_table_info(?1)", word);
            if (ofTable.empty())
                continue;
            if (const std::string_view current = CurrentColumnName(word, missing); !current.empty())
                renamed.emplace_back(current);
            columns.insert(columns.end(), std::make_move_iterator(ofTable.begin()), std::make_move_iterator(ofTable.end()));
        }
        return DidYouMean(renamed.empty() ? ClosestNames(missing, columns) : renamed);
    }

    // Runs every statement in the string; the result set is the last statement that returned columns.
    bool DbcDatabase::Query(const std::string& sql, SqlResult& out, std::string& error, size_t maxRows, size_t maxBytes)
    {
        out = SqlResult();
        const auto t0 = std::chrono::steady_clock::now();

        for (const char* cursor = sql.c_str(); *cursor;)
        {
            const char* tail = nullptr;
            sqlite3_stmt* stmt = nullptr;
            if (!PrepareLoading(cursor, stmt, tail, out, error))
                return false;
            cursor = tail;
            if (!stmt)
                continue;

            const std::unique_ptr<sqlite3_stmt, StmtFinalizer> finalizeStmt(stmt);
            struct DeadlineDisarm
            {
                Deadline& deadline;
                ~DeadlineDisarm() { deadline = Deadline::max(); }
            } disarmDeadline{ m_deadline };

            m_deadline = m_queryTimeout.count() > 0 ? t0 + m_queryTimeout : Deadline::max();

            const int ncol = sqlite3_column_count(stmt);
            size_t bytes = 0;
            if (ncol > 0)
            {
                out.columns.clear();
                out.rows.clear();
                out.kinds.clear();
                out.truncated = false;
                out.totalRows.reset();
                for (int c = 0; c < ncol; ++c)
                {
                    out.columns.push_back(sqlite3_column_name(stmt, c));
                    bytes += JsonBytesWithSeparator(out.columns.back());
                }
            }

            int rc;
            while ((rc = sqlite3_step(stmt)) == SQLITE_ROW)
            {
                std::vector<std::string> row(ncol);
                std::vector<CellKind> kinds(ncol);
                for (int c = 0; c < ncol; ++c)
                {
                    switch (sqlite3_column_type(stmt, c))
                    {
                    case SQLITE_INTEGER: kinds[c] = CellKind::Integer; break;
                    case SQLITE_FLOAT:   kinds[c] = CellKind::Float; break;
                    case SQLITE_NULL:    kinds[c] = CellKind::Null; break;
                    default:             kinds[c] = CellKind::Text; break;
                    }
                    if (kinds[c] == CellKind::Float)
                    {
                        char buf[32];
                        row[c].assign(buf, std::to_chars(buf, buf + sizeof(buf), sqlite3_column_double(stmt, c)).ptr);
                    }
                    else
                    {
                        const unsigned char* txt = sqlite3_column_text(stmt, c);
                        row[c] = txt ? (const char*)txt : "NULL";
                    }
                }
                const size_t rowBytes = maxBytes == SIZE_MAX ? 0 : RowJsonBytes(row, kinds);
                if (out.rows.size() >= maxRows || bytes + rowBytes > maxBytes)
                {
                    out.truncated = true;
                    m_deadline = std::min(m_deadline, std::chrono::steady_clock::now() + kRowCountBudget);
                    out.totalRows = TotalRows(m_db, stmt, out.rows.size() + 1);
                    break;
                }
                bytes += rowBytes;
                out.rows.push_back(std::move(row));
                out.kinds.push_back(std::move(kinds));
            }
            if (rc == SQLITE_INTERRUPT)
            {
                error = fmt::format("stopped after the {} s limit: narrow the statement with WHERE or LIMIT", m_queryTimeout.count());
                return false;
            }
            if (rc != SQLITE_DONE && rc != SQLITE_ROW)
            {
                error = sqlite3_errmsg(m_db);
                return false;
            }
        }

        out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return true;
    }
}
