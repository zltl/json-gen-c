/**
 * @file struct_parse.c
 * @brief parse struct definition file.
 */
#include "struct/struct_parse.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "utils/diag.h"
#include "utils/compat.h"
#include "utils/hash_map.h"
#include "utils/io.h"
#include "utils/sstr.h"
#include "utils/error_codes.h"

/*
    STRUCT_LIST = STRUCT STRUCT_LIST
    STRUCT = "struct" NAME "{" FIELD_LIST "}" | INCLUDE | empty
    FIELD_LIST = FIELD FIELD_LIST
    FIELDS = NAME NAME ";" | NAME NAME "[]" ";"
    INCLUDE = "#include <" NAME ">" | "#include \"" NAME "\""
    
    NAME = [a-zA-Z_][a-zA-Z0-9_]*
*/

static struct struct_field* struct_field_new(sstr_t name, int type,
                                             sstr_t type_name) {
    struct struct_field* field =
        (struct struct_field*)malloc(sizeof(struct struct_field));
    if (field == NULL) {
        return NULL;
    }
    field->name = name;
    field->type = type;
    field->type_name = type_name;
    field->next = NULL;
    field->is_array = 0;
    field->array_size = 0;
    field->map_value_type = 0;
    field->map_value_type_name = NULL;
    field->is_optional = 0;
    field->is_nullable = 0;
    field->json_name = NULL;
    field->default_value = NULL;
    field->default_token_type = 0;
    field->has_default = 0;
    field->is_deprecated = 0;
    field->line = 0;
    field->col = 0;
    return field;
}

static void struct_field_free(struct struct_field* field) {
    if (field) {
        sstr_free(field->name);
        sstr_free(field->type_name);
        sstr_free(field->map_value_type_name);
        sstr_free(field->json_name);
        sstr_free(field->default_value);
    }
    free(field);
}

static void struct_field_free_all(struct struct_field* field) {
    struct struct_field* tmp = NULL;
    while (field) {
        tmp = field->next;
        struct_field_free(field);
        field = tmp;
    }
}

static void struct_field_add(struct struct_field** head,
                             struct struct_field* field) {
    field->next = *head;
    *head = field;
}

static struct struct_container* struct_container_new() {
    struct struct_container* container =
        (struct struct_container*)malloc(sizeof(struct struct_container));
    if (container == NULL) {
        return NULL;
    }
    container->name = NULL;
    container->fields = NULL;
    container->name_line = 0;
    container->name_col = 0;
    container->filename = NULL;
    return container;
}

static void struct_container_free(struct struct_container* container) {
    if (container) {
        if (container->name) {
            sstr_free(container->name);
        }
        struct_field_free_all(container->fields);
        free(container);
    }
}

static void struct_field_reverse(struct struct_field** head) {
    struct struct_field* prev = NULL;
    struct struct_field* cur = *head;
    struct struct_field* next = NULL;
    while (cur) {
        next = cur->next;
        cur->next = prev;
        prev = cur;
        cur = next;
    }
    *head = prev;
}

static void struct_container_value_free(void* container) {
    struct struct_container* c = (struct struct_container*)container;
    struct_container_free(c);
}

static void enum_value_free(struct enum_value* val) {
    while (val) {
        struct enum_value* next = val->next;
        sstr_free(val->name);
        free(val);
        val = next;
    }
}

static void enum_container_free(struct enum_container* ec) {
    if (ec) {
        sstr_free(ec->name);
        enum_value_free(ec->values);
        free(ec);
    }
}

static void enum_container_value_free(void* ptr) {
    enum_container_free((struct enum_container*)ptr);
}

static void oneof_variant_free(struct oneof_variant* v) {
    while (v) {
        struct oneof_variant* next = v->next;
        sstr_free(v->name);
        sstr_free(v->struct_type_name);
        free(v);
        v = next;
    }
}

static void oneof_container_free(struct oneof_container* oc) {
    if (oc) {
        sstr_free(oc->name);
        sstr_free(oc->tag_field);
        oneof_variant_free(oc->variants);
        free(oc);
    }
}

static void oneof_container_value_free(void* ptr) {
    oneof_container_free((struct oneof_container*)ptr);
}

struct struct_parser* struct_parser_new() {
    struct struct_parser* parser =
        (struct struct_parser*)malloc(sizeof(struct struct_parser));
    if (parser == NULL) {
        return NULL;
    }
    parser->struct_map =
        hash_map_new(STRUCT_MAP_BUCKET_SIZE, sstr_key_hash, sstr_key_cmp,
                     sstr_key_free, struct_container_value_free);
    if (parser->struct_map == NULL) {
        free(parser);
        return NULL;
    }
    parser->enum_map =
        hash_map_new(STRUCT_MAP_BUCKET_SIZE, sstr_key_hash, sstr_key_cmp,
                     sstr_key_free, enum_container_value_free);
    if (parser->enum_map == NULL) {
        hash_map_free(parser->struct_map);
        free(parser);
        return NULL;
    }
    parser->oneof_map =
        hash_map_new(STRUCT_MAP_BUCKET_SIZE, sstr_key_hash, sstr_key_cmp,
                     sstr_key_free, oneof_container_value_free);
    if (parser->oneof_map == NULL) {
        hash_map_free(parser->enum_map);
        hash_map_free(parser->struct_map);
        free(parser);
        return NULL;
    }
    parser->pos.col = 0;
    parser->pos.line = 1;
    parser->pos.offset = 0;
    parser->name = NULL;
    parser->diag = NULL;
    parser->include_stack = NULL;
    parser->owned_filenames = NULL;
    parser->owned_filenames_root = &parser->owned_filenames;

    return parser;
}

static const char* parser_intern_filename(struct struct_parser* parser,
                                          const char* path) {
    if (parser == NULL || path == NULL) return NULL;
    struct owned_filename** root =
        parser->owned_filenames_root ? parser->owned_filenames_root
                                     : &parser->owned_filenames;
    for (struct owned_filename* n = *root; n; n = n->next) {
        if (strcmp(n->path, path) == 0) {
            return n->path;
        }
    }
    struct owned_filename* node =
        (struct owned_filename*)malloc(sizeof(struct owned_filename));
    if (node == NULL) return path;
    node->path = compat_strdup(path);
    if (node->path == NULL) {
        free(node);
        return path;
    }
    node->next = *root;
    *root = node;
    return node->path;
}

void struct_parser_free(struct struct_parser* parser) {
    if (parser) {
        hash_map_free(parser->struct_map);
        hash_map_free(parser->enum_map);
        hash_map_free(parser->oneof_map);
        if (parser->diag) {
            diag_engine_free(parser->diag);
            parser->diag = NULL;
        }
        struct owned_filename* fn = parser->owned_filenames;
        while (fn) {
            struct owned_filename* next = fn->next;
            free(fn->path);
            free(fn);
            fn = next;
        }
        free(parser);
    }
}

static void token_clear(struct struct_token* token) {
    if (token) {
        if (token->txt) {
            sstr_free(token->txt);
        }
        token->txt = NULL;
    }
}

static void ptoken(struct struct_parser* parser, struct struct_token* token) {
    int tk = token->type;
    if (tk == TOKEN_ERROR) {
        if (parser->diag) {
            diag_emit(parser->diag, DIAG_ERROR, parser->pos.line,
                      parser->pos.col, "expected identifier");
        }
        return;
    }
#ifdef JSON_DEBUG
    if (tk == TOKEN_EOF) {
        printf("TOKEN>EOF, file=%s\n", parser->name);
        return;
    }

    if (tk == TOKEN_IDENTIFY || tk == TOKEN_INTEGER || tk == TOKEN_FLOAT ||
        tk == TOKEN_STRING || tk == TOKEN_ANGLE_STRING) {
        printf("TOKEN>\'%s\', file=%s, line=%d, col=%d\n",
               token->txt ? sstr_cstr(token->txt) : "",
               parser->name ? parser->name : "<input>",
               parser->pos.line, parser->pos.col);
    } else {
        printf("TOKEN>\'%c\', file=%s, line=%d, col=%d\n", tk,
               parser->name ? parser->name : "<input>",
               parser->pos.line, parser->pos.col);
    }
#endif  // JSON_DEUBG
}

static int scan_number_literal(struct struct_parser* parser, const char* data,
                               long length, long start_pos,
                               struct struct_token* token) {
    long i = start_pos;
    int is_float = 0;
    int is_hex = 0;

    if (i < length && (data[i] == '-' || data[i] == '+')) {
        i++;
    }
    if (i >= length || !isdigit((unsigned char)data[i])) {
        token->type = TOKEN_ERROR;
        parser->pos.offset = start_pos + 1;
        return TOKEN_ERROR;
    }

    if (data[i] == '0' && i + 1 < length &&
        (data[i + 1] == 'x' || data[i + 1] == 'X')) {
        is_hex = 1;
        i += 2;
        long hex_start = i;
        while (i < length && isxdigit((unsigned char)data[i])) {
            i++;
        }
        if (i == hex_start) {
            token->type = TOKEN_ERROR;
            parser->pos.offset = i;
            return TOKEN_ERROR;
        }
    } else {
        while (i < length && isdigit((unsigned char)data[i])) {
            i++;
        }
        if (i < length && data[i] == '.') {
            is_float = 1;
            i++;
            long frac_start = i;
            while (i < length && isdigit((unsigned char)data[i])) {
                i++;
            }
            if (i == frac_start) {
                /* Reject trailing dot like "1." */
                token->type = TOKEN_ERROR;
                parser->pos.offset = i;
                return TOKEN_ERROR;
            }
            if (i < length && data[i] == '.') {
                /* Reject multi-dot floats like "1.2.3" */
                while (i < length &&
                       (isdigit((unsigned char)data[i]) || data[i] == '.')) {
                    i++;
                }
                token->type = TOKEN_ERROR;
                parser->pos.offset = i;
                return TOKEN_ERROR;
            }
        }
        if (i < length && (data[i] == 'e' || data[i] == 'E')) {
            is_float = 1;
            i++;
            if (i < length && (data[i] == '+' || data[i] == '-')) {
                i++;
            }
            long exp_start = i;
            while (i < length && isdigit((unsigned char)data[i])) {
                i++;
            }
            if (i == exp_start) {
                token->type = TOKEN_ERROR;
                parser->pos.offset = i;
                return TOKEN_ERROR;
            }
        }
    }

    /* Update column: start_pos char was already counted by main loop */
    parser->pos.col += (int)(i - start_pos - 1);
    parser->pos.offset = i;
    token->type = (is_float && !is_hex) ? TOKEN_FLOAT : TOKEN_INTEGER;
    token->txt = sstr_of(data + start_pos, (size_t)(i - start_pos));
    return token->type;
}

