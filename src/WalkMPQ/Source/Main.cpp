#include "Headers.h"

#include <MpqCore/AdbCache.h>
#include <MpqCore/ArchiveEdit.h>
#include <MpqCore/ArchiveFormat.h>
#include <MpqCore/ArchiveRead.h>
#include <MpqCore/CommandLine.h>
#include <MpqCore/Convert.h>
#include <MpqCore/Dbc.h>
#include <MpqCore/DbcDatabase.h>
#include <MpqCore/DbcSchema.h>
#include <MpqCore/DbcSet.h>
#include <MpqCore/GameFileSystem.h>
#include <MpqCore/Json.h>
#include <MpqCore/LoadOrder.h>
#include <MpqCore/MpqArchive.h>
#include <MpqCore/SpellEnums.h>
#include <MpqCore/SpellText.h>
#include <MpqCore/Strings.h>

#include <array>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace fs = std::filesystem;

namespace
{
    enum ExitCode
    {
        Ok = 0,
        BadUsage = (int)mpq::Failure::BadUsage,
        NotFound = (int)mpq::Failure::NotFound,
        WriteFailed = (int)mpq::Failure::WriteFailed,
        DecodeFailed = (int)mpq::Failure::DecodeFailed,
    };

    using Args = std::vector<std::string>;

    struct Options
    {
        mpq::ClientOptions client;
        bool json = false;
        bool quiet = false;
    };
    Options g_opt;

    struct Invocation
    {
        fs::path target;
        std::string command;
        Args args;
        Args options;
    };

    constexpr std::string_view kOptionsWithValue[] = { "--locale",    "--wdb",       "--cond",       "--names-file", "--patch",  "--format", "--sector",
                                                       "--max-files", "--raw-chunk", "--attributes", "--mask",       "--except", "--method", "-f",
                                                       "--codec",     "--skip-mips", "--block-samples", "--to-anim", "--from-anim", "--tile-size" };

    template <class... Items>
    void Error(fmt::format_string<Items...> format, Items&&... items)
    {
        std::fflush(stdout);
        fmt::print(stderr, "{}\n", mpq::DisplayText(fmt::format(format, std::forward<Items>(items)...)));
    }

    template <class... Items>
    void Status(fmt::format_string<Items...> format, Items&&... items)
    {
        if (!g_opt.quiet)
            Error(format, std::forward<Items>(items)...);
    }

    int NotFoundError(const std::string& name)
    {
        Error("not found: {}", name);
        return NotFound;
    }

    constexpr std::string_view kLocaleOption = "--locale";

    int NotFoundError(const mpq::GameFileSystem& gfs, const std::string& name)
    {
        Error("{}", mpq::ExplainNotFound(gfs, name, kLocaleOption));
        return NotFound;
    }

    void RefuseOptionLike(std::span<const std::string> args)
    {
        const auto optionLike = std::find_if(args.begin(), args.end(), [](const std::string& arg) { return arg.starts_with("--"); });
        if (optionLike != args.end())
            throw std::invalid_argument(fmt::format("unexpected option {}", *optionLike));
    }

    bool IsClientFolder(const fs::path& path)
    {
        std::error_code ec;
        if (fs::is_directory(path / "Data", ec))
            return true;
        if (fs::is_directory(path, ec))
            throw std::invalid_argument(fmt::format("no Data\\ folder under {}", mpq::PathToUtf8(path)));
        return false;
    }

    void RequireArchiveTarget(const Invocation& call)
    {
        if (IsClientFolder(call.target))
            throw std::invalid_argument(fmt::format("{} works on one archive, not on the client folder {}", call.command, mpq::PathToUtf8(call.target)));
    }

    mpq::ArchiveSource TakeStoredArchive(Invocation& call)
    {
        mpq::ArchiveSource source{ call.target };
        source.openFlags = mpq::ParseOpenFlags(mpq::TakeOpenFlags(call.options));
        for (const std::string& names : mpq::TakeValues(call.options, "--names-file"))
            source.namesFiles.push_back(mpq::PathFromUtf8(names));
        return source;
    }

    mpq::ArchiveSource TakeArchiveSource(Invocation& call, std::string_view localeToken)
    {
        mpq::ArchiveSource source = TakeStoredArchive(call);
        for (const std::string& patch : mpq::TakeValues(call.options, "--patch"))
            source.patches.push_back(mpq::PathFromUtf8(patch));
        if (!localeToken.empty())
            source.locale = mpq::ParseLocale(localeToken);
        return source;
    }

    mpq::ArchiveSource TakeArchiveOnlySource(Invocation& call)
    {
        RequireArchiveTarget(call);
        mpq::ArchiveSource source = TakeArchiveSource(call, mpq::TakeValue(call.options, "--locale").value_or(""));
        mpq::RequireNoOptionsLeft(call.command, call.options);
        return source;
    }

    mpq::ReportProgress PrintedProgress()
    {
        return [lastStage = std::string(), lastStep = uint64_t(0)](std::string_view stage, uint64_t done, uint64_t total) mutable {
            constexpr uint64_t kSteps = 10;
            const uint64_t step = total == 0 ? kSteps : done * kSteps / total;
            if (stage == lastStage && step == lastStep)
                return;
            lastStage = stage;
            lastStep = step;
            Status("{}: {}/{}", stage, done, total);
        };
    }

    void PrintReport(const mpq::json& report)
    {
        for (const auto& field : report.items())
        {
            const mpq::json& value = field.value();
            if (field.key() == "warnings")
                for (const mpq::json& warning : value)
                    Error("warning: {}", warning.get<std::string>());
            else if (value.is_array() && !value.empty() && (value.front().is_object() || value.front().is_string()))
            {
                fmt::print("{}:\n", field.key());
                for (const mpq::json& item : value)
                    fmt::print("  {}\n", item.is_string() ? item.get<std::string>() : mpq::DumpJson(item));
            }
            else
                fmt::print("{}: {}\n", field.key(), value.is_string() ? value.get<std::string>() : mpq::DumpJson(value));
        }
    }

    int WriteBytes(const fs::path& out, std::span<const uint8_t> bytes)
    {
        if (mpq::WriteDiskFile(out, bytes))
            return Ok;
        Error("cannot write {}", mpq::PathToUtf8(out));
        return WriteFailed;
    }

    std::span<const uint8_t> TextBytes(std::string_view text)
    {
        return std::span((const uint8_t*)text.data(), text.size());
    }

