**English** | [Русский](README.ru.md)

# WalkMPQ — MCP server for World of Warcraft client data

WalkMPQ is an **MCP (Model Context Protocol) server** that gives an LLM agent (Claude Code, Claude Desktop, Cursor or any other
MCP client) direct access to the data of a **World of Warcraft 3.3.5a (12340)** or **5.4.8 (18414)** client: MPQ archives,
DBC / DB2 tables, item and quest caches, decoded spells and SQL over all of it. It can also create and edit MPQ archives.

The client is read exactly as `Wow.exe` / `Wow-64.exe` reads it: archives are merged in the client's precedence order, 5.4.8 update
patches and `Cache\ADB` hotfixes are applied, the locale is picked the way the client picks it.

The same core also ships as a command-line tool and a desktop browser.

## MCP server

`WalkMPQMcp.exe` speaks MCP over stdio (JSON-RPC 2.0). Tools:

| Tool | What it does |
|---|---|
| `client` | the opened client: root, locale, archive load order, imported tables; (re)opens a client |
| `file` | list / grep / read / probe / convert / unpack files of the client; create, edit and inspect one MPQ archive |
| `sql` | read-only SQLite over every DBC / DB2 table and cache, with views and functions (`spell_desc`, `enum_name`, `flag_names`, …) |
| `dbc` | table layout, one record with file and in-memory offsets, record diff, C struct of the client's record, value search |
| `lookup` | decoded spells (tooltip, effects, triggers, talents), spell modifiers, items, and other game objects by id or name |

Add it to Claude Code:

```bat
claude mcp add walkmpq -- C:\Tools\WalkMPQ\WalkMPQMcp.exe "C:\Games\World of Warcraft 3.3.5a"
```

Any other MCP client:

```json
{
  "mcpServers": {
    "walkmpq": {
      "command": "C:\\Tools\\WalkMPQ\\WalkMPQMcp.exe",
      "args": ["C:\\Games\\World of Warcraft 3.3.5a"]
    }
  }
}
```

Without a client folder the server starts empty; the agent opens a client with the `client` tool or works on a single archive with
`file`. `WalkMPQMcp --help` lists the options (`--locale`, `--wdb`, `--verbose`, …).

Things to ask the agent: *"what does spell 116 do and which talents modify it"*, *"which archive does Spell.dbc come from"*,
*"find every item with a proc on hit"*, *"pack this folder into patch-4.MPQ"*, *"what is at offset 0x1C of the client's SpellRec"*.

## Fast and portable

- **One file, nothing to install.** `WalkMPQMcp.exe` is a single static 5.5 MB executable that needs no runtimes or installer
  and depends only on system DLLs. Copy it anywhere and point it at a client folder.
- **Never touches the client.** The client is opened read-only, SQL runs on an in-memory SQLite database, and nothing is written
  to disk unless you ask for it.
- **Lazy.** Opening a client only reads the archive tables. A DBC / DB2 table is imported into SQL on its first query, and text
  files are indexed on the first grep. After that the data stays in memory for the whole session.

Ryzen 9 9950X3D, NVMe, warm OS file cache:

| Operation | 3.3.5a — 16.5 GB, 199k files | 5.4.8 — 23.3 GB, 401k files |
|---|---|---|
| start the server and open the client | 16 ms | 0.44 s |
| `grep` through every text file, first / next | 0.40 s / 46 ms (446 files) | 0.97 s / 0.10 s (2,850 files) |
| first SQL query on `Spell` (table import) | 0.36 s (49,839 rows) | 0.13 s (94,842 rows) |
| `spell_desc()` on every spell | 0.13 s | 0.20 s |
| `WalkMPQ sql "SELECT * FROM Spell"` to CSV, whole process | 0.90 s | 0.77 s |
| `WalkMPQ dbc-all`: every table to CSV, whole process | 1.1 s (245 tables, 55 MB) | 2.7 s (417 tables, 122 MB) |

## Also included

| Binary | What it is |
|---|---|
| `WalkMPQ.exe` | CLI with the same features: `info`, `list`, `which`, `extract`, `unpack`, `sql`, `dbc`, `spell`, `create`, `edit`, `add`, … |
| `WalkMPQUI.exe` | Explorer-style browser of the client's files and tables (Dear ImGui + DX9) |

```bat
WalkMPQ "C:\Games\WoW 3.3.5a" info
WalkMPQ "C:\Games\WoW 3.3.5a" which DBFilesClient\Spell.dbc
WalkMPQ "C:\Games\WoW 3.3.5a" sql "SELECT id, name FROM Spell WHERE name LIKE '%Frostbolt%'"
WalkMPQ "C:\Games\WoW 3.3.5a" --json dbc Map
WalkMPQ "C:\Games\WoW 3.3.5a" spell 116
WalkMPQ "C:\Games\WoW 3.3.5a" unpack out "Interface\Icons\*"
WalkMPQ patch-4.mpq create operations.json
```

All commands and options: `WalkMPQ --help`. Archive editing and the `operations.json` format:
[docs/mpq_archives.md](docs/mpq_archives.md).

## Download

Prebuilt Windows x64 binaries are on the [Releases](https://github.com/FrostAtom/walkmpq/releases) page. They are statically
linked and need nothing else installed.

## Building

Windows x64 only: MSVC with C++23 (tested with Visual Studio 2026), CMake ≥ 3.25, Ninja, [vcpkg](https://github.com/microsoft/vcpkg)
with the `x64-windows-static` triplet.

```bat
vcpkg install --triplet x64-windows-static ^
    boost-algorithm boost-container boost-unordered boost-regex boost-beast boost-test ^
    fmt nlohmann-json rapidfuzz-cpp libspng stb drlibs tinygltf stormlib uni-algo libsquish sqlite3

cmake --preset x64-Release-Live
cmake --build out/build/x64-Release-Live
```

The presets expect vcpkg in `C:/vcpkg`; otherwise change `toolchainFile` in `CMakePresets.json` or override it in a
`CMakeUserPresets.json`. Binaries go to `build/<preset>/`.

The tests build their own archives. The suites on a real client are enabled by `WALKMPQ_TEST_CLIENT` (a 3.3.5a client folder)
and `WALKMPQ_TEST_CLIENT_548` (5.4.8) and skipped without them.

```bat
build\x64-Release-Live\WalkMPQTests.exe
```

## Game data

The repository contains no game files: you need your own client. The DBC / DB2 layouts live in
`src/MpqCore/Source/DbcSchemaWotlk.inl` and `DbcSchemaMop.inl`.

World of Warcraft is a trademark of Blizzard Entertainment. This project is not affiliated with Blizzard.

## License

[GPL-3.0](LICENSE).

Third-party code: [Dear ImGui](https://github.com/ocornut/imgui) in `deps/imgui` (MIT); the other dependencies come from vcpkg
(StormLib, SQLite, Boost, fmt, nlohmann/json, …) under their own licenses.