static int next_token_(struct struct_parser* parser, sstr_t content,
                       struct struct_token* token) {
    long i = 0;
    long length = (long)sstr_length(content);
    if (parser->pos.offset >= length) {
        parser->pos.offset = length;
        token->type = TOKEN_EOF;
        return TOKEN_EOF;
    }
    char* data = sstr_cstr(content);
    for (i = parser->pos.offset; i < length; ++i) {
        parser->pos.offset = i;

        if (data[i] == '\n') {
            parser->pos.line++;
            parser->pos.col = 0;
        } else {
            parser->pos.col++;
        }
        switch (data[i]) {
            case '@':
                token->type = TOKEN_AT;
                parser->pos.offset = i + 1;
                return TOKEN_AT;
            case '=':
                token->type = TOKEN_EQUAL;
                parser->pos.offset = i + 1;
                return TOKEN_EQUAL;
            case '#':
                token->type = TOKEN_SHARPE;
                parser->pos.offset = i + 1;
                return TOKEN_SHARPE;
            case '\"': {
                parser->pos.offset = i + 1;
                long cur = parser->pos.offset;
                sstr_t str = sstr_new();
                if (str == NULL) {
                    token->type = TOKEN_ERROR;
                    return TOKEN_ERROR;
                }
                for (; cur < length; ++cur) {
                    if (data[cur] == '\n') {
                        parser->pos.line++;
                        parser->pos.col = 0;
                        sstr_free(str);
                        token->type = TOKEN_ERROR;
                        parser->pos.offset = cur + 1;
                        return TOKEN_ERROR;
                    }
                    parser->pos.col++;
                    if (data[cur] == '\\' && cur + 1 < length) {
                        cur++;
                        parser->pos.col++;
                        char esc = data[cur];
                        switch (esc) {
                            case '\"': sstr_append_of(str, "\"", 1); break;
                            case '\\': sstr_append_of(str, "\\", 1); break;
                            case '/':  sstr_append_of(str, "/", 1); break;
                            case 'n':  sstr_append_of(str, "\n", 1); break;
                            case 'r':  sstr_append_of(str, "\r", 1); break;
                            case 't':  sstr_append_of(str, "\t", 1); break;
                            case 'b':  sstr_append_of(str, "\b", 1); break;
                            case 'f':  sstr_append_of(str, "\f", 1); break;
                            default: {
                                char pair[2] = { '\\', esc };
                                sstr_append_of(str, pair, 2);
                                break;
                            }
                        }
                        continue;
                    }
                    if (data[cur] == '\"') {
                        parser->pos.offset = cur + 1;
                        token->type = TOKEN_STRING;
                        token->txt = str;
                        return TOKEN_STRING;
                    }
                    sstr_append_of(str, &data[cur], 1);
                }
                sstr_free(str);
                token->type = TOKEN_ERROR;
                parser->pos.offset = cur;
                return TOKEN_ERROR;
            }
            case '<': {
                parser->pos.offset = i + 1;
                long start_pos = parser->pos.offset;
                long end_pos = start_pos;
                for (; end_pos < length; ++end_pos) {
                    if (data[end_pos] == '\n') {
                        parser->pos.line++;
                        parser->pos.col = 0;
                    } else {
                        parser->pos.col++;
                    }
                    if (data[end_pos] == '>') {
                        parser->pos.offset = end_pos + 1;
                        token->type = TOKEN_ANGLE_STRING;
                        token->txt = sstr_of(data + start_pos,
                                             (size_t)(end_pos - start_pos));
                        return TOKEN_ANGLE_STRING;
                    }
                }
                token->type = TOKEN_ERROR;
                parser->pos.offset = end_pos;
                return TOKEN_ERROR;
            }
            case '{':
                token->type = TOKEN_LEFT_BRACE;
                parser->pos.offset = i + 1;
                return TOKEN_LEFT_BRACE;
            case '}':
                token->type = TOKEN_RIGHT_BRACE;
                parser->pos.offset = i + 1;
                return TOKEN_RIGHT_BRACE;
            case '[':
                token->type = TOKEN_LEFT_BRACKET;
                parser->pos.offset = i + 1;
                return TOKEN_LEFT_BRACKET;
            case ']':
                token->type = TOKEN_RIGHT_BRACKET;
                parser->pos.offset = i + 1;
                return TOKEN_RIGHT_BRACKET;
            case ';':
                parser->pos.offset = i + 1;
                token->type = TOKEN_SEMICOLON;
                return TOKEN_SEMICOLON;
            case ',':
                parser->pos.offset = i + 1;
                token->type = TOKEN_COMMA;
                return TOKEN_COMMA;
            case '/':
                if (i + 1 < length && data[i + 1] == '/') {
                    i += 2;  // skip //
                    while (i < length && data[i] != '\n') {
                        i++;
                    }
                    if (i < length && data[i] == '\n') {
                        parser->pos.col = 0;
                        parser->pos.line++;
                    }
                    parser->pos.offset = i;
                    continue;
                } else if (i + 1 < length && data[i + 1] == '*') {
                    i += 2;  // skip /*
                    parser->pos.col += 1;
                    int closed = 0;
                    while (i + 1 < length) {
                        if (data[i] == '*' && data[i + 1] == '/') {
                            closed = 1;
                            /* Advance i to '/'; for-loop's ++i advances to the
                             * character immediately after '/'. */
                            i += 1;
                            parser->pos.col += 2;
                            parser->pos.offset = i + 1;
                            break;
                        }
                        if (data[i] == '\n') {
                            parser->pos.line++;
                            parser->pos.col = 0;
                        } else {
                            parser->pos.col++;
                        }
                        i++;
                    }
                    if (!closed) {
                        parser->pos.offset = length;
                        token->type = TOKEN_ERROR;
                        return TOKEN_ERROR;
                    }
                    continue;
                } else {
                    token->type = TOKEN_ERROR;
                    parser->pos.offset = i + 1;
                    return TOKEN_ERROR;
                }
            case ' ':
            case '\t':
            case '\r':
            case '\n':
                continue;
            case '-':
            case '+':
                if (i + 1 < length && isdigit((unsigned char)data[i + 1])) {
                    return scan_number_literal(parser, data, length, i, token);
                }
                token->type = TOKEN_ERROR;
                parser->pos.offset = i + 1;
                return TOKEN_ERROR;
            default:
                break;
                // identifier or number
        }
        // get identifier or number
        long start_pos = i;
        parser->pos.offset = i;
        if (isdigit((unsigned char)data[i])) {
            return scan_number_literal(parser, data, length, start_pos, token);
        }
        if (!isalpha((unsigned char)data[i]) && data[i] != '_') {
            token->type = TOKEN_ERROR;
            parser->pos.offset = i + 1;
            return TOKEN_ERROR;
        }
        token->type = TOKEN_IDENTIFY;
        parser->pos.col--;
        while (i < length && (isalnum((unsigned char)data[i]) || data[i] == '_')) {
            i++;
            parser->pos.col++;
        }
        token->txt = sstr_of(data + start_pos, (size_t)(i - start_pos));
        parser->pos.offset = i;
        return TOKEN_IDENTIFY;
    }
    parser->pos.offset = length;
    token->type = TOKEN_EOF;
    return TOKEN_EOF;
}

static int next_token(struct struct_parser* parser, sstr_t content,
                      struct struct_token* token) {
    token_clear(token);
    int tk = next_token_(parser, content, token);
    ptoken(parser, token);
    return tk;
}

static const char* token_type_str(struct struct_token* token) {
    switch (token->type) {
        case TOKEN_AT:
            return "@";
        case TOKEN_EQUAL:
            return "=";
        case TOKEN_SHARPE:
            return "#";
        case TOKEN_STRING:
        case TOKEN_ANGLE_STRING:
        case TOKEN_IDENTIFY:
        case TOKEN_INTEGER:
        case TOKEN_FLOAT:
            return token->txt ? sstr_cstr(token->txt) : "";
        case TOKEN_LEFT_BRACE:
            return "{";
        case TOKEN_RIGHT_BRACE:
            return "}";
        case TOKEN_LEFT_BRACKET:
            return "[";
        case TOKEN_RIGHT_BRACKET:
            return "]";
        case TOKEN_SEMICOLON:
            return ";";
        case TOKEN_COMMA:
            return ",";
        case TOKEN_EOF:
            return "--EOF--";
        case TOKEN_ERROR:
            return "--ERROR--";
    }
    return "--UNKNOWN--";
}

