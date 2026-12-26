# Changelog

All notable changes to `json-gen-c` are documented in this file.

## [1.2.0] - 2026-12-25

A comprehensive reliability, performance, multi-format, and developer-experience upgrade across the compiler, generated runtimes, cross-language targets, LSP server, build systems, and documentation.

### Highlights

- **100% Standalone Zero-Dependency C11 Output**: Generated `json.gen.{h,c}`, `msgpack.gen.{h,c}`, `cbor.gen.{h,c}`, and `sstr.{h,c}` compile anywhere with `-std=c11 -Wall -Wextra -Werror` — zero project headers, no `<malloc.h>`, and no `-lm` math library link dependency.
- **Structured JSON Error Reporting**: New `json_unmarshal_<T>_ex(in, obj, &err)` API populates `struct json_error` with exact error `code`, `line`, `col`, byte `offset`, and diagnostic `message`.
- **Faster JSON Runtime & Zero-Copy Selective Skipping**: Added fast `int64_t` integer formatting, 2x geometric `sstr_t` buffer growth, in-place struct array unmarshaling, and an iterative zero-copy `json_unmarshal_ignore_value()` (256-level depth cap) that dramatically accelerates selective parsing.
- **Hardened MessagePack & CBOR Codecs**: Eliminated exponential `O(2^D)` nested struct re-scanning, added `<T>_copy` / `<T>_move` helpers for all structs and oneofs, added IEEE-754 `float16` (`0xf9`), semantic tag unwrapping, and indefinite-length skipping for CBOR, plus `bin`/`ext` skipping for MessagePack and overflow/depth guards everywhere.
- **Upgraded C++17, Rust, Go, and LSP/VS Code Targets**: Full MessagePack/CBOR support in `--cpp-wrapper`, Rust keyword escaping & large fixed arrays (`> 32`), pure-Go clean output with `--go-package`, and full LSP hover / go-to-definition / document symbols / semantic diagnostics / multi-document support.

### New Features

- **CLI & Schema Parser**:
  - `--validate-only` flag to parse and semantically validate schemas without emitting files.
  - `--go-package <name>` flag to customize the generated Go package name.
  - Support reading schemas from stdin via `-in -` and automatic creation of `-out` directories (`ensure_dir`).
  - Two-pass type resolution supporting forward references between structs, enums, and oneofs.
  - DFS by-value cycle detection (rejects infinite value cycles while permitting dynamic-array self-references such as `Node children[];`).
  - Order-independent field annotations and modifiers (`optional`, `nullable`, `@json`, `@deprecated`).
  - Expanded `--check-compat` rules detecting breaking changes in `@json` wire keys, map value types, fixed-array lengths, `optional`/`nullable` transitions, `oneof` `@tag` & variant types, and enum/oneof reordering (plus informational notices for default-value updates).
- **JSON Codegen & Runtime**:
  - `json_unmarshal_<T>_ex()` returning rich `struct json_error` location and message details.
  - Support for `map<sstr_t, Oneof>`, empty structs/enums, and `INT64_MIN`/`UINT64_MAX` defaults.
- **MessagePack & CBOR**:
  - Generated `<T>_copy()` and `<T>_move()` for every struct and oneof.
  - Support for `map<sstr_t, V>[]` (arrays of maps) and `map<sstr_t, Oneof>`.
  - CBOR IEEE-754 binary16 (`0xf9`) decoding without `-lm`, indefinite-length container skipping, and semantic tag unwrapping.
  - MessagePack `bin8/16/32` and `ext8/16/32`/`fixext1..16` skipping.
- **C++17 / Rust / Go**:
  - C++17: `--cpp-wrapper` works cleanly with `--format json|msgpack|cbor`, strong exception/state guarantee on `unmarshal_into()`, `set_has_*` helpers, `marshal(int indent = 0)` for JSON, and `const` overloads for `*_data()`.
  - Rust: Full keyword escaping (`r#...`, `self_`/`Self_`/`super_`/`crate_`), const-generic serde helpers for fixed arrays `> 32`, `Default` impls across enums/structs/oneofs, and disambiguated default functions.
  - Go: Generic `_jgcPtr[T]` helper for optional/nullable defaults (including enums), exported leading-underscore identifiers, pointer-wrapped optional/nullable fixed arrays, `// Deprecated:` doc comments, and clean pure-Go output (skips emitting `.c` files when only `--rust` and/or `--go` are requested).
