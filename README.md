<div align="center">

<img src="assets/icons/png/everytwins-128.png" width="96" alt="EveryTwins icon" />

# EveryTwins

Find duplicate files across your whole PC in seconds — powered by Everything 1.5 and BLAKE3.

[![Release](https://img.shields.io/github/v/release/lsy223622/EveryTwins?include_prereleases&style=flat-square)](https://github.com/lsy223622/EveryTwins/releases)
[![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D6?style=flat-square)](https://github.com/lsy223622/EveryTwins/releases)
[![Requires](https://img.shields.io/badge/requires-Everything%201.5%2B-orange?style=flat-square)](https://www.voidtools.com/)
[![License](https://img.shields.io/badge/license-GPL--3.0-blue?style=flat-square)](LICENSE)

**English** · [简体中文](README.zh-CN.md)

<br />

<img src="docs/screenshots/everytwins-demo.png" width="900" alt="EveryTwins Win32 GUI showing confirmed duplicate groups, expanded paths, selection checkboxes, and Explorer file preview" />

</div>

> **Demo scan benchmark (68 mixed files, 678.95 MiB total):** Everything 1.5 filtered out all 25 unique files at query time and returned **19 duplicate groups (43 files, 672.58 MiB duplicate footprint)**. Keeping one copy per group reclaims **367.79 MiB** across **24 redundant copies**.
>
> | Mode | Measured Time | Content I/O Read | Result |
> | --- | --- | --- | --- |
> | **Metadata-only** (`everytwins_cli.exe`) | **~0.20 – 0.34 s** | 0 B | 19 size groups (43 files) |
> | **Sample hash** (`everytwins_cli.exe`) | **~0.23 – 0.51 s** | 24.40 MiB (5 × 64 KiB windows on large files) | 43 candidates matched |
> | **Full BLAKE3-256** (`everytwins_gui.exe` / CLI) | **~0.72 s** warm *(0.72–1.13 s GUI warm; 9.39 s CLI cold read)* | 24.40 MiB sampled + 652.55 MiB full-read *(29 small files reused with 0 re-reads)* | 19 confirmed duplicate groups |

---

## Why EveryTwins?

Most duplicate-file finders start by walking every folder on your disk just to list file sizes — which can take minutes on a large drive. If you already use [Everything](https://www.voidtools.com/), that work is already done.

EveryTwins queries your running **Everything 1.5** index directly over its SDK3 named pipe, streams same-size groups as they arrive, and only touches the disk to verify actual file content.

- **Instant whole-disk discovery** — Queries Everything 1.5's live index instead of recursively walking directories.
- **Tiny memory footprint** — Keeps per-group metadata bounded in memory (4,096 entries by default) and automatically spools oversized groups to session-only temporary storage (as low as ~2 MB private bytes in bounded CLI runs).
- **Fast large-file screening** — Screens large files with 5-window BLAKE3-256 sampling (5 × 64 KiB = 320 KiB total) before doing full-file hashing or byte-for-byte checks.
- **Safe, auditable cleanup** — Sends files to the Windows Recycle Bin only (`FOFX_RECYCLEONDELETE`), never silently falls back to permanent deletion, always leaves at least one copy per group, re-checks file identity before recycling, and logs every action to UTF-8 JSONL.
- **Native Win32 UI + CLI** — Lightweight native Windows app with virtual listviews, Explorer thumbnails/context menu, pause/resume/stop, and automatic Simplified Chinese / English UI language selection.

## Requirements

- **OS:** Windows x64
- **Prerequisite:** [Everything 1.5+](https://www.voidtools.com/) installed and running in the background under the **same Windows user account and privilege level** as EveryTwins *(not bundled in the release ZIP)*.
- **Scope:** Indexed regular files on local fixed **NTFS / ReFS** volumes. Reparse points, unsupported volumes, and out-of-scope entries are skipped and counted.

## Quick Start

1. Download the portable x64 ZIP from [GitHub Releases](https://github.com/lsy223622/EveryTwins/releases) and extract it anywhere.
2. Make sure **Everything 1.5** is running.
3. Launch `everytwins_gui.exe`.
4. Pick your scan scope (**All indexed files**, **One folder**, or **Custom include/exclude**), minimum size, scan order, optional same-filename filter, and verification mode, then click **Start scan**.
5. Review the streaming groups, check the copies you want to remove, and click **Clean checked files**.

## Verification Modes

EveryTwins treats Everything results as **candidates**, not proof of equality. Pick the trade-off between speed and certainty:

| Mode | How it works | Best for | Trade-off |
| --- | --- | --- | --- |
| **Metadata-only** | Groups same-size files without opening them | Quick inventory, checking scope & Everything connectivity | Fastest, **not** content proof |
| **Sample hash** | Full BLAKE3-256 for small files; 5 × 64 KiB windows for large files | Fast screening before manual review | Much less I/O; large-file matches remain candidates |
| **Full hash** *(Default)* | Full BLAKE3-256 (reuses small-file digests; samples large files first, then full-hashes matches) | Everyday content-confirmed cleanup | Reads full content of matching files |
| **Byte-for-byte** *(GUI only)* | Direct byte comparison (large files are sampled first) | Tasks requiring exact byte proof | Highest I/O cost |

> **Tip:** **Scan order** (largest first / smallest first) controls which size groups are verified first — not just how they are sorted in the table.

## How Cleanup Works

Cleanup is always explicit and guarded:

- **At least one copy stays:** Checking a group keeps the lexicographically first path unchecked; manual unchecking enforces the same rule.
- **One batch confirmation:** You review and confirm once per batch. Metadata-only and large-file sample candidates require explicit confirmation and are recorded with `userConfirmedCandidate:true`.
- **Pre-recycle identity check:** Before moving each file, EveryTwins verifies that both the target and retained copy are still ordinary files with matching identities (and re-hashes / re-compares full-hash and byte-for-byte groups).
- **Recycle Bin only:** Uses Windows Shell `IFileOperation` with `FOFX_RECYCLEONDELETE`. If Recycle Bin semantics or audit preparation cannot be confirmed, the file is **not** permanently deleted.
- **Audit trail:** Rows are removed from the list only after Shell confirms success. Full per-file UTF-8 JSONL logs are saved to `%LOCALAPPDATA%\EveryTwins\audit\recycle-bin.jsonl`.
- **Logical vs. physical size:** **Expected reclaim** in the main window shows the logical size of checked files; hard-link and physical allocation accounting is tracked in the cleanup audit.

## CLI Usage

`everytwins_cli.exe` is a read-only discovery and verification tool — it never deletes files and intentionally omits byte-for-byte mode.

### Options

| Flag | Description |
| --- | --- |
| `--min-size <value>` | Minimum file size (`bytes`, `KiB`, `MiB`, `GiB`, `TiB`). Default: `1 MiB` |
| `--include <dir>` | Include directory (repeatable) |
| `--exclude <dir>` | Exclude directory (repeatable) |
| `--ascending` | Verify smallest groups first (default: largest first) |
| `--limit <count>` | Stop after emitting `<count>` size groups |
| `--max-group-entries <count>` | In-memory entry cap per group before spooling. Default: `4096` |
| `--sample-only` | Stop after sample verification (large-file matches stay candidates) |
| `--metadata-only` | Skip all file reads and report same-size groups only |
| `--help` | Show CLI help |

### Examples

```powershell
# Quick metadata-only inventory of >= 1 GiB files (first 20 groups)
.\everytwins_cli.exe --metadata-only --min-size 1GiB --limit 20 --include D:\Photos

# Fast sample-hash scan, smallest first, excluding a cache folder
.\everytwins_cli.exe --sample-only --min-size 100MiB --ascending --include D:\Photos --exclude D:\Photos\Cache

# Default full BLAKE3-256 verification
.\everytwins_cli.exe --min-size 100MiB --max-group-entries 4096 --include D:\Photos
```

## How It Works

```mermaid
flowchart LR
    A[Everything 1.5 Index] --> B[SDK3 Paged Query]
    B --> C[Scope & Type Recheck]
    C --> D[Streaming Size Grouping]
    D --> E[Selected Verification]
    E --> F[Win32 Virtual UI]
    F --> G[Explicit Selection]
    G --> H[Preflight & Audit]
    H --> I[Windows Recycle Bin]
```

<details>
<summary>Technical details: storage thresholds, 5-window sampling, identity checks, and worker separation</summary>

- **Exact scope boundaries:** EveryTwins re-checks include/exclude directory boundaries after Everything returns candidates, so `D:\Photo` never accidentally matches `D:\Photos`.
- **Storage-aware full-read thresholds:** Files at or below the threshold are read completely once with BLAKE3-256 (`4 MiB` for local storage without seek penalty, `32 MiB` for seek-penalty or unknown local storage, `64 MiB` for network classification in the hash layer).
- **5-window sampling:** Larger files read five 64 KiB windows (start, 1/4, 1/2, 3/4, end) and domain-separate the digest using policy type, file size, and window offsets/lengths.
- **Open-handle identity verification:** File size, modification time, volume serial number, and File ID are checked on the same open handle before and after content reads.
- **Non-blocking UI:** `ScanSession` runs Everything IPC, grouping, and verification on a `std::jthread` and pushes immutable events through a bounded queue drained in small batches by the Win32 message loop. Preview loading and Recycle Bin cleanup run on separate workers.

</details>

## Build from Source & Testing

**Prerequisites:** Visual Studio 2022 Build Tools (with C++ and CMake components) or an equivalent MSVC toolchain with CMake 3.21+.

```powershell
# Build Release binaries (everytwins_gui.exe & everytwins_cli.exe)
.\scripts\Invoke-Build.ps1 -Configuration Release
```

Outputs are written to:

- `.\out\build\vs2022-x64\Release\everytwins_gui.exe`
- `.\out\build\vs2022-x64\Release\everytwins_cli.exe`

To run the isolated core test suite (uses disposable temp fixtures only — never touches personal files or Recycle Bin):

```powershell
. .\scripts\Enter-BuildEnv.ps1
ctest --test-dir .\out\build\vs2022-x64 -C Debug --output-on-failure
```

See [TESTING.md](TESTING.md) for GUI smoke tests, live Everything verification rules, and packaging checks.

## Current Limitations

- Requires **Everything 1.5+** (no Everything 1.4 fallback and no recursive filesystem walk).
- Actual scan priority is **size ascending/descending only** (path/name scan priority is not implemented).
- **Byte-for-byte** verification is GUI-only.
- No persistent hash cache yet.
- UI language is chosen at startup based on the Windows UI language (Simplified Chinese for Chinese locales, English otherwise; restart required after changing OS language).

## License & Credits

- Licensed under the **GNU General Public License v3.0** — see [LICENSE](LICENSE).
- Powered by [Everything 1.5 SDK3](https://www.voidtools.com/) and [BLAKE3](https://github.com/BLAKE3-team/BLAKE3) — see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