    int WriteOrPrint(const fs::path& out, const std::string& text)
    {
        if (!out.empty())
            return WriteBytes(out, TextBytes(text));
        std::fwrite(text.data(), 1, text.size(), stdout);
        return Ok;
    }

    const std::string& SourceOf(const mpq::GameFileSystem& gfs, const std::string& name)
    {
        return gfs.Archives()[gfs.FindArchive(name)].entry.relative;
    }

    void PrintOrder(const mpq::GameFileSystem& gfs)
    {
        fmt::print("root:   {}\nclient: {}\nlocale: {}\n\n", mpq::PathToUtf8(gfs.Root()), mpq::ToString(gfs.Release()), gfs.Locale());
        fmt::print("{:>5}  {:<11}  {:<8}  {:>8}  {}\n", "prio", "kind", "status", "files", "archive");
        for (const auto& a : gfs.Archives())
        {
            const char* status = !a.entry.exists ? "missing" : (a.handle ? "ok" : "FAILED");
            fmt::print("{:>5}  {:<11}  {:<8}  {:>8}  {}{}{}\n", a.entry.priority, mpq::ToString(a.entry.kind), status, a.fileCount, a.entry.relative,
                       a.error.empty() ? "" : "  ", a.error);
        }
    }

    std::optional<mpq::ArchiveSource> TakeViewOptions(Invocation& call)
    {
        g_opt.client = mpq::TakeClientOptions(call.options);
        if (IsClientFolder(call.target))
            return std::nullopt;
        return TakeArchiveSource(call, g_opt.client.locale);
    }

    void OpenTakenView(const Invocation& call, const std::optional<mpq::ArchiveSource>& archive, mpq::GameFileSystem& gfs)
    {
        if (archive)
        {
            gfs.OpenArchive(*archive);
            return;
        }
        if (gfs.Open(call.target, g_opt.client.locale))
            return;
        PrintOrder(gfs);
        throw std::invalid_argument(fmt::format("no archives could be opened under {}", mpq::PathToUtf8(call.target)));
    }

    void OpenView(Invocation& call, mpq::GameFileSystem& gfs)
    {
        const std::optional<mpq::ArchiveSource> archive = TakeViewOptions(call);
        mpq::RequireNoOptionsLeft(call.command, call.options);
        OpenTakenView(call, archive, gfs);
    }

    using ViewCommand = int (*)(const mpq::GameFileSystem&, const Args&);

    template <ViewCommand Run>
    int OnView(Invocation& call)
    {
        mpq::GameFileSystem gfs;
        OpenView(call, gfs);
        return Run(gfs, call.args);
    }

    int CmdInfo(Invocation& call)
    {
        if (IsClientFolder(call.target))
        {
            mpq::GameFileSystem gfs;
            OpenView(call, gfs);
            PrintOrder(gfs);
            fmt::print("\nmerged index: {} unique file names\n", gfs.Files().size());
            return Ok;
        }
        PrintReport(mpq::ArchiveInfoJson(mpq::ReadArchiveSummary(TakeArchiveOnlySource(call))));
        return Ok;
    }

    void WarnAboutHiddenEntries(size_t hidden)
    {
        if (hidden != 0)
            Error("warning: entries without a name are not shown: {}; see them with entries --unnamed", hidden);
    }

    void WarnAboutMissingBlocks(const mpq::MpqArchive& archive)
    {
        if (const mpq::BlockMap blocks = archive.Blocks(); blocks.missing != 0)
            Error("warning: {} of {} blocks of the archive are not downloaded", blocks.missing, blocks.blocks);
    }

    int CmdList(const mpq::GameFileSystem& gfs, const Args& args)
    {
        const std::string_view filter = args.empty() ? std::string_view() : args[0];
        size_t n = 0;
        for (const auto& f : gfs.Files())
        {
            if (!mpq::NameMatches(filter, f.name))
                continue;
            fmt::print("{:>10}  {:<40}  {}\n", f.size, gfs.Archives()[f.archive].entry.relative, mpq::DisplayText(f.name));
            ++n;
        }
        Status("{} file(s)", n);
        const auto matchesFilter = [&](const mpq::ArchiveRecord& record) { return mpq::NameMatches(filter, record.name); };
        WarnAboutHiddenEntries(filter.empty() ? gfs.UnnamedCount() : (size_t)std::ranges::count_if(gfs.UnnamedRecords(), matchesFilter));
        for (const mpq::OpenedArchive& opened : gfs.Archives())
            if (opened.handle)
                WarnAboutMissingBlocks(*opened.handle);
        return Ok;
    }

    int CmdEntries(Invocation& call)
    {
        const bool showUnnamed = mpq::TakeFlag(call.options, "--unnamed");
        const mpq::MpqArchive archive = mpq::MpqArchive::OpenForList(TakeArchiveOnlySource(call));
        const std::string_view filter = call.args.empty() ? std::string_view() : call.args[0];
        const bool countHiddenApart = !showUnnamed && filter.empty();
        const std::vector<mpq::ArchiveRecord> records = countHiddenApart ? mpq::ListEntries(archive, filter) : mpq::ListEntriesWithUnnamed(archive, filter);

        constexpr std::string_view kRow = "{:<48}  {:<7}  {:>10}  {:>10}  {:<24}  {:<5}  {}";
        const auto printRow = [](const std::string& row) { fmt::print("{}\n", boost::algorithm::trim_right_copy(row)); };
        printRow(fmt::format(fmt::runtime(kRow), "name", "locale", "size", "packed", "method", "patch", "date"));
        size_t hidden = 0;
        for (const mpq::ArchiveRecord& record : records)
        {
            if (!record.hasName && !showUnnamed)
            {
                ++hidden;
                continue;
            }
            printRow(fmt::format(fmt::runtime(kRow), mpq::DisplayText(record.name), mpq::LocaleToken(record.Key().locale), record.size, record.packedSize, mpq::EntryMethodToken(archive, record),
                                 record.patch ? "patch" : "", record.time ? mpq::FileTimeToken(record.time) : std::string()));
        }
        Status("{} entries", records.size() - hidden);
        WarnAboutHiddenEntries(countHiddenApart ? archive.Census().unnamed : hidden);
        WarnAboutMissingBlocks(archive);
        return Ok;
    }

