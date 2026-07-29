# EveryTwins

Windows-native duplicate-file finder built around the local [Everything](https://www.voidtools.com/)
index. EveryTwins does not recursively traverse disks to discover candidates:
Everything supplies indexed metadata, while EveryTwins performs only the later
content verification and cleanup decisions.

## Current implementation status

Milestone 2 is in progress. The repository now contains a C++20 command-line
prototype that:

* requires a locally running Everything 1.5 instance;
* queries `file: size:>=... dupe:size` through the official IPC SDK;
* asks Everything to return results in size ascending or descending order;
* rechecks include/exclude path boundaries, skips reparse points, and accepts
  only fixed NTFS/ReFS volumes; and
* forms and prints same-size candidate groups as the query streams in;
* bounds each group’s in-memory metadata and spools oversized groups into a
  session-only temporary directory that is cleaned automatically; and
* does **not** hash, delete, enumerate the filesystem, or provide a GUI yet.

The planned GUI is a Win32 native UI inspired by Everything. WPF and WinUI are
not part of the product direction.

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
.\out\build\vs2022-x64\Debug\everytwins_cli.exe --min-size 1GiB --limit 20 --include D:\Photos
```

To use `cl`, `cmake`, and `ninja` interactively in the current shell, dot-source
the environment helper first:

```powershell
. .\scripts\Enter-BuildEnv.ps1
cmake --preset vs2022-x64
cmake --build --preset build-debug
```

See [TESTING.md](TESTING.md) for the default verification boundary. In
particular, routine checks must not scan without a minimum size, run a strict
byte comparison, or compute complete-file hashes.

Useful CLI options:

```text
--min-size <bytes|KiB|MiB|GiB|TiB>
--include <directory>       (repeatable)
--exclude <directory>       (repeatable)
--ascending
--limit <count>                    (size groups)
--max-group-entries <count>        (default: 4096)
```

For product scope, safety guarantees, and later milestones, read
[planning/codex-plan-v0.1.md](planning/codex-plan-v0.1.md).

## Third-party source

`third_party/everything-sdk3` contains the official voidtools SDK 3.0.0.9
source for Everything 1.5 named-pipe IPC. It is compiled into EveryTwins, so
the app does not deploy an SDK DLL; it still requires the user's own Everything
installation. The client first tries the default instance and then the `1.5a`
instance used by the alpha release.
