#pragma once

#include "MpqCore/GameFileSystem.h"
#include "MpqCore/SpellText.h"
#include "MpqCore/WdbCache.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace mpq
{
    enum class CellKind : uint8_t { Null, Integer, Float, Text };

    struct SqlResult
    {
        std::vector<std::string> columns;
        std::vector<std::vector<std::string>> rows;
        std::vector<std::vector<CellKind>> kinds;   // parallel to rows
        bool truncated = false;
        std::optional<uint64_t> totalRows;
        double seconds = 0.0;
        std::vector<std::string> loadedTables;
    };

    std::string ToCsv(const SqlResult& result);

    struct DbTableInfo
    {
        std::string name;
        std::string structName;
        std::vector<std::string> columns;
        uint32_t rows = 0;
    };

    // In-memory SQLite over DBFilesClient\*.dbc (a 5.4.8 .db2 with the hotfix rows of Cache\ADB\<locale> merged, as DbcSet has it) and
    // the caches in Cache\WDB\<locale>; tables are imported on first reference with
    // the client's field names, all of them on the first read of the whole schema (sqlite_master, pragma_table_info and the like).
    // Catalog: dbc_tables, dbc_columns, dbc_enums (the enums of the client's release). Views: SpellEffects, SpellTriggers,
    // SpellAffected, and on 3.3.5a TalentRanks. Functions: enum_name, flag_names, effect_name, aura_name, target_name, mod_op,
    // aura_state, mechanic_name, school_mask, power_name, dispel_name, family_name, proc_type_mask, class_mask, race_mask, mask_hits,
    // spell_desc, spell_tooltip. Query() is read-only: the imported data cannot change, only TEMP tables and views can be created.
    class DbcDatabase
    {
    public:
        DbcDatabase(const GameFileSystem& fs, std::filesystem::path wdbFolderOverride, SpellText::Branch branch);
        ~DbcDatabase();
        DbcDatabase(const DbcDatabase&) = delete;
        DbcDatabase& operator=(const DbcDatabase&) = delete;

        void SetQueryTimeout(std::chrono::seconds limit) { m_queryTimeout = limit; }

        bool Query(const std::string& sql, SqlResult& out, std::string& error, size_t maxRows = 200000, size_t maxBytes = SIZE_MAX);

        bool LoadTable(const std::string& name, std::string& error);
        bool IsLoaded(const std::string& name) const { return FindLoaded(name) != nullptr; }

        std::vector<std::string> AvailableTables() const;
        const std::vector<DbTableInfo>& LoadedTables() const { return m_loaded; }
        bool Describe(const std::string& name, DbTableInfo& out, std::string& error);

        std::filesystem::path WdbFolder() const;

        ClientRelease Release() const { return m_fs.Release(); }
        DbcSet& Set() { return m_set; }
        SpellText& Spell() { return m_spell; }
        SpellText::Branch SpellBranch() const { return m_branch; }

        struct SqlGuard
        {
            bool internalSql = false;
            bool readsWholeSchema = false;
            std::string describedTable;
        };

    private:
        using Deadline = std::chrono::steady_clock::time_point;

        struct ClientTable
        {
            std::string name;
            std::string path;
            const DbcSchema* schema;
        };

        const DbTableInfo* FindLoaded(std::string_view name) const;
        bool TableExists(const std::string& name) const;
        std::vector<const WdbCache*> CachesInClient() const;
        std::vector<ClientTable> TablesInClient() const;
        std::vector<std::string> FirstColumnOf(const std::string& sql, std::string_view argument);
        std::string NameHint(std::string_view sql, std::string_view sqliteError);
        bool Import(const std::string& table, SqlResult& out, std::string& error);
        bool ImportForSchemaRead(SqlResult& out);
        bool PrepareLoading(const char* sql, sqlite3_stmt*& stmt, const char*& tail, SqlResult& out, std::string& error);
        bool Exec(const std::string& sql, std::string* error = nullptr);
        sqlite3_stmt* BeginImport(const std::string& createSql, const std::string& insertSql, std::string& error);
        bool InsertRow(sqlite3_stmt* insert, std::string& error);
        bool FinishImport(sqlite3_stmt* insert, bool rowsWritten);
        bool LoadDbc(const std::string& name, std::string& error);
        bool LoadCache(const WdbCache& cache, std::string& error);
        void RegisterLoaded(DbTableInfo info);
        bool CreateCatalogTable(std::string_view name);
        void CreateTablesCatalog();
        void CreateColumnsCatalog();
        void CreateEnumsCatalog();
        void CreateViews();
        void RegisterFunctions();

        const GameFileSystem& m_fs;
        std::filesystem::path m_wdbFolderOverride;
        SpellText::Branch m_branch;
        sqlite3* m_db = nullptr;
        SqlGuard m_guard;
        std::vector<DbTableInfo> m_loaded;
        DbcSet m_set;
        SpellText m_spell;
        std::chrono::seconds m_queryTimeout{ 0 };
        Deadline m_deadline = Deadline::max();
    };
}
