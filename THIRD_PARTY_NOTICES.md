# Third-party notices

The portable EveryTwins package contains code from the following projects.
Their source files remain available in the repository under `third_party/`.

## Everything SDK3

EveryTwins statically includes the Everything 1.5 SDK3 named-pipe client from
voidtools / David Carpenter. The vendored SDK source is licensed under the
following MIT-style terms:

Copyright (C) 2025 voidtools / David Carpenter

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

The original SDK change log is included in the package at
`licenses/everything-sdk3/Changes.txt`.

## BLAKE3

EveryTwins statically includes the vendored BLAKE3 C implementation and its
Windows x64 assembly backends. BLAKE3 is available under the CC0 1.0 public
domain dedication or the Apache 2.0 licenses, including the LLVM exception
where applicable. The exact accompanying license texts are included in the
package under `licenses/blake3/` as `LICENSE_CC0`, `LICENSE_A2`, and
`LICENSE_A2LLVM`.

## Everything 1.5 runtime

The Everything 1.5 desktop application is not bundled or redistributed by
EveryTwins. Users must obtain, install, and run Everything 1.5 separately
under its own terms. EveryTwins connects to it through the official SDK3
named-pipe interface and requires the same Windows user account and privilege
level.
