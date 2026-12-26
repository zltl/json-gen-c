# json-gen-c

[![CI](https://github.com/zltl/json-gen-c/actions/workflows/test.yml/badge.svg?branch=main)](https://github.com/zltl/json-gen-c/actions/workflows/test.yml)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Version](https://img.shields.io/badge/version-1.2.0-0969DA.svg)](CHANGELOG.md)

> Fast, zero-dependency, schema-first code generator that compiles C-like schemas into standalone **JSON**, **MessagePack**, and **CBOR** serializers/deserializers for **C11**, plus idiomatic **C++17**, **Rust**, and **Go** bindings — with schema evolution checks and a built-in LSP server.

![json-gen-c Architecture Overview](doc/json-gen-c.png)

## Highlights

- **100% Standalone C11 Output** — Generated `json.gen.{h,c}`, `msgpack.gen.{h,c}`, `cbor.gen.{h,c}`, and `sstr.{h,c}` compile anywhere with `-std=c11 -Wall -Wextra -Werror`. Zero external runtime dependencies, no `<malloc.h>`, and no `-lm` required.
- **High Performance & Selective Parsing** — Faster than `cJSON` across all JSON benchmarks (and faster than `rapidjson` on nested/string-heavy workloads), with zero-copy selective field-mask parsing (`_selected` / `_deep`) and binary MessagePack/CBOR codecs that decode up to **7.3× faster**.
- **Rich Type System** — Nested structs with forward references, enums, tagged unions (`oneof`), fixed (`[N]`) and dynamic (`[]`) arrays, maps (`map<sstr_t, V>`), `optional` / `nullable` fields, `@json` wire aliases, `@deprecated` annotations, default values, and precise-width integers (`int8_t`..`uint64_t`).
- **Production Safety & Ergonomics** — Structured JSON error reporting (`json_unmarshal_<T>_ex` with `line`, `col`, `offset`, `message`), deep `<T>_copy()` / `<T>_move()` helpers across all C formats, custom allocator hooks (`JGENC_MALLOC` / `json_gen_c_set_alloc`), depth limits, and overflow-checked binary decoders.
- **Multi-Language from One Schema** — Emit C11, C++17 RAII wrappers (`--cpp-wrapper`), Rust `serde` (`--rust`), and pure Go `encoding/json` (`--go --go-package`) from the same `.json-gen-c` file.
- **Schema Evolution & IDE Tooling** — CI-ready breaking-change detection (`--check-compat`), dry-run validation (`--validate-only`), built-in Language Server Protocol server (`--lsp`), and a bundled VS Code extension (`editors/vscode/`).

## Contents

- [Benchmark](#benchmark)
- [Build and Install](#build-and-install)
- [Quick Start](#quick-start)
- [Schema Language Reference](#schema-language-reference)
- [Generated C API](#generated-c-api)
- [Multi-Format & Cross-Language Targets](#multi-format--cross-language-targets)
- [CLI Reference](#cli-reference)
- [Editor & LSP Support](#editor--lsp-support)
- [More Resources](#more-resources)
- [License](#license)

## Benchmark

![json-gen-c v1.2.0 Performance Benchmark](doc/benchmark_chart.png)

5-run medians on Intel Xeon 2.20 GHz (`GCC 13.3 -O2 -DNDEBUG`). Full tables, payload sizes, and one-command reproduction (`make benchmark-repro`) are in [benchmark/RESULTS.md](benchmark/RESULTS.md).

| Library / Format | Scalar (Marshal / Unmarshal) | Nested (Marshal / Unmarshal) | String-Heavy (Marshal / Unmarshal) |
|------------------|-----------------------------:|-----------------------------:|-----------------------------------:|
| **yyjson** (JSON) | 221 ns / 201 ns | 336 ns / 286 ns | 472 ns / 405 ns |
| **rapidjson** (JSON) | 385 ns / 752 ns | 650 ns / 1139 ns | 1270 ns / 1545 ns |
| **★ json-gen-c (JSON)** | **790 ns / 902 ns** | **606 ns / 1340 ns** | **805 ns / 1441 ns** |
| **★ json-gen-c (JSON Selective)** | — | — / **831 ns** (1.61×) | — / **1051 ns** (1.37×) |
| **★ json-gen-c (MessagePack)** | **223 ns / 124 ns** | **521 ns / 819 ns** | **437 ns / 588 ns** |
| **★ json-gen-c (CBOR)** | **227 ns / 228 ns** | **539 ns / 1017 ns** | **469 ns / 717 ns** |
| cJSON (JSON) | 968 ns* / 1282 ns | 1007 ns* / 1978 ns | 845 ns* / 1712 ns |
| json-c (JSON) | 2605 ns / 3161 ns | 3438 ns / 4975 ns | 2546 ns / 3869 ns |
| jansson (JSON) | 2750 ns / 3394 ns | 3991 ns / 5946 ns | 3797 ns / 7901 ns |

*\* cJSON marshal measures `cJSON_PrintUnformatted()` on a pre-built DOM tree.*

## Build and Install

### GNU Make (Default)

```bash
make -j$(nproc)
sudo make install          # installs json-gen-c and man page into /usr/local
```

Common targets:

```bash
make test                  # C/C++ Google Test suites + standalone compile + LSP tests
make test-all              # Above + Rust (cargo test) + Go (go test) codegen tests
make example               # Build example/ and example/advanced/
make benchmark-repro       # Install deps, build yyjson, run JSON/MsgPack/CBOR benchmarks
make sanitize              # Build with AddressSanitizer + UBSan (JSON_SANITIZE=1)
make doxygen               # Generate HTML API docs into build/doc/html/
```

### CMake (Linux, macOS, Windows MSVC / MinGW)

```bash
cmake -S . -B build-cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-cmake -j$(nproc)
ctest --test-dir build-cmake --output-on-failure
sudo cmake --install build-cmake
```

> On Windows (MSVC or MinGW), CMake automatically uses its built-in pure-CMake `xxd` replacement (`cmake/xxd.cmake`) — no extra tools beyond CMake and a C11 compiler are needed.

### Meson

```bash
meson setup build-meson --buildtype=release
meson compile -C build-meson
meson test -C build-meson --print-errorlogs
sudo meson install -C build-meson
```

See [BUILD_SYSTEM.md](BUILD_SYSTEM.md) for `find_package(JsonGenC)`, the `json_gen_c_generate()` CMake macro, and `pkg-config` integration.

### Package Managers

- **Homebrew (macOS/Linux)**: `brew install zltl/tap/json-gen-c` (see [`packaging/homebrew/`](packaging/homebrew/))
- **Debian/Ubuntu**: `cp -r packaging/debian . && dpkg-buildpackage -us -uc -b`
- **Arch Linux (AUR)**: `cd packaging/aur && makepkg -si`

## Quick Start

### 1. Define a Schema (`person.json-gen-c`)

```c
enum Role { ADMIN, USER, GUEST };

struct Address {
    sstr_t city;
    sstr_t country;
};

struct Person {
    @json "full_name"
    sstr_t name;
    int age;
    Role role = USER;
    optional sstr_t email;
    Address home;
    sstr_t tags[];
};
```

### 2. Generate Standalone C Code

```bash
json-gen-c -in person.json-gen-c -out gen
```

This creates `gen/` automatically and writes four standalone files:
- `gen/json.gen.h`, `gen/json.gen.c` — structs, enums, marshal/unmarshal, copy/move, and selective parse APIs
- `gen/sstr.h`, `gen/sstr.c` — lightweight dynamic string library (SSO for short strings, geometric growth)

### 3. Use and Compile Anywhere

```c
#include <stdio.h>
#include "json.gen.h"

int main(void) {
    struct Person p;
    Person_init(&p);                /* applies defaults: p.role == Role_USER */
    p.name = sstr("Alice");
    p.age = 30;
    p.has_email = true;
    p.email = sstr("alice@example.com");
    p.home.city = sstr("Zurich");
    p.home.country = sstr("CH");

    sstr_t out = sstr_new();
    json_marshal_indent_Person(&p, 2, 0, out);
    printf("%s\n", sstr_cstr(out));

    /* Deserialize with structured error reporting */
    struct Person parsed;
    Person_init(&parsed);
    struct json_error err;
    if (json_unmarshal_Person_ex(out, &parsed, &err) != 0) {
        fprintf(stderr, "Parse error at %d:%d: %s\n",
                err.line, err.col, err.message);
    }

    sstr_free(out);
    Person_clear(&parsed);
    Person_clear(&p);
    return 0;
}
```

Compile with any C11 compiler — zero external libraries required:

```bash
cc -std=c11 -Wall -Wextra -Igen main.c gen/json.gen.c gen/sstr.c -o app
./app
```

## Schema Language Reference

Schema files support `//` and `/* */` comments, `#include "other.json-gen-c"` directives (with cycle detection), and forward references between structs, enums, and oneofs.

### Supported Types

| Category | Schema Syntax |
|----------|---------------|
| Scalars | `int`, `long`, `float`, `double`, `bool`, `sstr_t` |
| Precise-width integers | `int8_t`, `int16_t`, `int32_t`, `int64_t`, `uint8_t`, `uint16_t`, `uint32_t`, `uint64_t` |
| User types | Any `struct`, `enum`, or `oneof` name |
| Dynamic arrays | `T field[];` (generates `T *field;` and `int field_len;`) |
| Fixed-size arrays | `T field[N];` (inline `T field[N];`) |
| Maps | `map<sstr_t, V> field;` and `map<sstr_t, V> field[];` (`V` can be scalar, enum, struct, or oneof) |

### Modifiers, Annotations & Defaults

Modifiers and annotations may appear in any order before a field type:

```c
enum Status { ACTIVE, @deprecated INACTIVE, ARCHIVED };

struct Config {
    @json "timeout_ms"
    int timeout = 5000;
    @deprecated optional int legacy_sec;
    nullable sstr_t proxy_url;
    optional nullable int max_retries = 3;
    map<sstr_t, int> limits;
};
```

- **`optional`**: adds `bool has_<field>`; omitted from marshaled output when `false`.
- **`nullable`**: accepts JSON `null` (and emits `null` when unset).
- **`@json "wire_key"`**: overrides the serialized wire key while keeping the C member name.
- **`@deprecated`**: marks fields, enum values, or oneof variants with compiler deprecation warnings while preserving full wire compatibility. See [doc/schema-evolution.md](doc/schema-evolution.md).
- **Defaults (`= value`)**: validated at compile time and applied in `<T>_init()`.

### Tagged Unions (`oneof`)

```c
struct Circle    { float radius; };
struct Rectangle { float width; float height; };

oneof Shape {
    @tag "type"
    Circle circle;
    Rectangle rectangle;
};
```

Marshals to a flattened JSON object `{"type":"circle","radius":5.0}`. Can be used as struct fields, dynamic/fixed arrays, and map values.

## Generated C API

For every struct or oneof `T`, all C formats generate:

```c
int T_init(struct T *obj);                         /* zero-init & apply defaults */
int T_clear(struct T *obj);                        /* free owned resources (idempotent) */
int T_copy(struct T *dest, const struct T *src);   /* deep copy; clears dest on failure */
int T_move(struct T *dest, struct T *src);         /* O(1) ownership transfer */
```

### JSON Functions

```c
int json_marshal_T(struct T *obj, sstr_t out);
int json_marshal_indent_T(struct T *obj, int indent, int curindent, sstr_t out);
int json_marshal_array_T(struct T *obj, int len, sstr_t out);
int json_marshal_array_indent_T(struct T *obj, int len, int indent, int curindent, sstr_t out);

int json_unmarshal_T(sstr_t in, struct T *obj);
int json_unmarshal_T_ex(sstr_t in, struct T *obj, struct json_error *err);
int json_unmarshal_array_T(sstr_t in, struct T **obj, int *len);
```

### Selective Unmarshal (Top-Level & Deep Nested)

Skip fields you don't need without allocating their strings, arrays, or nested objects:

```c
uint64_t mask[Person_FIELD_MASK_WORD_COUNT] = {0};
JSON_GEN_C_FIELD_MASK_SET(mask, Person_FIELD_name);
JSON_GEN_C_FIELD_MASK_SET(mask, Person_FIELD_home);

/* Optional: drill into nested struct fields with _deep */
uint64_t addr_mask[Address_FIELD_MASK_WORD_COUNT] = {0};
JSON_GEN_C_FIELD_MASK_SET(addr_mask, Address_FIELD_city);

struct json_nested_mask nested[] = {
    { Person_FIELD_home, addr_mask, Address_FIELD_MASK_WORD_COUNT, NULL, 0 }
};

json_unmarshal_selected_Person_deep(json_str, &person,
                                    mask, Person_FIELD_MASK_WORD_COUNT,
                                    nested, 1);
```

- Field indices (`<T>_FIELD_<member>`) always use the generated **C member name**, even when `@json` aliases rename wire keys.
- Unselected fields (including unselected nested sub-fields in `_deep`) are preserved untouched.

### Custom Allocators

Override allocations either at **compile time** (`-DJGENC_MALLOC=my_malloc -DJGENC_REALLOC=my_realloc -DJGENC_FREE=my_free`) or at **runtime**:

```c
json_gen_c_set_alloc(my_malloc, my_realloc, my_free);
```

## Multi-Format & Cross-Language Targets

### MessagePack & CBOR Binary Formats

```bash
json-gen-c --format msgpack -in person.json-gen-c -out gen_mp
json-gen-c --format cbor    -in person.json-gen-c -out gen_cb
```

Generates `msgpack.gen.{h,c}` (`msgpack_pack_<T>`, `msgpack_unpack_<T>`) or `cbor.gen.{h,c}` (`cbor_pack_<T>`, `cbor_unpack_<T>`) with the exact same struct definitions, `<T>_init`/`_clear`/`_copy`/`_move`, and hardened depth/bounds/overflow checks (including CBOR IEEE-754 `float16` decoding, tag unwrapping, and indefinite-length skipping).

### C++17 RAII Wrapper (`--cpp-wrapper`)

Works with JSON, MessagePack, and CBOR:

```bash
json-gen-c --cpp-wrapper -in person.json-gen-c -out gen
```

```cpp
#include "json_gen_c.gen.hpp"

jgc::Person p;
p.set_name("Alice");
p.set_age(30);

std::string json = p.marshal(2);                  // pretty JSON (default indent=0)
jgc::Person p2 = jgc::Person::unmarshal(json);
assert(p == p2);
```

### Rust `serde` Module (`--rust`)

```bash
json-gen-c --rust -in person.json-gen-c -out gen_rs
```

Generates `json_gen_c.gen.rs` (skips C files when `--format` / `--cpp-wrapper` are not passed) with `Serialize`/`Deserialize`, `Default` impls, keyword escaping (`r#type`, etc.), `#[serde(tag)]` oneofs, and const-generic serde helpers for fixed arrays `> 32`:

```rust
let p = Person { name: "Alice".into(), age: 30, ..Default::default() };
let json = serde_json::to_string(&p).unwrap();
let p2: Person = serde_json::from_str(&json).unwrap();
assert_eq!(p, p2);
```

### Go `encoding/json` Package (`--go`)

```bash
json-gen-c --go --go-package models -in person.json-gen-c -out models
```

Generates a clean pure-Go `json_gen_c.gen.go` (no `.c` files emitted so `go build` works directly in the package directory) with stdlib `encoding/json` struct tags, `New<T>()` default constructors, and custom tagged `oneof` JSON codecs:

```go
p := models.NewPerson()
p.Name = "Alice"
p.Age = 30
data, _ := json.Marshal(p)
var p2 models.Person
_ = json.Unmarshal(data, &p2)
```

## CLI Reference

| Option | Description |
|--------|-------------|
| `-in <file>` | Input `.json-gen-c` schema file (use `-` for stdin) |
| `-out <dir>` | Output directory (created automatically; defaults to `.`) |
| `--format <fmt>` | C serialization format: `json` (default), `msgpack`, or `cbor` |
| `--cpp-wrapper` | Also generate C++17 RAII wrapper (`json_gen_c.gen.hpp`) |
| `--rust` | Generate Rust `serde` module (`json_gen_c.gen.rs`) |
| `--go` | Generate Go `encoding/json` source (`json_gen_c.gen.go`) |
| `--go-package <name>` | Package name for `--go` output (default: `gen`) |
| `--validate-only` | Parse and semantically validate schema without writing files |
| `--check-compat <old> <new>` | Check backward compatibility (`0` = safe, `1` = breaking, `2` = error) |
| `--lsp` | Start built-in Language Server Protocol server on stdin/stdout |
| `-v`, `--version` | Print version (`1.2.0`) and exit |
| `-h`, `--help` | Print usage help and exit |

## Editor & LSP Support

### VS Code Extension

The bundled extension in [`editors/vscode/`](editors/vscode/) provides TextMate syntax highlighting plus full LSP integration backed by `json-gen-c --lsp`:

- Real-time syntax **and semantic** diagnostics (undefined types, duplicate fields/keys, invalid defaults, by-value cycles)
- Hover documentation for builtins and user-defined structs, enums, and oneofs
- Go-to-definition (`F12`) and Document Symbols outline (`Ctrl+Shift+O`)
- Code completion for keywords, builtin types, annotations, and user-defined types in scope
- Multi-document and `untitled` buffer support

Ensure `json-gen-c` is on your `PATH`, or configure `json-gen-c.serverPath` in VS Code settings. See [editors/vscode/README.md](editors/vscode/README.md) for installation instructions.

### Other Editors

Any LSP-capable editor (Neovim, Helix, Emacs, Zed, Sublime) can run `json-gen-c --lsp` over stdin/stdout (JSON-RPC 2.0 with `Content-Length` framing).

## More Resources

- [CHANGELOG.md](CHANGELOG.md) — full v1.2.0 release notes.
- [docs/GETTING_STARTED.md](docs/GETTING_STARTED.md) — step-by-step tutorial.
- [BUILD_SYSTEM.md](BUILD_SYSTEM.md) — Make, CMake, Meson, and pkg-config guide.
- [benchmark/RESULTS.md](benchmark/RESULTS.md) — detailed benchmark tables and methodology.
- [doc/schema-evolution.md](doc/schema-evolution.md) — safe schema evolution and `--check-compat` rules.
- [doc/json-gen-c.1](doc/json-gen-c.1) — CLI man page.
- [example/](example/) and [example/advanced/](example/advanced/) — runnable sample schemas and C programs.
- [Online API Reference](https://zltl.github.io/json-gen-c/) — Doxygen documentation.
- [CONTRIBUTING.md](CONTRIBUTING.md) — development setup and PR checklist.

## License

The `json-gen-c` compiler itself is licensed under [GPL-3.0](LICENSE). **Code generated by `json-gen-c` belongs solely to the author of the input schema** and is not subject to the GPL — just as the copyright of a PDF produced by LaTeX belongs to the author of the `.tex` file.