    int CmdVerify(Invocation& call)
    {
        RequireArchiveTarget(call);
        const mpq::ArchiveSource source = TakeStoredArchive(call);
        mpq::RequireNoOptionsLeft(call.command, call.options);
        const mpq::VerifyReport report = mpq::VerifyArchive(source, PrintedProgress());
        PrintReport(mpq::json{
            { "checked", report.checked },
            { "unchecked", report.unchecked },
            { "unnamed", report.unnamed },
            { "not_downloaded", report.notDownloaded },
            { "keys_unknown", report.keysUnknown },
            { "signature", mpq::SignatureStateToken(report.signature) },
            { "errors", report.errors.size() },
        });
        for (const mpq::VerifyFailure& failure : report.errors)
            fmt::print("error: {} ({}): {}\n", mpq::DisplayText(failure.name), mpq::LocaleToken(failure.locale), failure.reason);
        if (!report.note.empty())
            fmt::print("note: {}\n", report.note);
        return report.errors.empty() ? Ok : DecodeFailed;
    }

    int CmdUnpack(Invocation& call)
    {
        const auto select = mpq::TakeFlag(call.options, "--unnamed") ? mpq::SelectFilesWithUnnamed : mpq::SelectFiles;
        mpq::GameFileSystem gfs;
        OpenView(call, gfs);
        const std::string_view filter = call.args.size() > 1 ? std::string_view(call.args[1]) : std::string_view();
        const mpq::FileSelection selection = select(gfs, [&](std::string_view name) { return mpq::NameMatches(filter, name); });
        const mpq::ExtractReport report = mpq::ExtractFiles(gfs, selection, mpq::PathFromUtf8(call.args[0]), PrintedProgress());
        for (const mpq::ExtractFailure& failure : report.failures)
            Error("{}: {}", failure.name, failure.reason);
        const mpq::SkippedEntries& skipped = report.skipped;
        mpq::json out{
            { "written", report.written },
            { "bytes", report.bytes },
            { "failed", report.failures.size() },
        };
        out.update(mpq::SkippedEntriesJson(skipped));
        PrintReport(out);
        return report.failures.empty() && skipped.unnamed == 0 && skipped.otherLocales == 0 && skipped.lost == 0 ? Ok : WriteFailed;
    }

    int CmdWhich(const mpq::GameFileSystem& gfs, const Args& args)
    {
        const std::string& name = args[0];
        if (gfs.FindDeletion(name) >= 0)
            return NotFoundError(gfs, name);
        auto all = gfs.FindAllArchives(name);
        if (all.empty())
            return NotFoundError(gfs, name);
        fmt::print("{}\n", name);
        auto printRow = [top = true](int priority, std::string_view archive, std::string_view note) mutable {
            fmt::print("  {} prio {:>3}  {}{}\n", top ? "->" : "  ", priority, archive, note);
            top = false;
        };
        const std::vector<mpq::ChainEntry> chain = gfs.ChainEntries(name);
        for (const mpq::ChainEntry& entry : chain)
            printRow(entry.position, entry.archive, entry.marker ? "  (deleted)" : entry.patch ? "  (patch)" : "");
        if (chain.empty())
            for (const int archive : all)
                printRow(gfs.Archives()[archive].entry.priority, gfs.Archives()[archive].entry.relative, "");
        return Ok;
    }

    mpq::ArchiveFile RequireFile(const mpq::GameFileSystem& gfs, const std::string& name)
    {
        const int archive = gfs.FindArchive(name);
        if (archive < 0)
            throw mpq::ArchiveError(mpq::Failure::NotFound, mpq::ExplainNotFound(gfs, name, kLocaleOption));
        std::optional<mpq::ArchiveFile> file = gfs.OpenFrom(archive, name);
        if (!file)
            throw mpq::ArchiveError(mpq::Failure::DecodeFailed, fmt::format("cannot read {}", name));
        return std::move(*file);
    }

    fs::path OptionalPath(const Args& args, size_t index)
    {
        return args.size() > index ? mpq::PathFromUtf8(args[index]) : fs::path();
    }

    fs::path DefaultExtractPath(const std::string& name)
    {
        const std::string stored = mpq::StoredName(name);
        if (const std::optional<std::string> problem = mpq::ExtractPathProblem(stored))
            throw mpq::ArchiveError(mpq::Failure::WriteFailed, fmt::format("cannot write {}: {}", name, *problem));
        return mpq::PathFromUtf8(stored);
    }

    int CmdExtract(const mpq::GameFileSystem& gfs, const Args& args)
    {
        const std::string& name = args[0];
        mpq::ArchiveFile file = RequireFile(gfs, name);
        const fs::path out = args.size() > 1 ? OptionalPath(args, 1) : DefaultExtractPath(name);
        const uint32_t size = mpq::StreamToDisk(file, out);
        Status("{} -> {} ({} bytes, from {})", name, mpq::PathToUtf8(out), size, SourceOf(gfs, name));
        return Ok;
    }

    int CmdRead(const mpq::GameFileSystem& gfs, const Args& args)
    {
        mpq::ArchiveFile file = RequireFile(gfs, args[0]);
        _setmode(_fileno(stdout), _O_BINARY);
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        mpq::StreamFile(file, [](std::span<const uint8_t> chunk) {
            if (std::fwrite(chunk.data(), 1, chunk.size(), stdout) != chunk.size())
                throw mpq::ArchiveError(mpq::Failure::WriteFailed, "cannot write to the standard output");
        });
        return Ok;
    }

    template <class Rows, class RowJson>
    std::string JsonLines(const Rows& rows, RowJson rowJson)
    {
        std::string out = "[";
        bool first = true;
        for (const auto& row : rows)
        {
            out += first ? "\n" : ",\n";
            out += mpq::DumpJson(rowJson(row));
            first = false;
        }
        return out + (first ? "]\n" : "\n]\n");
    }

    std::string ResultText(const mpq::SqlResult& res)
    {
        if (!g_opt.json)
            return mpq::ToCsv(res);
        std::vector<size_t> rows(res.rows.size());
        std::iota(rows.begin(), rows.end(), 0);
        return JsonLines(rows, [&](size_t r) { return mpq::SqlRowJson(res, r); });
    }

    void PrintResult(const mpq::SqlResult& res)
    {
        const std::string text = ResultText(res);
        std::fwrite(text.data(), 1, text.size(), stdout);
    }

    std::string DbcText(const mpq::DbcFile& dbc, const mpq::DbcLayout& layout)
    {
        if (!g_opt.json)
            return mpq::FlatTableCsv(dbc, layout);
        const std::vector<mpq::FlatColumn> cols = mpq::FlattenLayout(dbc, layout);
        std::vector<uint32_t> rows(dbc.RecordCount());
        std::iota(rows.begin(), rows.end(), 0);
        return JsonLines(rows, [&](uint32_t r) {
            mpq::json row = mpq::json::object();
            for (const auto& c : cols)
                row[c.name] = mpq::FlatCellJson(dbc, c, r);
            return row;
        });
    }

