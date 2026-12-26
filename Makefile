# Modern Makefile for json-gen-c
# Includes common build configuration
include build.mk

.PHONY: all libs clean example benchmark benchmark-deps benchmark-repro benchmark-plot install uninstall test test-all doxygen fuzz debug sanitize show-config
.DEFAULT_GOAL := all

# Installation directories (standard DESTDIR + PREFIX pattern)
PREFIX ?= /usr/local
DESTDIR ?=
BENCH_PREFIX ?= $(ROOT_DIR)/benchmark/.deps/prefix
BENCH_OPT_FLAGS ?= -O2 -DNDEBUG

#==============================================================================
# Source file definitions
#==============================================================================

# Utils library sources
UTILS_SOURCES := $(wildcard src/utils/*.c)
UTILS_OBJECTS := $(patsubst src/utils/%.c,$(BUILD_DIR)/obj/utils/%.o,$(UTILS_SOURCES))

# Struct library sources
STRUCT_SOURCES := $(wildcard src/struct/*.c) $(wildcard src/compat/*.c)
STRUCT_OBJECTS := $(patsubst src/%.c,$(BUILD_DIR)/obj/%.o,$(STRUCT_SOURCES))

# Gencode library sources
GENCODE_SOURCES := $(wildcard src/gencode/*.c)
GENCODE_OBJECTS := $(patsubst src/gencode/%.c,$(BUILD_DIR)/obj/gencode/%.o,$(GENCODE_SOURCES))

# Main executable sources
MAIN_SOURCES := src/main/main.c
MAIN_OBJECTS := $(patsubst src/main/%.c,$(BUILD_DIR)/obj/main/%.o,$(MAIN_SOURCES))

# LSP library sources
LSP_SOURCES := $(wildcard src/lsp/*.c)
LSP_OBJECTS := $(patsubst src/lsp/%.c,$(BUILD_DIR)/obj/lsp/%.o,$(LSP_SOURCES))

ALL_OBJECTS := $(UTILS_OBJECTS) $(STRUCT_OBJECTS) $(GENCODE_OBJECTS) $(MAIN_OBJECTS) $(LSP_OBJECTS)
ALL_DEPS := $(ALL_OBJECTS:.o=.d)

# Extra code generation for gencode
GENCODE_EXTRA := $(BUILD_DIR)/obj/gencode/extra_codes.inc
GENCODE_MSGPACK_EXTRA := $(BUILD_DIR)/obj/gencode/extra_codes_msgpack.inc
GENCODE_CBOR_EXTRA := $(BUILD_DIR)/obj/gencode/extra_codes_cbor.inc
MAIN_EXTRA := $(BUILD_DIR)/obj/main/extra_codes_sstr.inc

#==============================================================================
# Build rules
#==============================================================================

all: $(JSON_GEN_C)

# Libraries
libs: $(ALL_LIBS)

# Generate compilation rules for all source files
$(foreach src,$(UTILS_SOURCES),$(eval $(call compile-c,$(src),$(patsubst src/utils/%.c,$(BUILD_DIR)/obj/utils/%.o,$(src)))))
$(foreach src,$(STRUCT_SOURCES),$(eval $(call compile-c,$(src),$(patsubst src/%.c,$(BUILD_DIR)/obj/%.o,$(src)))))

# Special rule for main (needs extra include)
$(foreach src,$(MAIN_SOURCES),$(eval $(call compile-c,$(src),$(patsubst src/main/%.c,$(BUILD_DIR)/obj/main/%.o,$(src)),-I$(BUILD_DIR)/obj/main)))

# Special rule for gencode (needs extra include)
$(foreach src,$(GENCODE_SOURCES),$(eval $(call compile-c,$(src),$(patsubst src/gencode/%.c,$(BUILD_DIR)/obj/gencode/%.o,$(src)),-I$(BUILD_DIR)/obj/gencode)))

# LSP sources
$(foreach src,$(LSP_SOURCES),$(eval $(call compile-c,$(src),$(patsubst src/lsp/%.c,$(BUILD_DIR)/obj/lsp/%.o,$(src)))))

# Generate extra codes for gencode
$(GENCODE_EXTRA): src/gencode/codes/json_parse.c src/gencode/codes/json_parse.h
	@echo "Generating extra codes: $@"
	@mkdir -p $(dir $@)
	cd src/gencode/codes && xxd -i json_parse.c > $(abspath $@)
	cd src/gencode/codes && xxd -i json_parse.h >> $(abspath $@)

# Generate extra codes for msgpack codec
$(GENCODE_MSGPACK_EXTRA): src/gencode/codes/msgpack_codec.c src/gencode/codes/msgpack_codec.h
	@echo "Generating msgpack extra codes: $@"
	@mkdir -p $(dir $@)
	cd src/gencode/codes && xxd -i msgpack_codec.c > $(abspath $@)
	cd src/gencode/codes && xxd -i msgpack_codec.h >> $(abspath $@)

# Generate extra codes for cbor codec
$(GENCODE_CBOR_EXTRA): src/gencode/codes/cbor_codec.c src/gencode/codes/cbor_codec.h
	@echo "Generating cbor extra codes: $@"
	@mkdir -p $(dir $@)
	cd src/gencode/codes && xxd -i cbor_codec.c > $(abspath $@)
	cd src/gencode/codes && xxd -i cbor_codec.h >> $(abspath $@)

# Generate extra codes for main (sstr utilities)
$(MAIN_EXTRA): src/utils/sstr.c src/utils/sstr.h
	@echo "Generating sstr extra codes: $@"
	@mkdir -p $(dir $@)
	cd src/utils && xxd -i sstr.c > $(abspath $@)
	cd src/utils && xxd -i sstr.h >> $(abspath $@)

# Create libraries
$(eval $(call create-lib,$(UTILS_LIB),$(UTILS_OBJECTS)))
$(eval $(call create-lib,$(STRUCT_LIB),$(STRUCT_OBJECTS)))
$(eval $(call create-lib,$(GENCODE_LIB),$(GENCODE_OBJECTS)))
$(eval $(call create-lib,$(LSP_LIB),$(LSP_OBJECTS)))

# Gencode library depends on extra codes
$(GENCODE_OBJECTS): $(GENCODE_EXTRA) $(GENCODE_MSGPACK_EXTRA) $(GENCODE_CBOR_EXTRA)

# Main objects depend on extra codes
$(MAIN_OBJECTS): $(MAIN_EXTRA)

# Main executable
$(eval $(call link-exe,$(JSON_GEN_C),$(MAIN_OBJECTS),$(GENCODE_LIB) $(STRUCT_LIB) $(LSP_LIB) $(UTILS_LIB)))

# Include auto-generated header dependency files
-include $(ALL_DEPS)

#==============================================================================
# Subdirectory targets
#==============================================================================

example: $(JSON_GEN_C)
	@echo "Building examples..."
	$(MAKE) -C example
	$(MAKE) -C example/advanced

benchmark: $(JSON_GEN_C)
	@echo "Building benchmark..."
	$(MAKE) -C benchmark

benchmark-deps:
	@echo "Preparing benchmark dependencies..."
	@./benchmark/bootstrap_deps.sh

benchmark-repro: benchmark-deps
	@echo "Building benchmark suite with release-style flags..."
	$(MAKE) $(JSON_GEN_C)
	$(MAKE) -C benchmark BENCH_PREFIX="$(BENCH_PREFIX)" CFLAGS="$(BENCH_OPT_FLAGS)" CXXFLAGS="$(BENCH_OPT_FLAGS)"
	@echo "Running benchmark suite..."
	$(MAKE) -C benchmark run BENCH_PREFIX="$(BENCH_PREFIX)" CFLAGS="$(BENCH_OPT_FLAGS)" CXXFLAGS="$(BENCH_OPT_FLAGS)"

benchmark-plot: benchmark-deps
	@echo "Building benchmark suite and regenerating doc/benchmark_chart.png..."
	$(MAKE) $(JSON_GEN_C)
	$(MAKE) -C benchmark plot BENCH_PREFIX="$(BENCH_PREFIX)" CFLAGS="$(BENCH_OPT_FLAGS)" CXXFLAGS="$(BENCH_OPT_FLAGS)"

test: $(JSON_GEN_C)
	@echo "Building and running tests..."
	$(MAKE) -C test run

test-all: $(JSON_GEN_C)
	@echo "Building and running full test matrix (C/C++/LSP/Rust/Go/standalone)..."
	$(MAKE) -C test run run-rust run-go

fuzz: $(JSON_GEN_C)
	@echo "Building fuzz harnesses..."
	$(MAKE) -C fuzz all

#==============================================================================
# Installation and cleanup
#==============================================================================

install: $(JSON_GEN_C)
	@echo "Installing json-gen-c to $(DESTDIR)$(PREFIX)..."
	@mkdir -p $(DESTDIR)$(PREFIX)/bin
	@mkdir -p $(DESTDIR)$(PREFIX)/share/man/man1
	@cp -f $(JSON_GEN_C) $(DESTDIR)$(PREFIX)/bin/json-gen-c
	@cp -f doc/json-gen-c.1 $(DESTDIR)$(PREFIX)/share/man/man1/
	@gzip -f $(DESTDIR)$(PREFIX)/share/man/man1/json-gen-c.1
	@echo "Installed json-gen-c to $(DESTDIR)$(PREFIX)"

uninstall:
	@echo "Uninstalling json-gen-c from $(DESTDIR)$(PREFIX)..."
	@rm -f $(DESTDIR)$(PREFIX)/bin/json-gen-c
	@rm -f $(DESTDIR)$(PREFIX)/share/man/man1/json-gen-c.1.gz
	@echo "Removed json-gen-c from $(DESTDIR)$(PREFIX)"

clean:
	@echo "Cleaning build artifacts..."
	rm -rf $(BUILD_DIR)
	$(MAKE) clean -C example
	$(MAKE) clean -C example/advanced
	$(MAKE) clean -C benchmark
	$(MAKE) clean -C test
	$(MAKE) clean -C fuzz

#==============================================================================
# Documentation
#==============================================================================

doxygen:
	@echo "Generating documentation..."
	@if [ ! -d $(BUILD_DIR)/doxygen-awesome-css ]; then \
		mkdir -p $(BUILD_DIR); \
		git clone --depth=1 https://github.com/jothepro/doxygen-awesome-css.git $(BUILD_DIR)/doxygen-awesome-css; \
	fi
	doxygen doc/Doxyfile

#==============================================================================
# Debug targets
#==============================================================================

debug: JSON_DEBUG=1
debug: all

sanitize: JSON_SANITIZE=1
sanitize: all

# Show build configuration
show-config:
	@echo "Build Configuration:"
	@echo "  VERSION: $(JSON_GEN_C_VERSION)"
	@echo "  ROOT_DIR: $(ROOT_DIR)"
	@echo "  BUILD_DIR: $(BUILD_DIR)"
	@echo "  CC: $(CC)"
	@echo "  CXX: $(CXX)"
	@echo "  CFLAGS: $(CFLAGS)"
	@echo "  CXXFLAGS: $(CXXFLAGS)"
	@echo "  JSON_DEBUG: $(JSON_DEBUG)"
	@echo "  JSON_SANITIZE: $(JSON_SANITIZE)"
