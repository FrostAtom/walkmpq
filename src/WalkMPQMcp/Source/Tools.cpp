#include "Headers.h"

#include "Encode.h"
#include "Mcp.h"
#include "Session.h"

#include <MpqCore/ArchiveEdit.h>
#include <MpqCore/ArchiveFormat.h>
#include <MpqCore/ArchiveRead.h>
#include <MpqCore/CommandLine.h>
#include <MpqCore/Convert.h>
#include <MpqCore/Dbc.h>
#include <MpqCore/DbcSchema.h>
#include <MpqCore/Image.h>
#include <MpqCore/LoadOrder.h>
#include <MpqCore/SpellEnums.h>
#include <MpqCore/Strings.h>
#include <MpqCore/WdbCache.h>

#include <optional>
#include <span>
#include <string_view>

#include <boost/regex.hpp>
#include <boost/unordered/unordered_flat_map.hpp>

using mcp::Args;
using mcp::ArrayProp;
using mcp::EnumProp;
using mcp::json;
using mcp::Prop;
using mcp::Schema;
using mcp::ToolError;
using mcp::ToolResult;

namespace fs = std::filesystem;

namespace
{
    constexpr int64_t kMaxInternalRows = 20000;
    constexpr int64_t kDefaultRows = 500;
    constexpr int64_t kDefaultFiles = 100;
    constexpr int64_t kDefaultExtracted = 1000;
    // A client refuses a larger tool result: its limit is in tokens, and digits take more of them than text.
    constexpr size_t kInlineResultBytes = 40 * 1024;
    constexpr size_t kInlinePayloadBytes = kInlineResultBytes - 2 * 1024;
    constexpr size_t kHexDumpBytesPerByte = 5;
    constexpr size_t kMaxHex = kInlinePayloadBytes / kHexDumpBytesPerByte;
    constexpr size_t kMaxBase64 = kInlinePayloadBytes / 4 * 3;
    constexpr int64_t kDefaultLines = 200;
    constexpr int64_t kDefaultGrepHits = 100;
    constexpr size_t kMaxGrepLineBytes = 240;
    constexpr std::chrono::seconds kGrepBudget{ 30 };
    constexpr int64_t kDefaultSearchHits = 50;
    constexpr int64_t kSampleIds = 5;
    constexpr std::string_view kTextExtensions[] = { "lua", "xml", "toc", "txt", "htm", "html", "xsd", "wtf", "ini" };
    constexpr std::string_view kLocaleParameter = "locale";

    class AnswerBudget
    {
    public:
        explicit AnswerBudget(int64_t maxEntries) : m_entriesLeft(maxEntries) {}

        bool Take(const json& entry)
        {
            const size_t bytes = mpq::JsonBytesWithSeparator(entry);
            m_exhausted = m_exhausted || m_entriesLeft == 0 || bytes > m_bytesLeft;
            if (m_exhausted)
                return false;
            --m_entriesLeft;
            m_bytesLeft -= bytes;
            return true;
        }

        bool Exhausted() const { return m_exhausted; }
        bool Full() const { return m_exhausted || m_entriesLeft == 0; }

    private:
        int64_t m_entriesLeft;
        size_t m_bytesLeft = kInlinePayloadBytes;
        bool m_exhausted = false;
    };

    json RowsToJson(const mpq::SqlResult& res)
    {
        json rows = json::array();
        for (size_t r = 0; r < res.rows.size(); ++r)
            rows.push_back(mpq::SqlRowJson(res, r));
        return rows;
    }

    json ResultToJson(const mpq::SqlResult& res)
    {
        json out = { { "row_count", res.rows.size() } };
        if (res.truncated)
            out["truncated"] = true;
        if (res.totalRows)
            out["total_rows"] = *res.totalRows;
        if (res.rows.size() == 1)
        {
            out["row"] = mpq::SqlRowJson(res, 0);
            return out;
        }
        json rows = json::array();
        for (size_t r = 0; r < res.rows.size(); ++r)
        {
            json row = json::array();
            for (size_t c = 0; c < res.rows[r].size(); ++c)
                row.push_back(mpq::SqlCellJson(res.rows[r][c], res.kinds[r][c]));
            rows.push_back(std::move(row));
        }
        out["columns"] = res.columns;
        out["rows"] = std::move(rows);
        return out;
    }

    json Tabular(const json& objects)
    {
        std::vector<std::string> columns;
        for (const auto& o : objects)
            for (auto it = o.begin(); it != o.end(); ++it)
                if (std::find(columns.begin(), columns.end(), it.key()) == columns.end())
                    columns.push_back(it.key());
        json rows = json::array();
        for (const auto& o : objects)
        {
            json row = json::array();
            for (const auto& key : columns)
            {
                const auto it = o.find(key);
                row.push_back(it == o.end() ? json(nullptr) : *it);
            }
            rows.push_back(std::move(row));
        }
        return { { "columns", columns }, { "rows", std::move(rows) } };
    }

    bool IsBlank(const json& v)
    {
        return v.is_null() || (v.is_string() ? v.get_ref<const std::string&>().empty() : v == 0);
    }

    json WithoutBlanks(const json& object)
    {
        json out = json::object();
        for (auto it = object.begin(); it != object.end(); ++it)
            if (!IsBlank(it.value()))
                out[it.key()] = it.value();
        return out;
    }

    mpq::SqlResult RunSql(Session& s, const std::string& sql, size_t maxRows = kMaxInternalRows, size_t maxBytes = SIZE_MAX)
    {
        mpq::SqlResult res;
        std::string err;
        if (!s.Db().Query(sql, res, err, maxRows, maxBytes))
        {
            if (err.find("did you mean") == std::string::npos && err.find("deleted by") == std::string::npos)
            {
                if (err.find("no such column") != std::string::npos)
                    err += " (column names are the client's field names: see the dbc tool or dbc_columns)";
                else if (err.find("no such table") != std::string::npos)
                    err += " (table names are the DBC file names without extension: SELECT name FROM dbc_tables)";
            }
            throw ToolError("sql error: " + err);
        }
        return res;
    }

    mpq::DbTableInfo DescribeTable(Session& s, const std::string& table)
    {
        mpq::DbTableInfo info;
        std::string err;
        if (!s.Db().Describe(table, info, err))
            throw ToolError(err);
        return info;
    }

    const mpq::DbcSet::Table& SetTable(Session& s, const std::string& table)
    {
        std::string err;
        const auto* t = s.Db().Set().Get(table, &err);
        if (!t)
            throw ToolError(err);
        return *t;
    }

    json ArchivesJson(const mpq::GameFileSystem& gfs)
    {
        json out = json::array();
        for (size_t i = 0; i < gfs.Archives().size(); ++i)
        {
            const auto& a = gfs.Archives()[i];
            json j = {
                { "index", i },
                { "priority", a.entry.priority },
                { "kind", mpq::ToString(a.entry.kind) },
                { "archive", a.entry.relative },
                { "status", !a.entry.exists ? "missing" : (a.handle ? "ok" : "failed") },
                { "files", a.fileCount },
            };
            if (!a.error.empty())
                j["error"] = a.error;
            out.push_back(std::move(j));
        }
        return out;
    }

    json ClientInfo(Session& s)
    {
        const auto& gfs = s.Fs();
        json loaded = json::array();
        for (const auto& t : s.Db().LoadedTables())
            loaded.push_back({ { "table", t.name }, { "rows", t.rows } });
        json info = {
            { "root", mpq::PathToUtf8(gfs.Root()) },
            { "client", mpq::ToString(gfs.Release()) },
            { "locale", gfs.Locale() },
            { "archives", Tabular(ArchivesJson(gfs)) },
            { "loaded_tables", Tabular(loaded) },
            { "wdb", mpq::PathToUtf8(s.Db().WdbFolder()) },
        };
        return info;
    }

    std::vector<uint8_t> ReadFile(const mpq::GameFileSystem& gfs, const std::string& name, int archive = -1)
    {
        std::optional<mpq::ArchiveFile> file = gfs.OpenFrom(archive >= 0 ? archive : gfs.FindArchive(name), name);
        if (!file)
            throw ToolError(mpq::ExplainNotFound(gfs, name, kLocaleParameter));
        return file->ReadAll();
    }

    fs::path AbsolutePath(const char* key, const std::string& text)
    {
        fs::path path = mpq::PathFromUtf8(text);
        if (!path.is_absolute())
            throw ToolError(fmt::format("{} must be absolute: {}", key, text));
        return path;
    }

    ToolError DoesNotTake(std::string_view op, std::string_view param)
    {
        return ToolError(fmt::format("op {} does not take '{}'", op, param));
    }

    class ToolOptions final : public mpq::OptionReader
    {
    public:
        ToolOptions(const Args& args, std::string_view op, std::initializer_list<std::string_view> taken) : m_args(args), m_op(op), m_read(taken) {}

        std::string Shown(std::string_view name) const override { return std::string(name); }

        std::string RequireText(std::string_view name) override { return m_args.RequireText(Read(name).c_str()); }

        std::optional<std::string> Text(std::string_view name) override
        {
            const std::string key = Read(name);
            return m_args.Has(key.c_str()) ? std::optional(m_args.RequireText(key.c_str())) : std::nullopt;
        }

        std::optional<uint32_t> Count(std::string_view name) override
        {
            const std::string key = Read(name);
            return m_args.Has(key.c_str()) ? std::optional(m_args.WholeNumber(key.c_str(), 0)) : std::nullopt;
        }

        std::vector<uint32_t> Counts(std::string_view name) override
        {
            const std::string key = Read(name);
            std::vector<uint32_t> counts;
            if (!m_args.Has(key.c_str()))
                return counts;
            const json& list = m_args.Value(key.c_str());
            if (!list.is_array() || !std::all_of(list.begin(), list.end(), [](const json& item) { return item.is_number_unsigned() && item <= UINT32_MAX; }))
                throw ToolError(fmt::format("argument '{}' must be an array of whole numbers", key));
            for (const json& item : list)
                counts.push_back(item.get<uint32_t>());
            return counts;
        }

        bool Flag(std::string_view name) override { return m_args.Flag(Read(name).c_str()); }

        void RequireAllRead() override
        {
            if (const std::optional<std::string> other = m_args.KeyOutside(m_read))
                throw DoesNotTake(m_op, *other);
        }

    private:
        std::string Read(std::string_view name)
        {
            m_read.push_back(name);
            return std::string(name);
        }

        const Args& m_args;
        std::string_view m_op;
        std::vector<std::string_view> m_read;
    };

    bool NamesAFolder(const fs::path& path, const std::string& text)
    {
        std::error_code ec;
        return fs::is_directory(path, ec) || text.back() == '\\' || text.back() == '/';
    }

    fs::path ArchivePath(const Args& a)
    {
        const std::string text = a.RequireText("mpq");
        fs::path path = AbsolutePath("mpq", text);
        if (NamesAFolder(path, text))
            throw ToolError("mpq must name a file, not a folder: " + text);
        return path;
    }

    mpq::ArchiveSource SourceOf(const Args& a)
    {
        mpq::ArchiveSource source;
        source.path = ArchivePath(a);
        for (const std::string& names : a.StrList("names_files"))
            source.namesFiles.push_back(AbsolutePath("names_files", names));
        for (const std::string& patch : a.StrList("patches"))
            source.patches.push_back(AbsolutePath("patches", patch));
        source.openFlags = mpq::ParseOpenFlags(a.StrList("open_flags"));
        if (a.Has("locale"))
            source.locale = mpq::ParseLocale(a.RequireText("locale"));
        return source;
    }

    void IgnoreProgress(std::string_view, uint64_t, uint64_t) {}

    constexpr const char* kCTypes[] = { "int32_t", "uint32_t", "float", "const char*", "uint8_t", "const char*", "uint8_t" };
    static_assert(std::size(kCTypes) == (size_t)mpq::ColType::Byte + 1);

