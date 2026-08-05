# Development verification policy

The normal live-Everything verification path is intentionally metadata-only.
EveryTwins is meant to operate on user files, so a developer must not turn
routine checks into broad content reads. The local fixture suite may create and
read disposable files under the system temporary directory.

## Normal checks

* Static checks, CMake configuration, and compilation are allowed.
* Unit tests must use disposable fixtures and must not enumerate personal
  directories.
* A live Everything query must use `--metadata-only` and set a positive
  `--min-size`; use `1GiB` or a higher threshold for ad-hoc manual checks, and
  use `--limit` to bound output.
* The Everything query encodes the requested direction in
  `dupe:size-ascending` or `dupe:size-descending`; the client also validates
  the sort metadata returned by every result viewport before accepting it.
* The CLI uses BLAKE3-256 for both stages. Small files are read completely
  once and their `Full` result is reused; large files are sampled first and
  only sample matches are full-hashed. `--sample-only` stops after that first
  stage. It does not perform strict byte comparison, delete files, or traverse
  directories itself.
* `everytwins_gui.exe` builds as part of both CMake presets. Its visual shell
  may be opened without starting a scan; pressing **开始扫描** performs the same
  candidate content reads as the selected verification mode and therefore must
  follow the explicit-authorization boundary above. Its **全字节比对** mode reads
  small files directly and samples large files before comparing matching
  candidates. GUI build checks do not query Everything or inspect user files.

## Fixture tests

After configuring/building with the supplied scripts, run:

```powershell
. .\scripts\Enter-BuildEnv.ps1
ctest --test-dir .\out\build\vs2022-x64 -C Debug --output-on-failure
```

The suite covers size grouping, ordering, singleton discard, oversized-group
spooling and cleanup, scope boundaries, deterministic SDK3 connection failure,
five-point sample windows, sample/full coverage, storage thresholds, identity
checks, stale candidates, cancellation, and missing files, plus official BLAKE3
vectors, full-hash progress, full-hash identity checks, stale candidates,
cancellation, unavailable files, and direct byte comparison (equal, unequal,
cancelled, and stale-identity cases).

`ScanSession` automated tests inject a candidate enumerator rather than connect
to a live Everything instance. They cover progressive event delivery, normal
completion and temporary-spool cleanup, source failure, pause/resume, and
cancellation. Recoverable file-error events preserve the failed candidate path
for the GUI diagnostics view. Disposable-file fixtures also cover
same-file-name partitioning and all four verification modes: small files reuse
complete first-stage BLAKE3 coverage (or compare directly in strict mode),
while files just above the current storage-class threshold prove the
sample-to-full-BLAKE3 and sample-to-byte-comparison pipelines. No automated
fixture enumerates a personal Everything index. The suite also constructs
complete-BLAKE3 cleanup requests from disposable files, proves that a changed
file is rejected by deletion preflight, and verifies JSONL audit serialization.
It separately proves that explicitly user-selected metadata and sampled
candidates can pass only the ordinary-file preflight and that the former is serialized with
`userConfirmedCandidate:true`; this is not a content-equality assertion. It
does not call the Windows Shell recycle operation. The cleanup selection and
batch seam also injects a deterministic executor to cover group/individual
selection, the last-retained-path constraint, multi-item success/failure,
cancellation completion, and removal from the result model only after a
successful event. It still does not instantiate the Win32 window or call the
Windows Shell recycle operation.

## Reusable GUI smoke interface

`scripts/Invoke-GuiSmokeTest.ps1` drives the native window through its stable
Win32 control IDs. It selects a single test directory, unlimited minimum size,
and sample-hash verification, starts a scan, checks that the window remains
responsive, and reports whether the virtual result list received rows. The
optional `-SelectFirstGroup -ExpandFirstGroup` path also performs the first
group selection and expansion so the parent and child checkbox states are
exercised. The default root is `T:\test\1`; pass `-TestRoot` to use another
disposable directory:

```powershell
.\scripts\Invoke-GuiSmokeTest.ps1 -TestRoot 'T:\test\1'
.\scripts\Invoke-GuiSmokeTest.ps1 -TestRoot 'T:\test\1' -SelectFirstGroup -ExpandFirstGroup
```

Use `-KeepOpen` when a manual visual check should follow the automated steps.
Because sample-hash mode reads small candidates and samples large candidates,
the test root must contain only files the user has explicitly provided for
testing. The script is intentionally separate from the core fixture suite so
it can be rerun after UI changes without connecting to the test harness.

The real cleanup path is opt-in and requires a second explicit switch because
it moves the first selected group into the Windows Recycle Bin. Use it only
with an isolated disposable root; the script handles the confirmation dialog,
fails if the GUI process exits during cleanup, and checks that the result list
shrinks:

```powershell
.\scripts\Invoke-GuiSmokeTest.ps1 -TestRoot 'T:\test\1' -ExerciseCleanup -ConfirmRecycleBinCleanup
```

## Release package check

The portable package is generated from a Release configuration. After the
Release build succeeds, generate and inspect the ZIP with:

```powershell
. .\scripts\Enter-BuildEnv.ps1
Push-Location .\out\build\vs2022-x64
cpack --config .\CPackConfig.cmake -C Release
Pop-Location
Get-ChildItem .\out\build\vs2022-x64\EveryTwins-0.1.0-win-x64.zip
```

The package check must confirm both executables, `LICENSE`,
`THIRD_PARTY_NOTICES.md`, `README.md`, `TESTING.md`, and the copied BLAKE3
license texts are present. It must also confirm that no Everything executable
or SDK DLL is being redistributed. A clean-checkout Release build, CLI
`--help`, GUI DPI/interaction smoke, and the separately authorized Shell
integration test remain release-candidate acceptance steps; generating a ZIP
alone does not claim those checks passed.

## Requires an explicit request

Do not run a test that does any of the following unless the user specifically
asks for it:

* scans with no minimum file-size limit;
* performs a strict byte-for-byte comparison; or
* computes complete-file hashes.

Deletion and recycle-bin integration tests also require an isolated disposable
fixture and an explicit request.
