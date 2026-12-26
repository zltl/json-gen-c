# Benchmark Makefile for json-gen-c
include ../build.mk

.PHONY: all clean deps run plot

BENCH_PREFIX ?= $(abspath .deps/prefix)

BENCH_INCLUDE_FLAGS :=
BENCH_LINK_FLAGS :=

ifneq ($(wildcard $(BENCH_PREFIX)/include),)
BENCH_INCLUDE_FLAGS += -I$(BENCH_PREFIX)/include
endif

ifneq ($(wildcard $(BENCH_PREFIX)/lib),)
BENCH_LINK_FLAGS += -L$(BENCH_PREFIX)/lib -Wl,-rpath,$(BENCH_PREFIX)/lib
endif

# Benchmark build directory
BENCH_BUILD := $(BUILD_DIR)/benchmark
MP_GEN_DIR  := $(BENCH_BUILD)/gen_mp
CB_GEN_DIR  := $(BENCH_BUILD)/gen_cb

# Generated JSON files
GENERATED_SOURCES := json.gen.c sstr.c
GENERATED_OBJECTS := $(patsubst %.c,$(BENCH_BUILD)/%.o,$(GENERATED_SOURCES))

# Generated MessagePack & CBOR files (isolated directories to avoid sstr/header clashes)
MP_GEN_C   := $(MP_GEN_DIR)/msgpack.gen.c
MP_SSTR_C  := $(MP_GEN_DIR)/sstr.c
MP_GEN_OBJ := $(BENCH_BUILD)/msgpack.gen.o
MP_SSTR_OBJ := $(BENCH_BUILD)/mp_sstr.o

CB_GEN_C   := $(CB_GEN_DIR)/cbor.gen.c
CB_SSTR_C  := $(CB_GEN_DIR)/sstr.c
CB_GEN_OBJ := $(BENCH_BUILD)/cbor.gen.o
CB_SSTR_OBJ := $(BENCH_BUILD)/cb_sstr.o

# Benchmark sources and objects
BENCH_SOURCE := json_bench.cc
BENCH_OBJECT := $(BENCH_BUILD)/json_bench.o

# Separate TU sources (jansson/json-c conflict on json_object)
BENCH_JANSSON_SRC := bench_jansson.cc
BENCH_JANSSON_OBJ := $(BENCH_BUILD)/bench_jansson.o
BENCH_JSONC_SRC   := bench_jsonc.cc
BENCH_JSONC_OBJ   := $(BENCH_BUILD)/bench_jsonc.o

BENCH_MP_SRC := bench_msgpack.cc
BENCH_MP_OBJ := $(BENCH_BUILD)/bench_msgpack.o
BENCH_CB_SRC := bench_cbor.cc
BENCH_CB_OBJ := $(BENCH_BUILD)/bench_cbor.o

# Benchmark executables
BENCHMARK    := $(BENCH_BUILD)/json_bench
MP_BENCHMARK := $(BENCH_BUILD)/msgpack_bench
CB_BENCHMARK := $(BENCH_BUILD)/cbor_bench

#==============================================================================
# Build rules
#==============================================================================

all: $(BENCHMARK) $(MP_BENCHMARK) $(CB_BENCHMARK)

deps:
	@./bootstrap_deps.sh

# Generate JSON benchmark structures
json.gen.c sstr.c: structs.json-gen-c $(JSON_GEN_C)
	@echo "Generating JSON benchmark structures..."
	$(JSON_GEN_C) -in structs.json-gen-c -out .

# Generate MessagePack benchmark structures
$(MP_GEN_C) $(MP_SSTR_C): structs.json-gen-c $(JSON_GEN_C)
	@echo "Generating MessagePack benchmark structures..."
	@mkdir -p $(MP_GEN_DIR)
	$(JSON_GEN_C) --format msgpack -in structs.json-gen-c -out $(MP_GEN_DIR)

# Generate CBOR benchmark structures
$(CB_GEN_C) $(CB_SSTR_C): structs.json-gen-c $(JSON_GEN_C)
	@echo "Generating CBOR benchmark structures..."
	@mkdir -p $(CB_GEN_DIR)
	$(JSON_GEN_C) --format cbor -in structs.json-gen-c -out $(CB_GEN_DIR)

# Compile generated JSON files (standalone: no -I$(ROOT_DIR)/src)
$(foreach src,$(GENERATED_SOURCES),$(eval $(call compile-c,$(src),$(patsubst %.c,$(BENCH_BUILD)/%.o,$(src)),-I.)))