#define PERROR(parser, fmt, ...)                                          \
    diag_emit(parser->diag, DIAG_ERROR, parser->pos.line, parser->pos.col, \
              fmt, ##__VA_ARGS__)

enum top_level_item_kind {
    TOP_LEVEL_ITEM_INVALID = 0,
    TOP_LEVEL_ITEM_INCLUDE,
    TOP_LEVEL_ITEM_STRUCT,
    TOP_LEVEL_ITEM_ENUM,
    TOP_LEVEL_ITEM_ONEOF,
};

static enum top_level_item_kind top_level_item_kind_from_token(
    struct struct_token* token) {
    if (token->type == TOKEN_SHARPE) {
        return TOP_LEVEL_ITEM_INCLUDE;
    }
    if (token->type != TOKEN_IDENTIFY || token->txt == NULL) {
        return TOP_LEVEL_ITEM_INVALID;
    }
    if (sstr_compare_c(token->txt, "struct") == 0) {
        return TOP_LEVEL_ITEM_STRUCT;
    }
    if (sstr_compare_c(token->txt, "enum") == 0) {
        return TOP_LEVEL_ITEM_ENUM;
    }
    if (sstr_compare_c(token->txt, "oneof") == 0) {
        return TOP_LEVEL_ITEM_ONEOF;
    }
    return TOP_LEVEL_ITEM_INVALID;
}

/* Recovery helpers: skip tokens to synchronization points */
static void skip_to_semicolon(struct struct_parser* parser, sstr_t content,
                              struct struct_token* token) {
    while (token->type != TOKEN_SEMICOLON && token->type != TOKEN_EOF &&
           token->type != TOKEN_RIGHT_BRACE) {
        next_token(parser, content, token);
    }
}

static void skip_to_top_level(struct struct_parser* parser, sstr_t content,
                              struct struct_token* token) {
    /* Skip tokens until we find struct/enum/oneof/# or EOF */
    while (1) {
        int tk = next_token(parser, content, token);
        if (tk == TOKEN_EOF) return;
        if (top_level_item_kind_from_token(token) != TOP_LEVEL_ITEM_INVALID) {
            return;
        }
    }
}

/* Normalize a file path by collapsing ".", "..", and redundant separators. */
static sstr_t normalize_path(const char* raw) {
    sstr_t out = sstr_new();
    if (out == NULL || raw == NULL) return out;

    size_t len = strlen(raw);
    int is_abs = (len > 0 && compat_is_path_sep(raw[0]));
#ifdef _WIN32
    char drive[3] = {0, 0, 0};
    size_t pos = 0;
    if (len >= 2 && isalpha((unsigned char)raw[0]) && raw[1] == ':') {
        drive[0] = raw[0];
        drive[1] = ':';
        pos = 2;
        if (pos < len && compat_is_path_sep(raw[pos])) {
            is_abs = 1;
            pos++;
        }
    } else if (is_abs) {
        pos = 1;
    }
#else
    size_t pos = is_abs ? 1 : 0;
#endif

    const char** segs = (const char**)malloc((len + 2) * sizeof(const char*));
    size_t* seglens = (size_t*)malloc((len + 2) * sizeof(size_t));
    if (segs == NULL || seglens == NULL) {
        free(segs);
        free(seglens);
        sstr_append_cstr(out, raw);
        return out;
    }
    size_t nseg = 0;

    while (pos < len) {
        while (pos < len && compat_is_path_sep(raw[pos])) pos++;
        if (pos >= len) break;
        size_t start = pos;
        while (pos < len && !compat_is_path_sep(raw[pos])) pos++;
        size_t slen = pos - start;
        if (slen == 1 && raw[start] == '.') {
            continue;
        }
        if (slen == 2 && raw[start] == '.' && raw[start + 1] == '.') {
            if (nseg > 0 &&
                !(seglens[nseg - 1] == 2 && segs[nseg - 1][0] == '.' &&
                  segs[nseg - 1][1] == '.')) {
                nseg--;
                continue;
            }
            if (is_abs) {
                continue;
            }
        }
        segs[nseg] = raw + start;
        seglens[nseg] = slen;
        nseg++;
    }

#ifdef _WIN32
    if (drive[0]) {
        sstr_append_of(out, drive, 2);
    }
#endif
    if (is_abs) {
        sstr_append_of(out, "/", 1);
    }
    for (size_t k = 0; k < nseg; ++k) {
        if (k > 0) sstr_append_of(out, "/", 1);
        sstr_append_of(out, segs[k], seglens[k]);
    }
    if (sstr_length(out) == 0) {
        sstr_append_of(out, ".", 1);
    }
    free(segs);
    free(seglens);
    return out;
}

static int is_absolute_path(const char* p) {
    if (p == NULL || p[0] == '\0') return 0;
    if (compat_is_path_sep(p[0])) return 1;
#ifdef _WIN32
    if (isalpha((unsigned char)p[0]) && p[1] == ':') return 1;
#endif
    return 0;
}

// '#include "filename"' or '#include <filename>'
/**
 * @brief Parse include directive with proper error handling and resource management
 * @param parser Current parser state
 * @param content Content being parsed
 * @param token Current token
 * @return 0 on success, negative on error
 */
static int parse_include_directive(struct struct_parser* parser, sstr_t content,
                                   struct struct_token* token) {
    // Validate input parameters
    if (parser == NULL || content == NULL || token == NULL) {
        return JSON_GEN_ERROR_INVALID_PARAM;
    }

    // 'include'
    int tk = next_token(parser, content, token);
    if (tk != TOKEN_IDENTIFY || sstr_compare_c(token->txt, "include") != 0) {
        PERROR(parser, "expected 'include' after '#', found '%s'",
               token_type_str(token));
        return JSON_GEN_ERROR_PARSE;
    }

    // '"filename"', or '<filename>'
    tk = next_token(parser, content, token);
    if (tk != TOKEN_STRING && tk != TOKEN_ANGLE_STRING) {
        PERROR(parser, "expected string file name, found '%s'",
               token_type_str(token));
        return JSON_GEN_ERROR_PARSE;
    }

    char* filename = sstr_cstr(token->txt);
    if (filename == NULL || filename[0] == '\0') {
        PERROR(parser, "invalid filename in include directive");
        return JSON_GEN_ERROR_INVALID_PARAM;
    }

    sstr_t raw_file = sstr_new();
    if (raw_file == NULL) {
        PERROR(parser, "memory allocation failed for file path");
        return JSON_GEN_ERROR_MEMORY;
    }

    if (!is_absolute_path(filename) && parser->name != NULL) {
        ptrdiff_t fname_len = (ptrdiff_t)strlen(parser->name) - 1;
        while (fname_len >= 0 && !compat_is_path_sep(parser->name[fname_len])) {
            fname_len--;
        }
        if (fname_len >= 0) {
            sstr_append_of(raw_file, parser->name, (size_t)(fname_len + 1));
        }
    }
    sstr_append_cstr(raw_file, filename);

    // Clean up token text
    if (token->txt) {
        sstr_free(token->txt);
        token->txt = NULL;
    }

    sstr_t file = normalize_path(sstr_cstr(raw_file));
    sstr_free(raw_file);
    if (file == NULL) {
        PERROR(parser, "memory allocation failed for normalized file path");
        return JSON_GEN_ERROR_MEMORY;
    }

    // Check for circular includes (compare normalized paths)
    for (struct include_node* node = parser->include_stack; node; node = node->parent) {
        if (node->path == NULL) continue;
        sstr_t norm_node = normalize_path(node->path);
        int same = (norm_node != NULL && sstr_compare(norm_node, file) == 0);
        sstr_free(norm_node);
        if (same) {
            PERROR(parser, "circular include detected: \"%s\"", sstr_cstr(file));
            sstr_free(file);
            return JSON_GEN_ERROR_PARSE;
        }
    }

    // read the contents of the file
    sstr_t sub_content = sstr_new();
    if (sub_content == NULL) {
        PERROR(parser, "memory allocation failed for file content");
        sstr_free(file);
        return JSON_GEN_ERROR_MEMORY;
    }

    int r = read_file(sstr_cstr(file), sub_content);
    if (r != 0) {
        PERROR(parser, "include file \"%s\" not found", sstr_cstr(file));
        sstr_free(sub_content);
        sstr_free(file);
        return JSON_GEN_ERROR_FILE_IO;
    }

    const char* owned_name = parser_intern_filename(parser, sstr_cstr(file));

    // then parse it.
    struct struct_parser sub_parser;
    sub_parser.name = (char*)owned_name;
    sub_parser.pos.col = 0;
    sub_parser.pos.line = 1;
    sub_parser.pos.offset = 0;
    sub_parser.struct_map = parser->struct_map;
    sub_parser.enum_map = parser->enum_map;
    sub_parser.oneof_map = parser->oneof_map;
    sub_parser.owned_filenames = NULL;
    sub_parser.owned_filenames_root =
        parser->owned_filenames_root ? parser->owned_filenames_root
                                     : &parser->owned_filenames;
    struct include_node this_node;
    this_node.path = owned_name;
    this_node.parent = parser->include_stack;
    sub_parser.include_stack = &this_node;
    sub_parser.diag = diag_engine_new(owned_name, sstr_cstr(sub_content),
                                      (long)sstr_length(sub_content));
    r = struct_parser_parse(&sub_parser, sub_content);
    if (sub_parser.diag) {
        diag_print_all(sub_parser.diag, stderr);
        if (diag_has_errors(sub_parser.diag)) {
            r = JSON_GEN_ERROR_PARSE;
            PERROR(parser, "errors in included file \"%s\"", owned_name);
        }
        diag_engine_free(sub_parser.diag);
        sub_parser.diag = NULL;
    }
    sstr_free(sub_content);
    sstr_free(file);

    return r;
}

static const char* top_level_item_name(enum top_level_item_kind kind) {
    switch (kind) {
        case TOP_LEVEL_ITEM_STRUCT:
            return "struct";
        case TOP_LEVEL_ITEM_ENUM:
            return "enum";
        case TOP_LEVEL_ITEM_ONEOF:
            return "oneof";
        default:
            return "item";
    }
}

static const char* top_level_item_defined_as_name(enum top_level_item_kind kind) {
    switch (kind) {
        case TOP_LEVEL_ITEM_STRUCT:
            return "a struct";
        case TOP_LEVEL_ITEM_ENUM:
            return "an enum";
        case TOP_LEVEL_ITEM_ONEOF:
            return "a oneof";
        default:
            return "an item";
    }
}

static struct hash_map* top_level_item_map(struct struct_parser* parser,
                                           enum top_level_item_kind kind) {
    switch (kind) {
        case TOP_LEVEL_ITEM_STRUCT:
            return parser->struct_map;
        case TOP_LEVEL_ITEM_ENUM:
            return parser->enum_map;
        case TOP_LEVEL_ITEM_ONEOF:
            return parser->oneof_map;
        default:
            return NULL;
    }
}

static int check_top_level_name_available(struct struct_parser* parser,
                                          sstr_t name,
                                          enum top_level_item_kind kind) {
    void* existing = NULL;
    struct hash_map* current_map = top_level_item_map(parser, kind);

    if (current_map != NULL &&
        hash_map_find(current_map, name, &existing) == HASH_MAP_OK) {
        PERROR(parser, "duplicate %s name '%s'",
               top_level_item_name(kind), sstr_cstr(name));
        return -1;
    }
    if (kind != TOP_LEVEL_ITEM_STRUCT &&
        hash_map_find(parser->struct_map, name, &existing) == HASH_MAP_OK) {
        PERROR(parser, "'%s' already defined as %s", sstr_cstr(name),
               top_level_item_defined_as_name(TOP_LEVEL_ITEM_STRUCT));
        return -1;
    }
    if (kind != TOP_LEVEL_ITEM_ENUM &&
        hash_map_find(parser->enum_map, name, &existing) == HASH_MAP_OK) {
        PERROR(parser, "'%s' already defined as %s", sstr_cstr(name),
               top_level_item_defined_as_name(TOP_LEVEL_ITEM_ENUM));
        return -1;
    }
    if (kind != TOP_LEVEL_ITEM_ONEOF &&
        hash_map_find(parser->oneof_map, name, &existing) == HASH_MAP_OK) {
        PERROR(parser, "'%s' already defined as %s", sstr_cstr(name),
               top_level_item_defined_as_name(TOP_LEVEL_ITEM_ONEOF));
        return -1;
    }
    return 0;
}

static int register_top_level_item(struct struct_parser* parser, sstr_t name,
                                   enum top_level_item_kind kind, void* item) {
    struct hash_map* map = top_level_item_map(parser, kind);
    if (map == NULL) {
        return -1;
    }
    if (check_top_level_name_available(parser, name, kind) != 0) {
        return -1;
    }
    if (hash_map_insert(map, sstr_dup(name), item) != HASH_MAP_OK) {
        return -1;
    }
    return 0;
}

// skip semicolons and commas, return the next meaningful token
static int next_meaningful_token(struct struct_parser* parser, sstr_t content,
                                 struct struct_token* token) {
    int tk = next_token(parser, content, token);
    while (tk == TOKEN_SEMICOLON || tk == TOKEN_COMMA) {
        tk = next_token(parser, content, token);
    }
    return tk;
}

/**
 * @brief Look up a primitive type name and return its FIELD_TYPE_* enum value.
 * @return The corresponding FIELD_TYPE_* value, or -1 if not a primitive type.
 */
static int lookup_primitive_type(sstr_t type_name) {
    static const struct {
        const char* name;
        int type_id;
    } type_table[] = {
        { TYPE_NAME_INT,    FIELD_TYPE_INT },
        { TYPE_NAME_BOOL,   FIELD_TYPE_BOOL },
        { TYPE_NAME_LONG,   FIELD_TYPE_LONG },
        { TYPE_NAME_FLOAT,  FIELD_TYPE_FLOAT },
        { TYPE_NAME_DOUBLE, FIELD_TYPE_DOUBLE },
        { TYPE_NAME_SSTR,   FIELD_TYPE_SSTR },
        { TYPE_NAME_INT8,   FIELD_TYPE_INT8 },
        { TYPE_NAME_INT16,  FIELD_TYPE_INT16 },
        { TYPE_NAME_INT32,  FIELD_TYPE_INT32 },
        { TYPE_NAME_INT64,  FIELD_TYPE_INT64 },
        { TYPE_NAME_UINT8,  FIELD_TYPE_UINT8 },
        { TYPE_NAME_UINT16, FIELD_TYPE_UINT16 },
        { TYPE_NAME_UINT32, FIELD_TYPE_UINT32 },
        { TYPE_NAME_UINT64, FIELD_TYPE_UINT64 },
    };
    for (int i = 0; i < (int)(sizeof(type_table) / sizeof(type_table[0])); i++) {
        if (sstr_compare_c(type_name, type_table[i].name) == 0) {
            return type_table[i].type_id;
        }
    }
    return -1;
}

/**
 * @brief Parse a map<key_type, value_type> field type.
 * Expects the tokenizer to have just consumed "map". Reads the <K,V> parameter.
 * @return 0 on success, -1 on error.
 */
static int parse_map_field(struct struct_parser* parser, sstr_t content,
                           struct struct_token* token, struct struct_field* field,
                           sstr_t type_name) {
    token->txt = NULL;
    next_token(parser, content, token);
    if (token->type != TOKEN_ANGLE_STRING) {
        PERROR(parser, "expected '<key_type, value_type>' after 'map'");
        sstr_free(type_name);
        return -1;
    }
    // token->txt contains e.g. "sstr_t, int"
    char* raw_start = sstr_cstr(token->txt);
    char* raw_end = raw_start + sstr_length(token->txt);
    char* comma = strchr(raw_start, ',');
    if (comma == NULL) {
        PERROR(parser, "expected ',' in map type parameters");
        sstr_free(type_name);
        return -1;
    }
    // extract and trim key type
    char* key_start = raw_start;
    while (key_start < comma && isspace((unsigned char)*key_start)) key_start++;
    char* key_end = comma;
    while (key_end > key_start && isspace((unsigned char)*(key_end - 1))) key_end--;
    // extract and trim value type
    char* val_start = comma + 1;
    while (val_start < raw_end && isspace((unsigned char)*val_start)) val_start++;
    char* val_end = raw_end;
    while (val_end > val_start && isspace((unsigned char)*(val_end - 1))) val_end--;

    // validate key type is sstr_t
    size_t key_len = (size_t)(key_end - key_start);
    if (key_len != 6 || strncmp(key_start, "sstr_t", 6) != 0) {
        PERROR(parser, "map key type must be 'sstr_t', got '%.*s'",
               (int)key_len, key_start);
        sstr_free(type_name);
        return -1;
    }

    size_t val_len = (size_t)(val_end - val_start);
    if (val_len == 0) {
        PERROR(parser, "expected value type in map<sstr_t, V>");
        sstr_free(type_name);
        return -1;
    }

    // determine value type (forward-referenced enums/oneofs are resolved in validate)
    sstr_t val_type_name = sstr_of(val_start, val_len);
    int map_val_type = lookup_primitive_type(val_type_name);
    if (map_val_type < 0) {
        void* existing = NULL;
        if (hash_map_find(parser->enum_map, val_type_name, &existing) == HASH_MAP_OK) {
            map_val_type = FIELD_TYPE_ENUM;
        } else if (hash_map_find(parser->oneof_map, val_type_name, &existing) == HASH_MAP_OK) {
            map_val_type = FIELD_TYPE_ONEOF;
        } else {
            map_val_type = FIELD_TYPE_STRUCT;
        }
    }

    field->type = FIELD_TYPE_MAP;
    field->map_value_type = map_val_type;
    if (map_val_type == FIELD_TYPE_BOOL) {
        field->map_value_type_name = sstr("int");
        sstr_free(val_type_name);
    } else {
        field->map_value_type_name = val_type_name;
    }
    field->type_name = type_name;
    sstr_free(token->txt);
    token->txt = NULL;
    return 0;
}

static int struct_parse_field(struct struct_parser* parser, sstr_t content,
                              struct struct_token* token,
                              struct struct_field* field) {
    sstr_t type_name = NULL;
    int type_id = 0;

    // ignore ';'
    int tk = next_token(parser, content, token);
    while (tk == TOKEN_SEMICOLON) {
        tk = next_token(parser, content, token);
    }

    // return if end of struct
    if (tk == TOKEN_RIGHT_BRACE) {
        return 0;
    }

    // parse @json "alias", @deprecated, optional, and nullable in any order
    for (;;) {
        if (tk == TOKEN_AT) {
            tk = next_token(parser, content, token);
            if (tk != TOKEN_IDENTIFY) {
                PERROR(parser, "expected annotation name after '@', found '%s'",
                       token_type_str(token));
                return -1;
            }
            if (sstr_compare_c(token->txt, "json") == 0) {
                sstr_free(token->txt);
                token->txt = NULL;
                tk = next_token(parser, content, token);
                if (tk != TOKEN_STRING) {
                    PERROR(parser, "expected string after '@json', found '%s'",
                           token_type_str(token));
                    return -1;
                }
                if (field->json_name != NULL) {
                    sstr_free(field->json_name);
                }
                field->json_name = token->txt;
                token->txt = NULL;
            } else if (sstr_compare_c(token->txt, "deprecated") == 0) {
                field->is_deprecated = 1;
                sstr_free(token->txt);
                token->txt = NULL;
            } else {
                PERROR(parser, "unknown annotation '@%s'",
                       sstr_cstr(token->txt));
                return -1;
            }
            tk = next_token(parser, content, token);
            continue;
        }
        if (tk == TOKEN_IDENTIFY && token->txt != NULL &&
            (sstr_compare_c(token->txt, "optional") == 0 ||
             sstr_compare_c(token->txt, "nullable") == 0)) {
            if (sstr_compare_c(token->txt, "optional") == 0) {
                field->is_optional = 1;
            } else {
                field->is_nullable = 1;
            }
            sstr_free(token->txt);
            token->txt = NULL;
            tk = next_token(parser, content, token);
            continue;
        }
        break;
    }

    // field type
    if (tk != TOKEN_IDENTIFY) {
        PERROR(parser, "expected type name, found '%s'",
               token_type_str(token));
        return -1;
    }

    if (sstr_length(token->txt) == 0) {
        PERROR(parser, "expected type name, found empty string");
        return -1;
    }

    type_name = token->txt;

    // capture field source position (type token location)
    field->line = parser->pos.line;
    field->col = parser->pos.col;

    // field type MUST not be 'struct', it's a reserved keyword.
    if (sstr_compare_c(type_name, "struct") == 0) {
        PERROR(parser,
               "expected field type, found reserve keyword 'struct'");
        token->txt = NULL;
        sstr_free(type_name);
        return -1;
    }

    // handle map<key_type, value_type> syntax
    if (sstr_compare_c(type_name, "map") == 0) {
        type_id = FIELD_TYPE_MAP;
        if (parse_map_field(parser, content, token, field, type_name) < 0) {
            return -1;
        }
        goto parse_field_name;
    }

    // get type id of typename (forward-referenced enums/oneofs resolved in validate)
    type_id = lookup_primitive_type(type_name);
    if (type_id < 0) {
        void* enum_val = NULL;
        void* oneof_val = NULL;
        if (hash_map_find(parser->enum_map, type_name, &enum_val) == HASH_MAP_OK) {
            type_id = FIELD_TYPE_ENUM;
        } else if (hash_map_find(parser->oneof_map, type_name, &oneof_val) == HASH_MAP_OK) {
            type_id = FIELD_TYPE_ONEOF;
        } else {
            type_id = FIELD_TYPE_STRUCT;
        }
    }
    field->type = type_id;
    // treat bool as int, because no 'bool' scalar type in C.
    if (type_id == FIELD_TYPE_BOOL) {
        field->type_name = sstr("int");
    } else {
        field->type_name = type_name;
        token->txt = NULL;
    }

    // field name
parse_field_name:
    tk = next_token(parser, content, token);
    if (tk != TOKEN_IDENTIFY) {
        PERROR(parser, "expected field name, found '%s'",
               token_type_str(token));
        return -1;
    }
    field->name = token->txt;
    token->txt = NULL;

    // field end or array []
    tk = next_token(parser, content, token);
    if (tk == TOKEN_LEFT_BRACKET) {
        field->is_array = 1;
        tk = next_token(parser, content, token);
        if (token->type == TOKEN_INTEGER) {
            // fixed-size array: parse the size safely
            errno = 0;
            char* endp = NULL;
            long sz = strtol(sstr_cstr(token->txt), &endp, 0);
            if (errno == ERANGE || sz <= 0 || sz > INT_MAX ||
                (endp && *endp != '\0')) {
                PERROR(parser, "array size must be a positive integer within int range");
                return -1;
            }
            if (field->type == FIELD_TYPE_MAP) {
                PERROR(parser, "fixed-size arrays of maps are not supported; use dynamic array '[]'");
                return -1;
            }
            field->array_size = (int)sz;
            tk = next_token(parser, content, token);
        }
        if (tk != TOKEN_RIGHT_BRACKET) {
            PERROR(parser, "expected ']', found '%s'",
                   token_type_str(token));
            return -1;
        }

        tk = next_token(parser, content, token);
    }
    // parse default value: = <literal>;
    if (tk == TOKEN_EQUAL) {
        if (field->is_array) {
            PERROR(parser, "default values are not supported for array fields");
            return -1;
        }
        if (field->type == FIELD_TYPE_MAP) {
            PERROR(parser, "default values are not supported for map fields");
            return -1;
        }
        if (field->type == FIELD_TYPE_ONEOF) {
            PERROR(parser, "default values are not supported for oneof fields");
            return -1;
        }
        tk = next_token(parser, content, token);
        if (tk != TOKEN_INTEGER && tk != TOKEN_FLOAT &&
            tk != TOKEN_IDENTIFY && tk != TOKEN_STRING) {
            PERROR(parser, "expected default value after '=', found '%s'",
                   token_type_str(token));
            return -1;
        }
        /* Reject struct defaults now if already known to be a struct (not forward enum/oneof) */
        if (field->type == FIELD_TYPE_STRUCT) {
            void* found_struct = NULL;
            if (hash_map_find(parser->struct_map, field->type_name, &found_struct) == HASH_MAP_OK) {
                PERROR(parser, "default values are not supported for struct fields");
                return -1;
            }
        }
        field->default_value = token->txt;
        field->default_token_type = tk;
        token->txt = NULL;
        field->has_default = 1;
        tk = next_token(parser, content, token);
    }
    if (tk != TOKEN_SEMICOLON) {
        PERROR(parser, "expected ';', found '%s'", token_type_str(token));
        return -1;
    }
    return 0;
}

// parse an enum body: name '{' value0, value1, ... '}'
// the 'enum' keyword must already be consumed by caller.
static int parse_enum_body(struct struct_parser* parser, sstr_t content,
                           struct struct_token* token) {
    // 'name'
    int tk = next_token(parser, content, token);
    if (tk != TOKEN_IDENTIFY) {
        PERROR(parser, "expected enum name, found '%s'",
               token_type_str(token));
        return -1;
    }
    sstr_t enum_name = token->txt;
    token->txt = NULL;
    int enum_name_line = parser->pos.line;
    int enum_name_col = parser->pos.col;

    // '{'
    tk = next_token(parser, content, token);
    if (tk != TOKEN_LEFT_BRACE) {
        PERROR(parser, "expected '{', found '%s'",
               token_type_str(token));
        sstr_free(enum_name);
        return -1;
    }

    struct enum_container* ec =
        (struct enum_container*)malloc(sizeof(struct enum_container));
    if (ec == NULL) {
        sstr_free(enum_name);
        return -1;
    }
    ec->name = enum_name;
    ec->values = NULL;
    ec->count = 0;
    ec->name_line = enum_name_line;
    ec->name_col = enum_name_col;
    ec->filename = parser->name;

    // parse enum values: [@deprecated] IDENT [, IDENT]* '}'
    int had_error = 0;
    while (1) {
        tk = next_meaningful_token(parser, content, token);
        if (tk == TOKEN_RIGHT_BRACE) {
            break;
        }
        if (tk == TOKEN_EOF) {
            PERROR(parser, "unexpected end of file in enum '%s'",
                   sstr_cstr(enum_name));
            enum_container_free(ec);
            return -1;
        }

        // parse optional @deprecated annotation on enum value
        int value_deprecated = 0;
        if (tk == TOKEN_AT) {
            tk = next_token(parser, content, token);
            if (tk != TOKEN_IDENTIFY ||
                sstr_compare_c(token->txt, "deprecated") != 0) {
                PERROR(parser,
                       "expected 'deprecated' after '@' in enum, found '%s'",
                       token_type_str(token));
                had_error = 1;
                while (token->type != TOKEN_COMMA &&
                       token->type != TOKEN_SEMICOLON &&
                       token->type != TOKEN_RIGHT_BRACE &&
                       token->type != TOKEN_EOF) {
                    next_token(parser, content, token);
                }
                if (token->type == TOKEN_RIGHT_BRACE) break;
                continue;
            }
            value_deprecated = 1;
            sstr_free(token->txt);
            token->txt = NULL;
            tk = next_token(parser, content, token);
        }

        if (tk != TOKEN_IDENTIFY) {
            PERROR(parser, "expected enum value name, found '%s'",
                   token_type_str(token));
            had_error = 1;
            /* skip to next comma, semicolon, or closing brace */
            while (token->type != TOKEN_COMMA &&
                   token->type != TOKEN_SEMICOLON &&
                   token->type != TOKEN_RIGHT_BRACE &&
                   token->type != TOKEN_EOF) {
                next_token(parser, content, token);
            }
            if (token->type == TOKEN_RIGHT_BRACE) break;
            continue;
        }
        struct enum_value* ev =
            (struct enum_value*)malloc(sizeof(struct enum_value));
        if (ev == NULL) {
            enum_container_free(ec);
            return -1;
        }
        ev->name = token->txt;
        token->txt = NULL;
        ev->index = ec->count;
        ev->is_deprecated = value_deprecated;
        ev->line = parser->pos.line;
        ev->col = parser->pos.col;
        ev->next = ec->values;
        ec->values = ev;
        ec->count++;

        // optional comma or semicolon separator
        tk = next_token(parser, content, token);
        if (tk == TOKEN_RIGHT_BRACE) {
            break;
        }
        if (tk != TOKEN_SEMICOLON && tk != TOKEN_COMMA) {
            PERROR(parser, "expected ',' or ';' or '}' in enum, found '%s'",
                   token_type_str(token));
            had_error = 1;
            /* skip to next comma, semicolon, or closing brace */
            while (token->type != TOKEN_COMMA &&
                   token->type != TOKEN_SEMICOLON &&
                   token->type != TOKEN_RIGHT_BRACE &&
                   token->type != TOKEN_EOF) {
                next_token(parser, content, token);
            }
            if (token->type == TOKEN_RIGHT_BRACE) break;
        }
    }

    // reverse the values list so they are in order
    struct enum_value* prev = NULL;
    struct enum_value* cur = ec->values;
    while (cur) {
        struct enum_value* next = cur->next;
        cur->next = prev;
        prev = cur;
        cur = next;
    }
    ec->values = prev;
    // re-index after reversing
    int idx = 0;
    for (struct enum_value* v = ec->values; v; v = v->next) {
        v->index = idx++;
    }

    if (register_top_level_item(parser, ec->name, TOP_LEVEL_ITEM_ENUM, ec) !=
        0) {
        enum_container_free(ec);
        return -1;
    }
    return had_error ? -1 : 0;
}

// parse a oneof body: name '{' [@tag "tagname"] (StructType variant_name ';')+ '}'
// the 'oneof' keyword must already be consumed by caller.
static int parse_oneof_body(struct struct_parser* parser, sstr_t content,
                             struct struct_token* token) {
    // 'name'
    int tk = next_token(parser, content, token);
    if (tk != TOKEN_IDENTIFY) {
        PERROR(parser, "expected oneof name, found '%s'",
               token_type_str(token));
        return -1;
    }
    sstr_t oneof_name = token->txt;
    token->txt = NULL;
    int oneof_name_line = parser->pos.line;
    int oneof_name_col = parser->pos.col;

    // '{'
    tk = next_token(parser, content, token);
    if (tk != TOKEN_LEFT_BRACE) {
        PERROR(parser, "expected '{', found '%s'",
               token_type_str(token));
        sstr_free(oneof_name);
        return -1;
    }

    struct oneof_container* oc =
        (struct oneof_container*)malloc(sizeof(struct oneof_container));
    if (oc == NULL) {
        sstr_free(oneof_name);
        return -1;
    }
    oc->name = oneof_name;
    oc->tag_field = sstr("type");  // default tag field name
    oc->variants = NULL;
    oc->count = 0;
    oc->name_line = oneof_name_line;
    oc->name_col = oneof_name_col;
    oc->filename = parser->name;

    int had_error = 0;
    while (1) {
        tk = next_meaningful_token(parser, content, token);
        if (tk == TOKEN_RIGHT_BRACE) {
            break;
        }
        if (tk == TOKEN_EOF) {
            PERROR(parser, "unexpected end of file in oneof '%s'",
                   sstr_cstr(oneof_name));
            oneof_container_free(oc);
            return -1;
        }

        // @tag "field_name" or @deprecated annotation (repeatable)
        int variant_deprecated = 0;
        int saw_tag = 0;
        while (tk == TOKEN_AT) {
            tk = next_token(parser, content, token);
            if (tk != TOKEN_IDENTIFY) {
                PERROR(parser, "expected annotation name after '@' in oneof, found '%s'",
                       token_type_str(token));
                had_error = 1;
                saw_tag = 1;
                break;
            }
            if (sstr_compare_c(token->txt, "tag") == 0) {
                sstr_free(token->txt);
                token->txt = NULL;
                tk = next_token(parser, content, token);
                if (tk != TOKEN_STRING) {
                    PERROR(parser, "expected string after '@tag' in oneof, found '%s'",
                           token_type_str(token));
                    had_error = 1;
                    saw_tag = 1;
                    break;
                }
                if (sstr_length(token->txt) == 0) {
                    PERROR(parser, "@tag field name cannot be empty");
                    had_error = 1;
                    saw_tag = 1;
                    break;
                }
                sstr_free(oc->tag_field);
                oc->tag_field = token->txt;
                token->txt = NULL;
                saw_tag = 1;
                break;
            } else if (sstr_compare_c(token->txt, "deprecated") == 0) {
                variant_deprecated = 1;
                sstr_free(token->txt);
                token->txt = NULL;
                tk = next_token(parser, content, token);
            } else {
                PERROR(parser, "unknown annotation '@%s' in oneof",
                       sstr_cstr(token->txt));
                had_error = 1;
                saw_tag = 1;
                break;
            }
        }
        if (saw_tag) {
            continue;
        }

        // expect: StructType variant_name ';'
        if (tk != TOKEN_IDENTIFY) {
            PERROR(parser, "expected struct type name in oneof, found '%s'",
                   token_type_str(token));
            had_error = 1;
            while (token->type != TOKEN_SEMICOLON &&
                   token->type != TOKEN_RIGHT_BRACE &&
                   token->type != TOKEN_EOF) {
                next_token(parser, content, token);
            }
            if (token->type == TOKEN_RIGHT_BRACE) break;
            continue;
        }
        sstr_t struct_type = token->txt;
        token->txt = NULL;

        tk = next_token(parser, content, token);
        if (tk != TOKEN_IDENTIFY) {
            PERROR(parser, "expected variant name in oneof, found '%s'",
                   token_type_str(token));
            sstr_free(struct_type);
            had_error = 1;
            while (token->type != TOKEN_SEMICOLON &&
                   token->type != TOKEN_RIGHT_BRACE &&
                   token->type != TOKEN_EOF) {
                next_token(parser, content, token);
            }
            if (token->type == TOKEN_RIGHT_BRACE) break;
            continue;
        }
        sstr_t variant_name = token->txt;
        int variant_line = parser->pos.line;
        int variant_col = parser->pos.col;
        token->txt = NULL;

        tk = next_token(parser, content, token);
        if (tk != TOKEN_SEMICOLON) {
            PERROR(parser, "expected ';' after variant declaration, found '%s'",
                   token_type_str(token));
            sstr_free(struct_type);
            sstr_free(variant_name);
            had_error = 1;
            while (token->type != TOKEN_SEMICOLON &&
                   token->type != TOKEN_RIGHT_BRACE &&
                   token->type != TOKEN_EOF) {
                next_token(parser, content, token);
            }
            if (token->type == TOKEN_RIGHT_BRACE) break;
            continue;
        }

        struct oneof_variant* v =
            (struct oneof_variant*)malloc(sizeof(struct oneof_variant));
        if (v == NULL) {
            sstr_free(struct_type);
            sstr_free(variant_name);
            oneof_container_free(oc);
            return -1;
        }
        v->name = variant_name;
        v->struct_type_name = struct_type;
        v->index = oc->count;
        v->is_deprecated = variant_deprecated;
        v->line = variant_line;
        v->col = variant_col;
        v->next = oc->variants;
        oc->variants = v;
        oc->count++;
    }

    if (oc->count == 0) {
        PERROR(parser, "oneof '%s' has no variants", sstr_cstr(oneof_name));
        oneof_container_free(oc);
        return -1;
    }

    // reverse the variants list so they are in order
    struct oneof_variant* prev = NULL;
    struct oneof_variant* cur = oc->variants;
    while (cur) {
        struct oneof_variant* next = cur->next;
        cur->next = prev;
        prev = cur;
        cur = next;
    }
    oc->variants = prev;
    // re-index after reversing
    int idx = 0;
    for (struct oneof_variant* v = oc->variants; v; v = v->next) {
        v->index = idx++;
    }

    if (register_top_level_item(parser, oc->name, TOP_LEVEL_ITEM_ONEOF, oc) !=
        0) {
        oneof_container_free(oc);
        return -1;
    }
    return had_error ? -1 : 0;
}

// parse a struct body: name '{' fields '}'
// the 'struct' keyword must already be consumed by caller.
static int parse_struct_body(struct struct_parser* parser, sstr_t content,
                             struct struct_token* token,
                             struct struct_container* sct) {
    // 'name'
    int tk = next_token(parser, content, token);
    if (tk != TOKEN_IDENTIFY) {
        PERROR(parser, "expected struct name, found '%s'",
               token_type_str(token));
        return -1;
    }
    sstr_t struct_name = token->txt;
    sct->name = struct_name;
    sct->name_line = parser->pos.line;
    sct->name_col = parser->pos.col;
    sct->filename = parser->name;
    token->txt = NULL;

    // '{'
    tk = next_token(parser, content, token);
    if (tk != TOKEN_LEFT_BRACE) {
        PERROR(parser, "expected '{', found '%s'", token_type_str(token));
        return -1;
    }

    // struct fields
    int had_error = 0;
    while (token->type != TOKEN_RIGHT_BRACE && token->type != TOKEN_EOF &&
           token->type != TOKEN_ERROR) {
        // field
        struct struct_field* field = struct_field_new(NULL, 0, NULL);
        if (field == NULL) {
            return JSON_GEN_ERROR_MEMORY;
        }
        int r = struct_parse_field(parser, content, token, field);
        if (r != 0) {
            struct_field_free(field);
            had_error = 1;
            // recovery: skip to next semicolon or closing brace
            skip_to_semicolon(parser, content, token);
            continue;
        }
        if (token->type == TOKEN_RIGHT_BRACE) {
            struct_field_free(field);
            break;
        }
        struct_field_add(&sct->fields, field);
#ifdef JSON_DEBUG
        printf("%s: inserting field: field name=%s typename=%s\n",
               sstr_cstr(struct_name), sstr_cstr(field->name),
               sstr_cstr(field->type_name));
#endif
    }
    // fields until '}'

    return had_error ? -1 : 0;
}

static int parse_struct_definition(struct struct_parser* parser, sstr_t content,
                                   struct struct_token* token) {
    struct struct_container* sct = struct_container_new();
    if (sct == NULL) {
        return JSON_GEN_ERROR_MEMORY;
    }

    int r = parse_struct_body(parser, content, token, sct);
    if (r != 0) {
        struct_container_free(sct);
        return r;
    }
    if (sct->name == NULL) {
        struct_container_free(sct);
        return 0;
    }

    // we insert fields into sct->fields at the head of the list, so reverse.
    struct_field_reverse(&sct->fields);
    if (register_top_level_item(parser, sct->name, TOP_LEVEL_ITEM_STRUCT, sct) !=
        0) {
        struct_container_free(sct);
        return -1;
    }
    return 0;
}

static int parse_top_level_item(struct struct_parser* parser, sstr_t content,
                                struct struct_token* token) {
    switch (top_level_item_kind_from_token(token)) {
        case TOP_LEVEL_ITEM_INCLUDE:
            return parse_include_directive(parser, content, token);
        case TOP_LEVEL_ITEM_STRUCT:
            return parse_struct_definition(parser, content, token);
        case TOP_LEVEL_ITEM_ENUM:
            return parse_enum_body(parser, content, token);
        case TOP_LEVEL_ITEM_ONEOF:
            return parse_oneof_body(parser, content, token);
        default:
            PERROR(parser,
                   "expected 'struct', 'enum', 'oneof' or '#include', found '%s'",
                   token_type_str(token));
            return JSON_GEN_ERROR_PARSE;
    }
}

// parse a struct definition file.
// return 0 if success, negative if error
// if success, the parser->struct_map will store all structs.
int struct_parser_parse(struct struct_parser* parser, sstr_t content) {
    struct struct_token token;
    token.txt = NULL;
    token.type = 0;
    int had_error = 0;

    // Create diag engine if not already set (top-level parse)
    int owns_diag = 0;
    if (parser->diag == NULL) {
        parser->diag = diag_engine_new(
            parser->name, sstr_cstr(content), (long)sstr_length(content));
        if (parser->diag == NULL) {
            fprintf(stderr, "fatal: failed to allocate diagnostic engine\n");
            return JSON_GEN_ERROR_MEMORY;
        }
        owns_diag = 1;
    }

    while (1) {
        int tk = next_meaningful_token(parser, content, &token);
        if (tk == TOKEN_EOF) {
            break;
        }

        if (top_level_item_kind_from_token(&token) == TOP_LEVEL_ITEM_INVALID) {
            PERROR(parser, "expected 'struct', 'enum', 'oneof' or '#include', found '%s'",
                   token_type_str(&token));
            had_error = 1;
            // recovery: skip to next top-level keyword
            skip_to_top_level(parser, content, &token);
            // Re-check what we landed on
            if (token.type == TOKEN_EOF) {
                break;
            }
        }

        int r = parse_top_level_item(parser, content, &token);
        if (r != 0) {
            // error already recorded; continue parsing
            had_error = 1;
            continue;
        }
    }
    token_clear(&token);

    // Print diagnostics and return error status
    if (owns_diag) {
        diag_print_all(parser->diag, stderr);
    }
    if (had_error || diag_has_errors(parser->diag)) {
        return JSON_GEN_ERROR_PARSE;
    }

    return 0;
}

/* ---- C11 keyword list for identifier validation ---- */
static const char* c_keywords[] = {
    "auto", "break", "case", "char", "const", "continue", "default", "do",
    "double", "else", "enum", "extern", "float", "for", "goto", "if",
    "inline", "int", "long", "register", "restrict", "return", "short",
    "signed", "sizeof", "static", "struct", "switch", "typedef", "union",
    "unsigned", "void", "volatile", "while",
    "_Alignas", "_Alignof", "_Atomic", "_Bool", "_Complex", "_Generic",
    "_Imaginary", "_Noreturn", "_Static_assert", "_Thread_local",
    NULL
};

static int is_c_keyword(const char* name) {
    for (const char** kw = c_keywords; *kw; kw++) {
        if (strcmp(name, *kw) == 0) return 1;
    }
    return 0;
}

/* ---- Two-pass type resolution & Validation callbacks ---- */

struct validate_ctx {
    struct diag_engine* diag;
    struct hash_map* struct_map;
    struct hash_map* enum_map;
    struct hash_map* oneof_map;
};

/* Pass 1: resolve forward references to enums and oneofs in struct/map fields */
static void resolve_struct_field_types(void* key, void* value, void* ptr) {
    (void)key;
    struct struct_container* sct = (struct struct_container*)value;
    struct validate_ctx* ctx = (struct validate_ctx*)ptr;
    for (struct struct_field* f = sct->fields; f; f = f->next) {
        void* found = NULL;
        if (f->type == FIELD_TYPE_STRUCT) {
            if (hash_map_find(ctx->enum_map, f->type_name, &found) == HASH_MAP_OK) {
                f->type = FIELD_TYPE_ENUM;
            } else if (hash_map_find(ctx->oneof_map, f->type_name, &found) == HASH_MAP_OK) {
                f->type = FIELD_TYPE_ONEOF;
            }
        } else if (f->type == FIELD_TYPE_MAP &&
                   f->map_value_type == FIELD_TYPE_STRUCT) {
            if (hash_map_find(ctx->enum_map, f->map_value_type_name, &found) == HASH_MAP_OK) {
                f->map_value_type = FIELD_TYPE_ENUM;
            } else if (hash_map_find(ctx->oneof_map, f->map_value_type_name, &found) == HASH_MAP_OK) {
                f->map_value_type = FIELD_TYPE_ONEOF;
            }
        }
    }
}

static void validate_field_default(struct struct_field* f, const char* sname,
                                   struct validate_ctx* ctx) {
    if (!f->has_default || f->default_value == NULL) return;
    const char* dv = sstr_cstr(f->default_value);
    int dtk = f->default_token_type;

    if (f->type == FIELD_TYPE_STRUCT) {
        diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                  "default values are not supported for struct field '%s' in struct '%s'",
                  sstr_cstr(f->name), sname);
        return;
    }
    if (f->type == FIELD_TYPE_ONEOF) {
        diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                  "default values are not supported for oneof field '%s' in struct '%s'",
                  sstr_cstr(f->name), sname);
        return;
    }
    if (f->type == FIELD_TYPE_ENUM) {
        if (dtk != TOKEN_IDENTIFY) {
            diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                      "default value for enum field '%s' in struct '%s' must be an enum constant identifier",
                      sstr_cstr(f->name), sname);
            return;
        }
        void* found = NULL;
        if (hash_map_find(ctx->enum_map, f->type_name, &found) == HASH_MAP_OK) {
            struct enum_container* ec = (struct enum_container*)found;
            int valid = 0;
            for (struct enum_value* v = ec->values; v; v = v->next) {
                if (sstr_compare(f->default_value, v->name) == 0) {
                    valid = 1;
                    break;
                }
            }
            if (!valid) {
                diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                          "default value '%s' is not a valid constant of enum '%s'",
                          dv, sstr_cstr(f->type_name));
            }
        }
        return;
    }
    if (f->type == FIELD_TYPE_SSTR) {
        if (dtk != TOKEN_STRING) {
            diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                      "default value for string field '%s' in struct '%s' must be a string literal",
                      sstr_cstr(f->name), sname);
        }
        return;
    }
    if (f->type == FIELD_TYPE_BOOL) {
        if (!(dtk == TOKEN_IDENTIFY &&
              (strcmp(dv, "true") == 0 || strcmp(dv, "false") == 0)) &&
            !(dtk == TOKEN_INTEGER &&
              (strcmp(dv, "0") == 0 || strcmp(dv, "1") == 0))) {
            diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                      "default value '%s' for bool field '%s' in struct '%s' must be 'true' or 'false'",
                      dv, sstr_cstr(f->name), sname);
        }
        return;
    }
    if (f->type == FIELD_TYPE_FLOAT || f->type == FIELD_TYPE_DOUBLE) {
        if (dtk != TOKEN_INTEGER && dtk != TOKEN_FLOAT) {
            diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                      "default value '%s' for floating-point field '%s' in struct '%s' must be a number",
                      dv, sstr_cstr(f->name), sname);
        }
        return;
    }
    /* Signed / unsigned integer types */
    if (dtk != TOKEN_INTEGER) {
        diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                  "default value '%s' for integer field '%s' in struct '%s' must be an integer",
                  dv, sstr_cstr(f->name), sname);
        return;
    }
    if (f->type == FIELD_TYPE_UINT8 || f->type == FIELD_TYPE_UINT16 ||
        f->type == FIELD_TYPE_UINT32 || f->type == FIELD_TYPE_UINT64) {
        if (dv[0] == '-') {
            diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                      "negative default value '%s' is not valid for unsigned field '%s' in struct '%s'",
                      dv, sstr_cstr(f->name), sname);
        }
    }
}