    bool LoadDbc(const mpq::GameFileSystem& gfs, const std::string& name, mpq::DbcFile& dbc, mpq::DbcLayout& layout, std::optional<mpq::AdbCache>& adb)
    {
        std::vector<uint8_t> data;
        try
        {
            data = RequireFile(gfs, name).ReadAll();
        }
        catch (const mpq::ArchiveError& error)
        {
            Error("{}", error.what());
            return false;
        }
        adb = mpq::ReadAdbCache(gfs, name, data);
        std::string err;
        if (!dbc.Load(std::move(data), &err))
        {
            Error("{}: {}", name, err);
            return false;
        }
        layout = mpq::ResolveLayout(dbc, mpq::FindSchema(gfs.Release(), name));
        if (adb)
            mpq::MergeAdbCache(*adb, dbc, mpq::FlattenLayout(dbc, layout));
        return true;
    }

    int CmdDbc(const mpq::GameFileSystem& gfs, const Args& args)
    {
        const std::string name = mpq::TablePath(gfs, args[0]);
        const fs::path out = OptionalPath(args, 1);
        mpq::DbcFile dbc;
        mpq::DbcLayout layout;
        std::optional<mpq::AdbCache> adb;
        if (!LoadDbc(gfs, name, dbc, layout, adb))
            return gfs.Exists(name) ? DecodeFailed : NotFound;
        Status("{}: {} records, {} fields, string block {} bytes (from {})", name, dbc.RecordCount(), dbc.FieldCount(), dbc.StringBlockSize(),
               mpq::WithAdbSource(SourceOf(gfs, name), adb));
        if (layout.schema)
            Status("struct {}{}{}", layout.schema->structName, layout.matched ? "" : " (partial): ", layout.matched ? std::string() : layout.note);
        return WriteOrPrint(out, DbcText(dbc, layout));
    }

    int CmdDbcAll(const mpq::GameFileSystem& gfs, const Args& args)
    {
        const fs::path dir = mpq::PathFromUtf8(args[0]);
        std::error_code ec;
        fs::create_directories(dir, ec);
        size_t done = 0, failed = 0;
        for (const auto& f : gfs.Files())
        {
            if (!mpq::StartsWithI(f.name, mpq::kDbcDir) || !mpq::IsTableFileName(f.name))
                continue;
            mpq::DbcFile dbc;
            mpq::DbcLayout layout;
            std::optional<mpq::AdbCache> adb;
            if (!LoadDbc(gfs, f.name, dbc, layout, adb))
            {
                ++failed;
                continue;
            }
            const fs::path out = dir / mpq::PathFromUtf8(fmt::format("{}.{}", mpq::StripExtension(mpq::Leaf(f.name)), g_opt.json ? "json" : "csv"));
            if (WriteOrPrint(out, DbcText(dbc, layout)) != Ok)
            {
                ++failed;
                continue;
            }
            ++done;
            Status("{:<40} {:>7} rows  {}", mpq::PathToUtf8(out.filename()), dbc.RecordCount(), layout.schema ? layout.schema->structName : std::string("field_N"));
        }
        Status("{} table(s) written to {}{}", done, mpq::PathToUtf8(dir), failed ? fmt::format(", {} failed", failed) : std::string());
        return failed && !done ? DecodeFailed : Ok;
    }

    std::unique_ptr<mpq::DbcDatabase> OpenDb(const mpq::GameFileSystem& gfs)
    {
        return std::make_unique<mpq::DbcDatabase>(gfs, g_opt.client.wdbFolder, g_opt.client.branch);
    }

    int RunSql(mpq::DbcDatabase& db, const std::string& query)
    {
        mpq::SqlResult res;
        std::string err;
        if (!db.Query(query, res, err))
        {
            Error("sql error: {}", err);
            return DecodeFailed;
        }
        PrintResult(res);
        Status("{} row(s){} in {:.3f} s", res.rows.size(), res.truncated ? " (truncated)" : "", res.seconds);
        return Ok;
    }

    using DatabaseCommand = int (*)(mpq::DbcDatabase&, const Args&);

    template <DatabaseCommand Run>
    int OnDatabase(Invocation& call)
    {
        mpq::GameFileSystem gfs;
        OpenView(call, gfs);
        return Run(*OpenDb(gfs), call.args);
    }

    int CmdTables(mpq::DbcDatabase& db, const Args&)
    {
        mpq::SqlResult res;
        std::string err;
        if (!db.Query("SELECT name, struct, rows, source FROM dbc_tables ORDER BY name", res, err))
        {
            Error("{}", err);
            return DecodeFailed;
        }
        if (g_opt.json)
        {
            PrintResult(res);
            return Ok;
        }
        fmt::print("{:<34} {:<38} {:>8}  {}\n", "table", "struct", "rows", "source");
        for (const auto& r : res.rows)
            fmt::print("{:<34} {:<38} {:>8}  {}\n", r[0], r[1], r[2] == "NULL" ? "" : r[2], r[3]);
        Status("{} table(s)", res.rows.size());
        return Ok;
    }

    int CmdDescribe(mpq::DbcDatabase& db, const Args& args)
    {
        mpq::DbTableInfo info;
        std::string err;
        if (!db.Describe(args[0], info, err))
        {
            Error("{}", err);
            return NotFound;
        }
        mpq::SqlResult res;
        db.Query(fmt::format("PRAGMA table_info(\"{}\")", info.name), res, err);
        res.columns = { "ordinal", "name", "type" };
        for (auto& row : res.rows)
            row.resize(res.columns.size());
        for (auto& kinds : res.kinds)
            kinds.resize(res.columns.size());
        if (g_opt.json)
        {
            PrintResult(res);
            return Ok;
        }
        fmt::print("{}  ({})  {} rows, {} columns\n", info.name, info.structName.empty() ? "no field names" : info.structName, info.rows, info.columns.size());
        for (const auto& r : res.rows)
            fmt::print("  {:>3}  {:<40} {}\n", r[0], r[1], r[2]);
        return Ok;
    }

