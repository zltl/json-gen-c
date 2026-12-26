# Benchmark Results

Comprehensive comparison of **json-gen-c v1.2.0** (JSON, Selective JSON, MessagePack, and CBOR) against five popular C/C++ JSON libraries.

![json-gen-c v1.2.0 Performance Benchmark](../doc/benchmark_chart.png)

## Environment

- **CPU**: 4x Intel Xeon @ 2.20 GHz (L1d 32 KiB, L2 256 KiB, L3 56 MiB)
- **Compiler**: GCC 13.3.0 with `-O2 -DNDEBUG`
- **OS**: Linux x86_64
- **Framework**: Google Benchmark (`--benchmark_repetitions=5`, reporting medians; CV < 2% on all steady-state workloads)

## Libraries Tested

| Library | Version | Language | Type |
|---------|---------|----------|------|
| [json-gen-c](https://github.com/zltl/json-gen-c) | 1.2.0 | C11 | Schema-first code generator (JSON + MessagePack + CBOR) |
| [yyjson](https://github.com/ibireme/yyjson) | latest | C | High-speed immutable/mutable DOM |
| [rapidjson](https://github.com/Tencent/rapidjson) | 1.1 | C++ | Template-optimized SAX/DOM |
| [cJSON](https://github.com/DaveGamble/cJSON) | 1.7.17 | C | Tree-based DOM |
| [json-c](https://github.com/json-c/json-c) | 0.17 | C | Tree-based DOM |
| [jansson](https://github.com/akheron/jansson) | 2.14 | C | Tree-based DOM |

### Methodology Notes

- **Unmarshal**: Every library parses the exact same static `BENCH_JSON_SCALAR`, `BENCH_JSON_NESTED`, and `BENCH_JSON_STRING_HEAVY` buffers, extracts every field (guarded with `benchmark::DoNotOptimize`), checks return codes, and frees per-iteration allocations.
- **Marshal**:
  - `json-gen-c` marshals a pre-populated typed C struct into a caller-reused `sstr_t` buffer (`sstr_clear()` per iteration), matching idiomatic production usage.
  - `cJSON*` measures only `cJSON_PrintUnformatted()` on a pre-built DOM tree (excluding DOM construction cost).
  - `rapidjson` streams fields directly through `Writer<StringBuffer>`.
  - `yyjson`, `json-c`, and `jansson` construct a DOM tree from field values and serialize it on each iteration.

## JSON Comparison (5-Run Medians)

### Marshal (Serialize to Compact JSON)

| Library | Scalar (6 fields, 103 B) | Nested (12 fields, 194 B) | String-Heavy (8 fields, 358 B) |
|---------|-------------------------:|--------------------------:|-------------------------------:|
| **yyjson** | 227 ns (450 MiB/s) | 362 ns (511 MiB/s) | 471 ns (725 MiB/s) |
| **rapidjson** | 394 ns (259 MiB/s) | 653 ns (283 MiB/s) | 1283 ns (266 MiB/s) |
| **★ json-gen-c** | **789 ns** (125 MiB/s) | **601 ns** (308 MiB/s) | **803 ns** (425 MiB/s) |
| cJSON* | 946 ns (104 MiB/s) | 980 ns (189 MiB/s) | 847 ns (403 MiB/s) |
| json-c | 2676 ns (38 MiB/s) | 3534 ns (52 MiB/s) | 2696 ns (128 MiB/s) |
| jansson | 2758 ns (37 MiB/s) | 4018 ns (46 MiB/s) | 3860 ns (88 MiB/s) |

### Unmarshal (Deserialize from JSON)

| Library | Scalar (6 fields) | Nested (12 fields) | String-Heavy (8 fields) |
|---------|------------------:|-------------------:|------------------------:|
| **yyjson** | 205 ns (498 MiB/s) | 291 ns (635 MiB/s) | 400 ns (853 MiB/s) |
| **rapidjson** | 756 ns (135 MiB/s) | 1152 ns (161 MiB/s) | 1522 ns (224 MiB/s) |
| **★ json-gen-c** | **861 ns** (119 MiB/s) | **1341 ns** (138 MiB/s) | **1437 ns** (238 MiB/s) |
| cJSON | 1290 ns (79 MiB/s) | 1992 ns (93 MiB/s) | 1714 ns (199 MiB/s) |
| json-c | 3191 ns (32 MiB/s) | 5126 ns (36 MiB/s) | 3875 ns (88 MiB/s) |
| jansson | 3408 ns (30 MiB/s) | 5999 ns (31 MiB/s) | 7955 ns (43 MiB/s) |

### Selective Unmarshal (`json_unmarshal_selected_*`)

Using bitmask-driven selective parsing with zero-copy raw-byte field skipping:

| Workload | Full Unmarshal | Selective Unmarshal | Speedup |
|----------|---------------:|--------------------:|--------:|
| Nested (2 of 12 fields: `name`, `age`) | 1341 ns | **830 ns** (223 MiB/s) | **1.62×** |
| String-Heavy (2 of 8 fields: `email`, `phone`) | 1437 ns | **1036 ns** (329 MiB/s) | **1.39×** |

### Array Throughput (64-Element `struct scalar` Array)

| Operation | 64-Element Array | Per Element | Throughput |
|-----------|-----------------:|------------:|-----------:|
| `json_marshal_array_scalar` | 49.0 µs | 766 ns | 130 MiB/s |
| `json_unmarshal_array_scalar` | 53.5 µs | 836 ns | 119 MiB/s |

## Multi-Format Benchmarks (Same Schema)

From the exact same `benchmark/structs.json-gen-c` schema, `json-gen-c` also generates binary MessagePack and CBOR (RFC 8949) codecs:

### Encode & Decode Latency (5-Run Medians)

| Workload | JSON Marshal / Unmarshal | MessagePack Pack / Unpack | CBOR Pack / Unpack |
|----------|-------------------------:|--------------------------:|-------------------:|
| **Scalar** (6 fields) | 789 ns / 861 ns | **226 ns / 126 ns** | **228 ns / 231 ns** |
| **Nested** (12 fields) | 601 ns / 1341 ns | **529 ns / 832 ns** | **538 ns / 1018 ns** |
| **String-Heavy** (8 fields) | 803 ns / 1437 ns | **475 ns / 589 ns** | **461 ns / 716 ns** |

### Serialized Wire Size

| Workload | JSON (compact) | MessagePack | CBOR (RFC 8949) |
|----------|---------------:|------------:|----------------:|
| **Scalar** (6 fields) | 103 B | **96 B** (-7%) | **96 B** (-7%) |
| **Nested** (12 fields) | 194 B | **148 B** (-24%) | **149 B** (-23%) |
| **String-Heavy** (8 fields) | 358 B | **328 B** (-8%) | **331 B** (-8%) |

## Key Takeaways

1. **Beats cJSON on all 6/6 JSON benchmarks**: 5–39% faster marshal and 16–33% faster unmarshal while generating strongly typed C structs with zero manual tree boilerplate.
2. **Competitive with RapidJSON**: beats `rapidjson` on Nested Marshal (601 vs 653 ns), String-Heavy Marshal (803 vs 1283 ns, 1.60×), String-Heavy Unmarshal (1437 vs 1522 ns), and Nested Selective Unmarshal (830 vs 1152 ns).
3. **2.7×–6.7× faster than `json-c` and `jansson`** across every benchmark.
4. **Zero-copy binary codecs**: switching a single CLI flag to `--format msgpack` speeds up scalar decoding by **6.8×** (126 ns — faster than `yyjson` JSON read at 205 ns!) and shrinks nested wire payloads by **24%**.

## Reproducing

### One-Command Reproduction (Debian/Ubuntu)

```bash
make benchmark-repro
```

This installs missing distro packages (`libcjson-dev`, `libjansson-dev`, `libjson-c-dev`, `rapidjson-dev`, `libbenchmark-dev`, `xxd`), clones and builds `yyjson` locally into `benchmark/.deps/prefix/` (gitignored), builds `json_bench`, `msgpack_bench`, and `cbor_bench` with `-O2 -DNDEBUG`, and runs all three suites.

### Custom Flags / Repetitions

```bash
make -C benchmark BENCH_PREFIX="$(pwd)/benchmark/.deps/prefix" \
    CFLAGS="-O2 -DNDEBUG" CXXFLAGS="-O2 -DNDEBUG"
./build/benchmark/json_bench    --benchmark_repetitions=5 --benchmark_report_aggregates_only=true
./build/benchmark/msgpack_bench --benchmark_repetitions=5 --benchmark_report_aggregates_only=true
./build/benchmark/cbor_bench    --benchmark_repetitions=5 --benchmark_report_aggregates_only=true
```