    class FileFilter
    {
    public:
        FileFilter(const std::string& pattern, const Args& a)
            : m_pattern(mpq::GameFileSystem::NormalizeName(pattern)), m_prefix(mpq::GameFileSystem::NormalizeName(a.Str("prefix"))), m_extension(a.Str("extension"))
        {
            if (!m_extension.empty() && m_extension[0] != '.')
                m_extension.insert(0, ".");
        }

        bool HasExtension() const { return !m_extension.empty(); }

        bool Matches(std::string_view name) const
        {
            return (m_prefix.empty() || mpq::StartsWithI(name, m_prefix)) && (m_extension.empty() || mpq::EndsWithI(name, m_extension)) && mpq::NameMatches(m_pattern, name);
        }

    private:
        std::string m_pattern;
        std::string m_prefix;
        std::string m_extension;
    };

    ToolResult ListFiles(const mpq::GameFileSystem& gfs, const Args& a)
    {
        const FileFilter filter(a.Str("filter"), a);
        const int64_t offset = a.NonNegative("offset", 0);
        AnswerBudget budget(a.Positive("limit", kDefaultFiles));

        json rows = json::array();
        json archives = json::object();
        size_t total = 0;
        for (const auto& f : gfs.Files())
        {
            if (!filter.Matches(f.name))
                continue;
            if ((int64_t)total >= offset && !budget.Exhausted())
            {
                json row = { f.name, f.size, f.archive };
                if (budget.Take(row))
                {
                    rows.push_back(std::move(row));
                    archives[fmt::to_string(f.archive)] = gfs.Archives()[f.archive].entry.relative;
                }
            }
            ++total;
        }
        return ToolResult().Json({
            { "total_matches", total },
            { "offset", offset },
            { "truncated", budget.Exhausted() },
            { "columns", { "name", "size", "archive" } },
            { "rows", std::move(rows) },
            { "archives", std::move(archives) },
        });
    }

    ToolResult ListDirs(const mpq::GameFileSystem& gfs, const Args& a)
    {
        std::string prefix = mpq::GameFileSystem::NormalizeName(a.Str("prefix"));
        if (!prefix.empty() && prefix.back() != '\\')
            prefix += '\\';
        const int64_t offset = a.NonNegative("offset", 0);
        AnswerBudget budget(a.Positive("limit", kDefaultFiles));

        struct Dir
        {
            std::string name;
            uint64_t files = 0;
            uint64_t bytes = 0;
        };
        std::vector<Dir> dirs;
        boost::unordered_flat_map<std::string, size_t, mpq::HashI, mpq::EqualToI> dirIndex;
        Dir here;
        for (const auto& f : gfs.Files())
        {
            if (!mpq::StartsWithI(f.name, prefix))
                continue;
            const std::string_view rest = std::string_view(f.name).substr(prefix.size());
            const size_t separator = rest.find('\\');
            Dir* dir = &here;
            if (separator != std::string_view::npos)
            {
                const auto [it, inserted] = dirIndex.try_emplace(std::string(rest.substr(0, separator)), dirs.size());
                if (inserted)
                    dirs.push_back({ it->first });
                dir = &dirs[it->second];
            }
            ++dir->files;
            dir->bytes += f.size;
        }
        if (dirs.empty() && here.files == 0 && !prefix.empty())
            throw ToolError("no files under " + prefix);
        json rows = json::array();
        for (size_t i = (size_t)offset; i < dirs.size() && !budget.Exhausted(); ++i)
        {
            json row = { dirs[i].name, dirs[i].files, dirs[i].bytes };
            if (budget.Take(row))
                rows.push_back(std::move(row));
        }
        return ToolResult().Json({
            { "prefix", prefix },
            { "files_here", here.files },
            { "bytes_here", here.bytes },
            { "total_dirs", dirs.size() },
            { "offset", offset },
            { "truncated", budget.Exhausted() },
            { "columns", { "dir", "files", "bytes" } },
            { "rows", std::move(rows) },
        });
    }

    bool IsTextExtension(std::string_view name)
    {
        const std::string_view extension = mpq::Extension(name);
        return std::any_of(std::begin(kTextExtensions), std::end(kTextExtensions), [&](std::string_view e) { return mpq::EqualsI(e, extension); });
    }

    ToolError BadRegex(const std::runtime_error& e)
    {
        return ToolError(fmt::format("bad regular expression: {}", e.what()));
    }

    // boost::regex_search gives up on a pattern that backtracks too much by throwing std::runtime_error.
    bool LineMatches(const boost::regex& regex, const char* begin, const char* end)
    {
        try
        {
            return boost::regex_search(begin, end, regex);
        }
        catch (const std::runtime_error& e)
        {
            throw BadRegex(e);
        }
    }

    ToolResult GrepFiles(const mpq::GameFileSystem& gfs, const Args& a)
    {
        boost::regex regex;
        try
        {
            regex.assign(a.Require("text"), boost::regex::perl | boost::regex::icase);
        }
        catch (const boost::regex_error& e)
        {
            throw BadRegex(e);
        }
        const FileFilter filter(a.Str("filter"), a);
        const int64_t offset = a.NonNegative("offset", 0);
        AnswerBudget budget(a.Positive("limit", kDefaultGrepHits));
        const auto deadline = std::chrono::steady_clock::now() + kGrepBudget;

        json hits = json::object();
        int64_t matched = 0, shown = 0;
        size_t scanned = 0;
        bool outOfTime = false;
        for (const auto& f : gfs.Files())
        {
            if (!filter.Matches(f.name) || (!filter.HasExtension() && !IsTextExtension(f.name)))
                continue;
            outOfTime = std::chrono::steady_clock::now() > deadline;
            if (budget.Exhausted() || outOfTime)
                break;
            const auto data = gfs.ReadFrom(f.archive, f.name);
            if (!data)
                continue;
            ++scanned;
            const char* const end = (const char*)data->data() + data->size();
            int line = 1;
            for (const char* begin = (const char*)data->data(); begin < end && !budget.Exhausted(); ++line)
            {
                const char* const newline = std::find(begin, end, '\n');
                const char* lineEnd = newline;
                if (lineEnd > begin && lineEnd[-1] == '\r')
                    --lineEnd;
                if (LineMatches(regex, begin, lineEnd) && matched++ >= offset)
                {
                    json hit = { line, std::string(begin, std::min<size_t>(lineEnd - begin, kMaxGrepLineBytes)) };
                    if (budget.Take(hits.contains(f.name) ? hit : json::array({ f.name, hit })))
                    {
                        hits[f.name].push_back(std::move(hit));
                        ++shown;
                    }
                }
                begin = newline < end ? newline + 1 : end;
            }
        }
        return ToolResult().Json({ { "offset", offset }, { "matches", shown }, { "files_scanned", scanned }, { "truncated", budget.Exhausted() || outOfTime }, { "hits", std::move(hits) } });
    }

    ToolResult WhichInChain(const mpq::GameFileSystem& gfs, const std::string& name, const std::vector<mpq::ChainEntry>& chain)
    {
        const auto entryJson = [](const mpq::ChainEntry& entry) -> json { return { { "archive", entry.archive }, { "priority", entry.position } }; };
        const auto rowsOf = [&](auto first, auto last) {
            json rows = json::array();
            std::for_each(first, last, [&](const mpq::ChainEntry& entry) { rows.push_back(entryJson(entry)); });
            return rows;
        };
        const auto wholeBelow = [&](auto from) { return std::find_if(from, chain.end(), [](const mpq::ChainEntry& entry) { return !entry.marker && !entry.patch; }); };
        const auto marker = std::find_if(chain.begin(), chain.end(), [](const mpq::ChainEntry& entry) { return entry.marker; });
        if (marker != chain.end() && gfs.FindDeletion(name) >= 0)
            return ToolResult().Json({ { "name", name }, { "deleted_by", entryJson(*marker) }, { "shadowed_copies", rowsOf(wholeBelow(marker), chain.end()) } });
        const auto readFrom = wholeBelow(chain.begin());
        if (readFrom == chain.end())
            throw ToolError(mpq::ExplainNotFound(gfs, name, kLocaleParameter));
        return ToolResult().Json({
            { "name", name },
            { "size", gfs.FileSize(gfs.FindArchive(name), name).value_or(0) },
            { "read_from", entryJson(*readFrom) },
            { "patched_by", rowsOf(chain.begin(), readFrom) },
            { "shadowed_copies", rowsOf(readFrom + 1, chain.end()) },
        });
    }

    ToolResult WhichFile(const mpq::GameFileSystem& gfs, const Args& a)
    {
        const std::string name = a.Require("name");
        if (const std::vector<mpq::ChainEntry> chain = gfs.ChainEntries(name); !chain.empty())
            return WhichInChain(gfs, name, chain);
        const auto all = gfs.FindAllArchives(name);
        const int deletedBy = gfs.FindDeletion(name);
        if (all.empty() && deletedBy < 0)
            throw ToolError(mpq::ExplainNotFound(gfs, name, kLocaleParameter));
        const auto archiveJson = [&](int index) -> json {
            const auto& e = gfs.Archives()[index].entry;
            return { { "archive", e.relative }, { "priority", e.priority }, { "index", index } };
        };
        json alsoIn = json::array();
        for (size_t i = deletedBy >= 0 ? 0 : 1; i < all.size(); ++i)
            alsoIn.push_back(archiveJson(all[i]));
        if (deletedBy >= 0)
            return ToolResult().Json({ { "name", name }, { "deleted_by", archiveJson(deletedBy) }, { "shadowed_copies", alsoIn } });
        return ToolResult().Json({
            { "name", name },
            { "size", gfs.FileSize(all[0], name).value_or(0) },
            { "read_from", archiveJson(all[0]) },
            { "shadowed_copies", alsoIn },
        });
    }

    size_t WithoutCutCharacter(const std::vector<uint8_t>& data, size_t offset, size_t length)
    {
        const size_t end = offset + length;
        if (end >= data.size())
            return length;
        for (size_t back = 0; back <= 3 && back < length; ++back)
            if ((data[end - back] & 0xC0) != 0x80)
                return length - back;
        return length;
    }

    struct WholeLines
    {
        size_t offset;
        size_t length;
        std::optional<int64_t> nextLine;
    };

    WholeLines LinesThatFit(const std::vector<uint8_t>& data, int64_t firstLine, int64_t lines)
    {
        auto start = data.begin();
        for (int64_t line = firstLine; line > 1 && start != data.end(); --line)
        {
            start = std::find(start, data.end(), (uint8_t)'\n');
            start += start != data.end();
        }
        auto end = start;
        int64_t taken = 0;
        while (taken < lines && end != data.end())
        {
            auto next = std::find(end, data.end(), (uint8_t)'\n');
            next += next != data.end();
            if ((size_t)(next - start) > kInlinePayloadBytes)
                break;
            end = next;
            ++taken;
        }
        const size_t offset = (size_t)(start - data.begin());
        if (taken == 0 && start != data.end())
            throw ToolError(fmt::format("line {} alone is over the {} KB limit: read it with offset and length, from offset {}", firstLine, kInlineResultBytes / 1024, offset));
        return { offset, (size_t)(end - start), end != data.end() ? std::optional(firstLine + taken) : std::nullopt };
    }

