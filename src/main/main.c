#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "utils/compat.h"
#include "utils/getopt_compat.h"

#include "compat/compat_check.h"
#include "gencode/gencode.h"
#include "lsp/lsp_server.h"
#include "struct/struct_parse.h"
#include "utils/io.h"
#include "utils/error_codes.h"

#ifndef JSON_GEN_C_VERSION
#define JSON_GEN_C_VERSION "unknown"
#endif

/** Output format for code generation. */
enum output_format {
    FORMAT_JSON = 0,
    FORMAT_MSGPACK = 1,
    FORMAT_CBOR = 2,
};

/**
 * @brief Join directory path and filename cleanly without duplicate slashes.
 */
static sstr_t join_path(const char *dir, const char *filename) {
    sstr_t path = sstr(dir);
    if (path == NULL) return NULL;
    size_t len = sstr_length(path);
    if (len > 0 && !compat_is_path_sep(sstr_cstr(path)[len - 1])) {
        sstr_append_of(path, "/", 1);
    }
    sstr_append_cstr(path, filename);
    return path;
}

/**
 * @brief Display usage information
 * @param stream Output stream (stdout or stderr)
 */
static void usage(FILE *stream) {
    fprintf(stream,
        "Usage: json-gen-c -in <input_file> [-out <output_dir>] [options]\n"
        "       json-gen-c --check-compat <old_schema> <new_schema>\n"
        "       json-gen-c --lsp\n"
        "Generate serialization code from .json-gen-c schema definitions.\n\n"
        "Options:\n"
        "    -in <input_file>       Input schema file (use '-' for stdin)\n"
        "    -out <output_dir>      Output directory (created if missing, default: '.')\n"
        "    --format <format>      C output format: json (default), msgpack, or cbor\n"
        "    --cpp-wrapper          Also generate a C++17 RAII wrapper header (.gen.hpp)\n"
        "    --rust                 Also generate a Rust serde module (.gen.rs)\n"
        "    --go                   Also generate a Go source file (.gen.go)\n"
        "    --go-package <name>    Go package name for --go output (default: gen)\n"
        "    --validate-only        Parse and validate schema without generating files\n"
        "    --check-compat <old> <new>\n"
        "                           Compare two schemas and report compatibility\n"
        "    --lsp                  Run as Language Server Protocol (LSP) server\n"
        "    -h, --help             Show this help message\n"
        "    -v, --version          Show version information\n\n"
        "Documentation: https://zltl.github.io/json-gen-c/\n"
        "Report bugs:   https://github.com/zltl/json-gen-c/issues\n");
}

/**
 * @brief Command line options structure
 */
struct options {
    char *input_file;          /**< Input struct definition file path */
    char *output_path;         /**< Output directory path */
    char *compat_old;          /**< Old schema for --check-compat */
    char *compat_new;          /**< New schema for --check-compat */
    const char *go_package;    /**< Go package name for --go */
    enum output_format format; /**< Output serialization format */
    int format_explicit;       /**< Whether --format was explicitly provided */
    int cpp_wrapper;           /**< Generate C++ wrapper header (.gen.hpp) */
    int rust_gen;              /**< Generate Rust module (.gen.rs) */
    int go_gen;                /**< Generate Go source file (.gen.go) */
    int validate_only;         /**< Validate schema only, no codegen */
    int lsp_mode;              /**< Run as LSP server */
    int check_compat_mode;     /**< Run schema compatibility check */
};

enum long_only_opt {
    OPT_CHECK_COMPAT = 1000,
    OPT_LSP = 1001,
    OPT_GO_PACKAGE = 1002,
    OPT_VALIDATE_ONLY = 1003,
};

/**
 * @brief Parse command line options
 */