static void validate_struct_fields(void* key, void* value, void* ptr) {
    (void)key;
    struct struct_container* sct = (struct struct_container*)value;
    struct validate_ctx* ctx = (struct validate_ctx*)ptr;
    const char* sname = sstr_cstr(sct->name);

    /* Check for duplicate field names and duplicate effective JSON keys */
    for (struct struct_field* f = sct->fields; f; f = f->next) {
        sstr_t fk = f->json_name ? f->json_name : f->name;
        for (struct struct_field* g = f->next; g; g = g->next) {
            if (sstr_compare(f->name, g->name) == 0) {
                diag_emit(ctx->diag, DIAG_ERROR, g->line, g->col,
                          "duplicate field name '%s' in struct '%s'",
                          sstr_cstr(f->name), sname);
            } else {
                sstr_t gk = g->json_name ? g->json_name : g->name;
                if (fk && gk && sstr_compare(fk, gk) == 0) {
                    diag_emit(ctx->diag, DIAG_ERROR, g->line, g->col,
                              "duplicate JSON key '%s' in struct '%s' (fields '%s' and '%s')",
                              sstr_cstr(gk), sname,
                              sstr_cstr(f->name), sstr_cstr(g->name));
                }
            }
        }
    }

    /* Check for undefined type references */
    for (struct struct_field* f = sct->fields; f; f = f->next) {
        if (f->type == FIELD_TYPE_STRUCT) {
            void* found = NULL;
            if (hash_map_find(ctx->struct_map, f->type_name, &found) != HASH_MAP_OK) {
                diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                          "use of undefined type '%s' in struct '%s' field '%s'",
                          sstr_cstr(f->type_name), sname, sstr_cstr(f->name));
            }
        }
        if (f->type == FIELD_TYPE_ONEOF) {
            void* found = NULL;
            if (hash_map_find(ctx->oneof_map, f->type_name, &found) != HASH_MAP_OK) {
                diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                          "use of undefined oneof type '%s' in struct '%s' field '%s'",
                          sstr_cstr(f->type_name), sname, sstr_cstr(f->name));
            }
        }
        if (f->type == FIELD_TYPE_MAP && f->map_value_type == FIELD_TYPE_STRUCT) {
            void* found = NULL;
            if (hash_map_find(ctx->struct_map, f->map_value_type_name, &found) != HASH_MAP_OK) {
                diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                          "use of undefined type '%s' in struct '%s' field '%s'",
                          sstr_cstr(f->map_value_type_name), sname, sstr_cstr(f->name));
            }
        }
        if (f->type == FIELD_TYPE_MAP && f->map_value_type == FIELD_TYPE_ONEOF) {
            void* found = NULL;
            if (hash_map_find(ctx->oneof_map, f->map_value_type_name, &found) != HASH_MAP_OK) {
                diag_emit(ctx->diag, DIAG_ERROR, f->line, f->col,
                          "use of undefined oneof type '%s' in struct '%s' field '%s'",
                          sstr_cstr(f->map_value_type_name), sname, sstr_cstr(f->name));
            }
        }
    }

    /* Check for C keyword usage in field names */
    for (struct struct_field* f = sct->fields; f; f = f->next) {
        if (f->name && is_c_keyword(sstr_cstr(f->name))) {
            diag_emit(ctx->diag, DIAG_WARNING, f->line, f->col,
                      "field name '%s' in struct '%s' is a C keyword",
                      sstr_cstr(f->name), sname);
        }
    }

    /* Validate default values */
    for (struct struct_field* f = sct->fields; f; f = f->next) {
        validate_field_default(f, sname, ctx);
    }

    /* Check struct name against C keywords */
    if (sct->name && is_c_keyword(sname)) {
        diag_emit(ctx->diag, DIAG_WARNING, sct->name_line, sct->name_col,
                  "struct name '%s' is a C keyword", sname);
    }
}

