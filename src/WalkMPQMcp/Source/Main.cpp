#include "Headers.h"

#include "Mcp.h"
#include "Session.h"

#include <MpqCore/CommandLine.h>

namespace
{
    void Usage()
    {
        std::fputs(
            "WalkMPQMcp - MCP server (stdio, JSON-RPC) exposing WoW 3.3.5a and 5.4.8 game data: MPQ files, DBC and DB2 tables, SQL over them\n"
            "\n"
            "usage: WalkMPQMcp [<game-root>] [options]\n"
            "\n"
            "options:\n",
            stderr);
        std::fputs(mpq::kClientOptionsUsage, stderr);
        std::fputs(
            "  --verbose            log every request and tool call to stderr\n"
            "\n"
            "Without <game-root> the client must be opened with the client tool (root argument); the file tool works on one archive with mpq.\n"
            "\n"
            "Claude Code:  claude mcp add walkmpq -- <path>\\WalkMPQMcp.exe \"C:\\Games\\World of Warcraft 3.3.5a\"\n"
            "Generic:      { \"mcpServers\": { \"walkmpq\": { \"command\": \"<path>\\\\WalkMPQMcp.exe\", \"args\": [\"<game-root>\"] } } }\n",
            stderr);
    }

    constexpr const char* kInstructions =
        "Data files of a World of Warcraft 3.3.5a (12340) or 5.4.8 (18414) client, read-only and merged with the archive precedence of its Wow.exe / Wow-64.exe, "
        "5.4.8 update patches applied; the file tool with mpq reads, creates and edits one MPQ archive. "
        "To name what the disassembly shows: dbc_enums / enum_name() for effect, aura, target and flag values, dbc_columns for a member offset, "
        "dbc struct for a record type, dbc search for a value. Paths take \\ or / and are case-insensitive.";
}

int main(int argc, char** argv)
{
    std::vector<std::string> args(argv + 1, argv + argc);
    if (mpq::TakeFlag(args, "--help") || mpq::TakeFlag(args, "-h"))
    {
        Usage();
        return 0;
    }

    mpq::ClientOptions client;
    try
    {
        client = mpq::TakeClientOptions(args);
    }
    catch (const std::invalid_argument& e)
    {
        fmt::print(stderr, "{}\n", e.what());
        return 1;
    }
    const bool verbose = mpq::TakeFlag(args, "--verbose") | mpq::TakeFlag(args, "-v");

    if (args.size() > 1)
    {
        Usage();
        return 1;
    }

    Session session(args.empty() ? std::filesystem::path() : mpq::PathFromUtf8(args[0]), std::move(client));
    mcp::Server server(APP_NAME, APP_VERSION, kInstructions);
    server.SetVerbose(verbose);
    RegisterTools(server, session);
    return server.Run();
}