    bool DotCommand(mpq::DbcDatabase& db, const std::string& line)
    {
        std::vector<std::string> words;
        boost::algorithm::split(words, line, boost::algorithm::is_space(), boost::algorithm::token_compress_on);
        words.erase(std::remove(words.begin(), words.end(), ""), words.end());
        if (words.empty())
            return true;
        const std::string& cmd = words[0];
        if (cmd == ".quit" || cmd == ".exit")
            return false;
        if (cmd == ".tables")
            CmdTables(db, {});
        else if (cmd == ".describe" && words.size() > 1)
            CmdDescribe(db, { words[1] });
        else if (cmd == ".json")
            g_opt.json = true;
        else if (cmd == ".csv")
            g_opt.json = false;
        else
            Error("unknown command {} (.tables, .describe <table>, .json, .csv, .quit)", cmd);
        return true;
    }

    int CmdSqlRepl(mpq::DbcDatabase& db)
    {
        const bool tty = _isatty(_fileno(stdin));
        std::string pending, line;
        int rc = Ok;
        for (;;)
        {
            if (tty)
                fmt::print(stderr, "{}", pending.empty() ? "sql> " : "  -> ");
            if (!std::getline(std::cin, line))
                break;
            const std::string trimmed = boost::algorithm::trim_copy(line);
            if (pending.empty() && !trimmed.empty() && trimmed[0] == '.')
            {
                if (!DotCommand(db, trimmed))
                    break;
                continue;
            }
            pending += line + "\n";
            if (trimmed.empty() || trimmed.back() != ';')
                continue;
            rc = RunSql(db, pending);
            pending.clear();
        }
        if (!boost::algorithm::trim_copy(pending).empty())
            rc = RunSql(db, pending);
        return rc;
    }

    int CmdSql(Invocation& call)
    {
        const std::optional<std::string> scriptFile = mpq::TakeValue(call.options, "-f");
        if (scriptFile && !call.args.empty())
            throw std::invalid_argument("sql takes a query or -f <file.sql>, not both");
        mpq::GameFileSystem gfs;
        OpenView(call, gfs);
        const std::unique_ptr<mpq::DbcDatabase> db = OpenDb(gfs);
        if (!scriptFile)
            return call.args.empty() ? CmdSqlRepl(*db) : RunSql(*db, call.args[0]);
        const auto script = mpq::ReadDiskFile(mpq::PathFromUtf8(*scriptFile));
        if (!script)
        {
            Error("cannot open {}", *scriptFile);
            return NotFound;
        }
        return RunSql(*db, std::string(script->begin(), script->end()));
    }

    int CmdSpell(const mpq::GameFileSystem& gfs, const Args& args)
    {
        const std::string& arg = args[0];
        mpq::DbcSet set(gfs);
        mpq::SpellText text(set, gfs.Release());
        char* end = nullptr;
        uint32_t id = (uint32_t)std::strtoul(arg.c_str(), &end, 10);
        if (*end != 0)
        {
            auto matches = text.FindByName(arg);
            if (matches.empty())
                return NotFoundError(fmt::format("spell named like \"{}\"", arg));
            if (matches.size() > 1)
            {
                for (const auto& m : matches)
                    fmt::print("{:>6}  {}{}{}\n", m.id, m.name, m.rank.empty() ? "" : "  ", m.rank);
                Status("{} match(es); pass an id for the full decode", matches.size());
                return Ok;
            }
            id = matches[0].id;
        }
        std::string err;
        const std::string out = text.Describe(id, g_opt.client.branch, &err);
        if (out.empty())
        {
            Error("{}", err);
            return NotFound;
        }
        std::fwrite(out.data(), 1, out.size(), stdout);
        return Ok;
    }

    int CmdEnumList()
    {
        for (const auto& s : mpq::AllEnumSets(mpq::ClientRelease::Wotlk))
            fmt::print("{:<24} {:<6} {} entries\n", s.name, s.flags ? "flags" : "enum", s.entries.size());
        return Ok;
    }

    int CmdEnumValues(const std::string& name)
    {
        const mpq::EnumSet* set = mpq::FindEnumSet(mpq::ClientRelease::Wotlk, name);
        if (!set)
            return NotFoundError(fmt::format("enum set {}", name));
        for (const auto& e : set->entries)
        {
            if (set->flags)
                fmt::print("bit {:>2}  0x{:08X}  {}\n", e.value, 1u << e.value, e.name);
            else
                fmt::print("{:>5}  {}\n", e.value, e.name);
        }
        return Ok;
    }

    int CmdEnums(Invocation& call)
    {
        return call.args.empty() ? CmdEnumList() : CmdEnumValues(call.args[0]);
    }

    int CmdProbe(const mpq::GameFileSystem& gfs, const Args& args)
    {
        PrintReport(mpq::ProbeClientFile(gfs, args[0], RequireFile(gfs, args[0]).ReadAll()));
        return Ok;
    }

    int CmdProbeOnDisk(Invocation& call)
    {
        PrintReport(mpq::ProbeFile(call.args[0], mpq::ReadInputFile(mpq::PathFromUtf8(call.args[0]))));
        return Ok;
    }

    int CmdConvert(Invocation& call)
    {
        mpq::CommandLineOptions options(call.command, call.options);
        PrintReport(mpq::ConvertFile(mpq::PathFromUtf8(call.args[0]), mpq::PathFromUtf8(call.args[1]), options, PrintedProgress()));
        return Ok;
    }

    int CmdConvertInView(Invocation& call)
    {
        mpq::GameFileSystem gfs;
        OpenTakenView(call, TakeViewOptions(call), gfs);
        mpq::CommandLineOptions options(call.command, call.options);
        PrintReport(mpq::ConvertClientFile(gfs, call.args[0], mpq::PathFromUtf8(call.args[1]), options, PrintedProgress()));
        return Ok;
    }

    using TargetReader = mpq::EditTarget (*)(const fs::path&);

    TargetReader TakeTargetReader(Invocation& call)
    {
        return mpq::TakeFlag(call.options, "--allow-unnamed") ? mpq::TargetAllowingUnnamed : mpq::TargetForEdit;
    }

    int RunOperations(const fs::path& path, const mpq::EditTarget& target, std::span<const mpq::Operation> operations)
    {
        const mpq::CheckedOperations checked = mpq::CheckOperations(target, operations);
        PrintReport(mpq::EditReportJson(mpq::EditArchive(path, checked, PrintedProgress())));
        return Ok;
    }

    int CmdCreate(Invocation& call)
    {
        mpq::CommandLineOptions options(call.command, call.options);
        const mpq::ArchiveLayout layout = mpq::ReadArchiveLayout(options);
        const bool replace = options.Flag("replace");
        options.RequireAllRead();

        RequireArchiveTarget(call);
        if (!replace)
            mpq::RejectExisting(call.target);
        const mpq::EditTarget target = mpq::TargetForCreate(call.target, layout);
        const std::vector<mpq::Operation> operations = call.args.empty() ? std::vector<mpq::Operation>() : mpq::ReadOperationsFile(mpq::PathFromUtf8(call.args[0]));
        const mpq::CheckedOperations checked = mpq::CheckOperations(target, operations);
        PrintReport(mpq::EditReportJson(mpq::CreateArchive(call.target, layout, checked, PrintedProgress())));
        return Ok;
    }

