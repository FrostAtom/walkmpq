**English** | [Русский](mpq_archives.ru.md)

# MPQ archives in WalkMPQ

WalkMPQ reads the merged view of a 3.3.5a or 5.4.8 client and works with a single MPQ archive: creates it, edits it and reads files
from it. The CLI (`WalkMPQ.exe`) and the MCP server (`WalkMPQMcp.exe`, tool `file`) call the same MpqCore code; the archive is read and
written by StormLib 9.40. File contents (BLP, DBC) are not parsed on write.

Write defaults target the 3.3.5a client: format 2, method `zlib` for `add`, sector 4096, neutral locale. Whatever the client will not
read, according to analysis of `Wow.exe`, the command writes with a warning. A refusal happens where StormLib cannot cope, where an edit
without explicit permission would lose entries, or where a name cannot be extracted to disk; other losses produce a warning. All refusal
cases and their codes are in [Exit codes](#exit-codes).

## Terms

- **Entry** — a file or a deletion marker in the archive. An entry is identified by the pair of name and locale.
- **Deletion marker** — an entry with the deletion flag and no data: the client considers the file deleted and does not look for it in
  archives with lower priority. A marker works only if the client loads its archive above the archive with the file; the order is shown
  by `WalkMPQ <client> order`. A 0-byte file is an ordinary file.
- **Special files** — `(listfile)`, `(attributes)`, `(signature)`, case-insensitive for A–Z. They are written by the archive itself.
  `(a).txt` and `(user data)` are ordinary files.
- **Unnamed entry** — an entry whose name is neither in `(listfile)` nor in the `--names` files. It is visible under a StormLib
  **alias** `File########.xxx`: the block number and an extension guessed from the start of the data.
- **Map archive** — a file with the extension `.w3m`, `.w3x` (Warcraft III), `.scm`, `.scx` (StarCraft).
- **Block map** — the bitmap of downloaded blocks (`ptv3`) at the end of a partially downloaded archive.
- **Corruption** — a nonzero corruption counter of the [Summary](#summary).
- **Mask** — an exact name or a pattern over the whole name: `*` and `?` match across `\`, a trailing `\` or `/` means the whole folder,
  masks are separated by `;`. A mask with a pattern or a folder does not capture an unnamed entry; only the exact alias finds it.
- Read **filter** — a substring, or, with `*` or `?`, a pattern that matches the whole name or its last part. `;` does not split a
  filter. With `--unnamed` the filter is also compared against aliases.

## Names

Names in the archive are compared as UTF-8 bytes, case-insensitive only for A–Z; masks, filters and comparison do not distinguish `/` and
`\`, `?` is one UTF-8 character. The archive stores `\`: `/` in a new name is replaced on input. Arguments, the operations file and names
files are UTF-8, CLI stdout is UTF-8. A non-UTF-8 name from a foreign archive is printed with bytes replaced; `copy` transfers it as is.
An entry from another tool hashed with `/` is a separate name for StormLib: `add`, `copy` and `mark-deleted` under the name with `\` do
not replace it; `rename`, and `set-method` when it changes the method, rewrite it under `\`; `remove` deletes it. If a name has two
entries of the same locale, `set-method` and `rename` refuse on it and name the spelling with `/`: `remove` on it deletes both.

**New name** — the resulting name of `add`, `add-patch`, `copy`, `mark-deleted`, the new name of `rename`. It is rejected if:

- it is empty or longer than 259 bytes;
- it is special or starts like an alias: `File`, 8 digits, a dot;
- it contains `;`, byte 0x7F, a control character or one of `<>:"|?*`;
- a segment of it is empty (also a leading `\` and `\\`), equals `.` or `..`, ends with a dot or a space, or is a device name: `CON`,
  `PRN`, `AUX`, `NUL`, `COM1`–`COM9`, `LPT1`–`LPT9`, also with the digits `¹²³`, with an extension and with spaces before the dot.

The rule checks each name separately; for a non-UTF-8 name, its ASCII part. A trailing `\` on a prefix does not affect the rule: the
resulting name is checked. Old names in `remove` and `rename` and the names of `merge-names` are not subject to the rule.

A mask cannot name exactly a name with `;`, `*` or `?`: `remove "a;b.txt"` is two masks. Such a foreign entry is renamed via `rename`,
where the old name is exact, and removed by the new name. In `except`, `?` is written instead of `;`.

**Extraction** — `unpack`, `extract` without a path, and MCP `extract` into a folder. It does not write a file if its name is not UTF-8,
contains a control character or `<>:"|?*`, or violates the segment rule above. This is an extraction failure. `unpack` and MCP `extract`
by filters write in name order, and they have two more failures, arising from pairs of names each of which is valid:

- the name matches one already written by this run, case-insensitively across all of Unicode, not only A–Z: of `Файл.txt` and
  `файл.txt` the second is not written;
- the path goes through an already written file: of `A` and `A\x`, the file `A` remains.

A file is written to a temporary file next to it and renamed after it has been read to the end; on failure the temporary file is
deleted. If, with `unpack` or MCP `extract` by filters, a file opened but could not be read, the file from a previous extraction at that
path is deleted too. `extract` of a single name, and a file that did not open, leave the previous file.

## CLI

`WalkMPQ <client or archive> [options] <command> [arguments]`

- The first argument is a folder with `Data\`: that is a client; any other folder is a refusal; otherwise it is a single archive with any
  extension (`.mpq`, SFX `.exe`, `.w3x`).
- Options are taken from any position on the line. An option is an argument `--word` or `-letter`; an unknown option and any other
  remaining argument starting with `--` is a refusal. A file with such a name is written as `.\--x`; such a name in the archive goes in
  the operations file.
- Inside quotes, `\` before the closing quote escapes it: a quoted folder is written with a trailing `/` (`"Textures\old/"`) or without
  quotes.
- The result goes to stdout (for `verify` also the `error:` and `note:` lines), errors, warnings and progress go to stderr. `--quiet` (`-q`) removes progress and the final counts
  (`N entries`, `N file(s)`) from stderr; the result in stdout and warnings remain. `--json` applies only to `dbc`, `dbc-all`, `sql`,
  `tables`, `describe`; other commands accept it and are unchanged.

### Single-archive options

They apply to single-archive read commands and to the `copy` source. For the other write commands they are a refusal, except `--locale`
for `add`, `add-patch`, `remove`, `rename`, `mark-deleted`, `set-method`: there it has its own meaning (the [Writing](#writing) table).
Open flag tokens and `(attributes)` column tokens are written in lowercase, as in the table.

| Option | What it does |
|---|---|
| `--locale LOCALE` | Which locale of a name to read; if the name does not have it, the neutral entry is read. Without the option the neutral one is read; a name with only other locales is not found, and the message names them, except in an archive with HET (formats 3 and 4): there StormLib finds an entry of any locale. Changes nothing for `entries` and `info`. For `copy`, selects source entries exactly. For a client, the locale folder |
| `--names <file>` | Entry names; not written to the archive. Each line (split by CR and LF) is taken whole and in parts between `;`; a BOM is skipped. Repeatable |
| `--patch <archive>` | Applies a patch archive; repeatable, in application order |
| `--force-v1` | Read as format 1 |
| `--no-header-search` | MPQ header only at the start of the file |
| `--check-crc` | Verify sector checksums on every read |
| `--stream-part`, `--stream-mpqe`, `--stream-block4` | A `.part` file, an encrypted `.MPQE`, a block4 set `<name>.0`, `<name>.1` and so on. Only one of the three is allowed |

### Reading

A single archive works with the same commands as a client: `order`, `info`, `list`, `which`, `extract`, `cat`, `unpack`, `dbc`,
`dbc-all`, `tables`, `describe`, `sql`, `spell`, `image`, `enums`, `enum`. `list` and `entries` warn about hidden unnamed entries and
about blocks not downloaded. `cat`, `extract` and MCP `read` read an unnamed entry by its alias.

| Command | What it does |
|---|---|
| `info` | For an archive, the [Summary](#summary). For a client, the load order and the number of names |
| `entries [filter] [--unnamed]` | Archive only. Named entries, also markers and special files, by name, then by locale: name, locale, size, compressed size, method, patch flag, date if it is nonzero. A marker's method is `-`; `?` means the entry does not open or its start cannot be read; readability of the whole entry is shown by `verify`. With `--unnamed`, also unnamed entries. For a patch file the size is the one after application, while `cat` returns the bytes of the patch itself |
| `verify` | Archive only, section [Verification](#verification) |
| `extract <name> [path]` | Without a path, writes to the current folder under the entry name, with the extraction check. A path is a file; the entry name is then not checked; a folder in place of the path is a write failure |
| `unpack <folder> [filter] [--unnamed]` | Extracts files with their paths; for a client, the merged view. Overwrites; continues after a failure. With `--unnamed` also extracts unnamed entries under their aliases |

The output of `entries` is a table: the first line is the header `name locale size packed method patch date`, columns are padded with
spaces, the name takes up to 48 characters, a longer one shifts the other columns. The patch flag is `patch` or empty, the date is
`YYYY-MM-DDTHH:MM:SSZ` or empty. For parsing by a program, MCP `entries` is suitable.

Output of `unpack`:

- `written`, `bytes`, `failed` — files written, their bytes, the number of failures; the reasons for failures are in stderr;
- `skipped_markers` — names matching the filter whose entry selected by name (below) is a marker; with `--unnamed`, also unnamed
  markers;
- `skipped_unnamed` — all unnamed entries of the archive, regardless of the filter; with `--unnamed`, 0;
- `skipped_other_locales` — entries matching the filter, files and markers, of locales other than the entry selected by name. The
  selected one is chosen by StormLib: in the hash table, the first entry of the `--locale` locale, otherwise the last neutral one, not
  beyond a free slot; if not found there and the archive has HET (formats 3 and 4), the entry from HET, of any locale. A repeated entry of
  the same locale is not counted. A name that has a neutral entry or an entry of the `--locale` locale, but that StormLib did not open,
  is a `cannot open` failure;
- `skipped_lost` — entries the archive has lost (`missing_names`, `orphan_blocks`, `entries_past_end`), and one for each corruption that
  does not count entries (`table_bytes_past_end`, the format word, `missing_blocks`); regardless of the filter.

Nonzero `failed`, `skipped_unnamed`, `skipped_other_locales` or `skipped_lost` give code 3. `skipped_unnamed` and `skipped_lost` do not
depend on the filter, so on an archive with unnamed entries or with corruption code 3 can occur even with a filter that has no matches;
on a clean archive such a filter gives code 0.

### Writing

Form: `WalkMPQ <archive> <command>`. Except for `create`, an existing archive is required. The command works on a copy of the archive: a
failure leaves it as it was.

| Command | What it does |
|---|---|
| `create [--format 1\|2\|3\|4] [--sector N] [--max-files N] [--raw-chunk N] [--attributes COLUMNS] [--no-listfile] [--replace] [operations.json]` | Creates an archive (section [Creation](#creation)) and applies the operations. `--replace` replaces an existing file. Missing folders are created, and removed after a failure |
| `apply <operations.json>` | Applies a list of operations in one pass |
| `merge-names <names file>` | Appends names to `(listfile)`, section [Unnamed entries](#unnamed-entries) |
| `add <file or folder> [name or prefix\] [--mask MASK] [--except MASK] [--method METHOD] [--locale LOCALE] [--keep-time]` | Adds files, replacing entries with the same name and locale |
| `add-patch <file> <name> [--locale LOCALE]` | Writes an incremental patch file with the patch flag, method `zlib`. The file is a `BSD0` patch: at least 100 bytes, `BSD0` at offset 0x40. Reading of patch files by the client has not been verified; there is no warning |
| `copy <other archive> [mask] [--except MASK] [--method METHOD] [--locale LOCALE] [--keep-time] [--skip-unreadable] [single-archive options]` | Copies files and markers, recompressing the files and replacing entries with the same name and locale |
| `remove <mask> [--locale LOCALE]` | Removes entries. The client will again find a copy in an archive with lower priority; to hide it, use `mark-deleted` |
| `rename <old> <new> [--locale LOCALE]` | Renames an entry or a folder |
| `mark-deleted <name> [--locale LOCALE]` | Writes a deletion marker, replacing the entry with this name and locale. The entry itself need not exist |
| `set-method <mask> <method> [--locale LOCALE]` | Recompresses files with the given method |
| `set-locale <name> <from> <to>` | Changes the locale of an entry |
| `set-attributes <columns>` | Selects the `(attributes)` columns: the same tokens as for `--attributes` |
| `set-max-files <N>` | Grows the file table: StormLib takes the nearest power of two not less than N |
| `sign` | Applies a weak signature. Saving a signed archive signs it again |
| `compact` | Removes from the file the data left over after replacements and removals |

`--allow-unnamed` for `apply` and the commands from `add` to `compact` allows editing an archive with unnamed entries or corruption
(section [Unnamed entries](#unnamed-entries)). Without `--locale`, the commands `remove`, `rename`, `set-method` and `copy` take all
locales of a name.

The result of a write command is lines `key: value`; for MCP, the same fields in JSON. Counters go per operation, each against the
archive as it is at that moment: an entry added and then replaced in the same list gives `added` 1 and `replaced` 1.

- `added`, `replaced`, `removed`, `renamed` — entries, markers included; `recompressed` — files. A file over a marker and a marker over a
  file are `replaced`, a marker in an empty place is `added`. `set-locale`, `set-attributes`, `set-max-files`, `sign`, `compact` are not
  visible in the counters;
- `converted` — `copy` files written with a method other than the one selected: without `--method`, with a method different from the
  one found in the source (as `entries` shows it), except a file without compressed sectors; with `--method`, patch files rewritten as
  `zlib`;
- `skipped_unnamed` — all unnamed entries of the `copy` source, regardless of mask and locale; `skipped_patch` — patch files not of type
  `BSD0`; `skipped_unreadable` — files skipped by `--skip-unreadable`;
- `files`, `markers`, `bytes` — named files and markers, special files excluded, and the archive size after the command;
- `warnings` — for the CLI, the `warning:` lines in stderr.

### Special cases

| Case | Result |
|---|---|
| `add` of a file | Without a name the file gets its own leaf name; `name` is an exact name; `prefix\` is a prefix plus the leaf. `--mask` and `--except` with a single file are a refusal |
| `add` of a folder | Recursive, hidden files included; symbolic links and junctions, also to files, are skipped without a warning. The name of the folder itself is not part of the path; `name` is a prefix with or without a trailing `\`. Masks are compared with the resulting name. Only the archive itself, its `.tmp`, `.tmp.tmp` and `.lock` are skipped: the operations file and other archives in the folder end up in the archive unless excluded via `except` |
| `add` method | `zlib`, including over an entry with a different method |
| `copy` without `--method` | A file keeps the source method: compression mask, single-unit, encryption and its variant, sector checksums. The mask is taken from the first compressed sector, so `wave` is copied as `pkware`. A lossy mask and a mask not available in the target format (`lzma` on format 1) become `zlib` with the other flags kept (`converted`). A compressed file none of whose sectors compressed is written as `zlib` without `converted` |
| Completeness of `copy` | Code 0 does not mean completeness: unnamed entries, special files, the signature and patch files not of type `BSD0` are not transferred. Corruption of the source is a warning that what was lost will not get into the copy. Data damage that `verify` would find is no longer visible in the new archive, so `verify` of the source is run before `copy` |
| Patch file in `copy` | Transferred with the patch flag; a method in which StormLib does not store patches becomes `zlib`. With `--patch` on the source, the file is read already applied and written as an ordinary file |
| `--skip-unreadable` | A source file that cannot be read to the end is skipped and counted in `skipped_unreadable`, the reason is in a `skipped:` warning; the target entry with that name remains. Without the flag, the first such file cancels the whole command |
| `--method` and `set-method` | The method is specified in full: `zlib` removes encryption, `zlib-encrypted` sets it |
| `set-method` | A lossy method first requires PCM WAV, as with `add`, even for a file that will stay as it is. Skipped are markers and files that writing with this method would not change: the flags are the same, and trial compression of each sector with this method gives the same mask as in the archive; for `implode`, which has no mask, whether a sector is compressed in the archive exactly when the trial compresses it. A sector of a lossy method is compared without a trial: the mask in the archive is a part of the method's mask with the same ADPCM kind; for a sector shorter than 128 bytes, any part of the method's mask, 0 included. Repeating the same method does not touch the file. A file already compressed with ADPCM, given a lossy method that would write ADPCM again (other flags or masks), is a refusal of the whole command: quality would be lost again; a lossless method decodes it. The file is read into memory whole, the masks of its sectors once. A patch file that would have to be rewritten with a method in which patches are not stored is a refusal of the whole command |
| Patch not stored | With the method `stored`, lossy methods, `-encrypted`, and single-unit with encryption |
| `rename` | A resulting name of the same locale occupied by a file or a marker is a refusal of the whole operation, also with a different A–Z case; therefore changing only the case of a name is a refusal too. A folder is `\` or `/` at the end of both names, markers are moved with the files; `\` at the end of only one name, and a folder into itself, are a refusal. Renaming a marker removes the hiding of the old name |
| Marker on read | `which`, `extract`, `cat` and MCP `read` report the marker and do not find the file; `list` and `unpack` skip it; it is visible in `entries` and MCP `find` |
| Special file | Not included in masks, extraction and the file count. `cat`, `extract` and MCP `read` read it by its exact name; `remove`, `rename` and `set-locale` do not find it. Therefore `(listfile)` and the weak signature of an existing archive cannot be removed |
| Empty operations list | `apply` and `edit`: the archive does not change if the target passed the checks of the [Order of checks](#order-of-checks). `create`: an empty archive with special files |
| `compact` in a list | Removes only what accumulated before it, so it is placed last. A repeated `compact` does not change the size |
| `set-attributes` | `none` removes the columns, while the `(attributes)` file remains, and the columns can be brought back. On an archive without `(attributes)` (`create --attributes none`), columns other than `none` are a refusal; `info` in both cases prints `attributes: none`. New CRC32 and MD5 columns are computed over nonempty named files, a new `filetime` stays zero |
| `set-max-files` | N less than the number of entries or greater than 524 288 is a refusal. StormLib only grows the table: if the power of two from N is less than the current table, a refusal; if equal, the table does not change, code 0 |
| File date | `add` and `copy` write a zero date; `--keep-time` (`keep_time`) takes the date of the file on disk or of the source entry; without the `filetime` column this is a warning. `set-method` and `rename` preserve the date, `add-patch` and `mark-deleted` write zero |
| Reproducibility | The same operations list as one command on the same data gives the same bytes; separate `create` and `add` give a different table size |

### Order of checks

Editing (`apply`, the commands from `add` to `compact`, MCP `edit`):

1. Arguments and options. For a separate CLI command (`add`, `remove` and others), its operation is parsed here too: method, locale,
   columns, number.
2. Target: whether the file exists; whether another program holds it open for writing; whether it is MPQ; that there are no files in
   sectors of a different size and no block map; then corruption, unnamed entries and absence of `(listfile)` — without `--allow-unnamed`
   a refusal, with it warnings.
3. The operations file of `apply` and `operations` of MCP `edit`: whether it exists, parsing (section [Operations file](#operations-file)).
4. Operations in order, without writing.
5. Writing: the lock against a second run, whether the archive is open in another program and whether the file has write permission;
   then the copy, execution of the operations and replacement. An archive with the StormLib corruption flag and zero corruption counters
   passes steps 2–4 and refuses here, on the first write.

`create`: arguments, the target is neither a folder nor an existing file (without `--replace`), creation options (MCP checks them before
the existing file), operations file, operations, writing. `merge-names`: arguments, whether the target and the names file exist, the
target as in step 2 without the check of unnamed entries and `(listfile)` (corruption is a refusal), writing.

### Exit codes

| Code | When |
|---|---|
| 0 `Ok` | Success. A read filter, `mask` and `except` in `add` and `copy` with no matches are also a success; for `unpack`, see the code 3 conditions in [Reading](#reading) |
| 1 `BadUsage` | Input: arguments, command, option, first argument a folder without `Data\`, an archive-only command on a client, operations file, method, locale, columns, new name, `rename` form, `create` options, the limits in [Limits](#limits). Prohibitions: `create` over an existing file without `--replace`, `copy` from itself, `rename` to an occupied name, a method or locale not available in the target format, a single-unit method in a map archive, a marker in `.scm` and `.scx`, a lossy method (`wave`, `wave-mono`, a mask with ADPCM) not on a suitable PCM WAV, `add-patch` of something other than a `BSD0` patch, `set-method` of a patch file with a method in which patches are not stored, `set-method` of a file already compressed with ADPCM with another lossy method, `set-method` and `rename` of a name with two entries of the same locale, `set-method` of an unnamed entry, `set-locale` to an occupied locale, `set-attributes` without `(attributes)`, `set-max-files` out of limits, editing an archive with a block map or with files in sectors of a different size |
| 2 `NotFound` | Missing: the edit target or the read archive, the `copy` source, the file or folder of `add` and `add-patch`, files in the `add` folder, named entries in the `copy` source, matches of the `remove` and `set-method` mask, the old name of `rename`, the `set-locale` entry, the operations file, the names file, any `merge-names` name in the archive (also an empty names file), the file in a read command, also when under a marker |
| 3 `WriteFailed` | Writing failed: a StormLib or disk failure, the `copy` source is not MPQ or could not be read, format 1 tables beyond 2 GiB, StormLib reported a full table. Target: held by another program or a second run, the file has no write permission, corrupted, with unnamed entries or without `(listfile)` — without `--allow-unnamed`. With `--allow-unnamed`: `compact` with unnamed entries or corruption, `set-max-files` and table growth with unnamed entries. `unpack`: the conditions in [Reading](#reading); `extract` without a path: the name cannot be extracted; `extract` with a folder as the path |
| 4 `DecodeFailed` | Cannot be read: the edit target or the read archive is not MPQ (also sector 512), the file in a read command, except `unpack`, an empty `--names` file in a read command, a names file that exists but cannot be opened for reading (for `names_files` in `copy`, code 3); `verify` found an error |

## Operations file

A JSON array of objects; a BOM is skipped. Example — an archive with different methods:

```json
[
  { "op": "add", "file": "work", "except": "*.mp3;*.dbc" },
  { "op": "add", "file": "work", "mask": "*.mp3", "method": "stored" },
  { "op": "add", "file": "work", "mask": "*.dbc", "method": "lzma-single" },
  { "op": "copy", "from": "D:\\old\\first.mpq", "mask": "Interface\\*" }
]
```

| `op` | Fields |
|---|---|
| `add` | `file`; optional `name`, `mask`, `except`, `method`, `locale`, `keep_time` |
| `add-patch` | `file`, `name`; optional `locale` |
| `copy` | `from`; optional `names_files`, `patches`, `open_flags`, `mask`, `except`, `method`, `locale`, `keep_time`, `skip_unreadable` |
| `remove` | `mask`; optional `locale` |
| `rename` | `old`, `new`; optional `locale` |
| `mark-deleted` | `name`; optional `locale` |
| `set-method` | `mask`, `method`; optional `locale` |
| `set-locale` | `name`, `from`, `to` |
| `set-attributes` | `columns`, a string like `"crc32,md5"` |
| `set-max-files` | `count`, an integer |
| `sign`, `compact` | None |

Types: `names_files`, `patches`, `open_flags` are string arrays, `keep_time` and `skip_unreadable` are `true` or `false`, `count` is an
integer, the rest are strings. `open_flags` are single-archive option tokens without `--`: `force-v1`, `no-header-search`, `check-crc`,
`stream-part`, `stream-mpqe`, `stream-block4`. A relative path is resolved from the folder of the operations file.

1. The whole file is parsed: an unknown operation, a missing required field, an extra field, a field of the wrong type, an unknown
   method, locale, column or open flag token is a refusal.
2. In operation order, starting from number 1, the following are checked before writing: format and methods, locales, new names of
   `add`, `add-patch`, `copy`, `mark-deleted`, the new name and form of `rename`, the sources of `add`, `add-patch` and `copy`, `copy`
   from itself, file sizes, the number of entries, map archive prohibitions, the upper limit of `set-max-files`, `compact` on a corrupted
   archive. For `copy`, the start of each source file is also read here to learn its method: without `skip_unreadable`, a read failure
   cancels everything. `mask` and `except` in `add` and `copy` are applied before the name and size checks, so a bad name or a large file
   can be bypassed via `except`; the refusal names the operation number and all such names.
3. Operations are executed in order; when names coincide, the last one wins. Checked here: the masks of `remove` and `set-method`, the
   old name, occupancy and the new names of a folder in `rename`, `set-locale`, `BSD0` for `add-patch`, WAV for lossy methods, the patch file method and repeated ADPCM in `set-method`, two entries of the same locale for a name in `set-method` and `rename`,
   `set-attributes`, the lower limits of `set-max-files`, `compact` with unnamed entries. The first error cancels everything done, so `remove` operations that
   do not need the preceding operations are placed first: a mask without matches surfaces before the long `add` and `copy`.

## Methods

Grammar: `<base>[-single][-encrypted|-encrypted-v1][-nocrc]`, case-insensitive.

| Base | Compression, mask of the first and the other sectors | Where |
|---|---|---|
| `stored` | No compression | Everywhere |
| `uncompressed` | Compression flag, sectors not compressed (`0x00`) | Everywhere |
| `zlib` | `0x02` | Everywhere |
| `lzma` | `0x12` | Not on format 1 |
| `bzip2` | `0x10` | Everywhere |
| `pkware` | `0x08` | Everywhere |
| `huffman` | `0x01` | Format 1 only |
| `sparse`, `sparse+zlib`, `sparse+bzip2` | `0x20`, `0x22`, `0x30` | Everywhere |
| `implode` | IMPLODE flag instead of the compression flag, the old method | Everywhere |
| `wave-high` | `0x08`, as `SFileAddWave` with high quality; reads back as the token `pkware` | Everywhere |
| `wave`, `wave-mono` | `0x08`, then `0x81` or `0x41`: lossy ADPCM. `wave` — PCM WAV with 2 or more channels, `wave-mono` — exactly 1 channel, both 16-bit or more | Everywhere |
| `0xNN` | Any mask | Formats 2–4: only `00 02 08 10 12 20 22 30 41 81`; format 1: everything except `0x12` and ADPCM together with sparse. Bit `0x04` — nowhere |

Suffixes:

- `-single` — the file as a single unit. Not combined with bits `0x01`, `0x40`, `0x80`;
- `-encrypted` — encryption with a key that depends on offset and size (`MPQ_FILE_ENCRYPTED | MPQ_FILE_KEY_V2`), `-encrypted-v1` —
  without this key adjustment;
- `-nocrc` — without sector checksums, which every compressed sectored file otherwise has. For a method without checksums, `-nocrc`
  disappears from the token.

Two substitutions on write: a `sparse` sector that StormLib would not read back is written without bit `0x20` (`sparse` and
`sparse+zlib` become `zlib`, `sparse+bzip2` becomes `bzip2`); an ADPCM sector shorter than 128 bytes is written uncompressed.

`entries` prints the method in the same form, but takes the mask from the first compressed sector for all sectors: `wave` and
`wave-mono` appear as `pkware`, and if their first sector did not compress, as `0x81` and `0x41`; a step that did not shrink the sector
is not visible in the mask (`sparse+zlib` without zero runs is `zlib`). A file compressed by flag none of whose sectors compressed is
shown as `uncompressed`.

A single-unit file is decompressed whole on the first partial read and stays in memory while it is open. The client is 32-bit: for
large files and streamed music, `stored` or sectored `zlib` are suitable. A larger sector makes the archive smaller, but every read
decompresses a whole sector.

The warning "the client does not read method …" is issued for a mask outside `00 02 08 10 12 20 22 30` in the first or the other sectors
and for sectored `stored` with encryption ([Client 3.3.5a](#client-335a)).

## Locales

Tokens: `neutral` (0), `zhTW`, `deDE`, `enUS`, `esES`, `frFR`, `itIT`, `jaJP`, `koKR`, `plPL`, `ptPT`, `ruRU`, `enGB`, or `0xNNNN`;
case-insensitive.

- `add`, `add-patch`, `mark-deleted` write an entry of this locale, neutral by default. Replacement is of the same name and locale pair.
- `verify` checks all locales.
- Formats 3 and 4 do not store locales: a nonzero locale on them is a refusal.
- The client sees only neutral entries, so a nonzero locale gives a warning.

## Creation

| Option | Default | What it sets |
|---|---|---|
| `--format N` | 2 | Format 1–4. Format 1 — without `lzma`, file and tables under 2 GiB. Formats 3 and 4 write HET and BET along with the regular tables |
| `--sector N` | 4096 | Sector: a power of two from 1024 to 1 MiB. StormLib does not open sector 512 |
| `--max-files N` | From the operations' entries | File table not less than N (from 1 to 524 288) and not less than `((entries + 2) × 4 + 2) / 3`, not more than 524 288 |
| `--raw-chunk N` | 0 | MD5 of raw data for every N bytes, a power of two, format 4 only |
| `--attributes COLUMNS` | `crc32,filetime,md5` | Comma-separated `(attributes)` columns, also `patch-bit`; `none` — without `(attributes)` |
| `--no-listfile` | Listfile present | Without `(listfile)`: after creation all entries are unnamed, further editing only with `--allow-unnamed`, and `compact`, `set-max-files` and table growth on such an archive refuse ([Unnamed entries](#unnamed-entries)). The table for future entries is sized right away via `--max-files` |
| `--replace` | No | Replace an existing file |

## Editing

Editing preserves the format and the sector; to change them, `create` a new file at a different path and `copy` from the old one
(`create --replace` of the same path with `copy` from it is a `copy` from itself). An SFX prefix and user data (`MPQ\x1B`) stay byte for
byte. Saving cuts off bytes beyond the end of the archive and loses a strong signature; both losses are a warning, and a strong
signature cannot be recreated.

The file table grows by itself before writing when there is no room for new entries: up to `((occupied + new) × 4 + 2) / 3`, which
StormLib rounds up to a power of two, but not more than 524 288, as with `create`. Entries are also limited to 524 288.

Editing is not accepted for: a corrupted archive without `--allow-unnamed` (saving would lose these entries forever); an archive with a
block map and an archive with files in sectors of a different size (StormLib only reads them); a busy archive or one without write
permission. What survived is transferred to a new archive via `create` and `copy`. A `.w3m` and `.w3x` target, also for `create`, does
not accept single-unit methods, `.scm` and `.scx` also do not accept markers: StormLib would silently drop these flags.

### Unnamed entries

Editing an archive with unnamed entries or without `(listfile)` refuses without `--allow-unnamed`: an updated `(listfile)` would hide
them from the client. The ways out are `merge-names` or `--allow-unnamed` (MCP `allow_unnamed`):

- editing proceeds; warnings state how many entries the updated `(listfile)` will hide, and, for an archive without `(listfile)`, that a
  new name is found only by its exact name;
- a corrupted archive is edited too, with a warning that what was lost will be gone forever; `compact` on it refuses;
- with unnamed entries, `compact`, `set-max-files` and table growth for new entries of `add`, `copy`, `add-patch`, `mark-deleted` refuse
  when there is no free room: StormLib requires all names to be known;
- the real name of an entry, without `*`, `?`, `;` and without a trailing `\`, in `remove`, `rename`, `set-method` and `set-locale` finds
  an unnamed entry by hash; after saving, that name goes into `(listfile)`;
- an alias is an exact entry name in `remove`, `rename` and `set-locale` only if it matches the current one in full, extension included.
  Saving rewrites the block table and changes the numbers, so after an edit `entries --unnamed` is checked again;
- `rename` by alias rewrites the entry under the new name with the method `entries` shows; a lossy mask and a method in which patches
  are not stored become `zlib`.
  An encrypted entry whose key depends on the name cannot be renamed by alias, but can be by its real name;
- `set-method` by alias refuses: first `rename`, or use the real name.

`merge-names <file>` appends names to `(listfile)`, and on an archive without `(listfile)` creates it; it does not take
`--allow-unnamed`:

- lines are split by CR and LF, `;` does not split a line (unlike `--names`), a BOM is skipped, `/` is replaced with `\`;
- `accepted` — distinct accepted names: each has at least one entry in the archive; `dropped` — lines with names without entries,
  aliases and special names, each repeat too; a repeat of an accepted name, case-insensitive for A–Z, is counted nowhere; no accepted
  name at all is a refusal;
- `changed` — whether at least one unnamed entry got a name. With `false` the archive does not change: a warning, code 0;
- `left_unnamed` — entries left unnamed. With `changed` and a nonzero `left_unnamed`, a warning: the client will stop seeing them.
  There is no rollback, so an incomplete list is run on a copy.

### Reliability

- **All or nothing.** Editing happens on `<archive>.tmp` (`compact` also uses `.tmp.tmp`). After success the file is flushed to disk
  (`FlushFileBuffers`) and replaces the archive via `MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)` in the same
  folder. On error the working files are deleted. An interruption exactly at the moment of replacement has not been tested by a run.
- **One run per archive.** A run holds `<archive>.lock`. A `.tmp` left by an interrupted run is deleted by the next one.
- **Busy archive.** An archive that becomes busy only by the time of replacement is a refusal; the work is lost.
- **Space:** a copy of the archive and the new data; with `compact`, also the resulting archive.
- **Old data.** Replacement and `set-method` leave the old data in the file; removal does too if data of other files lies after it.
  Only `compact` is guaranteed to remove it.

### Limits

| What | Limit |
|---|---|
| Entries in the archive, special files included | 524 288; more is a refusal at the check |
| File | Less than 4 GiB |
| Single-unit file | Less than 2 GiB |
| Format 1 | File less than 2 GiB; tables that would lie beyond 2 GiB are a refusal on save |
| Name | 259 bytes |

The limits also apply to the files of `copy` and `set-method`.

## Summary and verification

### Summary

`info` of an archive and `info` in the MCP `entries` response:

| Fields | What they show |
|---|---|
| `format`, `format_word`, `sector` | Format 1–4, the format word from the header, the sector size |
| `other_sector`, `files_in_other_sector` | The sector with which some of the files are written, and their number |
| `hash_entries`, `block_entries`, `max_files` | Sizes of the hash table, the block table and the file table |
| `files`, `markers`, `unnamed`, `file_size` | Named files and markers excluding special files, unnamed entries, the archive size |
| `header_offset`, `user_data_offset`, `user_data_size` | Header offset past the SFX prefix, user data |
| `raw_chunk`, `het`, `bet` | Block size of the raw data MD5, presence of HET and BET |
| `attributes`, `listfile`, `signature` | `(attributes)` columns, presence of `(listfile)`, signature: `none`, `weak`, `strong` |
| `read_only` | A file without write permission, a block map, files in sectors of a different size, the StormLib corruption flag, or opening with `--force-v1` or a stream option. Corruption by counters, unnamed entries, a busy file and map archive restrictions are not reflected in it |
| `map` | StormLib recognized the file as a map archive |
| `missing_names` | `(listfile)` names whose entries are not in the archive |
| `orphan_blocks` | Blocks that no hash table entry points to |
| `entries_past_end`, `table_bytes_past_end` | Block table entries and table bytes beyond the end of the file |
| `blocks`, `missing_blocks` | Blocks of the block map and how many of them are not downloaded |

The corruption counters are `missing_names`, `orphan_blocks`, `entries_past_end`, `table_bytes_past_end`, `missing_blocks`, and also a
format word that StormLib reads as a corrupted format 1 (visible in `info` as `format_word` greater than 3): it counts as one
corruption in `skipped_lost` and in the reason of the `(header)` error of `verify`. In a map archive, a forged format
word and table size are protection, not corruption.

### Verification

`verify` checks the archive as it is written: it does not accept `--patch` and `--locale`, it accepts `--names` and open flags. Every
entry except markers, including unnamed and special ones, is checked against CRC32 and MD5 from `(attributes)`, sector checksums and the
raw data MD5; for format 4, also the header, HET, BET and the tables; then the signature. For a file with an ADPCM sector, a CRC32 and
MD5 mismatch is not counted as an error. A map archive is not checked by CRC32 and MD5: StormLib reads it without `(attributes)`.

| Field | Meaning |
|---|---|
| `checked` | Nonempty files that have CRC32, MD5 or raw data MD5; mismatches go to the errors. Sector checksums alone do not put a file here |
| `unchecked` | The other files: empty, without these checksums, with no key found, failed to open |
| `unnamed` | Unnamed entries; the files among them are also in `checked`, `unchecked` or `not_downloaded` |
| `not_downloaded` | Files whose blocks are missing according to the block map; not checked and not included in the other counters |
| `keys_unknown` | Encrypted entries whose key StormLib did not find; not counted as errors |
| `signature` | `none`, `weak-valid`, `weak-invalid`, `strong-valid`, `strong-invalid` |
| `errors`, `note` | CLI: `errors` is a number among the `key: value` lines, followed by the lines `error: <name> (<locale>): <reason>` and `note: …`. Errors of the archive as a whole go under the labels `(listfile)`, `(block table)`, `(tables)`, `(header)`, `(block map)`, `(signature)`, `MPQ header`, `HET table`, `BET table`, `hash table`, `block table`, `hi-block table` |

Error (code 4): an open or read failure, a checksum mismatch, a marker with a size, corruption, an invalid signature, a mismatch of the
raw data MD5 of the tables, and unnamed entries in an archive with `(listfile)`: the client will not see them. If `(listfile)` itself is
not downloaded, a `note` is given instead of this error. An archive without `(listfile)` with unnamed entries gives code 0 on a clean
check and a `note`: the client looks up such files by name hash. A `note` also reports that there was nothing to compare against and the
files were only read.

### Patch chain

With `--patch` (MCP `patches`) files are read with the patches applied. `which`, MCP `find` and the "not found" message name the archive
of the chain where the file was changed or deleted. For the 5.4.8 client, versions under a `wow-update` patch are shown the same way ([Client 5.4.8](#client-548)). A patch that does not fit the base is a read error with that reason. A patch of type `COPY` that changes a file is not read:
StormLib copies the source file instead of the patch data, and the MD5 does not match.

## MCP

There are five tools; everything about a single archive is in `file`. `sql`, `dbc` and `lookup` work only with a client; the tables of a
single archive are read by the CLI.

```json
{ "op": "create", "mpq": "D:\\new.mpq", "operations": [{ "op": "add", "file": "D:\\work" }] }
{ "op": "edit", "mpq": "D:\\a.mpq", "operations": [{ "op": "remove", "mask": "Textures\\old\\*" }] }
{ "op": "entries", "mpq": "D:\\a.mpq", "pattern": "*.blp" }
```

- **`mpq`** — an absolute path to a single archive with any extension, not a folder and not a path with a trailing `\` or `/`; the
  archive is open only for the duration of the call. With it, `list`, `dirs`, `grep`, `find`, `read`, `extract`, `image` read this
  archive with the same parameters; no client is needed. `archive` is not combined with `mpq`.
- **Single-archive parameters** — `names_files`, `patches` (absolute paths), `open_flags` (operations file tokens), `locale`, `unnamed`;
  without `mpq` any of them is a refusal. `list`, `dirs`, `grep`, `find`, `read`, `image` take `names_files`, `patches`, `open_flags`,
  `locale`; `extract` also `unnamed`; the lists for the new `op`s are below.
- **`entries`** — `names_files`, `patches`, `open_flags`, `unnamed`, `pattern`, `offset`, `limit` (100 by default). Response: `info`,
  `total_matches`, `offset`, `truncated`, the columns `name`, `locale`, `size`, `packed_size`, `method`, `patch`, `time`, and the rows.
- **`verify`** — `names_files`, `open_flags`. Response: `checked`, `unchecked`, `unnamed`, `not_downloaded`, `keys_unknown`,
  `signature`, `note`, `errors` as objects `name`, `locale`, `reason`, and `truncated`. Damage is an ordinary result: the archive is
  intact when `errors` is empty.
- **`create`** — `format`, `sector`, `max_files`, `raw_chunk`, `attributes`, `no_listfile`, `replace`, optional `operations`.
- **`edit`** — required `operations`, `allow_unnamed`.
- **`merge-names`** — `names_file`, an absolute path. Response: `accepted`, `dropped`, `left_unnamed`, `changed`, `warnings`.
- **`extract`**, with and without `mpq`. `out_path` is an absolute path; a folder is a path that exists on disk as a folder or ends with
  `\` or `/`. A single name is written to the file `out_path`, and into a folder under the entry name, with the extraction check;
  response: `name`, `written`, `size`, `archive`. Filters are `name` with `*` or `?`, `pattern`, `prefix`, `extension`, at least one;
  `out_path` is then a folder; at most `limit` files are written, 1000 by default. Response for filters: `matched`, `written`, `bytes`,
  `out_dir`, `truncated` (more than `limit` matched), `skipped_markers`, `skipped_unnamed`, `skipped_other_locales`, `skipped_lost`,
  `failures` (a number) and, on failures, `failed` as objects `name`, `reason`; `failed` is cut at 40 KB without an indicator —
  completeness is shown by comparing with `failures`. Failures and skips are an ordinary response, not a tool error.

`operations` is an array as in the operations file, with absolute paths only. The response of `create` and `edit` is the CLI fields,
`warnings` as an array, and `truncated`. A response is up to 40 KB, beyond that `truncated`.

Parameters are checked strictly: `entries`, `verify`, `create`, `edit`, `merge-names` refuse on any parameter not in their list; the
other `op`s refuse on a single-archive parameter they do not take and on the parameters of the new `op`s (`format`, `sector`,
`max_files`, `raw_chunk`, `attributes`, `no_listfile`, `replace`, `operations`, `allow_unnamed`, `names_file`). An error is a tool result
with `isError` and a reason.

A call holds the server until the work is done: cancellation and timeout of the MCP client do not interrupt the work; the outcome is
visible with the next `entries`. If the target of `create`, `edit` or `merge-names` lies in `Data` of the open client or in its
subfolders, the server closes the client: for `create` and `edit` after the operations check, for `merge-names` after the parameter check, before the checks of the target and the names file. The client is reopened on the first request without `mpq` with the same locale; loaded
tables and SQL TEMP tables are lost, even if the write failed. `from` of `copy` does not close the client. An archive busy with a running
game or another server refuses as busy.

## Client 3.3.5a

How `Wow.exe` 12340 reads archives.

| Topic | Client behavior | Address |
|---|---|---|
| File | Load order archives are opened with a check of the `.mpq` extension. Names are fixed ones and those matching the masks `patch-?.MPQ`, `patch-<locale>-?.MPQ` (WalkMPQ replicates this in `src/MpqCore/Source/LoadOrder.cpp`): the client will not pick up an archive with a name outside them | `SFile::OpenArchive` 0x421950, `OpenArchives` 0x405DD0, `OpenSplitUpdateArchive` 0x405AB0 |
| Header | Format 1 (`wFormatVersion` 0) requires exactly 32 bytes, format 2 exactly 44, formats 3 and 4 at least 44 bytes. A header is accepted if the file has 44 bytes after it and the hash table and the block table start inside the file; otherwise the search continues in steps of 512. `ReadHeader` and `LoadTables` do not read `dwArchiveSize` | `ReadHeader` 0x45BFE0, 0x45C183, 0x45C179 |
| Tables | `LoadTables` does not look at the version: hash table, block table and hi-block; the client does not read HET and BET. The tables lie back to back, otherwise they are considered compressed. The hash table size is a power of two | `LoadTables` 0x45B8B0, `SearchHashTable` 0x42C7E0 |
| Over 4 GB | Offsets are 64-bit from the tables through file reading, hi-block is read, the field width in the packed table is computed from the high bits. A 32-bit shift exists only in the retry after a read failure | 0x45B8B0, `SetFieldWidths` 0x42C050, `IOFileUnit__ReadAt` 0x453860 |
| Sector | `512 << shift`, no upper limit: what does not fit into the 128 KB buffer is decompressed in place, on overlap a temporary buffer is used | 0x45BFE0, `Mopaq__SectorUnit_Read` 0x45D900, 0x431380 |
| Sector checksums | The sector table is strictly increasing. The checksum is `adler32(0, ...)` of the compressed sector, a zero `adler32` is compared as 0xFFFFFFFF, a zero checksum in the table is not verified; a mismatch is a read error | 0x459A00, 0x459B90, 0x430FD0 |
| Single unit | A partial read decompresses the file once and keeps a file-sized buffer until close. Reading the whole file in one call bypasses this cache | `Mopaq__AlignUnit_GetBlock` 0x4308C0, 0x457A00 |
| Compression | With the COMPRESS flag reads the masks `0x02` zlib, `0x12` LZMA, `0x08`, `0x10`, `0x20`, `0x22`, `0x30`; does not read ADPCM and Huffman. Sectors with the IMPLODE flag without COMPRESS are decompressed by the same PKWARE decoder (`_blast`) as mask `0x08`; both flags together are a failure. A full-size sector is taken as is. A single-unit file is processed the same way as one sector with the table `{0, packed size}` | `Decompress` 0x4585F0, `Mopaq__SectorUnit_DecompressRun` 0x459B90, 0x459C43, 0x42FB60, 0x430FD0 |
| Encryption | Read for files with COMPRESS or IMPLODE and for single-unit `stored`. For sectored `stored` the client expects a sector table, which StormLib does not write | 0x4609B0, 0x459A00, 0x460BF1 |
| Locale | Sees only neutral entries; all entries of the 16 archives of a clean client are neutral | 0x42C7E0 |
| `(listfile)` | In archives with flag 0x400 builds a lookup table; a file not in the list becomes invisible. The regular table remains if there is no `(listfile)` or `(attributes)`, or a line is missing from the archive, is empty, is repeated or equals `(listfile)`, `(attributes)`. An empty or unreadable `(listfile)` with `(attributes)` present hides all files. A last line without CR or LF is lost | 0x45B6A0, 0x45B830, 0x426A40 |
| `(attributes)` | Its presence is required for the lookup table. A wrong size only discards the attributes, with a log entry. In load order archives (0xC00) CRC32 is neither stored nor verified. Without a packed table, a nonzero CRC32 is verified for `stored`, single-unit and sectored files without flag 0x04000000 | 0x431B50, 0x42C720, 0x4609B0 |
| Signature | `(signature)` is not checked on load. The file `signaturefile` is mandatory: without it, or with an invalid RSA signature, the client exits. The MD5s from it are not verified in 0xC00 archives. WalkMPQ does not guard this file | 0x45A260, `LoadMopaqFileSigningData` 0x402F60, 0x42C680 |
| Sound | FMOD reads streams via `SFile::Read`; there is no separate path | 0x87EE60, 0x878190 |

`tests/tools/client_read_check.py <archive> <source archive or -> <client folder> [--changed <names file>]` reads the archive following
these steps: header, tables, hash lookup, the lookup table from `(listfile)`, `(attributes)`, sector table, checksums, key,
decompression. LZMA is decompressed by the `LzmaMemDecode` 0x463FD0 code from the `Wow.exe` of the given client in the Unicorn emulator
(`py -m pip install unicorn`). Each file is compared with the source or with the CRC32 from `(attributes)`; names from `--changed` must
differ from the source. Names are taken from the archive's `(listfile)`, without it from the source. Code 0 — all files were read and
matched, there are no entries invisible to the client, and `(listfile)` has no lines without an entry and no repeats that would keep the
client from building the lookup table; 1 — otherwise, including an archive the client would not accept, and a missing `unicorn`
module; 2 — the check cannot be run: the archive, source or `--changed` file cannot be read, the source is not MPQ, there is no
`Wow.exe` of build 12340, there is neither `(listfile)` nor a source with names, invalid arguments. The script decompresses IMPLODE with
the same decoder as mask `0x08`.

The script does not replicate the packed block table, the cache, streams and in-place decompression, and Python has no 32-bit overflow:
client reading of archives larger than 4 GB rests on code analysis. Not tested with a live client: loading an archive from the load
order, streamed sound, load time, reading of `implode` and of patch files.

## Client 5.4.8

A folder that contains `Data\world.MPQ` is considered a 5.4.8 client: this archive is not present in any 3.3.5a layout. How
`Wow-64.exe` 18414 reads archives.

| Topic | Client behavior | Address |
|---|---|---|
| Stack | One archive stack by priority, searched top down, the first hit wins; a deletion marker is also a hit: the file is not found | `OpenArchives` 0x140009680, `ProbeArchiveForFile` 0x14006DBF0 |
| Order | From priority 256 downward: locale updates, locale archives (`Data\<locale>\locale-`, `speech-`, `expansion1..4-speech-`), `base` updates, base archives (`misc`, `texture`, `itemtexture`, `model`, `world`, `interface`, `sound`, `expansion1..4`, `signaturefile`). A table row occupies its priority even when the archive is absent | table 0x141181270, `OpenLocaleArchives` 0x140009250, `OpenBaseArchives` 0x140009430 |
| Not in the stack | `development*` (flag 4); `alternate.MPQ` — only with `overrideArchive`, which by default is enabled only for zhCN; WalkMPQ does not replicate this case; `art.MPQ`, `world2.MPQ`, `base-Win.MPQ` are not opened by the client; `Data\base.MPQ` is opened only for `telemetry.dat` | `OpenOverrideArchives` 0x140005400, `ReadTelemetryFromBaseMpq` 0x140A816F0 |
| Updates | `wow-update-base-*.mpq` in `Data\` and `wow-update-<locale>-*.mpq` in `Data\<locale>\`: the build is the number in place of `*`, builds newer than 18414 and repeats are discarded, newer ones are above older ones | `ParseUpdateBuild` 0x14001F0E0, `InsertUpdateArchiveSorted` 0x14001EFD0 |
| Patch cache | For each build, `Data\Cache\patch-base-N.MPQ` (for a locale, `Data\Cache\<locale>\patch-<locale>-N.MPQ`) sits one priority above its update. The client creates it itself and writes into it every file it has assembled, so next time the file is taken whole from the cache. A cache with a `.writeCacheBackup` file next to it is unfinished (the header signature is zeroed): WalkMPQ shows it as `FAILED` and reads such files through the patches below, while the client repairs such a cache or creates it anew | `OpenUpdateArchive` 0x140005100, `OnPatchApplied` 0x140020E10, `OpenOrCreatePatchCache` 0x140004A20 |
| Patch | A found patch file is applied to a version found only below its archive; a version with a different MD5 in `(attributes)` than the patch expects is skipped, a deletion marker stops the search. The chain is applied bottom up. Names in updates have no `base\` prefix | `DeltaData_OpenSrcFile` 0x14006B920, `DeltaData_PatchIntoAppliedBuffer` 0x1400662B0 |
| Locale | The same folder `Data\<locale>\` with `locale-<locale>.MPQ`; speech is taken from the same locale | `GetDefaultLocaleName` 0x1407B6DA0 |
| Files from disk | Normal reading is only from MPQ | `SFile::FindFile` 0x14001E0A0 |

## Testing the tool

- `WalkMPQTests.exe` (Boost.Test) covers reading, writing, the CLI and MCP. The `real_client` suite runs on a real client whose folder is
  set by `WALKMPQ_TEST_CLIENT`, for example `C:\Games\World of Warcraft 3.3.5a`; the `real_client_548` suite, on a 5.4.8 client from
  `WALKMPQ_TEST_CLIENT_548`; without the variable the suite is skipped.
- The suites `mpq_archive_huge` and `archive_edit_huge` (files up to 4 GiB, hundreds of thousands of entries) are disabled and run only
  by name: `--run_test=archive_edit_huge`.
- `client_read_check.py` — manually, on archives built by WalkMPQ itself.

## Design and limitations

| MpqCore module | What it contains |
|---|---|
| `MpqArchive` | A single archive: all StormLib calls, open factories for reading, listing, verification, editing, names, creation |
| `ArchiveFormat` | Values: methods, locales, columns, open flags, limits, StormLib error texts |
| `StormGuards` (private) | Data checks before calling StormLib where it reads the data incorrectly or crashes |
| `ArchiveRead` | Summary, entry list, verification, extraction |
| `ArchiveOperations` | Operations and their parsing from JSON |
| `ArchiveEdit` | Operations check, creation, editing, `merge-names`, reports |

The CLI (`src/WalkMPQ/Source/Main.cpp`) and MCP (`src/WalkMPQMcp/Source/Tools.cpp`, `Session.cpp`) only parse input and format output.
StormLib is a static ANSI vcpkg build, its sources are not modified; MpqCore declares some internal StormLib 9.40 symbols in its own
`.cpp` files, so they are rechecked when the port is updated.

Limitations:

- there is no copying without recompression: the StormLib API does not provide it; an archive inside an archive is not read;
- StormLib writes only patches of type `BSD0`;
- `set-method` holds the file in memory: a 4 GiB file needs about 6 GB;
- `--patch` with a large patch and `entries` with a filter on an archive with tens of thousands of unnamed entries are slow;
- there is no updating of only changed files, comparison of an archive with a folder, dry run, or `--json` for `info`, `entries`,
  `verify`, `unpack` and the write commands;
- running out of disk space and interruption at the moment of file replacement have not been tested by a run.

