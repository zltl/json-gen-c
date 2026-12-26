# Getting Started with json-gen-c

This guide walks you through installing `json-gen-c`, defining a schema, generating standalone zero-dependency C code, and exploring multi-format and multi-language targets.

## Prerequisites

- **C11 compiler**: GCC, Clang, or MSVC
- **Build tool**: GNU Make (or CMake 3.16+ / Meson 0.56+)
- **`xxd`** (Linux/macOS, typically provided by `xxd` or `vim`; on Windows, CMake automatically uses its built-in `cmake/xxd.cmake` replacement)

## 1. Build and Install

```bash
git clone https://github.com/zltl/json-gen-c.git
cd json-gen-c
make -j$(nproc)
sudo make install   # optional: installs json-gen-c and man page into /usr/local
```

Verify the installation:

```bash
json-gen-c --version
# json-gen-c version 1.2.0
```

## 2. Write a Schema

Create a `.json-gen-c` file describing your data structures. Forward references between types are resolved automatically:

```c
// file: demo.json-gen-c
enum Role { ADMIN, USER, GUEST };

struct User {
    int id;
    @json "user_name"
    sstr_t name;
    Role role = USER;
    optional sstr_t email;
    double balance = 0.0;
    Address address;
    sstr_t tags[];
};

struct Address {
    sstr_t city;
    sstr_t country;
};
```

Validate your schema without generating files:

```bash
json-gen-c --validate-only -in demo.json-gen-c
```

## 3. Generate Standalone C Code

```bash
json-gen-c -in demo.json-gen-c -out gen
```

`json-gen-c` creates the output directory automatically and emits four completely self-contained C11 files (no external runtime dependencies, no `-lm` required):

- `gen/json.gen.h` / `gen/json.gen.c` — generated struct/enum types and marshal/unmarshal/copy/move functions.
- `gen/sstr.h` / `gen/sstr.c` — lightweight dynamic string library used by the generated code.

## 4. Use the Generated API

Create `main.c`:

```c
#include <stdio.h>
#include "json.gen.h"

int main(void) {
    struct User user;
    User_init(&user);  /* applies defaults: user.role == Role_USER */

    user.id = 7;
    user.name = sstr("Ada Lovelace");
    user.has_email = true;
    user.email = sstr("ada@example.com");
    user.balance = 42.5;
    user.address.city = sstr("London");
    user.address.country = sstr("UK");

    /* Serialize to pretty JSON */
    sstr_t payload = sstr_new();
    json_marshal_indent_User(&user, 2, 0, payload);
    printf("%s\n", sstr_cstr(payload));

    /* Deserialize with structured error reporting */
    struct User parsed;
    User_init(&parsed);
    struct json_error err;
    if (json_unmarshal_User_ex(payload, &parsed, &err) != 0) {
        fprintf(stderr, "JSON error at %d:%d: %s\n",
                err.line, err.col, err.message);
    } else {
        printf("Parsed user: %s (%s)\n",
               sstr_cstr(parsed.name), sstr_cstr(parsed.address.city));
    }

    sstr_free(payload);
    User_clear(&parsed);
    User_clear(&user);
    return 0;
}
```

Compile and run with any C11 compiler — only `-Igen` is needed:

```bash
cc -std=c11 -Wall -Wextra -Igen main.c gen/json.gen.c gen/sstr.c -o demo
./demo
```

## 5. Going Further

From the **exact same** `demo.json-gen-c` schema, you can generate binary formats, cross-language bindings, and CI compatibility checks:

```bash
# Binary serialization (MessagePack or CBOR RFC 8949)
json-gen-c --format msgpack -in demo.json-gen-c -out gen_mp
json-gen-c --format cbor    -in demo.json-gen-c -out gen_cb

# C++17 RAII wrapper (works with JSON, MessagePack, or CBOR)
json-gen-c --cpp-wrapper -in demo.json-gen-c -out gen_cpp

# Rust serde module / Go encoding/json package (no C files emitted)
json-gen-c --rust -in demo.json-gen-c -out gen_rs
json-gen-c --go --go-package demo -in demo.json-gen-c -out gen_go

# Detect breaking schema changes in CI
json-gen-c --check-compat demo_v1.json-gen-c demo_v2.json-gen-c

# Start the built-in LSP server (used by editors/vscode)
json-gen-c --lsp
```

## 6. Learn More

- [README.md](../README.md) — full feature reference and API guide.
- [example/](../example/) and [example/advanced/](../example/advanced/) — runnable schemas and C host programs.
- [BUILD_SYSTEM.md](../BUILD_SYSTEM.md) — integrating `json-gen-c` with Make, CMake, Meson, and pkg-config.
- [doc/schema-evolution.md](../doc/schema-evolution.md) — safe schema evolution and `--check-compat` rules.
- [Online API Reference](https://zltl.github.io/json-gen-c/) — Doxygen documentation.