- **LSP & VS Code Extension**:
  - Semantic diagnostics, `textDocument/hover`, `textDocument/definition`, `textDocument/documentSymbol`, user-defined types in `textDocument/completion`, and multi-document URI management.

### Bug Fixes

- Fixed `sstr_vslprintf_append` formatting edge cases, self-append aliasing, and unaligned reads in MurmurHash.
- Fixed IEEE-754 `NaN`/`Inf` marshaling to emit valid JSON `"null"` without requiring `-lm`.
- Fixed generated JSON code emitting double commas `,,` on non-optional `map` fields.
- Fixed `bool` arrays and `map<sstr_t, bool>` marshaling `0`/`1` instead of JSON `true`/`false`.
- Fixed `oneof` pretty-print indentation, blank lines, empty variants, and variant default initialization during unmarshal.
- Fixed deep selective unmarshal (`_deep`) clearing unselected sub-fields in nested structs.
- Fixed JSON string/key C-escaping for quotes, backslashes, and control characters in `@json` aliases and string defaults.
- Fixed `strtof`/`strtod` finite subnormal float handling and trailing garbage rejection after root JSON values.
- Fixed `@deprecated` enum/oneof syntax errors in MessagePack/CBOR codegen and `JGENC_DEPRECATED` for MSVC.
- Fixed Go builds failing when `json-gen-c --go` also emitted `.c` files into the Go package directory.
- Fixed LSP JSON-RPC request ID handling (strings, `0`, negative numbers), UTF-16 surrogate pairs, case-insensitive `Content-Length` headers, and clean shutdown exit code.
- Fixed VS Code folding regex, TextMate grammar edge cases (Allman braces, `#include <...>`, map user types), and extension lifecycle disposal.

### Security & Hardening

- Added allocation count overflow checks (`mp_check_alloc_count`, `cb_check_alloc_count`) and overflow-safe bounds checks (`n > r->len - r->pos`) in MessagePack and CBOR codecs to prevent DoS allocations on crafted inputs.
- Enforced 256-level nesting depth caps across JSON skipping and MessagePack/CBOR recursive unpacking and skipping.
- Added 16 MiB `Content-Length` cap and 128-level JSON nesting cap in the LSP JSON-RPC parser.
- Made `_clear()` idempotent (double-clear safe) across JSON, MessagePack, and CBOR.
- Tightened narrow-integer range checks and duplicate-key cleanup during binary unpacking.

### Build System, CI, Packaging & Documentation

- Unified all version numbers to `1.2.0` across GNU Make, CMake, Meson, `sstr.h`, Doxygen, man page, VS Code extension, and Homebrew/AUR/Debian packaging.
- Fixed parallel build races in `test/Makefile`, updated Meson and CMake builds to include all 6 code generators and the LSP server, fixed `cmake/xxd.cmake` edge cases, and upgraded CI workflows to test Make, CMake, Meson, sanitizers, LSP, and standalone compilation.
- Expanded `benchmark/` with fair apples-to-apples JSON comparisons plus dedicated MessagePack and CBOR benchmarks.
- Redrew `doc/json-gen-c.png` and `doc/benchmark_chart.png` and rewrote `README.md`, `docs/GETTING_STARTED.md`, `BUILD_SYSTEM.md`, `doc/json-gen-c.1`, `doc/schema-evolution.md`, `benchmark/RESULTS.md`, and `editors/vscode/README.md`.

## [1.1.3] and earlier

- Initial C JSON code generator, selective parsing, MessagePack & CBOR codecs, C++/Rust/Go generators, schema compatibility checker, and initial LSP/VS Code support.
