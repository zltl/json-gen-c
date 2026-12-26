# Build System

`json-gen-c` supports three first-class build systems: **GNU Make** (primary), **CMake**, and **Meson**.
All three compile the full generator (JSON, MessagePack, CBOR, C++17, Rust, Go, schema compatibility checker, and LSP server) and install identical artifacts.

## GNU Make (Default)

```bash
make -j$(nproc)
sudo make install        # installs to /usr/local by default (supports DESTDIR & PREFIX)
```

Pass `RELEASE=1` for an optimized `-O2 -DNDEBUG` compiler build. Header dependencies (`-MMD -MP`) are tracked automatically.

### Useful Targets

| Target | Description |
|--------|-------------|
| `make` | Build the `json-gen-c` binary (`build/bin/json-gen-c`) |
| `make test` | Build and run all C/C++ Google Test suites, standalone compile check, and LSP tests |
| `make test-all` | Run `make test` plus Rust (`cargo test`) and Go (`go test`) codegen suites |
| `make example` | Build both `example/` and `example/advanced/` |
| `make benchmark` | Build JSON, MessagePack, and CBOR benchmark binaries |
| `make benchmark-repro` | Install deps + build `yyjson` + run release benchmarks (`-O2 -DNDEBUG`) |
| `make benchmark-plot` | Run benchmarks (5 repetitions) and regenerate `doc/benchmark_chart.png` |
| `make debug` | Debug build (`-O0 -g -DDEBUG`) |
| `make sanitize` | AddressSanitizer + UndefinedBehaviorSanitizer build (`JSON_SANITIZE=1`) |
| `make fuzz` | Build Clang libFuzzer harnesses under `fuzz/` |
| `make doxygen` | Generate HTML documentation under `build/doc/html/` |
| `make install` / `uninstall` | Install/remove binary and gzipped man page |
| `make clean` | Remove all build artifacts across root, examples, tests, benchmarks, and fuzz |
| `make show-config` | Print active compiler, version, and build flags |

## CMake

Requires CMake 3.16+. Uses `xxd` on Unix when available, and automatically falls back to the built-in pure-CMake `cmake/xxd.cmake` generator (zero extra tools required on Windows).

### Building and Testing

```bash
cmake -S . -B build-cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-cmake -j$(nproc)
ctest --test-dir build-cmake --output-on-failure
```

Multi-config generators (Visual Studio / MSVC):

```cmd
cmake -S . -B build-msvc
cmake --build build-msvc --config Release
ctest --test-dir build-msvc -C Release --output-on-failure
```

Windows MinGW (MSYS2):

```bash
cmake -S . -B build-mingw -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-mingw
ctest --test-dir build-mingw --output-on-failure
```

Optional CMake options:

- `-DJSON_GEN_C_DEBUG=ON` — enable debug flags and `-DDEBUG`
- `-DJSON_GEN_C_SANITIZE=ON` — enable ASan/UBSan (GCC/Clang)
- `-DJSON_GEN_C_BUILD_TESTS=OFF` — skip registering CTest targets

### Installing

```bash
sudo cmake --install build-cmake
# Or install to a custom prefix:
cmake --install build-cmake --prefix /opt/json-gen-c
```

Installed files:

| File | Location |
|------|----------|
| `json-gen-c` | `<prefix>/bin/` |
| `json-gen-c.1` | `<prefix>/share/man/man1/` |
| CMake package config + macro | `<prefix>/lib/cmake/JsonGenC/` |
| pkg-config metadata | `<prefix>/lib/pkgconfig/json-gen-c.pc` |

### Using from a Downstream CMake Project

Define your target first, then invoke `json_gen_c_generate()`:

```cmake
find_package(JsonGenC REQUIRED)

add_executable(my_app main.c)

# Generate standalone C code (JSON by default; supports FORMAT msgpack|cbor and CPP_WRAPPER)
json_gen_c_generate(
    TARGET my_app
    SCHEMA ${CMAKE_CURRENT_SOURCE_DIR}/structs.json-gen-c
    OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated
    # FORMAT json          # optional: json (default), msgpack, or cbor
    # CPP_WRAPPER          # optional: also generate json_gen_c.gen.hpp
)
```

`json_gen_c_generate()`:
- Creates `OUTPUT_DIR` automatically at build time.
- Runs `json-gen-c` whenever the schema changes.
- Adds the generated `.c`/`.h` (and `.hpp` when `CPP_WRAPPER` is set) sources and `OUTPUT_DIR` include path to `TARGET`.

### pkg-config

After installation via CMake or Meson:

```bash
pkg-config --modversion json-gen-c          # prints 1.2.0
pkg-config --variable=generator json-gen-c  # prints full path to json-gen-c
```

Example Makefile integration:

```makefile
JSON_GEN_C := $(shell pkg-config --variable=generator json-gen-c)
gen/json.gen.c gen/sstr.c: structs.json-gen-c
	$(JSON_GEN_C) -in $< -out gen
```

## Meson

Requires Meson 0.56+ and `xxd`.

```bash
meson setup build-meson --buildtype=release
meson compile -C build-meson
meson test -C build-meson --print-errorlogs
sudo meson install -C build-meson
```

Installs the `json-gen-c` binary, man page (`json-gen-c.1`), and `json-gen-c.pc` pkg-config file.

## Requirements Summary

| Component | Requirements |
|-----------|--------------|
| Building `json-gen-c` | C11 compiler (GCC / Clang / MSVC), `xxd` (Unix) or CMake's built-in `cmake/xxd.cmake` |
| Compiling generated C code | **Any C11 compiler only** — zero external libraries, zero `-lm` |
| Running C/C++ unit tests (`make test`) | C++17 compiler, Google Test (`libgtest-dev`), Python 3 (for LSP tests) |
| Running cross-language tests (`make test-all`) | Rust (`cargo`) and Go 1.21+ (`go`) |
| Running fuzz harnesses (`make -C fuzz`) | Clang with libFuzzer |