    ToolResult ReadFileTool(const mpq::GameFileSystem& gfs, const Args& a)
    {
        const std::string name = a.Require("name");
        const int archive = (int)(a.Has("archive") ? a.NonNegative("archive", 0) : -1);
        if (archive >= (int)gfs.Archives().size())
            throw ToolError("archive index out of range");
        std::vector<uint8_t> data = ReadFile(gfs, name, archive);

        const bool byLine = a.Has("line") || a.Has("lines");
        std::string encoding = mpq::ToLower(a.Str("encoding", "auto"));
        if (byLine && (a.Has("offset") || a.Has("length") || encoding == "hex" || encoding == "base64"))
            throw ToolError("line and lines give whole lines of text: they do not go with offset, length or encoding hex or base64");
        size_t offset = (size_t)std::min<int64_t>(a.NonNegative("offset", 0), (int64_t)data.size());
        if (encoding == "auto")
            encoding = byLine || enc::LooksLikeText(data.data(), std::min<size_t>(data.size(), 4096)) ? "text" : "hex";

        size_t cap, dflt;
        if (encoding == "text")      { cap = kInlinePayloadBytes; dflt = cap; }
        else if (encoding == "hex")  { cap = kMaxHex;    dflt = 4096; }
        else if (encoding == "base64") { cap = kMaxBase64; dflt = cap; }
        else
            throw ToolError("encoding must be auto, text, hex or base64");
        size_t length = 0;
        std::optional<int64_t> nextLine;
        if (byLine)
        {
            const WholeLines lines = LinesThatFit(data, a.Positive("line", 1), a.Positive("lines", kDefaultLines));
            offset = lines.offset;
            length = lines.length;
            nextLine = lines.nextLine;
        }
        else
        {
            length = std::min(data.size() - offset, (size_t)std::min<int64_t>(a.NonNegative("length", (int64_t)dflt), (int64_t)cap));
            if (encoding == "text")
                length = WithoutCutCharacter(data, offset, length);
        }

        const int from = archive >= 0 ? archive : gfs.FindArchive(name);
        json meta = {
            { "name", name },
            { "size", data.size() },
            { "archive", from >= 0 ? gfs.Archives()[from].entry.relative : "" },
            { "offset", offset },
            { "length", length },
            { "encoding", encoding },
            { "truncated", offset + length < data.size() },
        };
        if (byLine)
            meta["total_lines"] = std::count(data.begin(), data.end(), (uint8_t)'\n') + (data.empty() || data.back() == '\n' ? 0 : 1);
        if (nextLine)
            meta["next_line"] = *nextLine;
        ToolResult r;
        r.Json(meta);
        if (encoding == "text")
            r.Text(std::string((const char*)data.data() + offset, length));
        else if (encoding == "hex")
            r.Text(enc::HexDump(data.data() + offset, length, offset));
        else
            r.Text(enc::Base64(data.data() + offset, length));
        return r;
    }

    ToolResult UnpackFiles(const mpq::GameFileSystem& gfs, const Args& a)
    {
        if (a.Has("name"))
            throw ToolError("unpack selects files with 'filter', 'prefix' or 'extension'; extract writes the one file 'name' gives");
        const std::string pattern = a.Str("filter");
        if (pattern.empty() && !a.Has("prefix") && !a.Has("extension"))
            throw ToolError("select the files with 'filter', 'prefix' or 'extension'");
        const FileFilter filter(pattern, a);
        const std::string outText = a.Require("out_path");
        const fs::path dir = AbsolutePath("out_path", outText);
        if (!NamesAFolder(dir, outText))
            throw ToolError("filters select many files: end out_path with \\ to name a folder: " + outText);
        const int64_t limit = a.Positive("limit", kDefaultExtracted);

        const mpq::NamePredicate wanted = [&](std::string_view name) { return filter.Matches(name); };
        mpq::FileSelection selection = a.Flag("unnamed") ? mpq::SelectFilesWithUnnamed(gfs, wanted) : mpq::SelectFiles(gfs, wanted);
        const int64_t matched = (int64_t)selection.files.size();
        if (matched > limit)
            selection.files.resize((size_t)limit);
        const mpq::ExtractReport report = mpq::ExtractFiles(gfs, selection, dir, IgnoreProgress);
        json out = {
            { "matched", matched },
            { "written", report.written },
            { "bytes", report.bytes },
            { "out_dir", mpq::PathToUtf8(dir) },
            { "truncated", matched > limit },
            { "failures", report.failures.size() },
        };
        out.update(mpq::SkippedEntriesJson(report.skipped));
        AnswerBudget budget(INT64_MAX);
        json failed = json::array();
        for (const mpq::ExtractFailure& failure : report.failures)
        {
            json item = { { "name", failure.name }, { "reason", failure.reason } };
            if (!budget.Take(item))
                break;
            failed.push_back(std::move(item));
        }
        if (!failed.empty())
            out["failed"] = std::move(failed);
        return ToolResult().Json(out);
    }

    ToolResult ExtractFile(const mpq::GameFileSystem& gfs, const Args& a)
    {
        const std::string name = a.Require("name");
        if (name.find_first_of("*?") != std::string::npos)
            throw ToolError("extract writes one file; unpack writes the files a 'filter' selects");

        const std::string outText = a.Require("out_path");
        fs::path out = AbsolutePath("out_path", outText);
        const int archive = gfs.FindArchive(name);
        std::optional<mpq::ArchiveFile> file = gfs.OpenFrom(archive, name);
        if (!file)
            throw ToolError(mpq::ExplainNotFound(gfs, name, kLocaleParameter));
        if (NamesAFolder(out, outText))
        {
            if (const std::optional<std::string> problem = mpq::ExtractPathProblem(name))
                throw ToolError(fmt::format("{}: {}", name, *problem));
            out /= mpq::PathFromUtf8(name);
        }
        const uint32_t size = mpq::StreamToDisk(*file, out);
        std::error_code ec;
        return ToolResult().Json({
            { "name", name },
            { "written", mpq::PathToUtf8(fs::absolute(out, ec)) },
            { "size", size },
            { "archive", gfs.Archives()[archive].entry.relative },
        });
    }

    ToolResult DbcDescribe(Session& s, const Args& a)
    {
        const std::string table = a.Require("table");
        const mpq::DbTableInfo info = DescribeTable(s, table);
        mpq::SqlResult cols = RunSql(s, fmt::format("PRAGMA table_info(\"{}\")", info.name));
        json columns = json::array();
        for (const auto& r : cols.rows)
            columns.push_back(r[1] + " " + r[2]);
        json out = {
            { "table", info.name },
            { "struct", info.structName.empty() ? json(nullptr) : json(info.structName) },
            { "rows", info.rows },
        };
        if (!mpq::FindWdbCache(s.Fs().Release(), info.name))
        {
            const auto& t = SetTable(s, info.name);
            out["record_size"] = t.file.RecordSize();
            out["client_record_size"] = t.layout.memorySize;
            out["layout_matched"] = t.layout.matched;
            if (!t.layout.note.empty())
                out["layout_note"] = t.layout.note;
        }
        out["columns"] = std::move(columns);
        return ToolResult().Json(out);
    }

    std::optional<uint32_t> RowOf(const mpq::DbcSet::Table& t, const Args& a, const char* idKey)
    {
        return t.Row((int32_t)a.Int(idKey, 0));
    }

    ToolResult DbcRow(Session& s, const Args& a)
    {
        const std::string table = a.Require("table");
        if (mpq::FindWdbCache(s.Fs().Release(), table))
            throw ToolError(fmt::format("{0} has no record layout; use sql: SELECT * FROM {0} WHERE entry = N", table));
        const auto& t = SetTable(s, table);
        std::optional<uint32_t> row;
        if (a.Has("id"))
            row = RowOf(t, a, "id");
        else if (a.Has("index"))
        {
            const int64_t i = a.Int("index", 0);
            if (i >= 0 && i < (int64_t)t.file.RecordCount())
                row = (uint32_t)i;
        }
        else
            throw ToolError("pass 'id' (value of the first column) or 'index' (0-based record number)");
        if (!row)
            throw ToolError("no such record in " + t.name);

        json values = json::object();
        size_t omitted = 0;
        for (const auto& c : t.columns)
        {
            json v = mpq::FlatCellJson(t.file, c, *row);
            if (IsBlank(v) && &c != &t.columns.front())
                ++omitted;
            else
                values[c.name] = std::move(v);
        }
        return ToolResult().Json({
            { "table", t.name },
            { "index", *row },
            { "file_offset", sizeof(mpq::DbcHeader) + (uint64_t)*row * t.file.RecordSize() },
            { "client_offset", (uint64_t)*row * t.layout.memorySize },
            { "omitted_blank_columns", omitted },
            { "values", values },
        });
    }

    ToolResult DbcDiff(Session& s, const Args& a)
    {
        const auto& t = SetTable(s, a.Require("table"));
        if (!a.Has("id") || !a.Has("other"))
            throw ToolError("pass 'id' and 'other': the first-column values of the two records");
        const std::optional<uint32_t> first = RowOf(t, a, "id"), second = RowOf(t, a, "other");
        if (!first || !second)
            throw ToolError("no such record in " + t.name);
        json rows = json::array();
        size_t same = 0;
        for (const auto& c : t.columns)
        {
            json x = mpq::FlatCellJson(t.file, c, *first), y = mpq::FlatCellJson(t.file, c, *second);
            if (x == y)
                ++same;
            else
                rows.push_back({ c.name, std::move(x), std::move(y) });
        }
        return ToolResult().Json({ { "table", t.name }, { "same_columns", same }, { "columns", { "column", "a", "b" } }, { "rows", std::move(rows) } });
    }

    struct CellHasBits
    {
        uint32_t bits;

        bool operator()(uint32_t v) const { return v == bits; }
        bool operator()(int32_t v) const { return (uint32_t)v == bits; }
        bool operator()(float) const { return false; }
        bool operator()(std::string_view) const { return false; }
    };

    ToolResult DbcSearch(Session& s, const Args& a)
    {
        const bool byValue = a.Has("value");
        const std::string text = a.Str("text");
        if (!byValue && text.empty())
            throw ToolError("pass 'value' (a 32-bit integer cell) or 'text' (substring of a string cell)");
        const uint32_t bits = (uint32_t)a.Int("value", 0);
        const std::string tablePattern = a.Str("table"), columnPattern = a.Str("column");
        const int64_t offset = a.NonNegative("offset", 0);
        AnswerBudget budget(a.Positive("limit", kDefaultSearchHits));

        auto columnWanted = [&](mpq::ColType type, std::string_view name) {
            const bool stringCell = type == mpq::ColType::String || type == mpq::ColType::LocString;
            return (byValue ? !stringCell && type != mpq::ColType::Float : stringCell) && mpq::NameMatches(columnPattern, name);
        };

        json rows = json::array();
        size_t total = 0;
        for (const mpq::DbcSchema* schema : mpq::AllSchemas(s.Fs().Release()))
        {
            if (!mpq::NameMatches(tablePattern, schema->table))
                continue;
            const auto flat = mpq::FlattenSchema(*schema);
            if (std::none_of(flat.begin(), flat.end(), [&](const mpq::FlatColumn& c) { return columnWanted(c.type, c.name); }))
                continue;
            const mpq::DbcSet::Table* t = s.Db().Set().Get(schema->table);
            if (!t)
                continue;
            for (const auto& c : t->columns)
            {
                if (!columnWanted(c.type, c.name))
                    continue;
                size_t count = 0;
                json ids = json::array();
                for (uint32_t r = 0; r < t->file.RecordCount(); ++r)
                {
                    const bool hit = byValue ? mpq::VisitFlatCell(t->file, c, r, CellHasBits{ bits }) : mpq::ContainsTextI(mpq::FlatCellString(t->file, c, r), text);
                    if (!hit)
                        continue;
                    if (count++ < kSampleIds)
                        ids.push_back(t->Int(r, 0));
                }
                if (!count || (int64_t)total++ < offset)
                    continue;
                json row = { t->name, c.name, count, std::move(ids) };
                if (budget.Take(row))
                    rows.push_back(std::move(row));
            }
        }
        return ToolResult().Json({ { "columns_matched", total }, { "offset", offset }, { "truncated", budget.Exhausted() }, { "columns", { "table", "column", "rows", "first_ids" } }, { "rows", std::move(rows) } });
    }

