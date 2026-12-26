# Test Makefile for json-gen-c
include ../build.mk

.PHONY: all clean run run-bugfix run-lsp run-rust run-go run-standalone run-unit run-enhanced run-empty-array run-comprehensive run-nested run-performance run-diagnostic run-copy-move

# Test build directory
TEST_BUILD := $(BUILD_DIR)/test
GEN_MP_DIR := $(TEST_BUILD)/gen_mp
GEN_CB_DIR := $(TEST_BUILD)/gen_cb

# Test source files
TEST_SOURCES := simple_test.cc struct_test.cc enhanced_test.cc empty_array_bugfix_test.cc comprehensive_test.cc nested_struct_test.cc performance_test.cc hash_map_test.cc enum_test.cc fixed_array_test.cc map_test.cc optional_test.cc precise_int_test.cc diagnostic_test.cc alias_test.cc default_value_test.cc allocator_test.cc oneof_test.cc copy_move_test.cc edge_case_test.cc selective_parse_test.cc compat_check_test.cc cpp_wrapper_test.cc
TEST_OBJECTS := $(patsubst %.cc,$(TEST_BUILD)/%.o,$(TEST_SOURCES))

# Generated files
GENERATED_SOURCES := json.gen.c sstr.c
GENERATED_OBJECTS := $(patsubst %.c,$(TEST_BUILD)/%.o,$(GENERATED_SOURCES))

# MessagePack & CBOR generated files (isolated directories avoid -j races on sstr.{c,h})
MSGPACK_GEN_C := $(GEN_MP_DIR)/msgpack.gen.c
MSGPACK_GEN_O := $(TEST_BUILD)/msgpack.gen.o
CBOR_GEN_C := $(GEN_CB_DIR)/cbor.gen.c
CBOR_GEN_O := $(TEST_BUILD)/cbor.gen.o

# Test executables
UNIT_TEST := $(TEST_BUILD)/unit_test
ENHANCED_TEST := $(TEST_BUILD)/enhanced_test
EMPTY_ARRAY_TEST := $(TEST_BUILD)/empty_array_test
COMPREHENSIVE_TEST := $(TEST_BUILD)/comprehensive_test
NESTED_STRUCT_TEST := $(TEST_BUILD)/nested_struct_test
PERFORMANCE_TEST := $(TEST_BUILD)/performance_test
HASH_MAP_TEST := $(TEST_BUILD)/hash_map_test
ENUM_TEST := $(TEST_BUILD)/enum_test
FIXED_ARRAY_TEST := $(TEST_BUILD)/fixed_array_test
MAP_TEST := $(TEST_BUILD)/map_test
OPTIONAL_TEST := $(TEST_BUILD)/optional_test
PRECISE_INT_TEST := $(TEST_BUILD)/precise_int_test
DIAGNOSTIC_TEST := $(TEST_BUILD)/diagnostic_test
ALIAS_TEST := $(TEST_BUILD)/alias_test
DEFAULT_VALUE_TEST := $(TEST_BUILD)/default_value_test
ALLOCATOR_TEST := $(TEST_BUILD)/allocator_test
ONEOF_TEST := $(TEST_BUILD)/oneof_test
COPY_MOVE_TEST := $(TEST_BUILD)/copy_move_test
EDGE_CASE_TEST := $(TEST_BUILD)/edge_case_test
SELECTIVE_PARSE_TEST := $(TEST_BUILD)/selective_parse_test
COMPAT_CHECK_TEST := $(TEST_BUILD)/compat_check_test
MSGPACK_TEST := $(TEST_BUILD)/msgpack_test
CBOR_TEST := $(TEST_BUILD)/cbor_test
CPP_WRAPPER_TEST := $(TEST_BUILD)/cpp_wrapper_test