static void validate_enum_values(void* key, void* value, void* ptr) {
    (void)key;
    struct enum_container* ec = (struct enum_container*)value;
    struct validate_ctx* ctx = (struct validate_ctx*)ptr;
    const char* ename = sstr_cstr(ec->name);

    /* Check for duplicate enum values (O(n^2) — fine for typical enums) */
    for (struct enum_value* v = ec->values; v; v = v->next) {
        for (struct enum_value* w = v->next; w; w = w->next) {
            if (sstr_compare(v->name, w->name) == 0) {
                diag_emit(ctx->diag, DIAG_ERROR,
                          w->line ? w->line : ec->name_line,
                          w->col ? w->col : ec->name_col,
                          "duplicate enum value '%s' in enum '%s'",
                          sstr_cstr(v->name), ename);
            }
        }
    }

    /* Check enum name against C keywords */
    if (ec->name && is_c_keyword(ename)) {
        diag_emit(ctx->diag, DIAG_WARNING, ec->name_line, ec->name_col,
                  "enum name '%s' is a C keyword", ename);
    }
}

static void validate_oneof_variants(void* key, void* value, void* ptr) {
    (void)key;
    struct oneof_container* oc = (struct oneof_container*)value;
    struct validate_ctx* ctx = (struct validate_ctx*)ptr;
    const char* oname = sstr_cstr(oc->name);

    /* Check that all variant struct types exist */
    for (struct oneof_variant* v = oc->variants; v; v = v->next) {
        void* found = NULL;
        if (hash_map_find(ctx->struct_map, v->struct_type_name, &found) != HASH_MAP_OK) {
            diag_emit(ctx->diag, DIAG_ERROR,
                      v->line ? v->line : oc->name_line,
                      v->col ? v->col : oc->name_col,
                      "variant '%s' references undefined struct '%s' in oneof '%s'",
                      sstr_cstr(v->name), sstr_cstr(v->struct_type_name), oname);
        }
        if (v->name && is_c_keyword(sstr_cstr(v->name))) {
            diag_emit(ctx->diag, DIAG_WARNING,
                      v->line ? v->line : oc->name_line,
                      v->col ? v->col : oc->name_col,
                      "variant name '%s' in oneof '%s' is a C keyword",
                      sstr_cstr(v->name), oname);
        }
    }

    /* Check for duplicate variant names */
    for (struct oneof_variant* v = oc->variants; v; v = v->next) {
        for (struct oneof_variant* w = v->next; w; w = w->next) {
            if (sstr_compare(v->name, w->name) == 0) {
                diag_emit(ctx->diag, DIAG_ERROR,
                          w->line ? w->line : oc->name_line,
                          w->col ? w->col : oc->name_col,
                          "duplicate variant name '%s' in oneof '%s'",
                          sstr_cstr(v->name), oname);
            }
        }
    }

    /* Check oneof name against C keywords */
    if (oc->name && is_c_keyword(oname)) {
        diag_emit(ctx->diag, DIAG_WARNING, oc->name_line, oc->name_col,
                  "oneof name '%s' is a C keyword", oname);
    }
}