    ToolResult DbcSql(Session& s, const Args& a)
    {
        const std::string sql = a.Require("sql");
        const int64_t maxRows = a.NonNegative("max_rows", kDefaultRows);
        const mpq::SqlResult res = RunSql(s, sql, (size_t)maxRows, kInlinePayloadBytes);
        if (maxRows > 0 && res.truncated && res.rows.empty())
            throw ToolError(fmt::format("the first row alone is over the {} KB limit: select fewer columns or substr() the long ones", kInlineResultBytes / 1024));
        return ToolResult().Json(ResultToJson(res));
    }

    std::string_view ArrayStem(std::string_view name)
    {
        return name.substr(0, name.find('['));
    }

    std::string CMemberName(std::string_view name)
    {
        static constexpr std::string_view kKeywords[] = { "float", "friend", "int", "operator" };
        const std::string id = mpq::SqlIdentifier(name);
        return std::find(std::begin(kKeywords), std::end(kKeywords), id) != std::end(kKeywords) ? id + "_" : id;
    }

    ToolResult DbcStruct(Session& s, const Args& a)
    {
        const auto& t = SetTable(s, a.Require("table"));
        const mpq::DbcFile& file = t.file;
        const mpq::DbcLayout& layout = t.layout;
        std::string structName = a.Str("struct_name");
        if (structName.empty())
            structName = layout.schema && !layout.schema->structName.empty() ? layout.schema->structName : t.name + "Rec";

        std::string out = fmt::format("// {}.dbc: {} records; {} bytes per record in the file, {} in the client's array\n", t.name, file.RecordCount(), file.RecordSize(), layout.memorySize);
        if (!layout.schema)
            out += "// no field names known for this table: types guessed from the data\n";
        else if (!layout.matched)
            out += "// PARTIAL layout: " + layout.note + "\n";
        out += fmt::format("struct {}\n{{\n", structName);

        auto line = [&](uint32_t offset, const std::string& decl) { fmt::format_to(std::back_inserter(out), "    /* 0x{:03X} */ {};\n", offset, decl); };

        if (!layout.schema)
        {
            for (const auto& c : t.columns)
                line(c.memoryOffset, fmt::format("{} {}", kCTypes[(size_t)c.type], c.name));
        }
        const auto& cols = layout.columns;
        for (size_t c = 0; c < cols.size(); ++c)
        {
            const auto& lc = cols[c];
            if (lc.type == mpq::ColType::Packed)
            {
                std::vector<std::string> members;
                boost::algorithm::split(members, lc.name, boost::algorithm::is_any_of("/"));
                for (std::string& member : members)
                    member = CMemberName(member);
                line(lc.memoryOffset, "uint8_t " + boost::algorithm::join(members, ", "));
                continue;
            }
            const std::string_view stem = ArrayStem(lc.name);
            size_t count = 1;
            while (stem.size() != lc.name.size() && c + count < cols.size() && cols[c + count].type == lc.type && ArrayStem(cols[c + count].name) == stem)
                ++count;
            const std::string member = fmt::format("{} {}", kCTypes[(size_t)lc.type], CMemberName(stem));
            line(lc.memoryOffset, stem.size() == lc.name.size() ? member : fmt::format("{}[{}]", member, count));
            c += count - 1;
        }
        if (layout.generatedIdOffset)
            line(*layout.generatedIdOffset, "int32_t generatedId");
        out += "};\n";
        if (layout.matched)
            fmt::format_to(std::back_inserter(out), "static_assert(sizeof({}) == {});\n", structName, layout.memorySize);
        return ToolResult().Text(out);
    }

    ToolResult Candidates(const json& found, int64_t limit, const char* hint)
    {
        AnswerBudget budget(limit);
        json shown = json::array();
        for (const json& candidate : found)
            if (budget.Take(candidate))
                shown.push_back(candidate);
        return ToolResult().Json({ { "matches", Tabular(shown) }, { "truncated", budget.Exhausted() }, { "hint", hint } });
    }

    ToolResult ForSpell(Session& s, const Args& a, ToolResult (*answer)(Session&, uint32_t))
    {
        if (a.Has("id"))
            return answer(s, (uint32_t)a.Int("id", 0));
        if (!a.Has("name"))
            throw ToolError("pass 'id' or 'name'");
        const std::string name = a.Str("name");
        const int64_t limit = std::min<int64_t>(a.Positive("limit", 50), 1000);
        const auto matches = s.Db().Spell().FindByName(name, (size_t)limit + 1);
        if (matches.empty())
            throw ToolError("no spell named like \"" + name + "\"");
        if (matches.size() == 1)
            return answer(s, matches[0].id);
        json list = json::array();
        for (const auto& m : matches)
            list.push_back({ { "id", m.id }, { "name", m.name }, { "nameSubtext", m.rank }, { "playerSpell", m.playerSpell } });
        return Candidates(list, limit, "pass id for the full answer");
    }

    ToolResult SpellInfo(Session& s, uint32_t id)
    {
        std::string err;
        const std::string text = s.Db().Spell().Describe(id, s.Db().SpellBranch(), &err);
        if (text.empty())
            throw ToolError(err.empty() ? fmt::format("spell {} not found", id) : err);
        return ToolResult().Text(text);
    }

    std::string IdList(const std::vector<int64_t>& ids)
    {
        std::string out;
        for (int64_t id : ids)
            fmt::format_to(std::back_inserter(out), "{}{}", out.empty() ? "" : ",", id);
        return out;
    }

    using OriginsBySpell = boost::unordered_flat_map<int64_t, std::string>;

    // Where a release keeps what lookup answers with: each query gives 3.3.5a's column names, so the answers read alike.
    // {0} is the spell id or the list of ids.
    struct LookupSql
    {
        std::string_view spells;
        std::string_view effects;
        std::string_view target;
        std::string_view modifiers;
        std::string_view ownModifiers;
        OriginsBySpell (*origins)(Session& s, const std::string& sources);
        std::string_view itemTable;    // what the items are read from
        std::string_view items;        // FROM source of the items with the columns of ItemCache
        std::string_view itemTableMissing;
        std::string_view noItem;
        std::string_view itemRowSource;
    };

    const LookupSql& Lookups(Session& s);

    json SpellSummaries(Session& s, const std::vector<int64_t>& ids)
    {
        json out = json::object();
        if (ids.empty())
            return out;
        const std::string list = IdList(ids);
        mpq::SqlResult sp = RunSql(s, fmt::format(fmt::runtime(Lookups(s).spells), list));
        for (const auto& row : RowsToJson(sp))
            out[fmt::to_string(row["id"].get<int64_t>())] = WithoutBlanks(row);
        mpq::SqlResult ef = RunSql(s, fmt::format(fmt::runtime(Lookups(s).effects), list));
        for (auto& row : RowsToJson(ef))
        {
            const std::string key = fmt::to_string(row["spell"].get<int64_t>());
            row.erase("spell");
            if (row["triggerSpell"] == 0 && (row["auraName"] == "DUMMY" || row["effectName"] == "DUMMY"))
                row["note"] = "scripted (server-side) proc: the spells it applies are not referenced from DBC";
            if (out.contains(key))
                out[key]["effects"].push_back(WithoutBlanks(row));
        }
        return out;
    }

    std::optional<ToolResult> ItemFromDbc(Session& s, const Args& a)
    {
        if (!a.Has("id"))
            return std::nullopt;
        const auto& t = SetTable(s, "Item");
        const std::optional<uint32_t> row = RowOf(t, a, "id");
        if (!row)
            return std::nullopt;
        json out = json::object();
        for (const auto& c : t.columns)
            out[c.name] = mpq::FlatCellJson(t.file, c, *row);
        return ToolResult().Json({ { "source", Lookups(s).itemRowSource }, { "item", WithoutBlanks(out) } });
    }

    ToolResult ItemInfo(Session& s, const Args& a)
    {
        mpq::DbcDatabase& db = s.Db();
        const LookupSql& lookups = Lookups(s);
        std::string err;
        if (!db.LoadTable(std::string(lookups.itemTable), err))
        {
            if (auto fromDbc = ItemFromDbc(s, a))
                return *fromDbc;
            throw ToolError(fmt::format(fmt::runtime(lookups.itemTableMissing), fmt::arg("error", err), fmt::arg("folder", mpq::PathToUtf8(db.WdbFolder()))));
        }

        std::string where, closestFirst;
        if (a.Has("id"))
            where = fmt::format("entry = {}", a.Int("id", 0));
        else if (a.Has("name"))
        {
            const std::string name = a.Str("name");
            std::string needle = name;
            for (const char* wildcard : { "\\", "%", "_" })
                boost::algorithm::replace_all(needle, std::string(wildcard), std::string("\\") + wildcard);
            where = "name LIKE " + mpq::SqlQuoted("%" + needle + "%") + " ESCAPE '\\'";
            closestFirst = fmt::format("name = {} COLLATE NOCASE DESC, name LIKE {} ESCAPE '\\' DESC, ", mpq::SqlQuoted(name), mpq::SqlQuoted(needle + "%"));
        }
        else
            throw ToolError("pass 'id' (item entry) or 'name'");

        const int64_t limit = std::min<int64_t>(a.Positive("limit", 20), 500);
        mpq::SqlResult items = RunSql(s, fmt::format("SELECT * FROM {} WHERE {} ORDER BY {}itemLevel DESC, entry LIMIT {}", lookups.items, where, closestFirst, limit + 1));
        if (items.rows.empty())
        {
            if (auto fromDbc = ItemFromDbc(s, a))
                return *fromDbc;
            throw ToolError(fmt::format(fmt::runtime(lookups.noItem), fmt::arg("where", where)));
        }
        json rows = RowsToJson(items);
        if (rows.size() > 1 && !a.Has("id"))
        {
            json list = json::array();
            for (const json& row : rows)
                list.push_back({ { "entry", row["entry"] }, { "name", row["name"] }, { "itemLevel", row["itemLevel"] },
                                 { "quality", row["quality"] }, { "requiredLevel", row["requiredLevel"] } });
            return Candidates(list, limit, "pass entry as id for the full record");
        }

        json item = rows[0];
        auto enumName = [&](const char* set, const json& v) -> json {
            if (!v.is_number())
                return nullptr;
            const mpq::EnumSet* e = mpq::FindEnumSet(s.Fs().Release(), set);
            return e ? json(mpq::EnumNameOr(*e, (int32_t)v.get<int64_t>())) : json(nullptr);
        };
        json out = {
            { "entry", item["entry"] },
            { "name", item["name"] },
            { "qualityName", enumName("itemQuality", item["quality"]) },
            { "className", enumName("itemClass", item["class"]) },
            { "subClass", item["subClass"] },
            { "inventoryTypeName", enumName("inventoryType", item["inventoryType"]) },
            { "itemLevel", item["itemLevel"] },
            { "requiredLevel", item["requiredLevel"] },
            { "bondingName", enumName("itemBonding", item["bonding"]) },
            { "displayId", item["displayId"] },
            { "flags_0", item["flags_0"] },
            { "flags_1", item["flags_1"] },
            { "description", item["description"] },
        };
        json stats = json::array();
        for (int i = 0; i < 10; ++i)
        {
            const json& t = item[fmt::format("statType_{}", i)];
            const json& v = item[fmt::format("statValue_{}", i)];
            if (v.is_number() && v.get<int64_t>() != 0)
                stats.push_back({ { "statTypeName", enumName("itemStat", t) }, { "statValue", v } });
        }
        out["stats"] = stats;
        if (item["damageMax_0"].is_number() && item["damageMax_0"].get<double>() > 0)
            for (const char* k : { "damageMin_0", "damageMax_0", "damageType_0", "delay" })
                out[k] = item[k];
        for (const char* k : { "resistances_0", "resistances_1", "resistances_2", "resistances_3", "resistances_4", "resistances_5", "resistances_6",
                               "itemSet", "socketBonus", "gemProperties", "maxDurability", "randomProperty", "randomSuffix", "startQuest", "itemLimitCategory",
                               "socketColor_0", "socketColor_1", "socketColor_2" })
            if (item[k].is_number() && item[k].get<int64_t>() != 0)
                out[k] = item[k];

        std::vector<int64_t> spellIds;
        json spells = json::array();
        for (int i = 0; i < 5; ++i)
        {
            const std::string k = fmt::format("_{}", i);
            const json& id = item["spellId" + k];
            if (!id.is_number() || id.get<int64_t>() == 0)
                continue;
            spellIds.push_back(id.get<int64_t>());
            spells.push_back({
                { "spellId", id },
                { "spellTriggerName", enumName("itemSpellTrigger", item["spellTrigger" + k]) },
                { "spellCharges", item["spellCharges" + k] },
                { "spellCooldown", item["spellCooldown" + k] },
                { "spellCategory", item["spellCategory" + k] },
                { "spellCategoryCooldown", item["spellCategoryCooldown" + k] },
            });
        }
        json summaries = SpellSummaries(s, spellIds);
        for (auto& sp : spells)
        {
            const std::string key = fmt::to_string(sp["spellId"].get<int64_t>());
            if (summaries.contains(key))
                sp["spell"] = summaries[key];
        }
        out["spells"] = spells;

        if (out.contains("itemSet"))
        {
            mpq::SqlResult set = RunSql(s, fmt::format("SELECT * FROM ItemSet WHERE id = {}", out["itemSet"].get<int64_t>()));
            if (!set.rows.empty())
                out["set"] = WithoutBlanks(RowsToJson(set)[0]);
        }
        return ToolResult().Json(out);
    }