static json_gen_error_t options_parse(int argc, char **argv, struct options *options) {
    if (options == NULL) {
        return JSON_GEN_ERROR_INVALID_PARAM;
    }

    static struct option long_options[] = {
        {"in", required_argument, 0, 'i'},
        {"out", required_argument, 0, 'o'},
        {"format", required_argument, 0, 'f'},
        {"cpp-wrapper", no_argument, 0, 'c'},
        {"rust", no_argument, 0, 'r'},
        {"go", no_argument, 0, 'g'},
        {"go-package", required_argument, 0, OPT_GO_PACKAGE},
        {"validate-only", no_argument, 0, OPT_VALIDATE_ONLY},
        {"check-compat", no_argument, 0, OPT_CHECK_COMPAT},
        {"lsp", no_argument, 0, OPT_LSP},
        {"help", no_argument, 0, 'h'},
        {"version", no_argument, 0, 'v'},
        {0, 0, 0, 0}
    };

    int c;
    int option_index = 0;

    optind = 1;

    while ((c = getopt_long_only(argc, argv, "i:o:f:chvrg", long_options, &option_index)) != -1) {
        switch (c) {
            case 'i':
                options->input_file = optarg;
                break;
            case 'o':
                options->output_path = optarg;
                break;
            case 'f':
                options->format_explicit = 1;
                if (strcmp(optarg, "json") == 0) {
                    options->format = FORMAT_JSON;
                } else if (strcmp(optarg, "msgpack") == 0) {
                    options->format = FORMAT_MSGPACK;
                } else if (strcmp(optarg, "cbor") == 0) {
                    options->format = FORMAT_CBOR;
                } else {
                    fprintf(stderr, "Error: unknown format '%s' (expected json, msgpack, or cbor)\n", optarg);
                    return JSON_GEN_ERROR_INVALID_PARAM;
                }
                break;
            case 'c':
                options->cpp_wrapper = 1;
                break;
            case 'r':
                options->rust_gen = 1;
                break;
            case 'g':
                options->go_gen = 1;
                break;
            case OPT_GO_PACKAGE:
                if (optarg[0] == '\0') {
                    fprintf(stderr, "Error: --go-package cannot be empty\n");
                    return JSON_GEN_ERROR_INVALID_PARAM;
                }
                options->go_package = optarg;
                break;
            case OPT_VALIDATE_ONLY:
                options->validate_only = 1;
                break;
            case OPT_CHECK_COMPAT:
                options->check_compat_mode = 1;
                break;
            case OPT_LSP:
                options->lsp_mode = 1;
                break;
            case 'h':
                usage(stdout);
                exit(0);
            case 'v':
                printf("json-gen-c %s\n", JSON_GEN_C_VERSION);
                exit(0);
            case '?':
            default:
                return JSON_GEN_ERROR_INVALID_PARAM;
        }
    }

    if (options->check_compat_mode) {
        if (argc - optind != 2) {
            fprintf(stderr, "Error: --check-compat requires exactly two arguments: "
                            "<old_schema> <new_schema>\n");
            return JSON_GEN_ERROR_INVALID_PARAM;
        }
        options->compat_old = argv[optind];
        options->compat_new = argv[optind + 1];
        return JSON_GEN_SUCCESS;
    }

    if (optind < argc) {
        fprintf(stderr, "Error: unexpected positional argument '%s'\n", argv[optind]);
        return JSON_GEN_ERROR_INVALID_PARAM;
    }

    if (options->output_path == NULL) {
        options->output_path = ".";
    }
    if (options->go_package == NULL) {
        options->go_package = "gen";
    }

    return JSON_GEN_SUCCESS;
}

/**
 * @brief Clean up resources and exit
 */
static void cleanup_and_exit(sstr_t content, struct struct_parser *parser,
                             sstr_t source, sstr_t head, int exit_code) {
    if (parser) struct_parser_free(parser);
    if (content) sstr_free(content);
    if (source) sstr_free(source);
    if (head) sstr_free(head);
    exit(exit_code);
}

/**
 * @brief Parse and validate a schema file into a parser context.
 * @return 0 on success, non-zero on failure.
 */
static int parse_schema_file(const char *path, struct struct_parser *parser) {
    sstr_t content = sstr_new();
    if (content == NULL) return -1;
    if (read_file(path, content) != 0) {
        fprintf(stderr, "Error: failed to read '%s'\n", path);
        sstr_free(content);
        return -1;
    }
    parser->name = (char *)path;
    struct include_node root_inc;
    root_inc.path = path;
    root_inc.parent = NULL;
    parser->include_stack = &root_inc;
    int r = struct_parser_parse(parser, content);
    if (r == 0) {
        r = struct_parser_validate(parser);
    }
    /* Clear pointers into local stack/content before freeing content */
    parser->include_stack = NULL;
    if (parser->diag) {
        parser->diag->source = NULL;
        parser->diag->source_len = 0;
    }
    sstr_free(content);
    return r;
}