/* DFS cycle detection for by-value struct/oneof embedding cycles */
struct cycle_ctx {
    struct validate_ctx* vctx;
    struct hash_map* state_map; /* name -> (void*)1 visiting, (void*)2 done */
};

static void dummy_free(void* p) { (void)p; }

static int check_struct_cycle(struct struct_container* sct,
                              struct cycle_ctx* cctx);

static int check_oneof_cycle(struct oneof_container* oc,
                             struct cycle_ctx* cctx) {
    for (struct oneof_variant* v = oc->variants; v; v = v->next) {
        void* found = NULL;
        if (hash_map_find(cctx->vctx->struct_map, v->struct_type_name,
                          &found) == HASH_MAP_OK) {
            if (check_struct_cycle((struct struct_container*)found, cctx)) {
                return 1;
            }
        }
    }
    return 0;
}

static int check_struct_cycle(struct struct_container* sct,
                              struct cycle_ctx* cctx) {
    if (sct == NULL) return 0;
    void* st = NULL;
    if (hash_map_find(cctx->state_map, sct->name, &st) == HASH_MAP_OK) {
        if (st == (void*)1) {
            return 1; /* cycle detected */
        }
        return 0; /* already verified acyclic */
    }
    hash_map_insert(cctx->state_map, sct->name, (void*)1);

    for (struct struct_field* f = sct->fields; f; f = f->next) {
        /* Dynamic arrays and maps hold pointers, so they break by-value cycles */
        if (f->is_array && f->array_size == 0) continue;
        if (f->type == FIELD_TYPE_MAP) continue;

        if (f->type == FIELD_TYPE_STRUCT) {
            void* found = NULL;
            if (hash_map_find(cctx->vctx->struct_map, f->type_name, &found) ==
                HASH_MAP_OK) {
                if (check_struct_cycle((struct struct_container*)found, cctx)) {
                    diag_emit(cctx->vctx->diag, DIAG_ERROR, f->line, f->col,
                              "recursive by-value cycle involving struct '%s' field '%s' of type '%s' "
                              "(use dynamic array '[]' to break recursion)",
                              sstr_cstr(sct->name), sstr_cstr(f->name),
                              sstr_cstr(f->type_name));
                    hash_map_delete(cctx->state_map, sct->name);
                    hash_map_insert(cctx->state_map, sct->name, (void*)2);
                    return 0; /* already reported */
                }
            }
        } else if (f->type == FIELD_TYPE_ONEOF) {
            void* found = NULL;
            if (hash_map_find(cctx->vctx->oneof_map, f->type_name, &found) ==
                HASH_MAP_OK) {
                if (check_oneof_cycle((struct oneof_container*)found, cctx)) {
                    diag_emit(cctx->vctx->diag, DIAG_ERROR, f->line, f->col,
                              "recursive by-value cycle involving struct '%s' field '%s' of oneof type '%s'",
                              sstr_cstr(sct->name), sstr_cstr(f->name),
                              sstr_cstr(f->type_name));
                    hash_map_delete(cctx->state_map, sct->name);
                    hash_map_insert(cctx->state_map, sct->name, (void*)2);
                    return 0;
                }
            }
        }
    }

    hash_map_delete(cctx->state_map, sct->name);
    hash_map_insert(cctx->state_map, sct->name, (void*)2);
    return 0;
}