    int CmdEdit(Invocation& call)
    {
        const TargetReader readTarget = TakeTargetReader(call);
        mpq::RequireNoOptionsLeft(call.command, call.options);
        RequireArchiveTarget(call);
        const mpq::EditTarget target = readTarget(call.target);
        return RunOperations(call.target, target, mpq::ReadOperationsFile(mpq::PathFromUtf8(call.args[0])));
    }

    int CmdMergeNames(Invocation& call)
    {
        mpq::RequireNoOptionsLeft(call.command, call.options);
        RequireArchiveTarget(call);
        PrintReport(mpq::NamesReportJson(mpq::MergeNamesInArchive(call.target, mpq::PathFromUtf8(call.args[0]), PrintedProgress())));
        return Ok;
    }

    constexpr std::string_view kLocaleField[] = { "locale" };
    constexpr std::string_view kAddOptions[] = { "mask", "except", "method", "locale" };
    constexpr std::string_view kCopyOptions[] = { "except", "method", "locale" };
    constexpr std::string_view kKeepTimeFlag[] = { "keep_time" };
    constexpr std::string_view kCopyFlags[] = { "keep_time", "skip_unreadable" };

    struct EditCommand
    {
        std::string_view name;
        std::string_view syntax;
        std::string_view help;
        std::array<const char*, 3> fields;
        size_t minArgs;
        std::span<const std::string_view> values;
        std::span<const std::string_view> flags;
        mpq::json (*build)(const EditCommand&, Invocation&);
    };

    mpq::json BuildFromFields(const EditCommand& command, Invocation& call)
    {
        mpq::CommandLineOptions options(call.command, call.options);
        mpq::json operation = mpq::json::object();
        operation["op"] = std::string(command.name);
        for (size_t i = 0; i < call.args.size(); ++i)
            operation[command.fields[i]] = call.args[i];
        for (const std::string_view field : command.values)
            if (std::optional<std::string> text = options.Text(field))
                operation[std::string(field)] = std::move(*text);
        for (const std::string_view field : command.flags)
            if (options.Flag(field))
                operation[std::string(field)] = true;
        return operation;
    }

    mpq::json BuildCopy(const EditCommand& command, Invocation& call)
    {
        mpq::json operation = BuildFromFields(command, call);
        operation["names_files"] = mpq::TakeValues(call.options, "--names-file");
        operation["patches"] = mpq::TakeValues(call.options, "--patch");
        operation["open_flags"] = mpq::TakeOpenFlags(call.options);
        return operation;
    }

    mpq::json BuildSetMaxFiles(const EditCommand& command, Invocation& call)
    {
        mpq::json operation = BuildFromFields(command, call);
        operation["count"] = mpq::ParseCount("the number of files", call.args[0]);
        return operation;
    }

    constexpr EditCommand kEditCommands[] = {
        { "add", "<file or folder> [name or prefix\\] [--mask MASK] [--except MASK] [--method METHOD] [--locale LOCALE] [--keep-time]",
          "add files, replacing entries of the same name and locale", { "file", "name" }, 1, kAddOptions, kKeepTimeFlag, BuildFromFields },
        { "add-patch", "<file> <name> [--locale LOCALE]", "store an incremental patch file (BSD0) with the patch flag", { "file", "name" }, 2, kLocaleField, {}, BuildFromFields },
        { "copy", "<other archive> [mask] [--except MASK] [--method METHOD] [--locale LOCALE] [--keep-time] [--skip-unreadable] [archive options for the source]",
          "copy files and markers, compressing them again, all locales unless --locale; --skip-unreadable leaves out a file that does not read to its end and keeps what the archive has under its name", { "from", "mask" }, 1, kCopyOptions, kCopyFlags, BuildCopy },
        { "remove", "<mask> [--locale LOCALE]", "remove entries, all locales unless --locale", { "mask" }, 1, kLocaleField, {}, BuildFromFields },
        { "rename", "<old> <new> [--locale LOCALE]", "rename an entry, or a folder with \\ at the end of both names", { "old", "new" }, 2, kLocaleField, {}, BuildFromFields },
        { "mark-deleted", "<name> [--locale LOCALE]", "write a deletion marker, replacing the entry of that name and locale", { "name" }, 1, kLocaleField, {}, BuildFromFields },
        { "set-method", "<mask> <method> [--locale LOCALE]", "compress files again with a method", { "mask", "method" }, 2, kLocaleField, {}, BuildFromFields },
        { "set-locale", "<name> <from> <to>", "change the locale of an entry", { "name", "from", "to" }, 3, {}, {}, BuildFromFields },
        { "set-attributes", "<crc32,filetime,md5,patch-bit|none>", "choose the columns of (attributes)", { "columns" }, 1, {}, {}, BuildFromFields },
        { "set-max-files", "<N>", "grow the file table to hold N entries", { "count" }, 1, {}, {}, BuildSetMaxFiles },
        { "sign", "", "add a weak signature; saving a signed archive signs it again", {}, 0, {}, {}, BuildFromFields },
        { "compact", "", "remove the data left behind by replaced and removed entries", {}, 0, {}, {}, BuildFromFields },
    };

    int RunEditCommand(const EditCommand& command, Invocation& call)
    {
        const TargetReader readTarget = TakeTargetReader(call);
        const std::vector<mpq::Operation> operations{ mpq::ParseOperation(command.build(command, call)) };
        mpq::RequireNoOptionsLeft(call.command, call.options);
        RequireArchiveTarget(call);
        return RunOperations(call.target, readTarget(call.target), operations);
    }

    struct Command
    {
        std::string_view name;
        std::string_view syntax;
        std::string_view help;
        size_t minArgs;
        size_t maxArgs;
        int (*run)(Invocation&);
    };

    constexpr std::string_view kSqlCommand = "sql";
    constexpr std::string_view kProbeHelp =
        "print the facts of a file of a probed format: format, sizes and counts, the files it names, every sequence of an M2 and where its keys are; from a client or "
        "archive, of a file that names others, also missing: those the client would load that are not there";
    constexpr std::string_view kOnTargetUsage = "WalkMPQ <client folder or archive>";
    constexpr std::string_view kStandaloneUsage = "WalkMPQ";

