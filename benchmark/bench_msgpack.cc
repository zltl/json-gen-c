/**
 * @file bench_msgpack.cc
 * @brief MessagePack pack/unpack benchmarks for json-gen-c.
 */

#include <benchmark/benchmark.h>
#include <cstring>

extern "C" {
#include "msgpack.gen.h"
}

static void set_sstr(sstr_t* field, const char* text) {
    if (*field) {
        sstr_clear(*field);
        sstr_append_cstr(*field, text);
    } else {
        *field = sstr(text);
    }
}

static void init_address(struct address* a, const char* street, const char* city,
                         const char* st, const char* zip) {
    address_init(a);
    set_sstr(&a->street, street);
    set_sstr(&a->city, city);
    set_sstr(&a->state, st);
    set_sstr(&a->zip, zip);
}

static void fill_scalar(struct scalar* o) {
    scalar_init(o);
    o->int_val1 = 1;
    o->int_val2 = 1;
    o->long_val = 2;
    o->double_val = 3.0;
    o->float_val = 4.0f;
    set_sstr(&o->sstr_val, "hello this is string");
}

static void fill_nested(struct nested* o) {
    nested_init(o);
    set_sstr(&o->name, "John Doe");
    o->age = 42;
    init_address(&o->home_addr, "123 Main St", "Springfield", "IL", "62701");
    init_address(&o->work_addr, "456 Oak Ave", "Chicago", "IL", "60601");
}

static void fill_string_heavy(struct string_heavy* o) {
    string_heavy_init(o);
    set_sstr(&o->first_name, "Alexander");
    set_sstr(&o->last_name, "Constantinovich");
    set_sstr(&o->email, "alexander.constantinovich@example.com");
    set_sstr(&o->phone, "+1-555-123-4567");
    set_sstr(&o->bio, "A software engineer with over 15 years of experience in "
                      "distributed systems and compiler design.");
    set_sstr(&o->website, "https://example.com/alexander");
    set_sstr(&o->company, "Acme Corporation International");
    set_sstr(&o->title, "Principal Software Engineer");
}

static void BM_jgenc_msgpack_pack_scalar(benchmark::State& s) {
    struct scalar o;
    fill_scalar(&o);
    sstr_t out = sstr_new();
    size_t t = 0, last_len = 0;
    for (auto _ : s) {
        int rc = msgpack_pack_scalar(&o, out);
        if (rc != 0) {
            s.SkipWithError("msgpack_pack_scalar failed");
            break;
        }
        last_len = sstr_length(out);
        benchmark::DoNotOptimize(sstr_cstr(out));
        t += last_len;
        sstr_clear(out);
    }
    s.SetBytesProcessed((int64_t)t);
    s.counters["payload_bytes"] = (double)last_len;
    sstr_free(out);
    scalar_clear(&o);
}

static void BM_jgenc_msgpack_unpack_scalar(benchmark::State& s) {
    struct scalar seed;
    fill_scalar(&seed);
    sstr_t bin = sstr_new();
    msgpack_pack_scalar(&seed, bin);
    scalar_clear(&seed);

    const unsigned char* data = (const unsigned char*)sstr_cstr(bin);
    size_t len = sstr_length(bin);
    struct scalar o;
    scalar_init(&o);
    size_t t = 0;
    for (auto _ : s) {
        scalar_clear(&o);
        scalar_init(&o);
        int rc = msgpack_unpack_scalar(data, len, &o);
        if (rc != 0) {
            s.SkipWithError("msgpack_unpack_scalar failed");
            break;
        }
        benchmark::DoNotOptimize(o.int_val1);
        benchmark::DoNotOptimize(o.sstr_val);
        t += len;
    }
    s.SetBytesProcessed((int64_t)t);
    s.counters["payload_bytes"] = (double)len;
    scalar_clear(&o);
    sstr_free(bin);
}

