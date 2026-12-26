# Contributing to json-gen-c

Thanks for taking the time to improve `json-gen-c`! Whether you are fixing a bug, adding a language/format feature, tightening security, or improving documentation, your contributions are welcome.

## Development Setup

1. **Clone the repository**
   ```bash
   git clone https://github.com/zltl/json-gen-c.git
   cd json-gen-c
   ```

2. **Build**
   ```bash
   make -j$(nproc)
   ```

3. **Run tests**
   ```bash
   make test          # All C/C++ Google Test suites + standalone compile + LSP tests
   make test-all      # Above + Rust (cargo test) + Go (go test) codegen suites
   ```

4. **Run with AddressSanitizer + UBSan**
   ```bash
   JSON_SANITIZE=1 make clean
   JSON_SANITIZE=1 make -j$(nproc)
   ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 \
   UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
   JSON_SANITIZE=1 make test
   ```

5. **Verify alternative build systems & docs**
   ```bash
   make example && ./build/example/example && ./build/example/advanced/advanced
   cmake -S . -B build-cmake -DCMAKE_BUILD_TYPE=Release && cmake --build build-cmake -j$(nproc) && ctest --test-dir build-cmake --output-on-failure
   meson setup build-meson --buildtype=release && meson compile -C build-meson && meson test -C build-meson --print-errorlogs
   make doxygen
   ```

## Coding Guidelines

- **C11 with strict warnings**: Code must compile cleanly under `-std=c11 -Wall -Wextra -Werror` (and `-std=c++17 -Wall -Wextra -Werror` for generated C++ wrappers).
- **Standalone generated C runtime**: Generated code (`json.gen.{h,c}`, `msgpack.gen.{h,c}`, `cbor.gen.{h,c}`, `sstr.{h,c}`) must compile outside this repository with zero project headers, zero external dependencies, no `<malloc.h>`, and no `-lm` link requirement.
- **Safety first**: Validate buffer bounds without integer overflow, cap recursion/nesting depth on untrusted inputs, check every allocation, and ensure `_clear()` is idempotent.
- **Cross-platform compatibility**: Avoid Linux/GNU-only APIs in core parser/runtime code so Windows MSVC and MinGW CI jobs stay green.
- **Tests for every change**: Add regression tests when fixing bugs or adding features.

## Version Sync Checklist (Maintainers)

When bumping the release version, update all of these locations together:

- `build.mk` (`JSON_GEN_C_VERSION`)
- `CMakeLists.txt` (`project(... VERSION ...)`)
- `meson.build` (`version:`)
- `src/utils/sstr.h` (`SSTR_VERSION`)
- `doc/Doxyfile` (`PROJECT_NUMBER`)
- `doc/json-gen-c.1` (`.TH` header)
- `editors/vscode/package.json` & `editors/vscode/README.md`
- `packaging/homebrew/json-gen-c.rb`, `packaging/aur/PKGBUILD`, `packaging/debian/changelog`, `.github/workflows/packaging.yml`
- `CHANGELOG.md`

## Pull Request Checklist

- [ ] `make test` (and `JSON_SANITIZE=1 make test`) pass locally with zero warnings.
- [ ] Generated C code compiles standalone (`make -C test run-standalone`).
- [ ] CMake and Meson builds succeed if build files or source lists changed.
- [ ] New behavior is covered by tests and documented in `README.md` / `doc/` / `CHANGELOG.md`.

Thanks for helping `json-gen-c` grow!