    constexpr Command kReadCommands[] = {
        { "info", "", "a client: the archive load order (highest priority first) with counts; an archive: format, sector, tables, counts, size, offsets, attributes, signature", 0, 0, CmdInfo },
        { "list", "[filter]", "list files, optionally filtered by a substring or a wildcard", 0, 1, OnView<CmdList> },
        { "entries", "[filter] [--unnamed]", "archive only: name, locale, size, packed size, method, patch flag, date of every entry; the size of a patch file is that of the patched file, read gives the bytes of the patch", 0, 1, CmdEntries },
        { "verify", "", "archive only, as it is stored, so not with --patch and --locale: check CRC32, MD5, sector sums, raw MD5 and the signature, also of entries without a name (exit code 4 on an error, on what is not downloaded and on an entry that a (listfile) leaves without a name)", 0, 0, CmdVerify },
        { "which", "<file>", "show which archive the client would read <file> from, and who else has it", 1, 1, OnView<CmdWhich> },
        { "read", "<file>", "write the bytes of <file> to stdout", 1, 1, OnView<CmdRead> },
        { "extract", "<file> [out]", "write <file> to disk (default: current dir, same relative path)", 1, 2, OnView<CmdExtract> },
        { "unpack", "<folder> [filter] [--unnamed]", "write files with their paths, goes on after a failure (exit code 3 if anything is left out)", 1, 2, CmdUnpack },
        { "probe", "<file>", kProbeHelp, 1, 1, OnView<CmdProbe> },
        { "convert", "<file> <output> [--replace] [options]",
          "convert <file> into <output> on disk as convert does a file on disk; the files <file> names come from the client or archive too", 2, 2, CmdConvertInView },
        { "tables", "", "list DBC tables with their struct and archive", 0, 0, OnDatabase<CmdTables> },
        { "describe", "<table>", "columns and types of a table as SQL sees them", 1, 1, OnDatabase<CmdDescribe> },
        { kSqlCommand, "[\"<query>\" | -f <file.sql>]", "run read-only SQL over DBC tables; no argument reads stdin (';' ends a statement; .tables .describe T .json .csv .quit)", 0, 1, CmdSql },
        { "dbc", "<name> [out]", "write a DBC with the columns of sql, as CSV or JSON (stdout if no output given)", 1, 2, OnView<CmdDbc> },
        { "dbc-all", "<dir>", "write every DBC into <dir>\\<Name>.csv (or .json) with the columns of sql", 1, 1, OnView<CmdDbcAll> },
        { "spell", "<id|name>", "decode a Spell row: $-tokens expanded, enums and flags named, effects, triggers, talent", 1, 1, OnView<CmdSpell> },
    };

    constexpr Command kConvertCommand = { "convert", "<input> <output> [--replace] [options]",
                                          "convert a file on disk into another format or encoding, chosen by the extensions of the two files; an existing output only with --replace; "
                                          "the files it names are read next to it, those it names by a path in the client only on a client or archive; the conversions are listed below",
                                          2, 2, CmdConvert };

    constexpr Command kStandaloneCommands[] = {
        kConvertCommand,
        { "probe", "<file>", kProbeHelp, 1, 1, CmdProbeOnDisk },
        { "enums", "[set]", "list the 3.3.5a enum sets usable with enum_name()/flag_names() and the dbc_enums table, or the values of one set (dbc_enums of a 5.4.8 client has its own)", 0, 1, CmdEnums },
    };

    constexpr Command kWriteCommands[] = {
        { "create", "[--format 1|2|3|4] [--sector N] [--max-files N] [--raw-chunk N] [--attributes COLUMNS] [--no-listfile] [--replace] [operations.json]",
          "create an archive, by default format 2, sector 4096, crc32,filetime,md5, and apply the operations", 0, 1, CmdCreate },
        { "edit", "<operations.json>", "apply a list of operations in one pass; relative paths count from the folder of the file", 1, 1, CmdEdit },
        { "merge-names", "<names file>", "add names of entries to (listfile), one name per line", 1, 1, CmdMergeNames },
    };

    template <class Rows>
    void PrintRows(const Rows& rows)
    {
        for (const auto& row : rows)
            fmt::print("  {}\n      {}\n", boost::algorithm::trim_right_copy(fmt::format("{} {}", row.name, row.syntax)), row.help);
    }

    std::string CommandLineSyntax(std::span<const mpq::OptionSyntax> options)
    {
        std::vector<std::string> parts;
        for (const mpq::OptionSyntax& option : options)
        {
            const std::string spelled = boost::algorithm::trim_right_copy(fmt::format("{} {}", mpq::CommandLineName(option.name), option.value));
            parts.push_back(option.required ? spelled : fmt::format("[{}]", spelled));
        }
        return boost::algorithm::join(parts, " ");
    }