static void BM_jgenc_msgpack_pack_nested(benchmark::State& s) {
    struct nested o;
    fill_nested(&o);
    sstr_t out = sstr_new();
    size_t t = 0, last_len = 0;
    for (auto _ : s) {
        int rc = msgpack_pack_nested(&o, out);
        if (rc != 0) {
            s.SkipWithError("msgpack_pack_nested failed");
            break;
        }
        last_len = sstr_length(out);
        benchmark::DoNotOptimize(sstr_cstr(out));
        t += last_len;
        sstr_clear(out);
    }
    s.SetBytesProcessed((int64_t)t);
    s.counters["payload_bytes"] = (double)last_len;
    sstr_free(out);
    nested_clear(&o);
}

static void BM_jgenc_msgpack_unpack_nested(benchmark::State& s) {
    struct nested seed;
    fill_nested(&seed);
    sstr_t bin = sstr_new();
    msgpack_pack_nested(&seed, bin);
    nested_clear(&seed);

    const unsigned char* data = (const unsigned char*)sstr_cstr(bin);
    size_t len = sstr_length(bin);
    struct nested o;
    nested_init(&o);
    size_t t = 0;
    for (auto _ : s) {
        nested_clear(&o);
        nested_init(&o);
        int rc = msgpack_unpack_nested(data, len, &o);
        if (rc != 0) {
            s.SkipWithError("msgpack_unpack_nested failed");
            break;
        }
        benchmark::DoNotOptimize(o.name);
        benchmark::DoNotOptimize(o.work_addr.zip);
        t += len;
    }
    s.SetBytesProcessed((int64_t)t);
    s.counters["payload_bytes"] = (double)len;
    nested_clear(&o);
    sstr_free(bin);
}

static void BM_jgenc_msgpack_pack_string_heavy(benchmark::State& s) {
    struct string_heavy o;
    fill_string_heavy(&o);
    sstr_t out = sstr_new();
    size_t t = 0, last_len = 0;
    for (auto _ : s) {
        int rc = msgpack_pack_string_heavy(&o, out);
        if (rc != 0) {
            s.SkipWithError("msgpack_pack_string_heavy failed");
            break;
        }
        last_len = sstr_length(out);
        benchmark::DoNotOptimize(sstr_cstr(out));
        t += last_len;
        sstr_clear(out);
    }
    s.SetBytesProcessed((int64_t)t);
    s.counters["payload_bytes"] = (double)last_len;
    sstr_free(out);
    string_heavy_clear(&o);
}

static void BM_jgenc_msgpack_unpack_string_heavy(benchmark::State& s) {
    struct string_heavy seed;
    fill_string_heavy(&seed);
    sstr_t bin = sstr_new();
    msgpack_pack_string_heavy(&seed, bin);
    string_heavy_clear(&seed);

    const unsigned char* data = (const unsigned char*)sstr_cstr(bin);
    size_t len = sstr_length(bin);
    struct string_heavy o;
    string_heavy_init(&o);
    size_t t = 0;
    for (auto _ : s) {
        string_heavy_clear(&o);
        string_heavy_init(&o);
        int rc = msgpack_unpack_string_heavy(data, len, &o);
        if (rc != 0) {
            s.SkipWithError("msgpack_unpack_string_heavy failed");
            break;
        }
        benchmark::DoNotOptimize(o.email);
        benchmark::DoNotOptimize(o.title);
        t += len;
    }
    s.SetBytesProcessed((int64_t)t);
    s.counters["payload_bytes"] = (double)len;
    string_heavy_clear(&o);
    sstr_free(bin);
}

BENCHMARK(BM_jgenc_msgpack_pack_scalar);
BENCHMARK(BM_jgenc_msgpack_unpack_scalar);
BENCHMARK(BM_jgenc_msgpack_pack_nested);
BENCHMARK(BM_jgenc_msgpack_unpack_nested);
BENCHMARK(BM_jgenc_msgpack_pack_string_heavy);
BENCHMARK(BM_jgenc_msgpack_unpack_string_heavy);

BENCHMARK_MAIN();
