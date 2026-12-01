# Testing & Verification Guide

> [!IMPORTANT]
> **Safety boundaries:** Routine checks against a live Everything index must stay **metadata-only** and bounded (`--metadata-only`, positive `--min-size`, and `--limit`). Never run `--min-size 0`, full-file hashing, byte-for-byte comparison, or Recycle Bin cleanup tests on personal directories unless explicitly requested and isolated to a disposable test folder.

---

## 1. Core Unit & Fixture Suite

The core test suite (`everytwins_core_tests.exe`) runs entirely against disposable temp fixtures and injected candidate sources. It never queries a live Everything index or calls the Windows Shell Recycle Bin.

```powershell
. .\scripts\Enter-BuildEnv.ps1
ctest --test-dir .\out\build\vs2022-x64 -C Debug --output-on-failure
```

**What it covers (26 fixtures):**
- Streaming size grouping, ascending/descending order checks, singleton discard, and oversized-group temporary spooling/cleanup
- Exact include/exclude directory scope boundaries and deterministic SDK3 connection failure
- Five-window BLAKE3 sampling, storage-class thresholds, small-file full-digest reuse, official BLAKE3 vectors, and open-handle identity checks
- Byte-for-byte comparison (equal, unequal, cancelled, and stale-identity cases)
- `ScanSession` lifecycle (progressive events, pause/resume, cancellation, recoverable file errors, same-filename partitioning, and all four verification pipelines)
- Recycle Bin preflight checks (rejecting changed files, enforcing ordinary-file checks for `userConfirmedCandidate`), UTF-8 JSONL audit serialization, physical hard-link accounting, and cleanup batch selection seams

---

## 2. Safe Live Everything Smoke Check

To verify Everything 1.5 SDK3 connectivity against a live index without reading user file contents:

```powershell
.\out\build\vs2022-x64\Release\everytwins_cli.exe --metadata-only --min-size 1GiB --limit 1
```

- Uses `dupe:size-ascending` or `dupe:size-descending` and validates returned viewport sort metadata.
- Do **not** omit `--metadata-only` or pass `--min-size 0` during routine checks.

---

## 3. Reusable GUI Smoke Test

`scripts/Invoke-GuiSmokeTest.ps1` drives the native Win32 window via its stable control IDs using a **disposable directory** containing only test files (default: `T:\test\1`).

```powershell
# Scan-only smoke check (selects single folder, unlimited size, sample-hash)
.\scripts\Invoke-GuiSmokeTest.ps1 -TestRoot "$env:TEMP\EveryTwins-Test" -SelectFirstGroup -ExpandFirstGroup
```

Pass `-KeepOpen` to leave the window open for manual visual/DPI inspection.

**Opt-in destructive cleanup check** (moves the first selected group to the Recycle Bin — use **only** on an isolated disposable folder):

```powershell
.\scripts\Invoke-GuiSmokeTest.ps1 -TestRoot "$env:TEMP\EveryTwins-Test" -ExerciseCleanup -ConfirmRecycleBinCleanup
```

---

## 4. Portable Release Package Check

After building `Release`:

```powershell
. .\scripts\Enter-BuildEnv.ps1
Push-Location .\out\build\vs2022-x64
cpack --config .\CPackConfig.cmake -C Release
Pop-Location
Get-ChildItem .\out\build\vs2022-x64\EveryTwins-0.1.0-win-x64.zip
```

Verify the generated ZIP contains:
- `everytwins_gui.exe` and `everytwins_cli.exe`
- `LICENSE`, `README.md`, `README.zh-CN.md`, `TESTING.md`, and `THIRD_PARTY_NOTICES.md`
- `licenses/blake3/` (`LICENSE_A2`, `LICENSE_A2LLVM`, `LICENSE_CC0`) and `licenses/everything-sdk3/Changes.txt`
- **No** Everything executable or SDK DLL redistributed inside the archive
