# EveryTwins

Windows-native duplicate-file finder built around the local [Everything](https://www.voidtools.com/)
index. EveryTwins does not recursively traverse disks to discover candidates:
Everything supplies indexed metadata, while EveryTwins performs only the later
content verification and cleanup decisions.

## Current implementation status

Milestones 1–4 are complete. The repository contains a C++20 command-line
prototype that:

* requires a locally running Everything 1.5 instance;
* queries `file: size:>=... dupe:size-ascending` or
  `dupe:size-descending` through the official IPC SDK; the explicit `dupe:`
  direction is required because `dupe:size` defaults to descending and can
  override the SDK sort request;
* verifies that each Everything result viewport reports the requested size
  sort before streaming candidates in size ascending or descending order;
* rechecks include/exclude path boundaries, skips reparse points, and accepts
  only fixed NTFS/ReFS volumes; and
* forms and prints same-size candidate groups as the query streams in;
* bounds each group’s in-memory metadata and spools oversized groups into a
  session-only temporary directory that is cleaned automatically; and
* uses the official BLAKE3 1.8.5 C implementation with x64 runtime SIMD
  dispatch and MASM backends;
* classifies each volume once and uses the `hash.md` thresholds (4 MiB for
  no-seek-penalty local storage, 32 MiB for seek-penalty/unknown storage, and
  64 MiB for network storage);
* reads small files completely once and marks the result `Full`, while large
  files use five 64 KiB windows (head, quarter, middle, three-quarter, and
  tail) and mark the result `Sampled`;
* uses BLAKE3-256 for both stages. Sample digests are domain-separated with
  the policy/version, file size, and every sample block’s offset and length;
  full-file digests remain raw BLAKE3-256 and are kept in a distinct full-hash
  type;
* checks the same handle’s file identity before and after reads, reuses
  `Full` results in full mode without a second read, and reports full-hash
  duplicate groups progressively; and
* provides `--sample-only` for an explicit candidate-only run; and
* supplies a Win32 native GUI (`everytwins_gui`) for Milestone 5. It contains
  scan-range, minimum-size, size-order, same-file-name, and verification-mode
  controls; native menu, toolbar, status bar, and virtual result-list controls;
  and a dedicated `ScanSession` worker that publishes candidate or confirmed
  groups progressively to the UI. Pause/resume waits at safe read boundaries
  and stop uses a `std::stop_token`; the window never directly calls
  Everything, reads files, or deletes files from its window procedure. Its
  embedded manifest requests the system Common Controls v6 activation context,
  so standard controls follow the current Windows visual style; the result list
  uses the native Explorer theme subclass. The native status bar keeps a short
  left-side activity message and a compact right-side selected/total summary
  for groups, files, and volume;
  it falls back to a single status pane when the window is too narrow. Detailed
  candidate/skip and verification-stage counters remain available from
  **扫描统计…**. A borderless bottom-right preview-pane icon toggles the
  Explorer-style pane without taking another function-area row.
  The owner-data result list occupies the body between the function area and
  status bar, while a right-side Explorer-style preview pane shows a Shell
  thumbnail plus filename, type, size, location, creation time, and modified
  time for the selected group/file. The pane can be toggled from the status-bar
  icon; its thumbnail is fitted to the available pane width without allowing
  the image height to exceed that width. Group rows summarize the drive roots
  represented by their files in the path column. Right-clicking the result-list
  header opens a checked column-visibility menu; hidden columns retain their
  data and can be restored without restarting a scan.
* implements Milestone 6 cleanup selection in the native GUI and
  `recycle_bin_cleanup` in the core library. Result groups can be expanded to
  their individual files and both levels have checkboxes. Checking a group
  selects all but the deterministic retained path (the lexicographically first
  path); individual paths can also be checked, but each group must keep one
  unchecked path. Complete-BLAKE3 and byte-for-byte groups revalidate every
  target and retained peer by file identity immediately before cleanup, then
  respectively re-hash or compare the target again. Metadata-only and sampled
  candidates are also selectable according to the user's chosen verification
  strength: they are checked only as current ordinary files, make no
  content-equality claim, and their UTF-8 JSONL audit record is marked
  `userConfirmedCandidate:true`. The Shell
  operation explicitly uses `FOFX_RECYCLEONDELETE`; checked paths are processed
  group-by-group by a bounded background worker, listed in the status bar and
  native **清理记录…** window, and removed from the virtual list only after a
  successful recycle. The selection rules, batch event loop, cancellation
  completion, and success-only result-list removal are covered through an
  injected fixture executor; the window thread never performs hashing, byte
  comparison, Shell work, or audit I/O. This repository has not exercised the
  Shell API against a Recycle Bin.

It does **not** enumerate the filesystem or provide a hash cache. User-initiated
GUI cleanup is limited to the Windows Recycle Bin and never falls back to
permanent deletion. Content-confirmed selections receive identity and content
revalidation; metadata/sample selections receive only the ordinary-file identity
check described above, without an automatic upgrade to a stronger verification
mode. The CLI does not expose strict byte comparison; the GUI offers it as an
explicit verification mode. Cleanup audit records may use File ID, hard-link
count, and allocated size for physical accounting; those estimates are not a
v0.1 user-facing physical-space guarantee. The main GUI's “预计释放” metric
intentionally reports the total logical size of checked files. Use
`--metadata-only` for a metadata-only Everything smoke test.

The GUI is a Win32 native UI inspired by Everything. WPF and WinUI are not part
of the product direction.

### GUI verification modes

The **验证方式** selector keeps the verification stages explicit:

* **仅元数据** shows same-size candidates without opening their content.
* **采样哈希** reads small files completely as BLAKE3 and samples large files;
  large-file matches remain candidates rather than confirmed duplicates.
* **完整 BLAKE3** uses the same direct full BLAKE3 result for small files. For
  large files it samples first, then fully hashes only matching samples.
* **全字节比对** compares small files directly without a redundant full-hash
  pass. Large files are sampled first, and matching samples are then compared
  byte-for-byte. Every comparison revalidates the candidate identity before and
  after reading.

**仅匹配同名文件** is an optional case-insensitive filename partition applied
before content verification; it never treats matching names as equal content.

### GUI scan ranges

The **扫描范围** selector offers all indexed files, one included folder, or a
custom range. The all-indexed choice hides the unused path and action controls;
the single-folder choice shows the path field and **浏览…**; the custom choice
shows its include/exclude summary and **编辑范围…**. The editor is a native
directory list: each path is one row, a click edits that row in place,
**添加…** opens the folder picker, and **移除** deletes the selected row. These
lists stay in memory only. On scan start they become the existing `QueryOptions`
include/exclude predicates, which are still rechecked for every candidate after
Everything returns it.

The custom-range summary remains an enabled, read-only native combo field so
its text stays readable in the active Windows theme. GUI scan events are held
in a bounded queue and drained in small batches: confirmed groups therefore
appear during scanning without allowing a fast worker to starve window input.

**扫描统计…** opens a non-modal native view of the current scan counters:
Everything candidates and skip reasons, group progress, sampling, full BLAKE3,
byte-comparison, and confirmation totals. It updates as the UI consumes scan
events, retains the most recent 256 recoverable errors with their candidate
paths, and resets its error list when a new scan begins.

## Prerequisites

* Windows
* Everything 1.5 or newer, installed and running in the background
  under the same Windows account and privilege level as EveryTwins
* Visual Studio 2022 Build Tools with the Desktop development with C++ and
  CMake components, or an equivalent MSVC toolchain and CMake 3.21+

## Build and use

The repository includes a reproducible x64 CMake preset and PowerShell entry
points. From a normal PowerShell prompt:

```powershell
.\scripts\Invoke-Build.ps1 -Configuration Debug
.\out\build\vs2022-x64\Debug\everytwins_cli.exe --metadata-only --min-size 1GiB --limit 20 --include D:\Photos
```

The Debug GUI is at:

```powershell
.\out\build\vs2022-x64\Debug\everytwins_gui.exe
```

Starting a GUI scan performs the same content-verification work as the CLI, so
only start one against real files when that work has been explicitly authorized.

To use `cl`, `cmake`, and `ninja` interactively in the current shell, dot-source
the environment helper first:

```powershell
. .\scripts\Enter-BuildEnv.ps1
cmake --preset vs2022-x64
cmake --build --preset build-debug
```

See [TESTING.md](TESTING.md) for the default verification boundary. In
particular, routine live checks must use `--metadata-only`, must not scan
without a minimum size, run a strict byte comparison, or compute complete-file
hashes.

### Portable release package

The v0.1 release shape is a portable x64 ZIP. Build the Release targets and
generate `out/build/vs2022-x64/EveryTwins-0.1.0-win-x64.zip` with:

```powershell
. .\scripts\Enter-BuildEnv.ps1
.\scripts\Invoke-Build.ps1 -Configuration Release
Push-Location .\out\build\vs2022-x64
cpack --config .\CPackConfig.cmake -C Release
Pop-Location
```

The ZIP contains `everytwins_cli.exe`, `everytwins_gui.exe`, the project
license, testing/use documentation, and third-party notices. It does not
contain Everything 1.5; that remains a separately installed prerequisite.

Useful CLI options:

```text
--min-size <bytes|KiB|MiB|GiB|TiB>
--include <directory>       (repeatable)
--exclude <directory>       (repeatable)
--ascending
--limit <count>                    (size groups)
--max-group-entries <count>        (default: 4096)
--sample-only                     (do not full-hash large-file sample matches)
--metadata-only                   (skip sample reads)
```

Run the disposable core fixture tests with:

```powershell
. .\scripts\Enter-BuildEnv.ps1
ctest --test-dir .\out\build\vs2022-x64 -C Debug --output-on-failure
```

For a reusable native-GUI smoke check against an explicitly provided test
directory, use `scripts/Invoke-GuiSmokeTest.ps1`. It selects unlimited size and
sample-hash verification, checks window responsiveness and progressive rows;
add `-SelectFirstGroup -ExpandFirstGroup` to exercise the parent/child
checkboxes:

```powershell
.\scripts\Invoke-GuiSmokeTest.ps1 -TestRoot 'T:\test\1'
.\scripts\Invoke-GuiSmokeTest.ps1 -TestRoot 'T:\test\1' -SelectFirstGroup -ExpandFirstGroup
```

The destructive cleanup path is opt-in and limited to an explicitly disposable
test root. `-ExerciseCleanup -ConfirmRecycleBinCleanup` handles the confirmation
dialog, detects a GUI crash, and verifies that the result list shrinks after the
first selected group is moved to the Recycle Bin.

For product scope, safety guarantees, and later milestones, read
[planning/codex-plan-v0.1.md](planning/codex-plan-v0.1.md).

## Third-party source

`third_party/everything-sdk3` contains the official voidtools SDK 3.0.0.9
source for Everything 1.5 named-pipe IPC. It is compiled into EveryTwins, so
the app does not deploy an SDK DLL; it still requires the user's own Everything
installation. The client first tries the default instance and then the `1.5a`
instance used by the alpha release.

`third_party/blake3` contains the official BLAKE3 1.8.5 C sources, Windows x64
runtime-dispatch code, and the corresponding SSE2, SSE4.1, AVX2, and AVX-512
MASM backends. See the vendored upstream license files in that directory.