ALL_TESTS := $(UNIT_TEST) $(ENHANCED_TEST) $(EMPTY_ARRAY_TEST) $(COMPREHENSIVE_TEST) $(NESTED_STRUCT_TEST) $(PERFORMANCE_TEST) $(HASH_MAP_TEST) $(ENUM_TEST) $(FIXED_ARRAY_TEST) $(MAP_TEST) $(OPTIONAL_TEST) $(PRECISE_INT_TEST) $(DIAGNOSTIC_TEST) $(ALIAS_TEST) $(DEFAULT_VALUE_TEST) $(ALLOCATOR_TEST) $(ONEOF_TEST) $(COPY_MOVE_TEST) $(EDGE_CASE_TEST) $(SELECTIVE_PARSE_TEST) $(COMPAT_CHECK_TEST) $(MSGPACK_TEST) $(CBOR_TEST) $(CPP_WRAPPER_TEST)

#==============================================================================
# Build rules
#==============================================================================

all: $(ALL_TESTS)

# Generate JSON test structures + C++ wrapper in one atomic command
json.gen.c json.gen.h sstr.c sstr.h json_gen_c.gen.hpp: test.json-gen-c $(JSON_GEN_C)
	@echo "Generating test structures and C++ wrapper..."
	$(JSON_GEN_C) --cpp-wrapper -in test.json-gen-c -out .

# Generate MessagePack test structures in isolated directory
$(MSGPACK_GEN_C): msgpack_test_schema.json-gen-c $(JSON_GEN_C)
	@echo "Generating msgpack test structures..."
	@mkdir -p $(GEN_MP_DIR)
	$(JSON_GEN_C) --format msgpack -in msgpack_test_schema.json-gen-c -out $(GEN_MP_DIR)

# Generate CBOR test structures in isolated directory
$(CBOR_GEN_C): cbor_test_schema.json-gen-c $(JSON_GEN_C)
	@echo "Generating cbor test structures..."
	@mkdir -p $(GEN_CB_DIR)
	$(JSON_GEN_C) --format cbor -in cbor_test_schema.json-gen-c -out $(GEN_CB_DIR)

# Compile generated C files
$(foreach src,$(GENERATED_SOURCES),$(eval $(call compile-c,$(src),$(patsubst %.c,$(TEST_BUILD)/%.o,$(src)),-I.)))
$(eval $(call compile-c,$(MSGPACK_GEN_C),$(MSGPACK_GEN_O),-I$(GEN_MP_DIR)))
$(eval $(call compile-c,$(CBOR_GEN_C),$(CBOR_GEN_O),-I$(GEN_CB_DIR)))

# Compile test C++ files
$(foreach src,$(TEST_SOURCES),$(eval $(call compile-cxx,$(src),$(patsubst %.cc,$(TEST_BUILD)/%.o,$(src)),-I.)))
$(eval $(call compile-cxx,msgpack_test.cc,$(TEST_BUILD)/msgpack_test.o,-I$(GEN_MP_DIR)))
$(eval $(call compile-cxx,cbor_test.cc,$(TEST_BUILD)/cbor_test.o,-I$(GEN_CB_DIR)))

# Dependencies on generated headers
$(TEST_OBJECTS): json.gen.h
$(TEST_BUILD)/cpp_wrapper_test.o: json_gen_c.gen.hpp
$(TEST_BUILD)/msgpack_test.o: $(MSGPACK_GEN_C)
$(TEST_BUILD)/cbor_test.o: $(CBOR_GEN_C)

# Link test executables
$(UNIT_TEST): $(TEST_BUILD)/simple_test.o $(TEST_BUILD)/struct_test.o $(GENERATED_OBJECTS)
	@echo "Linking unit tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(ENHANCED_TEST): $(TEST_BUILD)/enhanced_test.o $(UTILS_LIB)
	@echo "Linking enhanced tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $< -o $@ -lgtest -lgtest_main -lpthread $(UTILS_LIB)

$(EMPTY_ARRAY_TEST): $(TEST_BUILD)/empty_array_bugfix_test.o $(GENERATED_OBJECTS)
	@echo "Linking empty array tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(COMPREHENSIVE_TEST): $(TEST_BUILD)/comprehensive_test.o $(GENERATED_OBJECTS)
	@echo "Linking comprehensive tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(NESTED_STRUCT_TEST): $(TEST_BUILD)/nested_struct_test.o $(GENERATED_OBJECTS)
	@echo "Linking nested struct tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(PERFORMANCE_TEST): $(TEST_BUILD)/performance_test.o $(GENERATED_OBJECTS)
	@echo "Linking performance tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(HASH_MAP_TEST): $(TEST_BUILD)/hash_map_test.o $(GENERATED_OBJECTS) $(UTILS_LIB)
	@echo "Linking hash map tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $(TEST_BUILD)/hash_map_test.o $(GENERATED_OBJECTS) $(UTILS_LIB) -o $@ -lgtest -lgtest_main -lpthread

