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
| **yyjson** | 221 ns (462 MiB/s) | 336 ns (550 MiB/s) | 472 ns (724 MiB/s) |
| **rapidjson** | 385 ns (265 MiB/s) | 650 ns (284 MiB/s) | 1270 ns (269 MiB/s) |
| **★ json-gen-c** | **790 ns** (124 MiB/s) | **606 ns** (305 MiB/s) | **805 ns** (424 MiB/s) |
| cJSON* | 968 ns (102 MiB/s) | 1007 ns (184 MiB/s) | 845 ns (404 MiB/s) |
| json-c | 2605 ns (39 MiB/s) | 3438 ns (54 MiB/s) | 2546 ns (135 MiB/s) |
| jansson | 2750 ns (37 MiB/s) | 3991 ns (46 MiB/s) | 3797 ns (90 MiB/s) |

### Unmarshal (Deserialize from JSON)

| Library | Scalar (6 fields) | Nested (12 fields) | String-Heavy (8 fields) |
|---------|------------------:|-------------------:|------------------------:|
| **yyjson** | 201 ns (508 MiB/s) | 286 ns (648 MiB/s) | 405 ns (843 MiB/s) |
| **rapidjson** | 752 ns (136 MiB/s) | 1139 ns (162 MiB/s) | 1545 ns (221 MiB/s) |
| **★ json-gen-c** | **902 ns** (113 MiB/s) | **1340 ns** (138 MiB/s) | **1441 ns** (237 MiB/s) |
| cJSON | 1282 ns (80 MiB/s) | 1978 ns (94 MiB/s) | 1712 ns (199 MiB/s) |
| json-c | 3161 ns (32 MiB/s) | 4975 ns (37 MiB/s) | 3869 ns (88 MiB/s) |
| jansson | 3394 ns (30 MiB/s) | 5946 ns (31 MiB/s) | 7901 ns (43 MiB/s) |

### Selective Unmarshal (`json_unmarshal_selected_*`)

Using bitmask-driven selective parsing with zero-copy raw-byte field skipping:

| Workload | Full Unmarshal | Selective Unmarshal | Speedup |
|----------|---------------:|--------------------:|--------:|
| Nested (2 of 12 fields: `name`, `age`) | 1340 ns | **831 ns** (223 MiB/s) | **1.61×** |
| String-Heavy (2 of 8 fields: `email`, `phone`) | 1441 ns | **1051 ns** (325 MiB/s) | **1.37×** |

### Array Throughput (64-Element `struct scalar` Array)

| Operation | 64-Element Array | Per Element | Throughput |
|-----------|-----------------:|------------:|-----------:|
| `json_marshal_array_scalar` | 49.5 µs | 773 ns | 128 MiB/s |
| `json_unmarshal_array_scalar` | 54.5 µs | 852 ns | 117 MiB/s |

## Multi-Format Benchmarks (Same Schema)

From the exact same `benchmark/structs.json-gen-c` schema, `json-gen-c` also generates binary MessagePack and CBOR (RFC 8949) codecs:

### Encode & Decode Latency (5-Run Medians)

| Workload | JSON Marshal / Unmarshal | MessagePack Pack / Unpack | CBOR Pack / Unpack |
|----------|-------------------------:|--------------------------:|-------------------:|
| **Scalar** (6 fields) | 790 ns / 902 ns | **223 ns / 124 ns** | **227 ns / 228 ns** |
| **Nested** (12 fields) | 606 ns / 1340 ns | **521 ns / 819 ns** | **539 ns / 1017 ns** |
| **String-Heavy** (8 fields) | 805 ns / 1441 ns | **437 ns / 588 ns** | **469 ns / 717 ns** |

### Serialized Wire Size

| Workload | JSON (compact) | MessagePack | CBOR (RFC 8949) |
|----------|---------------:|------------:|----------------:|
| **Scalar** (6 fields) | 103 B | **96 B** (-7%) | **96 B** (-7%) |
| **Nested** (12 fields) | 194 B | **148 B** (-24%) | **149 B** (-23%) |
| **String-Heavy** (8 fields) | 358 B | **328 B** (-8%) | **331 B** (-8%) |

## Key Takeaways

1. **Beats cJSON on all 6/6 JSON benchmarks**: 5–40% faster marshal and 16–32% faster unmarshal while generating strongly typed C structs with zero manual tree boilerplate.
2. **Competitive with RapidJSON**: beats `rapidjson` on Nested Marshal (606 vs 650 ns), String-Heavy Marshal (805 vs 1270 ns, 1.58×), String-Heavy Unmarshal (1441 vs 1545 ns), and Nested Selective Unmarshal (831 vs 1139 ns).
3. **2.7×–6.6× faster than `json-c` and `jansson`** across every benchmark.
4. **Zero-copy binary codecs**: switching a single CLI flag to `--format msgpack` speeds up scalar decoding by **7.3×** (124 ns — faster than `yyjson` JSON read at 201 ns!) and shrinks nested wire payloads by **24%**.

## Reproducing

### One-Command Reproduction & Chart Generation (Debian/Ubuntu)

```bash
make benchmark-repro   # build and run all 3 benchmark suites
make benchmark-plot    # run with 5 repetitions and regenerate doc/benchmark_chart.png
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
