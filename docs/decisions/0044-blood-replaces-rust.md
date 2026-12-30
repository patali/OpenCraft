# 0044: Blood replaces Rust

- Status: Accepted
- Date: 2026-12-30

## Context

OpenCraft 0.7.0 was a Rust workspace with a GPUI window. A second
implementation in the language Blood was in the directory `oc-blood`. It has
the same layers, the same profile format (schema 8), the same built-in action
kinds, and a new window. Two implementations of one application need each
change two times.

## Decision

- The Blood implementation is the only one. It is at the root of the
  repository: `pkg/`, `assets/`, `workspace.blood`, and `package.lock`. The
  Rust code is removed. Commit `8a1e190` is the last one that has it.
- `workspace.blood` pins the version of the Blood toolchain. A new version is
  a change of its own, because Blood is before version 1.0 and gives no
  compatibility.
- `APP_VERSION` in `pkg/app/main.blood` is the one place of the version.
- The application reads its assets at run time. A bundle has them in
  `Contents/Resources/assets`.
- `scripts/notices.sh` makes `THIRD-PARTY-NOTICES.txt` from the notices of
  the pinned toolchain and from the licence of the Lucide icons. All packages
  in `package.lock` come from the Blood repository. The script stops for a
  package from a different source.
- The lowest macOS version is 15.0, the lowest version of the Blood
  toolchain.

This record replaces the choice of the libraries and of the tools in these
records: [0002](0002-hidapi-transport.md) (`hidapi`),
[0005](0005-gpui.md) (GPUI), [0008](0008-crate-boundaries.md) (crates), and
[0026](0026-licence-notices.md) (cargo-about). The other records stay. If a
record names a Rust file or a crate, the package with the same name in `pkg/`
has that part.

## Results

- One code base, and one build command.
- The new window has a different arrangement. It has the functions of 0.7.0
  from version 0.8.1. The place of each function is in the
  [user guide](../user/README.md#where-to-find-a-function).
- Blood is a young language. A fault of the toolchain can stop a release. The
  pinned version limits that risk.