# Compile generated MessagePack & CBOR files (standalone)
$(eval $(call compile-c,$(MP_GEN_C),$(MP_GEN_OBJ),-I$(MP_GEN_DIR)))
$(eval $(call compile-c,$(MP_SSTR_C),$(MP_SSTR_OBJ),-I$(MP_GEN_DIR)))
$(eval $(call compile-c,$(CB_GEN_C),$(CB_GEN_OBJ),-I$(CB_GEN_DIR)))
$(eval $(call compile-c,$(CB_SSTR_C),$(CB_SSTR_OBJ),-I$(CB_GEN_DIR)))

# Compile benchmark sources
$(eval $(call compile-cxx,$(BENCH_SOURCE),$(BENCH_OBJECT),-I. $(BENCH_INCLUDE_FLAGS)))
$(eval $(call compile-cxx,$(BENCH_JANSSON_SRC),$(BENCH_JANSSON_OBJ),$(BENCH_INCLUDE_FLAGS)))
$(eval $(call compile-cxx,$(BENCH_JSONC_SRC),$(BENCH_JSONC_OBJ),$(BENCH_INCLUDE_FLAGS)))
$(eval $(call compile-cxx,$(BENCH_MP_SRC),$(BENCH_MP_OBJ),-I$(MP_GEN_DIR) $(BENCH_INCLUDE_FLAGS)))
$(eval $(call compile-cxx,$(BENCH_CB_SRC),$(BENCH_CB_OBJ),-I$(CB_GEN_DIR) $(BENCH_INCLUDE_FLAGS)))

# Header generation dependencies
$(BENCH_OBJECT): json.gen.c
$(BENCH_MP_OBJ): $(MP_GEN_C)
$(BENCH_CB_OBJ): $(CB_GEN_C)

# Link JSON benchmark executable
$(BENCHMARK): $(BENCH_OBJECT) $(BENCH_JANSSON_OBJ) $(BENCH_JSONC_OBJ) $(GENERATED_OBJECTS)
	@echo "Linking benchmark: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $(BENCH_LINK_FLAGS) $^ -o $@ -lbenchmark -lcjson -lyyjson -ljansson -ljson-c -lpthread

# Link MessagePack benchmark executable
$(MP_BENCHMARK): $(BENCH_MP_OBJ) $(MP_GEN_OBJ) $(MP_SSTR_OBJ)
	@echo "Linking benchmark: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $(BENCH_LINK_FLAGS) $^ -o $@ -lbenchmark -lpthread

# Link CBOR benchmark executable
$(CB_BENCHMARK): $(BENCH_CB_OBJ) $(CB_GEN_OBJ) $(CB_SSTR_OBJ)
	@echo "Linking benchmark: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $(BENCH_LINK_FLAGS) $^ -o $@ -lbenchmark -lpthread

#==============================================================================
# Run benchmark
#==============================================================================

run: $(BENCHMARK) $(MP_BENCHMARK) $(CB_BENCHMARK)
	@echo "Running JSON benchmark..."
	$(BENCHMARK) $(BENCH_FLAGS)
	@echo "Running MessagePack benchmark..."
	$(MP_BENCHMARK) $(BENCH_FLAGS)
	@echo "Running CBOR benchmark..."
	$(CB_BENCHMARK) $(BENCH_FLAGS)

plot: $(BENCHMARK) $(MP_BENCHMARK) $(CB_BENCHMARK)
	@echo "Running benchmarks and regenerating ../doc/benchmark_chart.png..."
	$(BENCHMARK) --benchmark_repetitions=5 --benchmark_min_time=0.3s --benchmark_report_aggregates_only=true --benchmark_out=$(BENCH_BUILD)/json.json --benchmark_out_format=json
	$(MP_BENCHMARK) --benchmark_repetitions=5 --benchmark_min_time=0.3s --benchmark_report_aggregates_only=true --benchmark_out=$(BENCH_BUILD)/msgpack.json --benchmark_out_format=json
	$(CB_BENCHMARK) --benchmark_repetitions=5 --benchmark_min_time=0.3s --benchmark_report_aggregates_only=true --benchmark_out=$(BENCH_BUILD)/cbor.json --benchmark_out_format=json
	python3 plot_benchmark.py --json $(BENCH_BUILD)/json.json --msgpack $(BENCH_BUILD)/msgpack.json --cbor $(BENCH_BUILD)/cbor.json --out ../doc/benchmark_chart.png --print-markdown

#==============================================================================
# Cleanup
#==============================================================================

clean:
	@echo "Cleaning benchmark artifacts..."
	rm -rf $(GENERATED_SOURCES) *.h
	rm -rf $(BENCH_BUILD)