    std::string CellText(const json& v)
    {
        return v.is_string() ? v.get<std::string>() : v.dump();
    }

    OriginsBySpell WotlkOrigins(Session& s, const std::string& srcList)
    {
        OriginsBySpell origin;
        mpq::SqlResult tal = RunSql(s, "SELECT r.spell, r.talent, r.rank, r.tier, r.col, tt.name AS tab FROM TalentRanks r "
                                       "LEFT JOIN TalentTab tt ON tt.id = r.tab WHERE r.spell IN (" + srcList + ")");
        for (const auto& r : RowsToJson(tal))
            origin[r["spell"].get<int64_t>()] = fmt::format("talent {}: {} tier {} column {} rank {}", CellText(r["talent"]), CellText(r["tab"]), CellText(r["tier"]), CellText(r["col"]), CellText(r["rank"]));
        mpq::SqlResult gl = RunSql(s, "SELECT spellId, id, glyphSlotFlags FROM GlyphProperties WHERE spellId IN (" + srcList + ")");
        // client tooltip: glyphSlotFlags ? MINOR_GLYPH : MAJOR_GLYPH
        for (const auto& r : RowsToJson(gl))
            origin[r["spellId"].get<int64_t>()] = fmt::format("glyph {} {}", CellText(r["id"]), r["glyphSlotFlags"] == 0 ? "major" : "minor");
        std::string setSql;
        for (int k = 0; k < 8; ++k)
            fmt::format_to(std::back_inserter(setSql), "{0}SELECT setSpellId_{1} AS spell, id, name, setThreshold_{1} AS pieces FROM ItemSet WHERE setSpellId_{1} IN ({2})", k ? " UNION ALL " : "", k, srcList);
        for (const auto& r : RowsToJson(RunSql(s, setSql)))
            origin[r["spell"].get<int64_t>()] = fmt::format("item set {}: {}, {} pieces", CellText(r["id"]), CellText(r["name"]), CellText(r["pieces"]));
        if (std::string ignored; s.Db().LoadTable(std::string(mpq::kItemCacheTable), ignored))
        {
            std::string itemSql;
            for (int k = 0; k < 5; ++k)
                fmt::format_to(std::back_inserter(itemSql), "{0}SELECT spellId_{1} AS spell, entry, name FROM ItemCache WHERE spellId_{1} IN ({2})", k ? " UNION ALL " : "", k, srcList);
            for (const auto& r : RowsToJson(RunSql(s, itemSql)))
                origin.try_emplace(r["spell"].get<int64_t>(), fmt::format("item {}: {}", CellText(r["entry"]), CellText(r["name"])));
        }
        return origin;
    }

    // 5.4.8 talents have no ranks: a talent is a class's choice in a tier.
    OriginsBySpell MopOrigins(Session& s, const std::string& srcList)
    {
        OriginsBySpell origin;
        mpq::SqlResult tal = RunSql(s, "SELECT t.SpellId AS spell, t.TalentID AS talent, c.name AS class, t.Row + 1 AS tier, t.Col + 1 AS col FROM Talent t "
                                       "LEFT JOIN ChrClasses c ON c.ClassID = t.playerClass WHERE t.SpellId IN (" + srcList + ")");
        for (const auto& r : RowsToJson(tal))
            origin[r["spell"].get<int64_t>()] = fmt::format("talent {}: {} tier {} column {}", CellText(r["talent"]), CellText(r["class"]), CellText(r["tier"]), CellText(r["col"]));
        mpq::SqlResult gl = RunSql(s, "SELECT SpellId, Id, TypeFlags FROM GlyphProperties WHERE SpellId IN (" + srcList + ")");
        for (const auto& r : RowsToJson(gl))
            origin[r["SpellId"].get<int64_t>()] = fmt::format("glyph {} {}", CellText(r["Id"]), r["TypeFlags"] == 0 ? "major" : "minor");
        std::string setSql;
        for (int k = 0; k < 8; ++k)
            fmt::format_to(std::back_inserter(setSql), "{0}SELECT spells_{1} AS spell, id, name, items_to_triggerspell_{1} AS pieces FROM ItemSet WHERE spells_{1} IN ({2})", k ? " UNION ALL " : "", k, srcList);
        for (const auto& r : RowsToJson(RunSql(s, setSql)))
            origin[r["spell"].get<int64_t>()] = fmt::format("item set {}: {}, {} pieces", CellText(r["id"]), CellText(r["name"]), CellText(r["pieces"]));
        std::string itemSql;
        for (int k = 0; k < 5; ++k)
            fmt::format_to(std::back_inserter(itemSql), "{0}SELECT SpellId_{1} AS spell, ID AS entry, Name AS name FROM \"Item-sparse\" WHERE SpellId_{1} IN ({2})", k ? " UNION ALL " : "", k, srcList);
        for (const auto& r : RowsToJson(RunSql(s, itemSql)))
            origin.try_emplace(r["spell"].get<int64_t>(), fmt::format("item {}: {}", CellText(r["entry"]), CellText(r["name"])));
        return origin;
    }

    constexpr LookupSql kWotlkLookups{
        "SELECT id, name, nameSubtext, spell_desc(id) AS description, spell_tooltip(id) AS auraDescription, procChance, procCharges, "
        "proc_type_mask(procTypeMask) AS procTypeMaskName, recoveryTime, categoryRecoveryTime, category, durationIndex, "
        "school_mask(schoolMask) AS schoolMaskName, flag_names('attributes', attributes) AS attributesName FROM Spell WHERE id IN ({0})",

        "SELECT e.spell, e.idx, effect_name(e.effect) AS effectName, aura_name(NULLIF(e.aura, 0)) AS auraName, e.basePoints + e.dieSides AS value, "
        "e.dieSides, e.miscValue, e.miscValueB, e.period, target_name(NULLIF(e.targetA, 0)) AS targetAName, target_name(NULLIF(e.targetB, 0)) AS targetBName, "
        "e.triggerSpell, t.name AS triggerName, t.nameSubtext AS triggerNameSubtext, spell_desc(e.triggerSpell) AS triggerDescription "
        "FROM SpellEffects e LEFT JOIN Spell t ON t.id = e.triggerSpell WHERE e.spell IN ({0}) ORDER BY e.spell, e.idx",

        "SELECT id, name, nameSubtext, spellClassSet, family_name(spellClassSet) AS spellClassSetName, spellClassMask_0, "
        "spellClassMask_1, spellClassMask_2 FROM Spell WHERE id = {0}",

        "SELECT e.spell AS source, s.name, s.nameSubtext, e.idx, e.aura, aura_name(e.aura) AS auraName, "
        "e.miscValue, mod_op(e.miscValue) AS opName, e.basePoints + e.dieSides AS value, e.mask0, e.mask1, e.mask2, "
        "s.procChance, proc_type_mask(s.procTypeMask) AS procTypeMaskName, s.durationIndex "
        "FROM SpellEffects e JOIN Spell s ON s.id = e.spell JOIN Spell t ON t.id = {0} "
        "WHERE e.aura IN (107, 108, 112) AND s.spellClassSet = t.spellClassSet "
        "AND mask_hits(e.mask0, e.mask1, e.mask2, t.spellClassMask_0, t.spellClassMask_1, t.spellClassMask_2) "
        "ORDER BY e.aura, e.miscValue, e.spell, e.idx",

        "SELECT e.idx, e.aura, aura_name(e.aura) AS auraName, e.miscValue, mod_op(e.miscValue) AS opName, e.basePoints + e.dieSides AS value, "
        "e.mask0, e.mask1, e.mask2, (SELECT COUNT(*) FROM SpellAffected a WHERE a.spell = e.spell AND a.idx = e.idx) AS affectedCount, "
        "(SELECT group_concat(DISTINCT t.name) FROM SpellAffected a JOIN Spell t ON t.id = a.affected WHERE a.spell = e.spell AND a.idx = e.idx) AS affectedNames "
        "FROM SpellEffects e WHERE e.spell = {0} AND e.aura IN (107, 108, 112) ORDER BY e.idx",

        WotlkOrigins,
        mpq::kItemCacheTable,
        "ItemCache",
        "item cache not available: {error} (expected in {folder}; the client writes it after seeing the item - start with --wdb to point at another cache folder)",
        "no cached item matches ({where}); the cache only holds items this client has seen",
        "Item.dbc: name and stats exist only in the item cache, which lacks this item",
    };

