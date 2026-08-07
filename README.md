# EveryTwins

[简体中文](README.zh-CN.md)

## Key advantages

- **Whole-disk discovery through Everything's index:** EveryTwins uses the
  local Everything index to find candidates across indexed volumes instead of
  recursively scanning the filesystem, saving an enormous amount of scanning
  time.
- **Extremely low memory use:** Bounded in-memory metadata and session-only
  spooling keep the scanning path exceptionally lightweight, with memory use
  starting at roughly **2 MB+** depending on the environment and workload.
- **Near-instant large-file comparison:** Five-window BLAKE3 sample hashing
  can compare very large files without reading their entire contents. For
  non-adversarial inputs, the false-positive probability is negligible—in
  practice, an incorrect match is nearly impossible unless someone deliberately
  constructs one. A light manual confirmation is enough to review a sample
  match before cleanup.
- **High performance with low resource consumption:** Together, indexed
  discovery, bounded memory, and sample hashing make EveryTwins a high-
  performance, low-resource duplicate-file finder for whole-disk searches.

> A Windows-native duplicate-file finder that uses the local [Everything](https://www.voidtools.com/) 1.5 index for fast candidate discovery, then performs the selected content verification and safe cleanup itself.

The application selects Simplified Chinese for Chinese Windows user-interface
languages and English for other languages at startup. This README is the
default English entry point; a matching Chinese version is linked above.

## Features

- Uses the official Everything 1.5 SDK3 named-pipe interface instead of
  recursively walking the filesystem.
- Provides both a native Win32 GUI and a command-line verifier.
- Streams size-equal candidate groups progressively, so the first useful groups
  can appear before the whole query finishes.
- Offers four GUI verification modes: metadata-only, sample hash, full hash,
  and byte-for-byte comparison.
- Supports indexed-file scope selection, one-folder scans, custom include and
  exclude directories, minimum-size filters, size-priority scanning, and an
  optional same-filename partition.
- Uses an owner-data result list with group expansion, group/file selection,
  Explorer-style preview, column visibility, scan statistics, and pause,
  resume, and stop controls.
- Moves explicitly selected files to the Windows Recycle Bin only. It never
  silently falls back to permanent deletion.
- Rechecks file identity before cleanup, writes per-file UTF-8 JSONL audit
  records, and removes a result row only after a successful recycle operation.
- Keeps candidate metadata bounded in memory and spools oversized size groups
  to session-only temporary storage.

## Requirements and safety scope

- Windows x64.
- Everything 1.5 or newer, installed and running in the background under the
  same Windows user account and privilege level as EveryTwins.
- The normal search scope is indexed regular files on supported local NTFS/ReFS
  volumes. Reparse points, unsupported volumes, invalid results, and candidates
  outside the requested scope are skipped and counted.

EveryTwins treats Everything results as candidates, not proof of equality. Equal
file size, equal filename, or a sample-hash match alone does not prove that two
files have identical contents. The selected verification mode determines what
the program reads and what it reports.

The GUI's **Expected reclaim** value is the logical size of the checked files.
Physical allocation and hard-link accounting may be included in cleanup audit
details, but the main UI does not present them as guaranteed free disk space.

## Installation and first run

### Portable package

The packaged form is a portable x64 ZIP. It contains:

- `everytwins_gui.exe`;
- `everytwins_cli.exe`;
- `LICENSE`, `README.md`, `README.zh-CN.md`, `TESTING.md`, and
  `THIRD_PARTY_NOTICES.md`; and
- the required vendored license texts and Everything SDK change log.

Everything 1.5 is not bundled. Install and start it separately before starting a
scan. Run `everytwins_gui.exe` for the graphical interface.

### Build from source

The supplied PowerShell build entry point creates the x64 Visual Studio build
directory and builds the requested configuration:

```powershell
.\scripts\Invoke-Build.ps1 -Configuration Release
```

The GUI and CLI are then available at:

```powershell
.\out\build\vs2022-x64\Release\everytwins_gui.exe
.\out\build\vs2022-x64\Release\everytwins_cli.exe
```

For interactive CMake commands, load the supplied MSVC/CMake environment first:

```powershell
. .\scripts\Enter-BuildEnv.ps1
cmake --preset vs2022-x64
cmake --build --preset build-release
```

The build requires Visual Studio 2022 Build Tools with the C++ and CMake
components, or an equivalent MSVC toolchain with CMake 3.21 or newer.

## Choosing scan options

The right settings depend on whether the goal is a quick inventory, a fast
candidate list, or a content-confirmed cleanup.

| Option | What it changes | Choose it when |
| --- | --- | --- |
| **Scan range** | Limits the Everything query and the program's second scope check. | Use **all indexed files** for a broad inventory, **one folder** for a focused scan, or **custom include/exclude** rules for several selected roots. |
| **Minimum size** | Excludes smaller files before grouping and verification. GUI choices are 1 MiB, 10 MiB, 100 MiB, 1 GiB, and unlimited. | Use a larger value when looking for meaningful space recovery or when a broad index would be too large. Use unlimited only deliberately. |
| **Scan order** | Controls which size groups are verified first, not merely the final display order. | Choose **largest first** to prioritize potential space recovery; choose **smallest first** to process small files quickly. |
| **Same filename** | Partitions candidates by a case-insensitive filename match before content verification. | Enable it only when duplicates are expected to keep the same name. It never turns matching names into an equality result. |
| **Verification mode** | Selects how much file content is read and how a group is labeled. | Use the decision table below. The GUI defaults to full hash. |

### Verification modes

| Mode | Behavior | Best use | Trade-off |
| --- | --- | --- | --- |
| **Metadata-only** | Groups same-size candidates without opening their content. | Check Everything connectivity, scope, ordering, and candidate volume. | Fastest, but it is not a content-equality result. |
| **Sample hash** | Reads small files completely with BLAKE3; reads five bounded windows from large files. Large-file matches remain sample candidates. | Quickly narrow a large search before manual review. | Much less I/O than full verification, but a large-file match is not content-confirmed. |
| **Full hash** | Uses a complete BLAKE3-256 digest for small files. Large files are sampled first and only matching samples are fully hashed. | The normal choice for content-confirmed duplicate groups. | Reads more data than sampling and still identifies equality through a cryptographic digest rather than a byte-by-byte proof. |
| **Byte-for-byte** | Compares small files directly. Large files are sampled first and matching candidates are then compared byte by byte. | Use when exact byte equality matters more than throughput. | Highest I/O cost; available in the GUI, not in the CLI. |

### Practical presets

- **Quick inventory:** narrow the scope if possible, choose a positive minimum
  size, use largest-first ordering, and select metadata-only. Do not interpret
  the output as confirmed duplicates.
- **Fast candidate review:** choose the target folder, set a useful minimum
  size, use largest-first ordering, and select sample hash. Inspect the result
  and verification labels before deciding what to do.
- **Content-confirmed cleanup:** use the narrowest useful scope, select full
  BLAKE3, and review the groups before selecting files. Use byte-for-byte mode
  in the GUI when a hash-based confirmation is not sufficient for the task.

## Using the GUI

1. Start Everything 1.5 under the same account and privilege level as
   EveryTwins.
2. Start `everytwins_gui.exe`.
3. Choose a scan range. A single-folder path is kept only for the current
   process. A custom range editor stores one include or exclude directory per
   row and also remains in memory only.
4. Set the minimum size, scan order, filename option, and verification mode.
5. Choose **Start scan**. Groups are added progressively while the worker is
   running. **Pause** takes effect at a safe read boundary; **Stop** requests
   cancellation and cleans up the session.
6. Double-click a group to expand it and inspect individual files. Select the whole group or
   individual paths, then review the verification column, preview pane, and
   status-bar totals.
7. Use **Diagnostics** for candidate/skip counts, group progress, sample/full
   hash activity, byte-comparison activity, confirmed groups, and recent
   recoverable file errors.

The result list also supports a system file context menu, opening a file with
the Windows default handler, locating its containing folder, a right-click
column-visibility menu, and an Explorer-style preview pane with a Shell
thumbnail and basic file properties.

## Cleanup behavior

Cleanup is deliberately explicit:

1. Select **Clean checked files** only after reviewing the groups.
2. Every group must retain at least one unchecked path. Selecting a group checks
   every path except the deterministic retained path, which is the
   lexicographically first path. Individual selection follows the same rule.
3. The GUI asks for one confirmation for the batch.
4. Before each Shell operation, EveryTwins checks that the target and retained
   file are still ordinary files and that their recorded identities are still
   valid. Full hash groups re-hash the target; byte-for-byte groups compare it
   again.
5. A metadata-only or sample-hash candidate can be cleaned only after the user
   explicitly confirms that choice. That path checks current ordinary-file
   identity, makes no content-equality claim, and records
   `userConfirmedCandidate:true` in the audit record.
6. The operation uses Windows Shell with `FOFX_RECYCLEONDELETE`. If the Recycle
   Bin operation or audit preparation cannot be confirmed, the file is not
   permanently deleted.
7. Successful items are removed from the result list. Failed or cancelled items
   remain visible and receive a per-file result in the **Cleanup history**
   window. The complete UTF-8 JSONL audit is stored by default below
   `%LOCALAPPDATA%\EveryTwins\audit\recycle-bin.jsonl`.

The main window keeps the latest cleanup entries for quick review; the JSONL
audit is the durable record.

## CLI usage

The CLI is a candidate grouping and content-verification tool. It never deletes
files and never recursively scans directories.

### Command-line options

| Option | Meaning |
| --- | --- |
| `--min-size <value>` | Minimum file size. Accepts bytes, `KiB`, `MiB`, `GiB`, or `TiB`; the default is 1 MiB. |
| `--include <directory>` | Adds an included directory. Repeatable. |
| `--exclude <directory>` | Adds an excluded directory. Repeatable. |
| `--ascending` | Enumerates and verifies smaller size groups first. Without it, groups are processed largest first. |
| `--limit <count>` | Stops after emitting the requested number of size groups. Useful for bounded smoke checks. |
| `--max-group-entries <count>` | Maximum metadata entries kept in memory for one group; the default is 4096. Oversized groups use temporary metadata storage. |
| `--sample-only` | Stops after sample verification. Large-file matches are reported as sample candidates instead of being full-hashed. |
| `--metadata-only` | Skips all candidate content reads and reports metadata groups only. |
| `--help` | Prints the built-in help. |

### Examples

Metadata-only discovery:

```powershell
.\out\build\vs2022-x64\Release\everytwins_cli.exe `
  --metadata-only `
  --min-size 1GiB `
  --limit 20 `
  --include D:\Example\Photos
```

Fast sample-candidate search:

```powershell
.\out\build\vs2022-x64\Release\everytwins_cli.exe `
  --sample-only `
  --min-size 100MiB `
  --ascending `
  --include D:\Example\Photos `
  --exclude D:\Example\Photos\Cache
```

Default full hash verification, with a bounded group size:

```powershell
.\out\build\vs2022-x64\Release\everytwins_cli.exe `
  --min-size 100MiB `
  --max-group-entries 4096 `
  --include D:\Example\Photos
```

The CLI has no byte-for-byte mode. Use the GUI when the final verification
stage must compare bytes directly.

## Technical principles

```mermaid
flowchart LR
    A[Everything 1.5 index] --> B[SDK3 paged query]
    B --> C[Scope and file-type recheck]
    C --> D[Streaming size grouping]
    D --> E[Selected verification]
    E --> F[Progressive Win32 UI]
    F --> G[Explicit selection]
    G --> H[Preflight and audit]
    H --> I[Shell Recycle Bin]
```

### Candidate discovery

The client connects through the official Everything SDK3 named pipe. It builds
a complete query with the requested minimum size and directory predicates, then
uses `dupe:size-ascending` or `dupe:size-descending` to request the desired
priority. The client reads the result in bounded viewports and validates the
reported sort metadata. It also reapplies exact include/exclude boundaries after
Everything returns each candidate, so a directory such as `D:\Photo` does not
accidentally include `D:\Photos`.

Every candidate is checked for the supported regular-file and volume rules.
Reparse points and unsupported results are skipped. If the query snapshot or
reported order becomes inconsistent, the session reports an error rather than
silently mixing incompatible result pages.

### Streaming grouping and memory bounds

Candidates arrive in size order. The grouping stage keeps the current size group
and emits it as soon as the size changes; singleton groups are discarded. A
group normally holds only bounded metadata in memory. When it exceeds
`max-group-entries`, metadata is written to a session-only spool directory and
read back through the same group interface. The spool is removed when the
session ends and is not a user-facing database.

### Verification pipeline

The first content stage classifies the storage device and chooses a full-read
threshold: 4 MiB for local storage without a seek penalty, 32 MiB for local
storage with a seek penalty or unknown storage, and 64 MiB for network storage.

- Files at or below the threshold are read completely once with BLAKE3-256.
- Larger files use five 64 KiB windows: the beginning, quarter, middle,
  three-quarter, and end positions.
- Sample hashes include the policy/type, file size, and every window's offset
  and length, so sample results are distinct from full-file hashes.
- Full hash verification streams the whole file through a bounded buffer and
  reuses a small file's first full digest instead of reading it twice.
- Byte-for-byte verification compares the candidate and retained peer with
  bounded buffers; large files still pass through the sample filter first.
- File size, modification time, volume serial, and File ID are checked on the
  same open handle before and after reads. A changed or replaced file is not
  accepted as the result that was scanned.

### GUI and worker separation

`ScanSession` owns the worker-side Everything, grouping, and verification
pipeline. A `std::jthread` performs blocking work while the Win32 window consumes
immutable events. Scan events are held in a bounded queue and drained in small
batches, keeping the owner-data result list responsive while groups arrive.
Preview loading and cleanup use separate workers. The window procedure does not
call Everything, read file contents, compare bytes, invoke Shell operations, or
write audit records directly.

### Cleanup and physical accounting

Cleanup is a separate per-file worker. It rechecks the retained peer and target
immediately before invoking the Shell Recycle Bin operation. The cleanup audit
records verification mode, identities, result status, error information, and
logical/physical estimate fields where available.

Physical estimates use volume serial, 128-bit File ID, link count, and allocated
size. A hard-linked physical file contributes reclaimable allocated space only
when the selection removes its final link. The main UI intentionally reports
logical checked size instead, so a user can distinguish selected file size from
estimated physical reclaim.

## Testing

The automated core suite uses disposable fixtures and injected candidate sources;
it does not enumerate a personal Everything index. It covers size ordering,
scope boundaries, oversized-group spooling, BLAKE3 vectors and cancellation,
identity changes, all four GUI verification pipelines, `ScanSession` lifecycle,
cleanup preflight, JSONL serialization, physical hard-link accounting, and the
cleanup selection/batch seam.

Configure and run it with:

```powershell
. .\scripts\Enter-BuildEnv.ps1
ctest --test-dir .\out\build\vs2022-x64 -C Debug --output-on-failure
```

For a reusable GUI smoke check, prepare a disposable directory containing only
test files and run:

```powershell
.\scripts\Invoke-GuiSmokeTest.ps1 `
  -TestRoot "$env:TEMP\EveryTwins-Test" `
  -SelectFirstGroup `
  -ExpandFirstGroup
```

The optional cleanup path is destructive and must be used only with an isolated
disposable directory:

```powershell
.\scripts\Invoke-GuiSmokeTest.ps1 `
  -TestRoot "$env:TEMP\EveryTwins-Test" `
  -ExerciseCleanup `
  -ConfirmRecycleBinCleanup
```

See [TESTING.md](TESTING.md) for the complete verification boundary and the
explicit safety requirements for live Everything queries and Recycle Bin tests.

## Packaging and third-party notices

Generate the portable ZIP from a Release build:

```powershell
. .\scripts\Enter-BuildEnv.ps1
.\scripts\Invoke-Build.ps1 -Configuration Release
Push-Location .\out\build\vs2022-x64
cpack --config .\CPackConfig.cmake -C Release
Pop-Location
```

The output is
`out/build/vs2022-x64/EveryTwins-0.1.0-win-x64.zip`. The package does not
include the Everything executable or an SDK DLL: the official SDK3 client is
compiled into EveryTwins, while the Everything 1.5 application remains a
separate prerequisite.

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the Everything SDK3
and BLAKE3 licensing details. The project is distributed under the GNU GPL v3;
see [LICENSE](LICENSE).

## Current limitations

- Everything 1.5 is required; there is no Everything 1.4 fallback and no
  recursive filesystem discovery.
- Actual verification priority supports only size ascending and descending.
  Path and filename ordering are not GUI scan-order options.
- The CLI supports metadata-only, sample-only, and full-hash workflows. Its
  byte-for-byte mode is intentionally GUI-only.
- There is no persistent hash cache.
- The main UI reports logical checked size. Detailed physical-space accounting
  is retained for cleanup/audit calculations rather than presented as a disk
  space guarantee.
- The application selects Simplified Chinese for Chinese Windows UI languages
  and English otherwise at startup; changing the system language requires
  restarting the application.

## License

EveryTwins is released under the GNU General Public License v3. See
[LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