$(ENUM_TEST): $(TEST_BUILD)/enum_test.o $(GENERATED_OBJECTS)
	@echo "Linking enum tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(FIXED_ARRAY_TEST): $(TEST_BUILD)/fixed_array_test.o $(GENERATED_OBJECTS)
	@echo "Linking fixed array tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(MAP_TEST): $(TEST_BUILD)/map_test.o $(GENERATED_OBJECTS)
	@echo "Linking map tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(OPTIONAL_TEST): $(TEST_BUILD)/optional_test.o $(GENERATED_OBJECTS)
	@echo "Linking optional tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(PRECISE_INT_TEST): $(TEST_BUILD)/precise_int_test.o $(GENERATED_OBJECTS)
	@echo "Linking precise int tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(DIAGNOSTIC_TEST): $(TEST_BUILD)/diagnostic_test.o $(STRUCT_LIB) $(UTILS_LIB)
	@echo "Linking diagnostic tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $< $(STRUCT_LIB) $(UTILS_LIB) -o $@ -lgtest -lgtest_main -lpthread

$(ALIAS_TEST): $(TEST_BUILD)/alias_test.o $(GENERATED_OBJECTS)
	@echo "Linking alias tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(DEFAULT_VALUE_TEST): $(TEST_BUILD)/default_value_test.o $(GENERATED_OBJECTS)
	@echo "Linking default value tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(ALLOCATOR_TEST): $(TEST_BUILD)/allocator_test.o $(GENERATED_OBJECTS)
	@echo "Linking allocator tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(ONEOF_TEST): $(TEST_BUILD)/oneof_test.o $(GENERATED_OBJECTS)
	@echo "Linking oneof tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(COPY_MOVE_TEST): $(TEST_BUILD)/copy_move_test.o $(GENERATED_OBJECTS)
	@echo "Linking copy/move tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(EDGE_CASE_TEST): $(TEST_BUILD)/edge_case_test.o $(GENERATED_OBJECTS)
	@echo "Linking edge case tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(SELECTIVE_PARSE_TEST): $(TEST_BUILD)/selective_parse_test.o $(GENERATED_OBJECTS)
	@echo "Linking selective parse tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(COMPAT_CHECK_TEST): $(TEST_BUILD)/compat_check_test.o $(STRUCT_LIB) $(UTILS_LIB)
	@echo "Linking compat check tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $< $(STRUCT_LIB) $(UTILS_LIB) -o $@ -lgtest -lgtest_main -lpthread

$(MSGPACK_TEST): $(TEST_BUILD)/msgpack_test.o $(MSGPACK_GEN_O) $(TEST_BUILD)/sstr.o
	@echo "Linking msgpack tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(CBOR_TEST): $(TEST_BUILD)/cbor_test.o $(CBOR_GEN_O) $(TEST_BUILD)/sstr.o
	@echo "Linking cbor tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

$(CPP_WRAPPER_TEST): $(TEST_BUILD)/cpp_wrapper_test.o $(GENERATED_OBJECTS)
	@echo "Linking C++ wrapper tests: $@"
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ -lgtest -lgtest_main -lpthread

#==============================================================================
# Test execution
#==============================================================================