    // Spell links SpellMisc, SpellAuraOptions, SpellClassOptions and the others by id; Item-sparse has the item template.
    constexpr LookupSql kMopLookups{
        "SELECT s.Id AS id, s.SpellName AS name, s.Rank AS nameSubtext, spell_desc(s.Id) AS description, spell_tooltip(s.Id) AS auraDescription, "
        "a.procChance, a.procCharges, proc_type_mask(a.procFlags) AS procTypeMaskName, c.RecoveryTime AS recoveryTime, "
        "c.CategoryRecoveryTime AS categoryRecoveryTime, g.Category AS category, m.DurationIndex AS durationIndex, "
        "school_mask(m.SchoolMask) AS schoolMaskName, flag_names('attributes', m.Attributes) AS attributesName FROM Spell s "
        "LEFT JOIN SpellMisc m ON m.Id = s.SpellMiscId LEFT JOIN SpellAuraOptions a ON a.Id = s.SpellAuraOptionsId "
        "LEFT JOIN SpellCooldowns c ON c.Id = s.SpellCooldownsId LEFT JOIN SpellCategories g ON g.Id = s.SpellCategoriesId WHERE s.Id IN ({0})",

        "SELECT e.spell, e.idx, effect_name(e.effect) AS effectName, aura_name(NULLIF(e.aura, 0)) AS auraName, e.basePoints + e.dieSides AS value, "
        "e.dieSides, e.miscValue, e.miscValueB, e.period, target_name(NULLIF(e.targetA, 0)) AS targetAName, target_name(NULLIF(e.targetB, 0)) AS targetBName, "
        "e.triggerSpell, t.SpellName AS triggerName, t.Rank AS triggerNameSubtext, spell_desc(e.triggerSpell) AS triggerDescription "
        "FROM SpellEffects e LEFT JOIN Spell t ON t.Id = e.triggerSpell WHERE e.spell IN ({0}) ORDER BY e.spell, e.idx",

        "SELECT s.Id AS id, s.SpellName AS name, s.Rank AS nameSubtext, o.SpellFamilyName AS spellClassSet, family_name(o.SpellFamilyName) AS spellClassSetName, "
        "o.SpellFamilyFlags_0 AS spellClassMask_0, o.SpellFamilyFlags_1 AS spellClassMask_1, o.SpellFamilyFlags_2 AS spellClassMask_2, "
        "o.SpellFamilyFlags_3 AS spellClassMask_3 FROM Spell s LEFT JOIN SpellClassOptions o ON o.Id = s.SpellClassOptionsId WHERE s.Id = {0}",

        "SELECT e.spell AS source, s.SpellName AS name, s.Rank AS nameSubtext, e.idx, e.aura, aura_name(e.aura) AS auraName, "
        "e.miscValue, mod_op(e.miscValue) AS opName, e.basePoints + e.dieSides AS value, e.mask0, e.mask1, e.mask2, e.mask3, "
        "a.procChance, proc_type_mask(a.procFlags) AS procTypeMaskName, m.DurationIndex AS durationIndex "
        "FROM SpellEffects e JOIN Spell s ON s.Id = e.spell JOIN SpellClassOptions so ON so.Id = s.SpellClassOptionsId "
        "JOIN Spell t ON t.Id = {0} JOIN SpellClassOptions tco ON tco.Id = t.SpellClassOptionsId "
        "LEFT JOIN SpellAuraOptions a ON a.Id = s.SpellAuraOptionsId LEFT JOIN SpellMisc m ON m.Id = s.SpellMiscId "
        "WHERE e.aura IN (107, 108, 112) AND so.SpellFamilyName = tco.SpellFamilyName "
        "AND mask_hits(e.mask0, e.mask1, e.mask2, e.mask3, tco.SpellFamilyFlags_0, tco.SpellFamilyFlags_1, tco.SpellFamilyFlags_2, tco.SpellFamilyFlags_3) "
        "ORDER BY e.aura, e.miscValue, e.spell, e.idx",

        "SELECT e.idx, e.aura, aura_name(e.aura) AS auraName, e.miscValue, mod_op(e.miscValue) AS opName, e.basePoints + e.dieSides AS value, "
        "e.mask0, e.mask1, e.mask2, e.mask3, (SELECT COUNT(*) FROM SpellAffected a WHERE a.spell = e.spell AND a.idx = e.idx) AS affectedCount, "
        "(SELECT group_concat(DISTINCT t.SpellName) FROM SpellAffected a JOIN Spell t ON t.Id = a.affected WHERE a.spell = e.spell AND a.idx = e.idx) AS affectedNames "
        "FROM SpellEffects e WHERE e.spell = {0} AND e.aura IN (107, 108, 112) ORDER BY e.idx",

        MopOrigins,
        "Item-sparse",
        "(SELECT s.ID AS entry, s.Name AS name, s.Quality AS quality, i.Class AS class, i.SubClass AS subClass, s.InventoryType AS inventoryType, "
        "s.ItemLevel AS itemLevel, s.RequiredLevel AS requiredLevel, s.Bonding AS bonding, i.DisplayId AS displayId, s.Flags AS flags_0, s.Flags2 AS flags_1, "
        "s.Description AS description, "
        "s.ItemStatType_0 AS statType_0, s.ItemStatValue_0 AS statValue_0, s.ItemStatType_1 AS statType_1, s.ItemStatValue_1 AS statValue_1, "
        "s.ItemStatType_2 AS statType_2, s.ItemStatValue_2 AS statValue_2, s.ItemStatType_3 AS statType_3, s.ItemStatValue_3 AS statValue_3, "
        "s.ItemStatType_4 AS statType_4, s.ItemStatValue_4 AS statValue_4, s.ItemStatType_5 AS statType_5, s.ItemStatValue_5 AS statValue_5, "
        "s.ItemStatType_6 AS statType_6, s.ItemStatValue_6 AS statValue_6, s.ItemStatType_7 AS statType_7, s.ItemStatValue_7 AS statValue_7, "
        "s.ItemStatType_8 AS statType_8, s.ItemStatValue_8 AS statValue_8, s.ItemStatType_9 AS statType_9, s.ItemStatValue_9 AS statValue_9, "
        "s.SpellId_0 AS spellId_0, s.SpellTrigger_0 AS spellTrigger_0, s.SpellCharges_0 AS spellCharges_0, s.SpellCooldown_0 AS spellCooldown_0, "
        "s.SpellCategory_0 AS spellCategory_0, s.SpellCategoryCooldown_0 AS spellCategoryCooldown_0, "
        "s.SpellId_1 AS spellId_1, s.SpellTrigger_1 AS spellTrigger_1, s.SpellCharges_1 AS spellCharges_1, s.SpellCooldown_1 AS spellCooldown_1, "
        "s.SpellCategory_1 AS spellCategory_1, s.SpellCategoryCooldown_1 AS spellCategoryCooldown_1, "
        "s.SpellId_2 AS spellId_2, s.SpellTrigger_2 AS spellTrigger_2, s.SpellCharges_2 AS spellCharges_2, s.SpellCooldown_2 AS spellCooldown_2, "
        "s.SpellCategory_2 AS spellCategory_2, s.SpellCategoryCooldown_2 AS spellCategoryCooldown_2, "
        "s.SpellId_3 AS spellId_3, s.SpellTrigger_3 AS spellTrigger_3, s.SpellCharges_3 AS spellCharges_3, s.SpellCooldown_3 AS spellCooldown_3, "
        "s.SpellCategory_3 AS spellCategory_3, s.SpellCategoryCooldown_3 AS spellCategoryCooldown_3, "
        "s.SpellId_4 AS spellId_4, s.SpellTrigger_4 AS spellTrigger_4, s.SpellCharges_4 AS spellCharges_4, s.SpellCooldown_4 AS spellCooldown_4, "
        "s.SpellCategory_4 AS spellCategory_4, s.SpellCategoryCooldown_4 AS spellCategoryCooldown_4, "
        "s.ItemSet AS itemSet, s.SocketBonus AS socketBonus, s.GemProperties AS gemProperties, s.RandomProperty AS randomProperty, "
        "s.RandomSuffix AS randomSuffix, s.StartQuest AS startQuest, s.ItemLimitCategory AS itemLimitCategory, "
        "s.Color_0 AS socketColor_0, s.Color_1 AS socketColor_1, s.Color_2 AS socketColor_2 "
        "FROM \"Item-sparse\" s LEFT JOIN Item i ON i.ID = s.ID)",
        "Item-sparse not available: {error}",
        "no item matches ({where})",
        "Item.db2: Item-sparse lacks this item",
    };

    const LookupSql& Lookups(Session& s)
    {
        return s.Fs().Release() == mpq::ClientRelease::Mop ? kMopLookups : kWotlkLookups;
    }

    ToolResult SpellModifiers(Session& s, uint32_t id)
    {
        const LookupSql& lookups = Lookups(s);
        mpq::SqlResult target = RunSql(s, fmt::format(fmt::runtime(lookups.target), id));
        if (target.rows.empty())
            throw ToolError(fmt::format("spell {} not found", id));
        json out = { { "spell", RowsToJson(target)[0] } };

        // SPELL_AURA_ADD_FLAT_MODIFIER (107) / ADD_PCT_MODIFIER (108) / OVERRIDE_CLASS_SCRIPTS (112) whose class mask hits the spell
        json list = RowsToJson(RunSql(s, fmt::format(fmt::runtime(lookups.modifiers), id)));
        std::vector<int64_t> sources;
        for (const auto& m : list)
            sources.push_back(m["source"].get<int64_t>());
        const OriginsBySpell origin = sources.empty() ? OriginsBySpell() : lookups.origins(s, IdList(sources));
        for (auto& m : list)
        {
            const auto it = origin.find(m["source"].get<int64_t>());
            m["origin"] = it != origin.end() ? it->second : std::string("aura");
        }
        out["modified_by"] = Tabular(list);

        mpq::SqlResult own = RunSql(s, fmt::format(fmt::runtime(lookups.ownModifiers), id));
        if (!own.rows.empty())
            out["modifies"] = Tabular(RowsToJson(own));
        return ToolResult().Json(out);
    }

    json FileFacts(const mpq::GameFileSystem& gfs, const std::string& name, size_t size)
    {
        return { { "name", name }, { "size", size }, { "archive", gfs.Archives()[gfs.FindArchive(name)].entry.relative } };
    }

    json PagedFacts(json facts, const Args& a)
    {
        const int64_t offset = a.NonNegative("offset", 0);
        const int64_t limit = a.Positive("limit", kDefaultFiles);
        bool truncated = false;
        for (auto& item : facts.items())
        {
            json& list = item.value();
            if (!list.is_array())
                continue;
            const size_t begin = std::min((size_t)offset, list.size());
            const size_t end = std::min(begin + (size_t)limit, list.size());
            truncated = truncated || end < list.size();
            json page(list.begin() + begin, list.begin() + end);
            list = std::move(page);
        }
        facts["offset"] = offset;
        facts["truncated"] = truncated;
        if (mpq::DumpJson(facts).size() > kInlinePayloadBytes)
            throw ToolError(fmt::format("the facts are over the {} KB limit: page the lists with a lower limit", kInlineResultBytes / 1024));
        return facts;
    }

    ToolResult ProbeAnswer(const json& facts, const std::string& name, const std::vector<uint8_t>& data, const Args& a)
    {
        ToolResult r;
        r.Json(PagedFacts(facts, a));
        if (const int64_t maxSide = a.NonNegative("max_size", 0); maxSide > 0)
        {
            mpq::Image image;
            std::string error;
            if (!mpq::DecodeImage(mpq::Extension(name), data, image, &error))
                throw ToolError(fmt::format("max_size previews a texture: {}: {}", name, error));
            r.Image(mpq::EncodePng(mpq::Shrunk(image, (uint32_t)std::clamp<int64_t>(maxSide, 16, 1024))));
        }
        return r;
    }

    ToolResult ProbeInView(const mpq::GameFileSystem& gfs, const Args& a)
    {
        const std::string name = a.Require("name");
        const std::vector<uint8_t> data = ReadFile(gfs, name);
        json facts = FileFacts(gfs, name, data.size());
        facts.update(mpq::ProbeClientFile(gfs, name, data));
        return ProbeAnswer(facts, name, data, a);
    }

    fs::path DiskInputPath(const Args& a)
    {
        if (a.Has("name") || a.Has("mpq"))
            throw ToolError("'path' is a file on disk: it goes without 'name' and 'mpq'");
        return AbsolutePath("path", a.RequireText("path"));
    }

    ToolResult ProbeOnDisk(const Args& a)
    {
        const fs::path path = DiskInputPath(a);
        const std::vector<uint8_t> data = mpq::ReadInputFile(path);
        const std::string name = mpq::PathToUtf8(path);
        json facts{ { "path", name }, { "size", data.size() } };
        facts.update(mpq::ProbeFile(name, data));
        return ProbeAnswer(facts, name, data, a);
    }

    ToolResult ConvertInView(const mpq::GameFileSystem& gfs, const Args& a)
    {
        ToolOptions options(a, "convert", { "op", "name", "out_path", "mpq", "names_files", "patches", "open_flags", "locale" });
        return ToolResult().Json(mpq::ConvertClientFile(gfs, a.Require("name"), AbsolutePath("out_path", a.RequireText("out_path")), options, IgnoreProgress));
    }