    void Usage()
    {
        fmt::print(
            "WalkMPQ - reads WoW 3.3.5a and 5.4.8 game data with the client's archive precedence, creates and edits MPQ archives\n"
            "\n"
            "usage: WalkMPQ <client folder or archive> [options] <command> [args]\n"
            "       WalkMPQ <command> [args]   the commands without a client or archive, listed last\n"
            "\n"
            "the first argument: a folder with Data\\ is a client; anything else is one archive with any extension (.mpq, SFX .exe, .w3x)\n"
            "\n"
            "options:\n"
            "  --json               emit JSON (array of objects) instead of CSV for dbc / dbc-all / sql / tables / describe\n"
            "  --quiet, -q          no statistics and progress on stderr; warnings stay\n"
            "\n"
            "options of a client:\n"
            "{}"
            "\n"
            "options of one archive, for read commands and for the source of copy:\n"
            "  --locale LOCALE      read this variant of a file (the source of copy has none: copy --locale selects the entries)\n"
            "  --names-file <file>  names of entries, one per line, not written to the archive (repeats)\n"
            "  --patch <archive>    apply a patch archive on top (repeats, in the order of applying)\n"
            "  --force-v1           read the archive as format 1\n"
            "  --no-header-search   the MPQ header must be at the start of the file\n"
            "  --check-crc          check sector sums on every read\n"
            "  --stream-part        a .part file\n"
            "  --stream-mpqe        an encrypted .MPQE file\n"
            "  --stream-block4      a block4 set: <name>.0, <name>.1 and so on\n"
            "\n"
            "read commands:\n",
            mpq::kClientOptionsUsage);
        PrintRows(kReadCommands);
        fmt::print("\nwrite commands, one archive only; a command works on a copy, so a failure leaves the archive as it was:\n");
        PrintRows(kWriteCommands);
        PrintRows(kEditCommands);
        fmt::print(
            "\n"
            "  --allow-unnamed      edit and the commands from add on: edit an archive with entries without names; the updated (listfile) hides them from the client, and a save renumbers their aliases\n"
            "\n"
            "commands without a client or archive, on files on disk:\n");
        PrintRows(kStandaloneCommands);
        fmt::print("\nconversions:\n");
        for (const mpq::Conversion& conversion : mpq::Conversions())
            fmt::print("  {}\n      {}\n", boost::algorithm::trim_right_copy(fmt::format("{} -> {}  {}", conversion.from, conversion.to, CommandLineSyntax(conversion.options))), conversion.help);
        fmt::print("\nprobed formats: {}\n", mpq::ProbedExtensions());
        fmt::print(
            "\n"
            "methods: <base>[-single][-encrypted|-encrypted-v1][-nocrc], base: {} 0xNN; by default add takes zlib, copy keeps the source's method\n"
            "locales: {} 0xNNNN; default neutral\n"
            "a mask is an exact name or a wildcard over the whole name: * and ? pass \\, \\ or / at the end means a folder, ; separates masks\n"
            "         write masks in quotes, and / instead of \\ before a closing quote: \\\" escapes the quote\n"
            "a filter is a substring or a wildcard, also compared with the last part of a name\n"
            "INDICES are numbers separated by commas\n"
            "an argument that starts with -- is an option: write such a file as .\\--x, and such a name in an archive in a file of operations\n"
            "\n"
            "exit codes: 0 ok, 1 bad usage, 2 not found, 3 write failed, 4 decode failed\n"
            "\n"
            "SQL extras: catalog tables dbc_tables, dbc_columns, dbc_enums; views SpellEffects, SpellTriggers, SpellAffected,\n"
            "  TalentRanks (3.3.5a); functions effect_name(n), aura_name(n), target_name(n), mod_op(n), aura_state(n), mechanic_name(n),\n"
            "  school_mask(v), power_name(n), dispel_name(n), family_name(n), proc_type_mask(v), class_mask(v),\n"
            "  race_mask(v), enum_name(set, n), flag_names(set, v), mask_hits(a0,a1,a2,b0,b1,b2) (5.4.8: four words each),\n"
            "  spell_desc(id), spell_tooltip(id), spell_text(id, text); the enums are those of the client's release\n",
            mpq::MethodBaseTokens(), mpq::LocaleTokens());
    }

    void RequireArgCount(std::string_view usage, std::string_view name, std::string_view syntax, size_t given, size_t minArgs, size_t maxArgs)
    {
        if (given < minArgs || given > maxArgs)
            throw std::invalid_argument(boost::algorithm::trim_right_copy(fmt::format("usage: {} {} {}", usage, name, syntax)));
    }

    template <class Rows>
    auto FindRow(const Rows& rows, std::string_view name)
    {
        return std::find_if(std::begin(rows), std::end(rows), [&](const auto& row) { return row.name == name; });
    }

    int RunCommandRow(std::string_view usage, const Command& command, Invocation& call)
    {
        RequireArgCount(usage, command.name, command.syntax, call.args.size(), command.minArgs, command.maxArgs);
        return command.run(call);
    }

    int Run(Args args)
    {
        Args options = mpq::TakeOptions(args, kOptionsWithValue);
        g_opt.json = mpq::TakeFlag(options, "--json");
        g_opt.quiet = mpq::TakeFlag(options, "--quiet") | mpq::TakeFlag(options, "-q");

        constexpr size_t kTargetAndCommand = 2;
        const bool queryAfterComment = args.size() > kTargetAndCommand && args[1] == kSqlCommand && args[kTargetAndCommand].find('\n') != std::string::npos;
        RefuseOptionLike(queryAfterComment ? std::span(args).first(kTargetAndCommand) : std::span(args));

        const auto standalone = args.empty() ? std::end(kStandaloneCommands) : FindRow(kStandaloneCommands, args[0]);
        if (standalone != std::end(kStandaloneCommands))
        {
            if (standalone->name != kConvertCommand.name)
                mpq::RequireNoOptionsLeft(args[0], options);
            Invocation call{ {}, args[0], Args(args.begin() + 1, args.end()), std::move(options) };
            return RunCommandRow(kStandaloneUsage, *standalone, call);
        }

        if (args.size() < 2)
        {
            Usage();
            return BadUsage;
        }

        Invocation call{ mpq::PathFromUtf8(args[0]), args[1], Args(args.begin() + 2, args.end()), std::move(options) };
        if (const auto read = FindRow(kReadCommands, call.command); read != std::end(kReadCommands))
            return RunCommandRow(kOnTargetUsage, *read, call);
        if (const auto write = FindRow(kWriteCommands, call.command); write != std::end(kWriteCommands))
            return RunCommandRow(kOnTargetUsage, *write, call);
        if (const auto edit = FindRow(kEditCommands, call.command); edit != std::end(kEditCommands))
        {
            const size_t maxArgs = (size_t)std::count_if(edit->fields.begin(), edit->fields.end(), [](const char* field) { return field != nullptr; });
            RequireArgCount(kOnTargetUsage, edit->name, edit->syntax, call.args.size(), edit->minArgs, maxArgs);
            return RunEditCommand(*edit, call);
        }

        throw std::invalid_argument(fmt::format("unknown command: {}", call.command));
    }

    class ConsoleOutputInUtf8
    {
    public:
        ConsoleOutputInUtf8() : m_before(GetConsoleOutputCP()) { SetConsoleOutputCP(CP_UTF8); }
        ~ConsoleOutputInUtf8() { SetConsoleOutputCP(m_before); }
        ConsoleOutputInUtf8(const ConsoleOutputInUtf8&) = delete;
        ConsoleOutputInUtf8& operator=(const ConsoleOutputInUtf8&) = delete;

    private:
        UINT m_before;
    };
}

int main(int argc, char** argv)
{
    const ConsoleOutputInUtf8 console;
    try
    {
        return Run(Args(argv + 1, argv + argc));
    }
    catch (const mpq::ArchiveError& e)
    {
        Error("{}", e.what());
        return (int)e.Reason();
    }
    catch (const std::invalid_argument& e)
    {
        Error("{}", e.what());
        return BadUsage;
    }
    catch (const std::exception& e)
    {
        Error("error: {}", e.what());
        return DecodeFailed;
    }
}