static void check_cycle_cb(void* key, void* value, void* ptr) {
    (void)key;
    check_struct_cycle((struct struct_container*)value, (struct cycle_ctx*)ptr);
}

int struct_parser_validate_to(struct struct_parser* parser, FILE *out) {
    if (parser == NULL) return 0;

    if (parser->diag == NULL) {
        parser->diag = diag_engine_new(
            parser->name ? parser->name : "<schema>", NULL, 0);
        if (parser->diag == NULL) {
            fprintf(stderr, "fatal: failed to allocate validation diagnostic engine\n");
            return -1;
        }
    }

    int prev_count = parser->diag->count;
    int prev_errors = parser->diag->error_count;

    struct validate_ctx ctx;
    ctx.diag = parser->diag;
    ctx.struct_map = parser->struct_map;
    ctx.enum_map = parser->enum_map;
    ctx.oneof_map = parser->oneof_map;

    /* Pass 1: resolve forward references to enums and oneofs */
    hash_map_for_each(parser->struct_map, resolve_struct_field_types, &ctx);

    /* Pass 2: validate structs, enums, oneofs, and by-value cycles */
    hash_map_for_each(parser->struct_map, validate_struct_fields, &ctx);
    hash_map_for_each(parser->enum_map, validate_enum_values, &ctx);
    hash_map_for_each(parser->oneof_map, validate_oneof_variants, &ctx);

    struct hash_map* state_map =
        hash_map_new(64, sstr_key_hash, sstr_key_cmp, dummy_free, dummy_free);
    if (state_map != NULL) {
        struct cycle_ctx cctx;
        cctx.vctx = &ctx;
        cctx.state_map = state_map;
        hash_map_for_each(parser->struct_map, check_cycle_cb, &cctx);
        hash_map_free(state_map);
    }

    int new_errors = parser->diag->error_count - prev_errors;
    if (parser->diag->count > prev_count && out != NULL) {
        /* Print only diagnostics added during validation */
        struct diag_engine view = *parser->diag;
        view.entries = parser->diag->entries + prev_count;
        view.count = parser->diag->count - prev_count;
        view.error_count = new_errors;
        view.warning_count = 0;
        for (int i = 0; i < view.count; i++) {
            if (view.entries[i].severity == DIAG_WARNING) {
                view.warning_count++;
            }
        }
        diag_print_all(&view, out);
    }

    return new_errors > 0 ? -1 : 0;
}

int struct_parser_validate(struct struct_parser* parser) {
    return struct_parser_validate_to(parser, stderr);
}