    ToolResult ArchiveInfo(Session&, const Args& a)
    {
        return ToolResult().Json(mpq::ArchiveInfoJson(mpq::ReadArchiveSummary(SourceOf(a))));
    }

    ToolResult ArchiveEntries(Session&, const Args& a)
    {
        const mpq::ArchiveSource source = SourceOf(a);
        const std::string pattern = a.Str("filter");
        const int64_t offset = a.NonNegative("offset", 0);
        AnswerBudget budget(a.Positive("limit", kDefaultFiles));

        const mpq::MpqArchive archive = mpq::MpqArchive::OpenForList(source);
        const std::vector<mpq::ArchiveRecord> records = a.Flag("unnamed") ? mpq::ListEntriesWithUnnamed(archive, pattern) : mpq::ListEntries(archive, pattern);

        json rows = json::array();
        size_t next = std::min((size_t)offset, records.size());
        for (; next < records.size() && !budget.Full(); ++next)
        {
            const mpq::ArchiveRecord& record = records[next];
            json row = { record.name, mpq::LocaleToken(record.Key().locale), record.size, record.packedSize, mpq::EntryMethodToken(archive, record), record.patch,
                         record.time ? json(mpq::FileTimeToken(record.time)) : json(nullptr) };
            if (!budget.Take(row))
                break;
            rows.push_back(std::move(row));
        }
        return ToolResult().Json({
            { "total_matches", records.size() },
            { "offset", offset },
            { "truncated", next < records.size() },
            { "columns", { "name", "locale", "size", "packed_size", "method", "patch", "time" } },
            { "rows", std::move(rows) },
        });
    }

    ToolResult VerifyTool(Session&, const Args& a)
    {
        const mpq::VerifyReport report = mpq::VerifyArchive(SourceOf(a), IgnoreProgress);
        AnswerBudget budget(INT64_MAX);
        json errors = json::array();
        for (const mpq::VerifyFailure& failure : report.errors)
        {
            json error = { { "name", failure.name }, { "locale", mpq::LocaleToken(failure.locale) }, { "reason", failure.reason } };
            if (!budget.Take(error))
                break;
            errors.push_back(std::move(error));
        }
        return ToolResult().Json({
            { "checked", report.checked },
            { "unchecked", report.unchecked },
            { "unnamed", report.unnamed },
            { "not_downloaded", report.notDownloaded },
            { "keys_unknown", report.keysUnknown },
            { "signature", mpq::SignatureStateToken(report.signature) },
            { "note", report.note },
            { "errors", std::move(errors) },
            { "truncated", budget.Exhausted() },
        });
    }

    std::vector<mpq::Operation> OperationsOf(const json& list)
    {
        std::vector<mpq::Operation> operations = mpq::ParseOperations(list);
        mpq::RequireAbsolutePaths(operations);
        return operations;
    }

    ToolResult EditAnswer(const mpq::EditReport& report)
    {
        AnswerBudget budget(INT64_MAX);
        json warnings = json::array();
        for (const std::string& warning : report.warnings)
        {
            if (!budget.Take(warning))
                break;
            warnings.push_back(warning);
        }
        json answer = mpq::EditReportJson(report);
        answer["warnings"] = std::move(warnings);
        answer["truncated"] = budget.Exhausted();
        return ToolResult().Json(answer);
    }

    ToolResult CreateTool(Session& s, const Args& a)
    {
        const fs::path path = ArchivePath(a);
        ToolOptions options(a, "create", {});
        const mpq::ArchiveLayout layout = mpq::ReadArchiveLayout(options);
        const bool replace = options.Flag("replace");
        const mpq::EditTarget target = mpq::TargetForCreate(path, layout);
        if (!replace)
            mpq::RejectExisting(path);
        const std::vector<mpq::Operation> operations = a.Has("operations") ? OperationsOf(a.Value("operations")) : std::vector<mpq::Operation>();
        const mpq::CheckedOperations checked = mpq::CheckOperations(target, operations);
        s.ReleaseArchive(path);
        return EditAnswer(mpq::CreateArchive(path, layout, checked, IgnoreProgress));
    }

    ToolResult EditTool(Session& s, const Args& a)
    {
        const fs::path path = ArchivePath(a);
        const json& list = a.Value("operations");
        const mpq::EditTarget target = a.Flag("allow_unnamed") ? mpq::TargetAllowingUnnamed(path) : mpq::TargetForEdit(path);
        const mpq::CheckedOperations checked = mpq::CheckOperations(target, OperationsOf(list));
        s.ReleaseArchive(path);
        return EditAnswer(mpq::EditArchive(path, checked, IgnoreProgress));
    }

    ToolResult MergeNamesTool(Session& s, const Args& a)
    {
        const fs::path path = ArchivePath(a);
        const fs::path names = AbsolutePath("names_file", a.RequireText("names_file"));
        s.ReleaseArchive(path);
        return ToolResult().Json(mpq::NamesReportJson(mpq::MergeNamesInArchive(path, names, IgnoreProgress)));
    }

    using ViewRun = ToolResult (*)(const mpq::GameFileSystem&, const Args&);

    template <ViewRun Run>
    ToolResult OnView(Session& s, const Args& a)
    {
        if (!a.Has("mpq"))
            return Run(s.Fs(), a);
        mpq::GameFileSystem view;
        view.OpenArchive(SourceOf(a));
        return Run(view, a);
    }

    ToolResult ProbeTool(Session& s, const Args& a)
    {
        return a.Has("path") ? ProbeOnDisk(a) : OnView<ProbeInView>(s, a);
    }

    ToolResult ConvertTool(Session& s, const Args& a)
    {
        const fs::path output = AbsolutePath("out_path", a.RequireText("out_path"));
        s.ReleaseArchive(output);
        if (!a.Has("path"))
            return OnView<ConvertInView>(s, a);
        const fs::path input = DiskInputPath(a);
        ToolOptions options(a, "convert", { "op", "path", "out_path" });
        return ToolResult().Json(mpq::ConvertFile(input, output, options, IgnoreProgress));
    }

    struct Op
    {
        const char* name;
        ToolResult (*run)(Session&, const Args&);
    };

    constexpr std::string_view kViewParams[] = { "mpq", "names_files", "patches", "open_flags", "locale" };
    constexpr std::string_view kUnpackParams[] = { "mpq", "names_files", "patches", "open_flags", "locale", "unnamed" };
    constexpr std::string_view kInfoParams[] = { "op", "mpq", "names_files", "patches", "open_flags" };
    constexpr std::string_view kEntriesParams[] = { "op", "mpq", "names_files", "patches", "open_flags", "unnamed", "filter", "offset", "limit" };
    constexpr std::string_view kVerifyParams[] = { "op", "mpq", "names_files", "open_flags" };
    constexpr std::string_view kCreateParams[] = { "op", "mpq", "format", "sector", "max_files", "raw_chunk", "attributes", "no_listfile", "replace", "operations" };
    constexpr std::string_view kEditParams[] = { "op", "mpq", "operations", "allow_unnamed" };
    constexpr std::string_view kMergeNamesParams[] = { "op", "mpq", "names_file" };
    constexpr std::string_view kConvertParams[] = { "mpq", "names_files", "patches", "open_flags", "locale", "format", "sector", "max_files", "raw_chunk", "attributes", "no_listfile", "replace" };
    constexpr const char* kOnlyWithMpq[] = { "names_files", "patches", "open_flags", "locale", "unnamed" };
    constexpr const char* kArchiveParams[] = { "mpq", "names_files", "patches", "open_flags", "locale", "unnamed", "format", "sector", "max_files", "raw_chunk", "attributes", "no_listfile", "replace", "operations", "allow_unnamed", "names_file" };

    using RequireFitting = void (*)(const Args&, std::string_view op, std::span<const std::string_view> params);

    void RequireOnlyParams(const Args& a, std::string_view op, std::span<const std::string_view> params)
    {
        if (const std::optional<std::string> other = a.KeyOutside(params))
            throw DoesNotTake(op, *other);
    }

    void RefuseOtherArchiveParams(const Args& a, std::string_view op, std::span<const std::string_view> params)
    {
        for (const char* param : kArchiveParams)
            if (a.Has(param) && std::find(params.begin(), params.end(), param) == params.end())
                throw DoesNotTake(op, param);
    }

    struct FileOp : Op
    {
        RequireFitting requireFitting;
        std::span<const std::string_view> params;
    };

    constexpr FileOp kFileOps[] = {
        { { "list", OnView<ListFiles> }, RefuseOtherArchiveParams, kViewParams },
        { { "dirs", OnView<ListDirs> }, RefuseOtherArchiveParams, kViewParams },
        { { "grep", OnView<GrepFiles> }, RefuseOtherArchiveParams, kViewParams },
        { { "which", OnView<WhichFile> }, RefuseOtherArchiveParams, kViewParams },
        { { "read", OnView<ReadFileTool> }, RefuseOtherArchiveParams, kViewParams },
        { { "extract", OnView<ExtractFile> }, RefuseOtherArchiveParams, kViewParams },
        { { "unpack", OnView<UnpackFiles> }, RefuseOtherArchiveParams, kUnpackParams },
        { { "probe", ProbeTool }, RefuseOtherArchiveParams, kViewParams },
        { { "info", ArchiveInfo }, RequireOnlyParams, kInfoParams },
        { { "entries", ArchiveEntries }, RequireOnlyParams, kEntriesParams },
        { { "verify", VerifyTool }, RequireOnlyParams, kVerifyParams },
        { { "create", CreateTool }, RequireOnlyParams, kCreateParams },
        { { "edit", EditTool }, RequireOnlyParams, kEditParams },
        { { "merge-names", MergeNamesTool }, RequireOnlyParams, kMergeNamesParams },
        { { "convert", ConvertTool }, RefuseOtherArchiveParams, kConvertParams },
    };
    constexpr Op kDbcOps[] = { { "describe", DbcDescribe }, { "row", DbcRow }, { "diff", DbcDiff }, { "struct", DbcStruct }, { "search", DbcSearch } };
    constexpr Op kLookupKinds[] = {
        { "spell", [](Session& s, const Args& a) { return ForSpell(s, a, SpellInfo); } },
        { "modifiers", [](Session& s, const Args& a) { return ForSpell(s, a, SpellModifiers); } },
        { "item", ItemInfo },
    };

    template <class Entry, size_t Count>
    std::vector<std::string> OpNames(const Entry (&ops)[Count])
    {
        std::vector<std::string> names;
        for (const Entry& op : ops)
            names.emplace_back(op.name);
        return names;
    }

    template <class Entry, size_t Count>
    const Entry& FindOp(const Entry (&ops)[Count], const std::string& name)
    {
        const auto it = std::find_if(std::begin(ops), std::end(ops), [&](const Entry& op) { return name == op.name; });
        if (it == std::end(ops))
            throw ToolError(fmt::format("'{}' is not one of: {}", name, boost::algorithm::join(OpNames(ops), ", ")));
        return *it;
    }

    ToolResult Client(Session& s, const Args& a)
    {
        if (a.Has("root") || a.Has("locale"))
            s.Open(a.Path("root"), a.Str("locale"));
        return ToolResult().Json(ClientInfo(s));
    }

    ToolResult File(Session& s, const Args& a)
    {
        std::string name = mpq::ToLower(a.Str("op"));
        if (name.empty())
            name = a.Has("name") ? "read" : "list";
        const FileOp& op = FindOp(kFileOps, name);
        if (a.Has("mpq") && a.Has("archive"))
            throw ToolError("archive picks a copy in the client's merged view: it does not go with mpq");
        if (!a.Has("mpq"))
            for (const char* param : kOnlyWithMpq)
                if (a.Has(param))
                    throw ToolError(fmt::format("'{}' goes with 'mpq'", param));
        op.requireFitting(a, op.name, op.params);
        try
        {
            return op.run(s, a);
        }
        catch (const mpq::ArchiveError& e)
        {
            throw ToolError(e.what());
        }
        catch (const std::invalid_argument& e)
        {
            throw ToolError(e.what());
        }
    }

