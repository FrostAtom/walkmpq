[English](README.md) | **Русский**

# WalkMPQ — MCP-сервер для данных клиента World of Warcraft

WalkMPQ — это **MCP-сервер (Model Context Protocol)**, который даёт LLM-агенту (Claude Code, Claude Desktop, Cursor или любому
другому MCP-клиенту) прямой доступ к данным клиента **World of Warcraft 3.3.5a (12340)** или **5.4.8 (18414)**: архивам MPQ,
таблицам DBC / DB2, кешам предметов и квестов, разобранным заклинаниям и SQL поверх всего этого. Ещё он умеет создавать и править
архивы MPQ.

Клиент читается так же, как его читает `Wow.exe` / `Wow-64.exe`: архивы сливаются в порядке приоритета клиента, патчи обновлений
5.4.8 и хотфиксы `Cache\ADB` применяются, локаль выбирается так же, как в клиенте.

На том же ядре сделаны консольная утилита и браузер файлов.

## MCP-сервер

`WalkMPQMcp.exe` работает по MCP через stdio (JSON-RPC 2.0). Инструменты:

| Инструмент | Что делает |
|---|---|
| `client` | открытый клиент: папка, локаль, порядок загрузки архивов, загруженные таблицы; (пере)открывает клиент |
| `file` | список / grep / чтение / разбор / конвертация / выгрузка файлов клиента; создание, правка и разбор одного архива MPQ |
| `sql` | SQLite только на чтение поверх всех таблиц DBC / DB2 и кешей, с представлениями и функциями (`spell_desc`, `enum_name`, `flag_names`, …) |
| `dbc` | раскладка таблицы, одна запись со смещениями в файле и в памяти, сравнение записей, C-структура записи клиента, поиск значения |
| `lookup` | разобранные заклинания (подсказка, эффекты, триггеры, таланты), модификаторы заклинаний, предметы и другие объекты по id или имени |

Подключение к Claude Code:

```bat
claude mcp add walkmpq -- C:\Tools\WalkMPQ\WalkMPQMcp.exe "C:\Games\World of Warcraft 3.3.5a"
```

Любой другой MCP-клиент:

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

Без папки клиента сервер стартует пустым: агент открывает клиент инструментом `client` или работает с одним архивом через `file`.
Опции (`--locale`, `--wdb`, `--verbose`, …) — в `WalkMPQMcp --help`.

Что можно спросить у агента: *«что делает заклинание 116 и какие таланты его меняют»*, *«из какого архива берётся Spell.dbc»*,
*«найди все предметы с эффектом при ударе»*, *«упакуй эту папку в patch-4.MPQ»*, *«что лежит по смещению 0x1C в SpellRec клиента»*.

## Быстрый и портативный

- **Один файл, ничего не нужно ставить.** `WalkMPQMcp.exe` — один статически собранный exe размером 5,5 МБ. Ему не нужны
  рантаймы или установщик, а из DLL он использует только системные. Его можно положить в любую папку и указать путь к клиенту.
- **Клиент не трогает.** Клиент открывается только на чтение, SQL работает в SQLite в памяти, а на диск ничего не пишется без
  вашей просьбы.
- **Ленивый.** При открытии клиента читаются только таблицы архивов. Таблица DBC / DB2 импортируется в SQL при первом запросе к
  ней, текстовые файлы индексируются при первом grep. После этого данные лежат в памяти до конца сессии.

Ryzen 9 9950X3D, NVMe, файлы уже в кеше ОС:

| Операция | 3.3.5a — 16,5 ГБ, 199 тыс. файлов | 5.4.8 — 23,3 ГБ, 401 тыс. файлов |
|---|---|---|
| запуск сервера и открытие клиента | 16 мс | 0,44 с |
| `grep` по всем текстовым файлам, первый / следующий | 0,40 с / 46 мс (446 файлов) | 0,97 с / 0,10 с (2 850 файлов) |
| первый SQL-запрос к `Spell` (импорт таблицы) | 0,36 с (49 839 строк) | 0,13 с (94 842 строки) |
| `spell_desc()` по всем заклинаниям | 0,13 с | 0,20 с |
| `WalkMPQ sql "SELECT * FROM Spell"` в CSV, весь процесс | 0,90 с | 0,77 с |
| `WalkMPQ dbc-all`: все таблицы в CSV, весь процесс | 1,1 с (245 таблиц, 55 МБ) | 2,7 с (417 таблиц, 122 МБ) |

## Также в составе

| Файл | Что это |
|---|---|
| `WalkMPQ.exe` | CLI с теми же возможностями: `info`, `list`, `which`, `extract`, `unpack`, `sql`, `dbc`, `spell`, `create`, `edit`, `add`, … |
| `WalkMPQUI.exe` | браузер файлов и таблиц клиента в стиле Проводника (Dear ImGui + DX9) |

```bat
WalkMPQ "C:\Games\WoW 3.3.5a" info
WalkMPQ "C:\Games\WoW 3.3.5a" which DBFilesClient\Spell.dbc
WalkMPQ "C:\Games\WoW 3.3.5a" sql "SELECT id, name FROM Spell WHERE name LIKE '%Frostbolt%'"
WalkMPQ "C:\Games\WoW 3.3.5a" --json dbc Map
WalkMPQ "C:\Games\WoW 3.3.5a" spell 116
WalkMPQ "C:\Games\WoW 3.3.5a" unpack out "Interface\Icons\*"
WalkMPQ patch-4.mpq create operations.json
```

Все команды и опции: `WalkMPQ --help`. Правка архивов и формат `operations.json` —
[docs/mpq_archives.ru.md](docs/mpq_archives.ru.md).

## Скачать

Готовые бинарники для Windows x64 — на странице [Releases](https://github.com/FrostAtom/walkmpq/releases). Они собраны
статически, ничего доустанавливать не нужно.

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

Пресеты ждут vcpkg в `C:/vcpkg`; иначе поправьте `toolchainFile` в `CMakePresets.json` или переопределите его в
`CMakeUserPresets.json`. Бинарники кладутся в `build/<пресет>/`.

Тесты собирают свои архивы сами. Наборы на реальном клиенте включаются переменными `WALKMPQ_TEST_CLIENT` (папка клиента
3.3.5a) и `WALKMPQ_TEST_CLIENT_548` (5.4.8); без них эти наборы пропускаются.

```bat
build\x64-Release-Live\WalkMPQTests.exe
```

## Данные игры

Репозиторий не содержит файлов игры: нужен свой клиент. Раскладки таблиц DBC / DB2 лежат в
`src/MpqCore/Source/DbcSchemaWotlk.inl` и `DbcSchemaMop.inl`.

World of Warcraft — торговая марка Blizzard Entertainment. Проект с Blizzard не связан.

## Лицензия

[GPL-3.0](LICENSE).

Сторонний код: [Dear ImGui](https://github.com/ocornut/imgui) в `deps/imgui` (MIT); остальные зависимости ставятся через
vcpkg (StormLib, SQLite, Boost, fmt, nlohmann/json и др.) под своими лицензиями.