run: $(ALL_TESTS)
	@echo "Running all tests..."
	@echo "=== Unit Tests ==="
	$(UNIT_TEST)
	@echo "=== Enhanced Tests ==="
	$(ENHANCED_TEST)
	@echo "=== Empty Array Tests ==="
	$(EMPTY_ARRAY_TEST)
	@echo "=== Comprehensive Tests ==="
	$(COMPREHENSIVE_TEST)
	@echo "=== Nested Struct Tests ==="
	$(NESTED_STRUCT_TEST)
	@echo "=== Performance Tests ==="
	$(PERFORMANCE_TEST)
	@echo "=== Hash Map Tests ==="
	$(HASH_MAP_TEST)
	@echo "=== Enum Tests ==="
	$(ENUM_TEST)
	@echo "=== Fixed Array Tests ==="
	$(FIXED_ARRAY_TEST)
	@echo "=== Map Tests ==="
	$(MAP_TEST)
	@echo "=== Optional Tests ==="
	$(OPTIONAL_TEST)
	@echo "=== Precise Int Tests ==="
	$(PRECISE_INT_TEST)
	@echo "=== Diagnostic Tests ==="
	$(DIAGNOSTIC_TEST)
	@echo "=== Alias Tests ==="
	$(ALIAS_TEST)
	@echo "=== Default Value Tests ==="
	$(DEFAULT_VALUE_TEST)
	@echo "=== Allocator Tests ==="
	$(ALLOCATOR_TEST)
	@echo "=== Oneof Tests ==="
	$(ONEOF_TEST)
	@echo "=== Copy/Move Tests ==="
	$(COPY_MOVE_TEST)
	@echo "=== Edge Case Tests ==="
	$(EDGE_CASE_TEST)
	@echo "=== Selective Parse Tests ==="
	$(SELECTIVE_PARSE_TEST)
	@echo "=== Compat Check Tests ==="
	$(COMPAT_CHECK_TEST)
	@echo "=== MessagePack Tests ==="
	$(MSGPACK_TEST)
	@echo "=== CBOR Tests ==="
	$(CBOR_TEST)
	@echo "=== C++ Wrapper Tests ==="
	$(CPP_WRAPPER_TEST)
	@echo "=== Bugfix & Negative Schema Tests ==="
	$(MAKE) run-bugfix
	@echo "=== Standalone Generated-Code Compile Tests ==="
	$(MAKE) run-standalone
	@echo "=== LSP Integration Tests ==="
	$(MAKE) run-lsp
	@echo "All tests completed successfully!"

run-bugfix: $(JSON_GEN_C)
	@echo "Running bugfix test (off-by-one)..."
	$(JSON_GEN_C) -in bugfix_off_by_one.json-gen-c -out $(TEST_BUILD)/bugfix_out
	@rm -rf $(TEST_BUILD)/bugfix_out
	@echo "Running bugfix test (include before struct)..."
	$(JSON_GEN_C) -in bugfix_include_before_struct.json-gen-c -out $(TEST_BUILD)/bugfix_include_out
	@rm -rf $(TEST_BUILD)/bugfix_include_out
	@echo "Running bugfix test (empty enum)..."
	$(JSON_GEN_C) -in bugfix_empty_enum.json-gen-c -out $(TEST_BUILD)/bugfix_empty_enum_out
	@rm -rf $(TEST_BUILD)/bugfix_empty_enum_out
	@echo "Running bugfix test (include enum cross-file)..."
	$(JSON_GEN_C) -in bugfix_include_enum.json-gen-c -out $(TEST_BUILD)/bugfix_include_enum_out
	@rm -rf $(TEST_BUILD)/bugfix_include_enum_out
	@echo "Running validate-only test..."
	$(JSON_GEN_C) --validate-only -in test.json-gen-c
	@echo "Running negative tests (malformed schemas should fail)..."
	@mkdir -p $(TEST_BUILD)/malformed_out
	@! $(JSON_GEN_C) -in malformed_enum_no_brace.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_enum_no_brace should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_enum_no_name.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_enum_no_name should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_unexpected_token.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_unexpected_token should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_undefined_enum_ref.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_undefined_enum_ref should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_duplicate_struct.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_duplicate_struct should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_trailing_top_level_token.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_trailing_top_level_token should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_duplicate_enum.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_duplicate_enum should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_duplicate_field.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_duplicate_field should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_duplicate_enum_value.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_duplicate_enum_value should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_struct_enum_name_clash.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_struct_enum_name_clash should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_oneof_unknown_variant_type.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_oneof_unknown_variant_type should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_oneof_duplicate_variant.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_oneof_duplicate_variant should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_oneof_duplicate_name.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_oneof_duplicate_name should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_circular_include_a.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_circular_include should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_default_on_array.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_default_on_array should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_default_on_struct.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_default_on_struct should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_default_on_map.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_default_on_map should have failed" && false)
	@! $(JSON_GEN_C) -in malformed_default_bad_enum.json-gen-c -out $(TEST_BUILD)/malformed_out 2>/dev/null \
		|| (echo "FAIL: malformed_default_bad_enum should have failed" && false)
	@rm -rf $(TEST_BUILD)/malformed_out