    ToolResult Dbc(Session& s, const Args& a)
    {
        std::string op = mpq::ToLower(a.Str("op"));
        if (op.empty())
            op = a.Has("id") || a.Has("index") ? "row" : "describe";
        return FindOp(kDbcOps, op).run(s, a);
    }

    ToolResult Lookup(Session& s, const Args& a)
    {
        return FindOp(kLookupKinds, mpq::ToLower(a.Require("kind"))).run(s, a);
    }

    std::string ConversionsDescription()
    {
        std::vector<std::string> rows;
        for (const mpq::Conversion& conversion : mpq::Conversions())
        {
            if (!rows.empty() && rows.back().starts_with(fmt::format("{} ->", conversion.from)))
                rows.back() += fmt::format(" {}", conversion.to);
            else
                rows.push_back(fmt::format("{} -> {}", conversion.from, conversion.to));
        }
        return boost::algorithm::join(rows, "; ");
    }

    std::string FileDescription()
    {
        return "Files of the client's merged archive view, or with mpq of one archive. "
               "list: by filter, prefix, extension. dirs: subfolders of prefix with counts. "
               "grep: regex per line in text files (lua, xml, toc, txt... or extension), case-insensitive unless (?-i). "
               "which: source archive, patches on top, shadowed copies, deleting patch. "
               "read: text, hex or base64 by offset/length or line/lines. extract: one file. unpack: the files the filters select. "
               "probe: facts of " +
               mpq::ProbedExtensions() +
               " by name or path: format, counts, the files it names (by name also missing: those the view lacks), M2 sequences and where their keys are; "
               "lists page by offset, limit; texture preview with max_size. "
               "Only with mpq: info: archive facts. entries: every named record, markers and service files too; a patch file shows the patched size, read gives its bytes. "
               "verify: checksums, signature; damage is a result. "
               "create, edit: apply operations atomically. merge-names: names into (listfile). "
               "convert: name or path to out_path by the extensions: " +
               ConversionsDescription() +
               "; replace overwrites. "
               "A target in the client's Data closes it; TEMP tables are lost. "
               "Over 40 KB: truncated, go on with offset or next_line.";
    }

    std::string OperationsDescription()
    {
        return "create, edit: run in order, absolute paths. { op: add, file (or folder), name?, mask?, except?, method?, locale?, keep_time? }, "
               "{ op: add-patch, file (incremental patch: BSD0 at offset 0x40), name, locale? }, { op: copy, from, names_files?, patches?, open_flags?, mask?, except?, method?, locale?, keep_time?, skip_unreadable? }, "
               "{ op: remove, mask, locale? }, { op: rename, old, new, locale? }, { op: mark-deleted, name, locale? }, { op: set-method, mask, method, locale? }, "
               "{ op: set-locale, name, from, to }, { op: set-attributes, columns }, { op: set-max-files, count }, { op: sign }, { op: compact }. "
               "name: exact, or prefix ending with \\. mask, except: exact name or wildcard over the whole name, * and ? also cross \\, \\ at the end is a folder, ; separates. "
               "old, new: \\ at the end of both moves a folder. columns: as attributes. keep_time: keep the source's date. skip_unreadable: a file that does not read to its end stays out, and what the target has under its name stays. compact drops only what is left before it: put it last. "
               "method: " +
               mpq::MethodBaseTokens() +
               " or 0xNN, then optional -single, -encrypted or -encrypted-v1, -nocrc; no lzma on format 1; by default add takes zlib, copy keeps the source's method. "
               "locale: " +
               mpq::LocaleTokens() + " or 0xNNNN, default neutral; without it remove, rename, set-method, copy take every variant.";
    }
}

void RegisterTools(mcp::Server& server, Session& session)
{
    Session* s = &session;

    server.Add({ "client",
        "The opened WoW client: root, locale, archive load order (highest priority first), imported tables. "
        "Pass root and/or locale to (re)open.",
        Schema({
            { "root", Prop("string", "Game folder containing Data\\") },
            { "locale", Prop("string", "Locale folder such as enUS") },
        }),
        [s](const json& a) { return Client(*s, Args(a)); } });

    server.Add({ "file",
        FileDescription(),
        Schema({
            { "op", EnumProp(OpNames(kFileOps), "Default: read with name, else list") },
            { "name", Prop("string", "Path in the archives") },
            { "filter", Prop("string", "list, grep, unpack, entries: substring or wildcard") },
            { "prefix", Prop("string", "list, dirs, grep, unpack: folder, e.g. World\\Maps\\") },
            { "extension", Prop("string", "list, grep, unpack: e.g. lua") },
            { "text", Prop("string", "grep: regular expression") },
            { "offset", Prop("integer", "list, dirs, grep, entries: entries to skip; probe: items of each list; read: byte offset") },
            { "limit", Prop("integer", "list, dirs, grep, unpack, entries, probe (per list): max entries (default 100, unpack 1000)") },
            { "line", Prop("integer", "read: first line, 1-based") },
            { "lines", Prop("integer", "read: line count (default 200)") },
            { "encoding", EnumProp({ "auto", "text", "hex", "base64" }, "read") },
            { "length", Prop("integer", "read: bytes (default all that fit, hex 4 KB)") },
            { "archive", Prop("integer", "read: archive index, for a shadowed copy; not with mpq") },
            { "path", Prop("string", "Absolute disk file: probe, convert input") },
            { "out_path", Prop("string", "Absolute. extract: file or folder\\; unpack: folder; convert: output") },
            { "max_size", Prop("integer", "probe: texture preview's longest side (default none)") },
            { "mpq", Prop("string", "Absolute path of one archive, any extension. Required by info, entries, verify, create, edit, merge-names") },
            { "names_files", ArrayProp("string", "With mpq: absolute text files of extra names, not written to the archive") },
            { "patches", ArrayProp("string", "With mpq: absolute patch archives in the order they apply") },
            { "open_flags", ArrayProp("string", "With mpq: force-v1, no-header-search, check-crc, stream-part, stream-mpqe, stream-block4") },
            { "locale", Prop("string", "With mpq: variant of a name to read, as in operations") },
            { "unnamed", Prop("boolean", "With mpq, entries, unpack: also records without a name, as File########.xxx") },
            { "format", Prop("integer", "create, convert: 1, 2 (default), 3, 4") },
            { "sector", Prop("integer", "create, convert: power of two, 1024 to 1048576 (default 4096)") },
            { "max_files", Prop("integer", "create, convert: least file table size (default counted)") },
            { "raw_chunk", Prop("integer", "create, convert, format 4: bytes per raw MD5") },
            { "attributes", Prop("string", "create, convert: crc32,filetime,md5,patch-bit or none (default crc32,filetime,md5)") },
            { "no_listfile", Prop("boolean", "create, convert: no (listfile)") },
            { "method", Prop("string", "convert to mpq: recompress with this method (default: each file's)") },
            { "replace", Prop("boolean", "create, convert: overwrite") },
            { "codec", Prop("string", "convert: blp dxt1 (no alpha), dxt1a (1-bit), dxt3, dxt5, copy (drops levels only); wav pcm, ima-adpcm") },
            { "skip_mips", Prop("integer", "convert a texture: top mips to drop") },
            { "block_samples", Prop("integer", "convert to ima-adpcm: 8k+1 up to 2041, divides the frames") },
            { "to_anim", ArrayProp("integer", "convert m2: sequences whose keys go into .anim files") },
            { "from_anim", ArrayProp("integer", "convert m2: sequences whose keys go back into the model") },
            { "tile_size", Prop("integer", "convert wdt: pixels a minimap tile (256)") },
            { "allow_unnamed", Prop("boolean", "edit: allow records without a name; the new (listfile) hides them, a save renumbers their aliases") },
            { "names_file", Prop("string", "merge-names: absolute text file, a name per line") },
            { "operations", ArrayProp("object", OperationsDescription()) },
        }),
        [s](const json& a) { return File(*s, Args(a)); } });

    server.Add({ "sql",
        "Read-only SQLite over the client tables (table = file name, columns = field names, reagent[0] = reagent_0), imported on first use; "
        "Cache\\WDB\\xcache.wdb = table XCache; 5.4.8: questcache.wdb also QuestObjectiveCache, .db2 rows include Cache\\ADB hotfixes; "
        "TEMP tables and views are allowed. Catalog: dbc_tables(name, struct, rows, fields, record_size, source), "
        "dbc_columns(tbl, ordinal, name, type, file_offset, mem_offset = offset in the client's record); "
        "dbc_enums(enum, value, name, bit). Views: SpellEffects, SpellTriggers, SpellAffected, TalentRanks (3.3.5a). "
        "Functions: enum_name(set, v), flag_names(set, v) for any dbc_enums set; effect_name, aura_name, target_name, mod_op, aura_state, mechanic_name, "
        "school_mask, power_name, dispel_name, family_name, proc_type_mask, class_mask, race_mask, item_class, inventory_type, item_quality, item_stat; "
        "mask_hits(a0,a1,a2[,a3],b0,b1,b2[,b3]); spell_desc(id), spell_tooltip(id), spell_text(id, text) expand $-tokens; a ${} reading the character stays a formula. "
        "Result: columns + rows, a single row as an object. At most 40 KB: truncated, total_rows if counted in 2 s; page with LIMIT/OFFSET. Stops after 30 s.",
        Schema({
            { "sql", Prop("string", "Statements; the last SELECT is returned") },
            { "max_rows", Prop("integer", "Row cap, 0 = columns only (default 500)") },
        }, { "sql" }),
        [s](const json& a) { return DbcSql(*s, Args(a)); } });

    server.Add({ "dbc",
        "DBC records and layout. describe: columns, record sizes. row: one record without blank columns, with file and client offsets. "
        "diff: columns where two records differ. struct: C struct of the client's in-memory record. "
        "search: which columns of which tables hold a value or text.",
        Schema({
            { "table", Prop("string", "Table name, e.g. Spell; search: name filter") },
            { "op", EnumProp(OpNames(kDbcOps), "Default: row with id or index, else describe") },
            { "id", Prop("integer", "row, diff: value of the first column") },
            { "index", Prop("integer", "row: 0-based record number") },
            { "other", Prop("integer", "diff: first column of the second record") },
            { "value", Prop("integer", "search: 32-bit integer") },
            { "text", Prop("string", "search: substring") },
            { "column", Prop("string", "search: column filter, substring or wildcard") },
            { "limit", Prop("integer", "search: max columns (default 50)") },
            { "offset", Prop("integer", "search: columns to skip") },
            { "struct_name", Prop("string", "struct: name override") },
        }),
        [s](const json& a) { return Dbc(*s, Args(a)); } });

    server.Add({ "lookup",
        "Decoded game objects by id or name substring (candidates: exact names and player spells first), blanks omitted; fields are SQL columns, <column>Name a decoded value. "
        "spell: tooltip with $-tokens expanded, enums and flags named, effects, triggers, talent. "
        "modifiers: every talent, glyph, item, set bonus or aura whose spell modifier hits the spell, with op and value, plus what the spell itself modifies. "
        "item: template from the item cache or 5.4.8 Item-sparse/Item: stats, sockets, set, spells with trigger and proc chain - look proc spells up here, never guess their ids.",
        Schema({
            { "kind", EnumProp(OpNames(kLookupKinds), "What to look up") },
            { "id", Prop("integer", "Spell id or item entry") },
            { "name", Prop("string", "Name substring") },
            { "limit", Prop("integer", "Max name matches") },
        }, { "kind" }),
        [s](const json& a) { return Lookup(*s, Args(a)); } });
}
