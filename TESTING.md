# Development verification policy

The normal verification path is intentionally metadata-only. EveryTwins is
meant to operate on user files, so a developer must not turn routine checks
into broad content reads.

## Normal checks

* Static checks, CMake configuration, and compilation are allowed.
* Unit tests must use disposable fixtures and must not enumerate personal
  directories.
* A live Everything query must set a positive `--min-size`; use `1GiB` or a
  higher threshold for ad-hoc manual checks, and use `--limit` to bound output.
* The current Milestone 1 CLI only retrieves metadata. It does not hash,
  compare file contents, delete files, or traverse directories itself.

## Requires an explicit request

Do not run a test that does any of the following unless the user specifically
asks for it:

* scans with no minimum file-size limit;
* performs a strict byte-for-byte comparison; or
* computes complete-file hashes.

Deletion and recycle-bin integration tests also require an isolated disposable
fixture and an explicit request.