/**
 * @brief Run the --check-compat workflow.
 * @return 0 if schemas are compatible, 1 if breaking changes, 2 on error.
 */
static int run_compat_check(const char *old_path, const char *new_path) {
    struct struct_parser *old_p = struct_parser_new();
    struct struct_parser *new_p = struct_parser_new();
    if (old_p == NULL || new_p == NULL) {
        fprintf(stderr, "Error: failed to allocate parsers\n");
        if (old_p) struct_parser_free(old_p);
        if (new_p) struct_parser_free(new_p);
        return 2;
    }
    if (parse_schema_file(old_path, old_p) < 0) {
        fprintf(stderr, "Error: failed to parse old schema '%s'\n", old_path);
        struct_parser_free(old_p);
        struct_parser_free(new_p);
        return 2;
    }
    if (parse_schema_file(new_path, new_p) < 0) {
        fprintf(stderr, "Error: failed to parse new schema '%s'\n", new_path);
        struct_parser_free(old_p);
        struct_parser_free(new_p);
        return 2;
    }
    int rc = compat_check(old_p->struct_map, old_p->enum_map,
                          old_p->oneof_map, new_p->struct_map,
                          new_p->enum_map, new_p->oneof_map);
    struct_parser_free(old_p);
    struct_parser_free(new_p);
    return rc;
}

