# voidtools Everything SDK subset

This directory contains the minimal source subset used by EveryTwins to speak
to the locally running Everything service over its official IPC API:

- `include/Everything.h`
- `ipc/everything_ipc.h`
- `src/Everything.c`

Source: [voidtools Everything SDK](https://www.voidtools.com/Everything-SDK.zip),
downloaded on 2026-07-29.

The copied files carry the upstream MIT license and copyright notices. Their
SHA-256 hashes at import were:

```text
09CBE00C0E2B024CE49EC098BACFC4272F1D998F334E19E1D427AA8357D3AF78  include/Everything.h
A9DA767356AD89F676AE142A3FA611F529AE680CF79759170E6C6336D10722C9  ipc/everything_ipc.h
691FD71D4BAEB99774DC0F6B0BED35218684DA5C2F36FE02E73FF5C1E11B6BF2  src/Everything.c
```

EveryTwins compiles this IPC wrapper into its own executable. It does not
bundle Everything itself; users must install and run Everything 1.5 or newer.