run-standalone: $(JSON_GEN_C)
	@rm -rf $(TEST_BUILD)/standalone
	$(JSON_GEN_C) --cpp-wrapper -in test.json-gen-c -out $(TEST_BUILD)/standalone/json
	$(CC) -std=c11 -Wall -Wextra -Werror -c $(TEST_BUILD)/standalone/json/json.gen.c -o $(TEST_BUILD)/standalone/json/json.gen.o
	$(CC) -std=c11 -Wall -Wextra -Werror -c $(TEST_BUILD)/standalone/json/sstr.c -o $(TEST_BUILD)/standalone/json/sstr.o
	$(JSON_GEN_C) --format msgpack --cpp-wrapper -in test.json-gen-c -out $(TEST_BUILD)/standalone/mp
	$(CC) -std=c11 -Wall -Wextra -Werror -c $(TEST_BUILD)/standalone/mp/msgpack.gen.c -o $(TEST_BUILD)/standalone/mp/msgpack.gen.o
	$(CC) -std=c11 -Wall -Wextra -Werror -c $(TEST_BUILD)/standalone/mp/sstr.c -o $(TEST_BUILD)/standalone/mp/sstr.o
	$(JSON_GEN_C) --format cbor --cpp-wrapper -in test.json-gen-c -out $(TEST_BUILD)/standalone/cb
	$(CC) -std=c11 -Wall -Wextra -Werror -c $(TEST_BUILD)/standalone/cb/cbor.gen.c -o $(TEST_BUILD)/standalone/cb/cbor.gen.o
	$(CC) -std=c11 -Wall -Wextra -Werror -c $(TEST_BUILD)/standalone/cb/sstr.c -o $(TEST_BUILD)/standalone/cb/sstr.o
	@rm -rf $(TEST_BUILD)/standalone

run-lsp: $(JSON_GEN_C)
	JSON_GEN_C_LSP_TEST_SERVER=$(JSON_GEN_C) python3 lsp_test.py

run-rust: $(JSON_GEN_C)
	@mkdir -p $(TEST_BUILD)/rust_gen
	$(JSON_GEN_C) --rust -in test.json-gen-c -out $(TEST_BUILD)/rust_gen
	cp $(TEST_BUILD)/rust_gen/json_gen_c.gen.rs rust_test/src/gen.rs
	cd rust_test && RUSTFLAGS="-D warnings" cargo test
	@rm -rf $(TEST_BUILD)/rust_gen

run-go: $(JSON_GEN_C)
	@rm -rf go_test/gen
	$(JSON_GEN_C) --go --go-package gen -in test.json-gen-c -out go_test/gen
	cd go_test && go test -v ./...

run-unit: $(UNIT_TEST)
	$(UNIT_TEST)

run-enhanced: $(ENHANCED_TEST)
	$(ENHANCED_TEST)

run-empty-array: $(EMPTY_ARRAY_TEST)
	$(EMPTY_ARRAY_TEST)

run-comprehensive: $(COMPREHENSIVE_TEST)
	$(COMPREHENSIVE_TEST)

run-nested: $(NESTED_STRUCT_TEST)
	$(NESTED_STRUCT_TEST)

run-performance: $(PERFORMANCE_TEST)
	$(PERFORMANCE_TEST)

run-diagnostic: $(DIAGNOSTIC_TEST)
	$(DIAGNOSTIC_TEST)

run-copy-move: $(COPY_MOVE_TEST)
	$(COPY_MOVE_TEST)

#==============================================================================
# Cleanup
#==============================================================================

clean:
	@echo "Cleaning test artifacts..."
	rm -rf $(GENERATED_SOURCES) msgpack.gen.c cbor.gen.c json_gen_c.gen.hpp *.h
	rm -rf $(TEST_BUILD) go_test/gen
