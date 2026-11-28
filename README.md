# WalkMPQ

Чтение данных клиентов World of Warcraft **3.3.5a (12340)** и **5.4.8 (18414)** и работа с архивами MPQ.

Клиент читается так же, как его читает `Wow.exe` / `Wow-64.exe`: архивы сливаются в том же порядке приоритета, патчи 5.4.8
применяются, локаль выбирается так же, как в клиенте. Один архив MPQ можно создать, отредактировать или распаковать.

## Состав

| Модуль | Что это |
|---|---|
| `MpqCore` | библиотека: файловая система клиента, MPQ (через StormLib), DBC/DB2/ADB/WDB, SQL поверх таблиц (SQLite), конвертеры BLP/M2/звука |
| `WalkMPQ.exe` | CLI: `info`, `list`, `which`, `extract`, `unpack`, `sql`, `dbc`, `spell`, `create`, `edit`, `add`, … |
| `WalkMPQUI.exe` | браузер файлов клиента в стиле Проводника (Dear ImGui + DX9) |
| `WalkMPQMcp.exe` | MCP-сервер (stdio) для LLM-агентов: файлы, DBC, SQL, перечисления, правка MPQ |
| `WalkMPQTests.exe` | тесты (Boost.Test) |

## Примеры

```bat
WalkMPQ "C:\Games\WoW 3.3.5a" info
WalkMPQ "C:\Games\WoW 3.3.5a" which DBFilesClient\Spell.dbc
WalkMPQ "C:\Games\WoW 3.3.5a" sql "SELECT id, name FROM Spell WHERE name LIKE '%Frostbolt%'"
WalkMPQ "C:\Games\WoW 3.3.5a" --json dbc Map
WalkMPQ "C:\Games\WoW 3.3.5a" spell 116
WalkMPQ "C:\Games\WoW 3.3.5a" unpack out "Interface\Icons\*"
WalkMPQ patch-4.mpq create operations.json
```

Полный список команд и опций: `WalkMPQ --help`. Правка архивов и формат `operations.json` описаны в
[docs/mpq_archives.md](docs/mpq_archives.md).

MCP-сервер, например для Claude Code:

```bat
claude mcp add walkmpq -- <path>\WalkMPQMcp.exe "C:\Games\WoW 3.3.5a"
```

## Сборка

Только Windows x64: MSVC с C++23 (проверено на Visual Studio 2026), CMake ≥ 3.25, Ninja, [vcpkg](https://github.com/microsoft/vcpkg)
с триплетом `x64-windows-static`.

```bat
vcpkg install --triplet x64-windows-static ^
    boost-algorithm boost-container boost-unordered boost-regex boost-beast boost-test ^
    fmt nlohmann-json rapidfuzz-cpp libspng stb drlibs tinygltf stormlib uni-algo libsquish sqlite3

cmake --preset x64-Release-Live
cmake --build out/build/x64-Release-Live
```

Пресеты ждут vcpkg в `C:/vcpkg`; иначе поправьте `toolchainFile` в `CMakePresets.json` или передайте свой через
`CMakeUserPresets.json`. Бинарники кладутся в `build/<пресет>/`.

Тесты собирают свои архивы сами. Наборы на реальном клиенте включаются переменными `WALKMPQ_TEST_CLIENT` (путь к клиенту
3.3.5a) и `WALKMPQ_TEST_CLIENT_548` (5.4.8); без них эти наборы пропускаются.

```bat
build\x64-Release-Live\WalkMPQTests.exe
```

## Данные

Репозиторий не содержит файлов игры: нужен свой клиент. Раскладки таблиц DBC/DB2 лежат в
`src/MpqCore/Source/DbcSchemaWotlk.inl` и `DbcSchemaMop.inl`.

World of Warcraft — торговая марка Blizzard Entertainment. Проект с Blizzard не связан.

## Лицензия

[GPL-3.0](LICENSE).

Сторонний код: [Dear ImGui](https://github.com/ocornut/imgui) в `deps/imgui` (MIT); остальные зависимости ставятся через
vcpkg (StormLib, SQLite, Boost, fmt, nlohmann/json и др.) под своими лицензиями.