int main(int argc, char **argv) {
    struct options options;
    memset(&options, 0, sizeof(options));
    options.format = FORMAT_JSON;

    json_gen_error_t result = options_parse(argc, argv, &options);
    if (result != JSON_GEN_SUCCESS) {
        usage(stderr);
        return 1;
    }

    /* --check-compat mode: compare two schemas and exit. */
    if (options.check_compat_mode) {
        return run_compat_check(options.compat_old, options.compat_new);
    }

    /* --lsp mode: run language server and exit. */
    if (options.lsp_mode) {
        return lsp_server_run();
    }

    // Validate required input file parameter
    if (options.input_file == NULL) {
        fprintf(stderr, "Error: input file is required\n");
        usage(stderr);
        return 1;
    }

    // Read content of input file
    sstr_t content = sstr_new();
    if (content == NULL) {
        fprintf(stderr, "Error: failed to allocate memory for content\n");
        return 1;
    }

    int r = read_file(options.input_file, content);
    if (r != 0) {
        fprintf(stderr, "Error: failed to read file '%s'\n", options.input_file);
        cleanup_and_exit(content, NULL, NULL, NULL, 1);
    }

    // Create new parser
    struct struct_parser *parser = struct_parser_new();
    if (parser == NULL) {
        fprintf(stderr, "Error: failed to create parser\n");
        cleanup_and_exit(content, NULL, NULL, NULL, 1);
    }
    parser->name = options.input_file;
    struct include_node root_include;
    root_include.path = options.input_file;
    root_include.parent = NULL;
    parser->include_stack = &root_include;

    // Parse the struct definition
    r = struct_parser_parse(parser, content);
    if (r < 0) {
        cleanup_and_exit(content, parser, NULL, NULL, 1);
    }

    // Validate schema before code generation
    r = struct_parser_validate(parser);
    if (r < 0) {
        cleanup_and_exit(content, parser, NULL, NULL, 1);
    }

    if (options.validate_only) {
        printf("Schema validation succeeded\n");
        struct_parser_free(parser);
        sstr_free(content);
        return 0;
    }

    // Ensure output directory exists
    if (ensure_dir(options.output_path) != 0) {
        fprintf(stderr, "Error: failed to create output directory '%s'\n",
                options.output_path);
        cleanup_and_exit(content, parser, NULL, NULL, 1);
    }

    // Generate C code unless only non-C targets (--rust / --go) were requested
    // without an explicit --format or --cpp-wrapper flag.
    int emit_c = (!options.rust_gen && !options.go_gen) ||
                 options.cpp_wrapper || options.format_explicit;

    sstr_t source = NULL;
    sstr_t head = NULL;
    const char *out_c_name = OUTPUT_C_FILENAME;
    const char *out_h_name = OUTPUT_H_FILENAME;

    if (emit_c) {
        source = sstr_new();
        head = sstr_new();
        if (source == NULL || head == NULL) {
            fprintf(stderr, "Error: failed to allocate memory for output generation\n");
            cleanup_and_exit(content, parser, source, head, 1);
        }

        if (options.format == FORMAT_MSGPACK) {
            r = gencode_msgpack_source(parser->struct_map, parser->enum_map,
                                       parser->oneof_map, source, head);
            out_c_name = OUTPUT_MSGPACK_C_FILENAME;
            out_h_name = OUTPUT_MSGPACK_H_FILENAME;
        } else if (options.format == FORMAT_CBOR) {
            r = gencode_cbor_source(parser->struct_map, parser->enum_map,
                                    parser->oneof_map, source, head);
            out_c_name = OUTPUT_CBOR_C_FILENAME;
            out_h_name = OUTPUT_CBOR_H_FILENAME;
        } else {
            r = gencode_source(parser->struct_map, parser->enum_map,
                               parser->oneof_map, source, head);
            out_c_name = OUTPUT_C_FILENAME;
            out_h_name = OUTPUT_H_FILENAME;
        }
        if (r < 0) {
            fprintf(stderr, "Error: code generation failed\n");
            cleanup_and_exit(content, parser, source, head, 1);
        }

        // Write output files
        sstr_t out_c_file = join_path(options.output_path, out_c_name);
        sstr_t out_h_file = join_path(options.output_path, out_h_name);
        if (out_c_file == NULL || out_h_file == NULL) {
            fprintf(stderr, "Error: failed to allocate memory for file paths\n");
            sstr_free(out_c_file);
            sstr_free(out_h_file);
            cleanup_and_exit(content, parser, source, head, 1);
        }

        if (write_file(sstr_cstr(out_c_file), source) != 0) {
            fprintf(stderr, "Error: failed to write output C file '%s'\n", sstr_cstr(out_c_file));
            sstr_free(out_c_file);
            sstr_free(out_h_file);
            cleanup_and_exit(content, parser, source, head, 1);
        }

        if (write_file(sstr_cstr(out_h_file), head) != 0) {
            fprintf(stderr, "Error: failed to write output header file '%s'\n", sstr_cstr(out_h_file));
            sstr_free(out_c_file);
            sstr_free(out_h_file);
            cleanup_and_exit(content, parser, source, head, 1);
        }

        sstr_free(out_c_file);
        sstr_free(out_h_file);

        // Write utility files (sstr.h, sstr.c)
        sstr_t source_ext = join_path(options.output_path, "sstr.c");
        sstr_t head_ext = join_path(options.output_path, "sstr.h");
        if (source_ext == NULL || head_ext == NULL) {
            fprintf(stderr, "Error: failed to allocate memory for utility file paths\n");
            sstr_free(source_ext);
            sstr_free(head_ext);
            cleanup_and_exit(content, parser, source, head, 1);
        }

#include "extra_codes_sstr.inc"
        sstr_t source_ext_c = sstr_of(sstr_c, sstr_c_len);
        sstr_t head_ext_h = sstr_of(sstr_h, sstr_h_len);

        if (source_ext_c == NULL || head_ext_h == NULL) {
            fprintf(stderr, "Error: failed to create utility file content\n");
            sstr_free(source_ext_c);
            sstr_free(head_ext_h);
            sstr_free(source_ext);
            sstr_free(head_ext);
            cleanup_and_exit(content, parser, source, head, 1);
        }

        if (write_file(sstr_cstr(source_ext), source_ext_c) != 0) {
            fprintf(stderr, "Error: failed to write sstr.c file\n");
            sstr_free(source_ext_c);
            sstr_free(head_ext_h);
            sstr_free(source_ext);
            sstr_free(head_ext);
            cleanup_and_exit(content, parser, source, head, 1);
        }

        if (write_file(sstr_cstr(head_ext), head_ext_h) != 0) {
            fprintf(stderr, "Error: failed to write sstr.h file\n");
            sstr_free(source_ext_c);
            sstr_free(head_ext_h);
            sstr_free(source_ext);
            sstr_free(head_ext);
            cleanup_and_exit(content, parser, source, head, 1);
        }

        sstr_free(source_ext_c);
        sstr_free(head_ext_h);
        sstr_free(source_ext);
        sstr_free(head_ext);
    }

    // Generate C++ wrapper header if requested
    if (options.cpp_wrapper) {
        sstr_t cpp_header = sstr_new();
        if (cpp_header == NULL) {
            fprintf(stderr, "Error: failed to allocate memory for C++ wrapper\n");
            cleanup_and_exit(content, parser, source, head, 1);
        }
        r = gencode_cpp_wrapper(parser->struct_map, parser->enum_map,
                                parser->oneof_map, out_h_name,
                                options.format, cpp_header);
        if (r < 0) {
            fprintf(stderr, "Error: C++ wrapper generation failed\n");
            sstr_free(cpp_header);
            cleanup_and_exit(content, parser, source, head, 1);
        }
        sstr_t cpp_path = join_path(options.output_path, OUTPUT_CPP_FILENAME);
        if (cpp_path == NULL || write_file(sstr_cstr(cpp_path), cpp_header) != 0) {
            fprintf(stderr, "Error: failed to write C++ wrapper '%s'\n",
                    cpp_path ? sstr_cstr(cpp_path) : OUTPUT_CPP_FILENAME);
            sstr_free(cpp_path);
            sstr_free(cpp_header);
            cleanup_and_exit(content, parser, source, head, 1);
        }
        sstr_free(cpp_path);
        sstr_free(cpp_header);
    }

    // Generate Rust module if requested
    if (options.rust_gen) {
        sstr_t rust_src = sstr_new();
        if (rust_src == NULL) {
            fprintf(stderr, "Error: failed to allocate memory for Rust module\n");
            cleanup_and_exit(content, parser, source, head, 1);
        }
        r = gencode_rust(parser->struct_map, parser->enum_map,
                         parser->oneof_map, rust_src);
        if (r < 0) {
            fprintf(stderr, "Error: Rust code generation failed\n");
            sstr_free(rust_src);
            cleanup_and_exit(content, parser, source, head, 1);
        }
        sstr_t rust_path = join_path(options.output_path, OUTPUT_RUST_FILENAME);
        if (rust_path == NULL || write_file(sstr_cstr(rust_path), rust_src) != 0) {
            fprintf(stderr, "Error: failed to write Rust module '%s'\n",
                    rust_path ? sstr_cstr(rust_path) : OUTPUT_RUST_FILENAME);
            sstr_free(rust_path);
            sstr_free(rust_src);
            cleanup_and_exit(content, parser, source, head, 1);
        }
        sstr_free(rust_path);
        sstr_free(rust_src);
    }

    // Generate Go source if requested
    if (options.go_gen) {
        sstr_t go_src = sstr_new();
        if (go_src == NULL) {
            fprintf(stderr, "Error: failed to allocate memory for Go source\n");
            cleanup_and_exit(content, parser, source, head, 1);
        }
        r = gencode_go(parser->struct_map, parser->enum_map,
                       parser->oneof_map, options.go_package, go_src);
        if (r < 0) {
            fprintf(stderr, "Error: Go code generation failed\n");
            sstr_free(go_src);
            cleanup_and_exit(content, parser, source, head, 1);
        }
        sstr_t go_path = join_path(options.output_path, OUTPUT_GO_FILENAME);
        if (go_path == NULL || write_file(sstr_cstr(go_path), go_src) != 0) {
            fprintf(stderr, "Error: failed to write Go source '%s'\n",
                    go_path ? sstr_cstr(go_path) : OUTPUT_GO_FILENAME);
            sstr_free(go_path);
            sstr_free(go_src);
            cleanup_and_exit(content, parser, source, head, 1);
        }
        sstr_free(go_path);
        sstr_free(go_src);
    }

    struct_parser_free(parser);
    sstr_free(source);
    sstr_free(head);
    sstr_free(content);

    printf("Code generation completed successfully\n");
    return 0;
}
