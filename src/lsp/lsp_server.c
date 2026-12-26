/*
 * lsp_server.c - LSP server implementation for json-gen-c schema files
 *
 * Provides multi-document real-time syntax & semantic diagnostics,
 * type-aware completions, hover documentation, go-to-definition,
 * and document symbols for .json-gen-c schema files.
 */

#define _POSIX_C_SOURCE 200809L

#include "lsp/lsp_server.h"
#include "lsp/lsp_jsonrpc.h"
#include "struct/struct_parse.h"
#include "utils/compat.h"
#include "utils/diag.h"
#include "utils/hash_map.h"
#include "utils/sstr.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#ifndef JSON_GEN_C_VERSION
#define JSON_GEN_C_VERSION "1.2.0"
#endif

/* ---- Multi-document store ---- */

struct lsp_document {
    char *uri;
    sstr_t content;
};

struct lsp_state {
    struct lsp_document *docs;
    int doc_count;
    int doc_cap;
    int initialized;
    int shutdown_requested;
    int should_exit;
};

static void lsp_state_init(struct lsp_state *state)
{
    memset(state, 0, sizeof(*state));
}

static void lsp_state_cleanup(struct lsp_state *state)
{
    for (int i = 0; i < state->doc_count; i++) {
        free(state->docs[i].uri);
        if (state->docs[i].content)
            sstr_free(state->docs[i].content);
    }
    free(state->docs);
    memset(state, 0, sizeof(*state));
}

static struct lsp_document *lsp_find_doc(struct lsp_state *state, const char *uri)
{
    if (!uri)
        return NULL;
    for (int i = 0; i < state->doc_count; i++) {
        if (state->docs[i].uri && strcmp(state->docs[i].uri, uri) == 0)
            return &state->docs[i];
    }
    return NULL;
}

static struct lsp_document *lsp_upsert_doc(struct lsp_state *state,
                                           const char *uri, const char *text)
{
    if (!uri || !text)
        return NULL;
    struct lsp_document *doc = lsp_find_doc(state, uri);
    if (doc) {
        if (doc->content)
            sstr_free(doc->content);
        doc->content = sstr(text);
        return doc;
    }
    if (state->doc_count >= state->doc_cap) {
        int new_cap = state->doc_cap ? state->doc_cap * 2 : 8;
        struct lsp_document *nd = (struct lsp_document *)realloc(
            state->docs, sizeof(struct lsp_document) * (size_t)new_cap);
        if (!nd)
            return NULL;
        state->docs = nd;
        state->doc_cap = new_cap;
    }
    doc = &state->docs[state->doc_count++];
    doc->uri = compat_strdup(uri);
    doc->content = sstr(text);
    return doc;
}

static int lsp_remove_doc(struct lsp_state *state, const char *uri)
{
    if (!uri)
        return 0;
    for (int i = 0; i < state->doc_count; i++) {
        if (state->docs[i].uri && strcmp(state->docs[i].uri, uri) == 0) {
            free(state->docs[i].uri);
            if (state->docs[i].content)
                sstr_free(state->docs[i].content);
            for (int j = i + 1; j < state->doc_count; j++)
                state->docs[j - 1] = state->docs[j];
            state->doc_count--;
            return 1;
        }
    }
    return 0;
}

/* ---- URI to file path conversion (with percent-decoding) ---- */

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static char *uri_to_path(const char *uri)
{
    if (!uri)
        return NULL;
    const char *src = uri;
    if (strncmp(uri, "file://", 7) == 0) {
        src = uri + 7;
        /* Handle file://localhost/path */
        if (strncmp(src, "localhost/", 10) == 0)
            src += 9;
    }

    size_t slen = strlen(src);
    char *decoded = (char *)malloc(slen + 1);
    if (!decoded)
        return NULL;
    size_t out_i = 0;
    for (size_t i = 0; i < slen; i++) {
        if (src[i] == '%' && i + 2 < slen) {
            int hi = hex_val(src[i + 1]);
            int lo = hex_val(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                decoded[out_i++] = (char)((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        decoded[out_i++] = src[i];
    }
    decoded[out_i] = '\0';

    /* Strip leading '/' before Windows drive letter (e.g. /C:/foo -> C:/foo) */
    if (out_i >= 3 && decoded[0] == '/' &&
        isalpha((unsigned char)decoded[1]) && decoded[2] == ':') {
        memmove(decoded, decoded + 1, out_i);
    }
    return decoded;
}

/* ---- Helper: parse a document into a fresh struct_parser ---- */

static struct struct_parser *parse_lsp_document(struct lsp_document *doc,
                                                char **owned_name_out)
{
    *owned_name_out = NULL;
    if (!doc || !doc->uri || !doc->content)
        return NULL;

    struct struct_parser *parser = struct_parser_new();
    if (!parser)
        return NULL;

    char *filepath = uri_to_path(doc->uri);
    char *name_copy = filepath ? filepath : compat_strdup("<buffer>");
    parser->name = name_copy;
    *owned_name_out = name_copy;

    parser->diag = diag_engine_new(
        parser->name,
        sstr_cstr(doc->content),
        (long)sstr_length(doc->content));
    if (!parser->diag) {
        struct_parser_free(parser);
        free(name_copy);
        *owned_name_out = NULL;
        return NULL;
    }

    struct include_node root_inc;
    root_inc.path = parser->name;
    root_inc.parent = NULL;
    parser->include_stack = &root_inc;

    struct_parser_parse(parser, doc->content);
    struct_parser_validate_to(parser, NULL);
    parser->include_stack = NULL;
    return parser;
}

/* ---- Diagnostic publishing ---- */

static int lsp_severity_from_diag(enum diag_severity sev)
{
    switch (sev) {
    case DIAG_ERROR:   return 1;
    case DIAG_WARNING: return 2;
    case DIAG_NOTE:    return 3;
    }
    return 1;
}

static void publish_diagnostics(FILE *out, const char *uri,
                                struct diag_engine *diag)
{
    sstr_t params = sstr_new();
    sstr_append_cstr(params, "{\"uri\":");
    lsp_json_escape_string(uri, params);
    sstr_append_cstr(params, ",\"diagnostics\":[");

    int count = diag ? diag->count : 0;
    for (int i = 0; i < count; i++) {
        struct diag_entry *e = &diag->entries[i];
        if (i > 0)
            sstr_append_of(params, ",", 1);

        int line = (e->line > 0) ? e->line - 1 : 0;
        int col = (e->col > 0) ? e->col - 1 : 0;

        sstr_append_cstr(params, "{\"range\":{\"start\":{\"line\":");
        sstr_append_int_str(params, line);
        sstr_append_cstr(params, ",\"character\":");
        sstr_append_int_str(params, col);
        sstr_append_cstr(params, "},\"end\":{\"line\":");
        sstr_append_int_str(params, line);
        sstr_append_cstr(params, ",\"character\":");
        sstr_append_int_str(params, col + 1);
        sstr_append_cstr(params, "}},\"severity\":");
        sstr_append_int_str(params, lsp_severity_from_diag(e->severity));
        sstr_append_cstr(params, ",\"source\":\"json-gen-c\",\"message\":");
        lsp_json_escape_string(e->message, params);
        sstr_append_of(params, "}", 1);
    }

    sstr_append_cstr(params, "]}");

    sstr_t msg = lsp_jsonrpc_notification(
        "textDocument/publishDiagnostics", sstr_cstr(params));
    lsp_jsonrpc_write(out, msg);

    sstr_free(params);
    sstr_free(msg);
}

static void validate_document(FILE *out, struct lsp_document *doc)
{
    if (!doc || !doc->uri || !doc->content)
        return;

    char *owned_name = NULL;
    struct struct_parser *parser = parse_lsp_document(doc, &owned_name);
    if (!parser) {
        publish_diagnostics(out, doc->uri, NULL);
        return;
    }

    publish_diagnostics(out, doc->uri, parser->diag);
    struct_parser_free(parser);
    free(owned_name);
}

/* ---- Cursor word extraction ---- */

static int is_ident_char(char c)
{
    unsigned char uc = (unsigned char)c;
    return isalnum(uc) || c == '_' || c == '@' || c == '#';
}

/* Extract the identifier / annotation / directive word at 0-based (line, col). */
static sstr_t extract_word_at(sstr_t content, long target_line, long target_col)
{
    if (!content || target_line < 0 || target_col < 0)
        return NULL;

    const char *buf = sstr_cstr(content);
    size_t len = sstr_length(content);

    /* Find start of target_line */
    long cur_line = 0;
    size_t line_start = 0;
    while (line_start < len && cur_line < target_line) {
        if (buf[line_start] == '\n')
            cur_line++;
        line_start++;
    }
    if (cur_line != target_line)
        return NULL;

    size_t line_end = line_start;
    while (line_end < len && buf[line_end] != '\n' && buf[line_end] != '\r')
        line_end++;

    size_t pos = line_start + (size_t)target_col;
    if (pos > line_end)
        pos = line_end;
    if (pos == line_end && pos > line_start && is_ident_char(buf[pos - 1]))
        pos--;
    if (pos >= line_end || !is_ident_char(buf[pos]))
        return NULL;

    size_t start = pos;
    while (start > line_start && is_ident_char(buf[start - 1]))
        start--;
    size_t end = pos;
    while (end < line_end && is_ident_char(buf[end]))
        end++;

    if (end <= start)
        return NULL;
    return sstr_of(buf + start, end - start);
}

/* ---- Completion items ---- */

static const char *keyword_completions[] = {
    "struct", "enum", "oneof", "optional", "nullable",
    "map", "#include", NULL
};

static const char *type_completions[] = {
    "int", "long", "float", "double", "bool", "sstr_t",
    "int8_t", "int16_t", "int32_t", "int64_t",
    "uint8_t", "uint16_t", "uint32_t", "uint64_t", NULL
};

static const char *annotation_completions[] = {
    "@json", "@tag", "@deprecated", NULL
};

struct comp_emit_ctx {
    sstr_t result;
    int *first;
    int kind;
    const char *detail;
};

static void emit_user_completion_cb(void *key, void *value, void *ptr)
{
    (void)value;
    sstr_t name = (sstr_t)key;
    struct comp_emit_ctx *ctx = (struct comp_emit_ctx *)ptr;

    if (!*(ctx->first))
        sstr_append_of(ctx->result, ",", 1);
    *(ctx->first) = 0;

    sstr_append_cstr(ctx->result, "{\"label\":");
    lsp_json_escape_string(sstr_cstr(name), ctx->result);
    sstr_append_cstr(ctx->result, ",\"kind\":");
    sstr_append_int_str(ctx->result, ctx->kind);
    sstr_append_cstr(ctx->result, ",\"detail\":");
    lsp_json_escape_string(ctx->detail, ctx->result);
    sstr_append_of(ctx->result, "}", 1);
}

static sstr_t build_completion_response(const struct lsp_json_value *id,
                                        struct lsp_state *state,
                                        struct lsp_json_value *params)
{
    sstr_t result = sstr_new();
    sstr_append_of(result, "[", 1);

    int first = 1;

    /* Keywords (kind=14 = Keyword) */
    for (int i = 0; keyword_completions[i]; i++) {
        if (!first) sstr_append_of(result, ",", 1);
        first = 0;
        sstr_append_cstr(result, "{\"label\":");
        lsp_json_escape_string(keyword_completions[i], result);
        sstr_append_cstr(result, ",\"kind\":14}");
    }

    /* Built-in types (kind=25 = TypeParameter) */
    for (int i = 0; type_completions[i]; i++) {
        if (!first) sstr_append_of(result, ",", 1);
        first = 0;
        sstr_append_cstr(result, "{\"label\":");
        lsp_json_escape_string(type_completions[i], result);
        sstr_append_cstr(result, ",\"kind\":25,\"detail\":\"built-in type\"}");
    }

    /* Annotations (kind=15 = Snippet) */
    for (int i = 0; annotation_completions[i]; i++) {
        if (!first) sstr_append_of(result, ",", 1);
        first = 0;
        sstr_append_cstr(result, "{\"label\":");
        lsp_json_escape_string(annotation_completions[i], result);
        sstr_append_cstr(result, ",\"kind\":15,\"detail\":\"annotation\"}");
    }

    /* User-defined types from the active document */
    struct lsp_json_value *td = params ? lsp_json_get(params, "textDocument") : NULL;
    const char *uri = td ? lsp_json_string(lsp_json_get(td, "uri")) : NULL;
    struct lsp_document *doc = lsp_find_doc(state, uri);
    if (doc) {
        char *owned_name = NULL;
        struct struct_parser *parser = parse_lsp_document(doc, &owned_name);
        if (parser) {
            struct comp_emit_ctx sctx = { result, &first, 22, "struct" };
            hash_map_for_each(parser->struct_map, emit_user_completion_cb, &sctx);
            struct comp_emit_ctx ectx = { result, &first, 13, "enum" };
            hash_map_for_each(parser->enum_map, emit_user_completion_cb, &ectx);
            struct comp_emit_ctx octx = { result, &first, 22, "oneof" };
            hash_map_for_each(parser->oneof_map, emit_user_completion_cb, &octx);
            struct_parser_free(parser);
            free(owned_name);
        }
    }

    sstr_append_of(result, "]", 1);

    sstr_t resp = lsp_jsonrpc_response_val(id, sstr_cstr(result));
    sstr_free(result);
    return resp;
}

/* ---- Hover support ---- */

struct builtin_doc {
    const char *name;
    const char *doc;
};

static const struct builtin_doc builtin_docs[] = {
    { "int",         "**int** — platform signed integer (`int` in C, `i32` in Rust, `int32` in Go)." },
    { "long",        "**long** — platform signed long integer (`long` in C, `i64` in Rust, `int64` in Go)." },
    { "float",       "**float** — 32-bit IEEE 754 floating-point number." },
    { "double",      "**double** — 64-bit IEEE 754 floating-point number." },
    { "bool",        "**bool** — boolean (`int` in C, marshaled as JSON `true`/`false`)." },
    { "sstr_t",      "**sstr_t** — heap/SSO dynamic string type (`std::string` in C++, `String` in Rust, `string` in Go)." },
    { "int8_t",      "**int8_t** — signed 8-bit integer (`-128..127`)." },
    { "int16_t",     "**int16_t** — signed 16-bit integer." },
    { "int32_t",     "**int32_t** — signed 32-bit integer." },
    { "int64_t",     "**int64_t** — signed 64-bit integer." },
    { "uint8_t",     "**uint8_t** — unsigned 8-bit integer (`0..255`)." },
    { "uint16_t",    "**uint16_t** — unsigned 16-bit integer." },
    { "uint32_t",    "**uint32_t** — unsigned 32-bit integer." },
    { "uint64_t",    "**uint64_t** — unsigned 64-bit integer." },
    { "map",         "**map<sstr_t, T>** — string-keyed dictionary mapping `sstr_t` keys to values of type `T`." },
    { "optional",    "**optional** — field may be omitted during serialization (`has_<field>` boolean flag in C)." },
    { "nullable",    "**nullable** — field accepts and serializes JSON `null` (`has_<field>` boolean flag in C)." },
    { "@json",       "**@json \"alias\"** — override the JSON/wire key name for a field." },
    { "@tag",        "**@tag \"field\"** — set the discriminator key name inside a `oneof` tagged union (default: `\"type\"`)." },
    { "@deprecated", "**@deprecated** — mark a field, enum value, or oneof variant as deprecated in generated code." },
    { "#include",    "**#include \"file.json-gen-c\"** — include another schema file relative to the current file." },
    { NULL, NULL }
};

static sstr_t format_struct_hover(struct struct_container *sc)
{
    sstr_t md = sstr_new();
    sstr_printf_append(md, "```json-gen-c\nstruct %s {\n", sstr_cstr(sc->name));
    struct struct_field *f = sc->fields;
    while (f) {
        sstr_append_cstr(md, "    ");
        if (f->is_deprecated) sstr_append_cstr(md, "@deprecated ");
        if (f->json_name) {
            sstr_printf_append(md, "@json \"%s\" ", sstr_cstr(f->json_name));
        }
        if (f->is_optional) sstr_append_cstr(md, "optional ");
        if (f->is_nullable) sstr_append_cstr(md, "nullable ");
        if (f->type == FIELD_TYPE_MAP) {
            sstr_printf_append(md, "map<sstr_t, %s> ",
                               sstr_cstr(f->map_value_type_name));
        } else if (f->type == FIELD_TYPE_BOOL) {
            sstr_append_cstr(md, "bool ");
        } else {
            sstr_printf_append(md, "%s ", sstr_cstr(f->type_name));
        }
        sstr_append(md, f->name);
        if (f->is_array && f->array_size > 0) {
            sstr_printf_append(md, "[%d]", f->array_size);
        } else if (f->is_array) {
            sstr_append_cstr(md, "[]");
        }
        if (f->has_default && f->default_value) {
            if (f->type == FIELD_TYPE_SSTR) {
                sstr_printf_append(md, " = \"%s\"", sstr_cstr(f->default_value));
            } else {
                sstr_printf_append(md, " = %s", sstr_cstr(f->default_value));
            }
        }
        sstr_append_cstr(md, ";\n");
        f = f->next;
    }
    sstr_append_cstr(md, "};\n```");
    return md;
}

static sstr_t format_enum_hover(struct enum_container *ec)
{
    sstr_t md = sstr_new();
    sstr_printf_append(md, "```json-gen-c\nenum %s {\n", sstr_cstr(ec->name));
    struct enum_value *ev = ec->values;
    while (ev) {
        sstr_append_cstr(md, "    ");
        if (ev->is_deprecated) sstr_append_cstr(md, "@deprecated ");
        sstr_append(md, ev->name);
        if (ev->next) sstr_append_of(md, ",", 1);
        sstr_append_of(md, "\n", 1);
        ev = ev->next;
    }
    sstr_append_cstr(md, "};\n```");
    return md;
}

static sstr_t format_oneof_hover(struct oneof_container *oc)
{
    sstr_t md = sstr_new();
    sstr_printf_append(md, "```json-gen-c\noneof %s {\n", sstr_cstr(oc->name));
    if (oc->tag_field) {
        sstr_printf_append(md, "    @tag \"%s\";\n", sstr_cstr(oc->tag_field));
    }
    struct oneof_variant *v = oc->variants;
    while (v) {
        sstr_append_cstr(md, "    ");
        if (v->is_deprecated) sstr_append_cstr(md, "@deprecated ");
        sstr_printf_append(md, "%s %s;\n",
                           sstr_cstr(v->struct_type_name), sstr_cstr(v->name));
        v = v->next;
    }
    sstr_append_cstr(md, "};\n```");
    return md;
}

static sstr_t build_hover_response(const struct lsp_json_value *id,
                                   struct lsp_state *state,
                                   struct lsp_json_value *params)
{
    if (!params)
        return lsp_jsonrpc_response_val(id, "null");

    struct lsp_json_value *td = lsp_json_get(params, "textDocument");
    struct lsp_json_value *pos = lsp_json_get(params, "position");
    const char *uri = td ? lsp_json_string(lsp_json_get(td, "uri")) : NULL;
    struct lsp_document *doc = lsp_find_doc(state, uri);
    if (!doc || !pos)
        return lsp_jsonrpc_response_val(id, "null");

    long line = lsp_json_number(lsp_json_get(pos, "line"));
    long col = lsp_json_number(lsp_json_get(pos, "character"));
    sstr_t word = extract_word_at(doc->content, line, col);
    if (!word)
        return lsp_jsonrpc_response_val(id, "null");

    sstr_t markdown = NULL;

    /* Check user-defined types in parsed document */
    char *owned_name = NULL;
    struct struct_parser *parser = parse_lsp_document(doc, &owned_name);
    if (parser) {
        void *val = NULL;
        if (hash_map_find(parser->struct_map, word, &val) == HASH_MAP_OK) {
            markdown = format_struct_hover((struct struct_container *)val);
        } else if (hash_map_find(parser->enum_map, word, &val) == HASH_MAP_OK) {
            markdown = format_enum_hover((struct enum_container *)val);
        } else if (hash_map_find(parser->oneof_map, word, &val) == HASH_MAP_OK) {
            markdown = format_oneof_hover((struct oneof_container *)val);
        }
        struct_parser_free(parser);
        free(owned_name);
    }

    /* Fallback to built-in types / modifiers / annotations */
    if (!markdown) {
        const char *w = sstr_cstr(word);
        for (int i = 0; builtin_docs[i].name; i++) {
            if (strcmp(w, builtin_docs[i].name) == 0) {
                markdown = sstr(builtin_docs[i].doc);
                break;
            }
        }
    }

    sstr_free(word);
    if (!markdown)
        return lsp_jsonrpc_response_val(id, "null");

    sstr_t res = sstr_new();
    sstr_append_cstr(res, "{\"contents\":{\"kind\":\"markdown\",\"value\":");
    lsp_json_escape_string(sstr_cstr(markdown), res);
    sstr_append_cstr(res, "}}");
    sstr_free(markdown);

    sstr_t resp = lsp_jsonrpc_response_val(id, sstr_cstr(res));
    sstr_free(res);
    return resp;
}

/* ---- Go-to-definition support ---- */

static sstr_t build_definition_response(const struct lsp_json_value *id,
                                        struct lsp_state *state,
                                        struct lsp_json_value *params)
{
    if (!params)
        return lsp_jsonrpc_response_val(id, "null");

    struct lsp_json_value *td = lsp_json_get(params, "textDocument");
    struct lsp_json_value *pos = lsp_json_get(params, "position");
    const char *uri = td ? lsp_json_string(lsp_json_get(td, "uri")) : NULL;
    struct lsp_document *doc = lsp_find_doc(state, uri);
    if (!doc || !pos)
        return lsp_jsonrpc_response_val(id, "null");

    long line = lsp_json_number(lsp_json_get(pos, "line"));
    long col = lsp_json_number(lsp_json_get(pos, "character"));
    sstr_t word = extract_word_at(doc->content, line, col);
    if (!word)
        return lsp_jsonrpc_response_val(id, "null");

    char *owned_name = NULL;
    struct struct_parser *parser = parse_lsp_document(doc, &owned_name);
    if (!parser) {
        sstr_free(word);
        return lsp_jsonrpc_response_val(id, "null");
    }

    int found = 0;
    int def_line = 0;
    int def_col = 0;
    int def_len = (int)sstr_length(word);
    const char *def_file = NULL;

    void *val = NULL;
    if (hash_map_find(parser->struct_map, word, &val) == HASH_MAP_OK) {
        struct struct_container *sc = (struct struct_container *)val;
        def_line = sc->name_line > 0 ? sc->name_line - 1 : 0;
        def_col = sc->name_col > 0 ? sc->name_col - 1 : 0;
        def_file = sc->filename;
        found = 1;
    } else if (hash_map_find(parser->enum_map, word, &val) == HASH_MAP_OK) {
        struct enum_container *ec = (struct enum_container *)val;
        def_line = ec->name_line > 0 ? ec->name_line - 1 : 0;
        def_col = ec->name_col > 0 ? ec->name_col - 1 : 0;
        def_file = ec->filename;
        found = 1;
    } else if (hash_map_find(parser->oneof_map, word, &val) == HASH_MAP_OK) {
        struct oneof_container *oc = (struct oneof_container *)val;
        def_line = oc->name_line > 0 ? oc->name_line - 1 : 0;
        def_col = oc->name_col > 0 ? oc->name_col - 1 : 0;
        def_file = oc->filename;
        found = 1;
    }

    sstr_t resp;
    if (!found) {
        resp = lsp_jsonrpc_response_val(id, "null");
    } else {
        sstr_t target_uri = sstr_new();
        if (def_file && owned_name && strcmp(def_file, owned_name) != 0 &&
            def_file[0] != '<') {
            sstr_append_cstr(target_uri, "file://");
            sstr_append_cstr(target_uri, def_file);
        } else {
            sstr_append_cstr(target_uri, uri);
        }

        sstr_t loc = sstr_new();
        sstr_append_cstr(loc, "{\"uri\":");
        lsp_json_escape_string(sstr_cstr(target_uri), loc);
        sstr_append_cstr(loc, ",\"range\":{\"start\":{\"line\":");
        sstr_append_int_str(loc, def_line);
        sstr_append_cstr(loc, ",\"character\":");
        sstr_append_int_str(loc, def_col);
        sstr_append_cstr(loc, "},\"end\":{\"line\":");
        sstr_append_int_str(loc, def_line);
        sstr_append_cstr(loc, ",\"character\":");
        sstr_append_int_str(loc, def_col + def_len);
        sstr_append_cstr(loc, "}}}");

        resp = lsp_jsonrpc_response_val(id, sstr_cstr(loc));
        sstr_free(loc);
        sstr_free(target_uri);
    }

    struct_parser_free(parser);
    free(owned_name);
    sstr_free(word);
    return resp;
}

/* ---- Document symbols (outline) ---- */

struct docsym_ctx {
    sstr_t out;
    const char *doc_path;
    int first;
};

static void append_lsp_range(sstr_t out, int line_1b, int col_1b, int len)
{
    int l = line_1b > 0 ? line_1b - 1 : 0;
    int c = col_1b > 0 ? col_1b - 1 : 0;
    if (len < 1) len = 1;
    sstr_append_cstr(out, "{\"start\":{\"line\":");
    sstr_append_int_str(out, l);
    sstr_append_cstr(out, ",\"character\":");
    sstr_append_int_str(out, c);
    sstr_append_cstr(out, "},\"end\":{\"line\":");
    sstr_append_int_str(out, l);
    sstr_append_cstr(out, ",\"character\":");
    sstr_append_int_str(out, c + len);
    sstr_append_cstr(out, "}}");
}

static int belongs_to_doc(const char *container_file, const char *doc_path)
{
    if (!container_file || !doc_path)
        return 1;
    return strcmp(container_file, doc_path) == 0;
}

static void emit_struct_symbol_cb(void *key, void *value, void *ptr)
{
    (void)key;
    struct struct_container *sc = (struct struct_container *)value;
    struct docsym_ctx *ctx = (struct docsym_ctx *)ptr;
    if (!belongs_to_doc(sc->filename, ctx->doc_path))
        return;

    if (!ctx->first) sstr_append_of(ctx->out, ",", 1);
    ctx->first = 0;

    sstr_append_cstr(ctx->out, "{\"name\":");
    lsp_json_escape_string(sstr_cstr(sc->name), ctx->out);
    sstr_append_cstr(ctx->out, ",\"kind\":23,\"range\":");
    append_lsp_range(ctx->out, sc->name_line, sc->name_col, (int)sstr_length(sc->name));
    sstr_append_cstr(ctx->out, ",\"selectionRange\":");
    append_lsp_range(ctx->out, sc->name_line, sc->name_col, (int)sstr_length(sc->name));
    sstr_append_cstr(ctx->out, ",\"children\":[");

    struct struct_field *f = sc->fields;
    int cf = 1;
    while (f) {
        if (!cf) sstr_append_of(ctx->out, ",", 1);
        cf = 0;
        sstr_append_cstr(ctx->out, "{\"name\":");
        lsp_json_escape_string(sstr_cstr(f->name), ctx->out);
        sstr_append_cstr(ctx->out, ",\"kind\":8,\"range\":");
        append_lsp_range(ctx->out, f->line, f->col, (int)sstr_length(f->name));
        sstr_append_cstr(ctx->out, ",\"selectionRange\":");
        append_lsp_range(ctx->out, f->line, f->col, (int)sstr_length(f->name));
        sstr_append_of(ctx->out, "}", 1);
        f = f->next;
    }
    sstr_append_cstr(ctx->out, "]}");
}

static void emit_enum_symbol_cb(void *key, void *value, void *ptr)
{
    (void)key;
    struct enum_container *ec = (struct enum_container *)value;
    struct docsym_ctx *ctx = (struct docsym_ctx *)ptr;
    if (!belongs_to_doc(ec->filename, ctx->doc_path))
        return;

    if (!ctx->first) sstr_append_of(ctx->out, ",", 1);
    ctx->first = 0;

    sstr_append_cstr(ctx->out, "{\"name\":");
    lsp_json_escape_string(sstr_cstr(ec->name), ctx->out);
    sstr_append_cstr(ctx->out, ",\"kind\":10,\"range\":");
    append_lsp_range(ctx->out, ec->name_line, ec->name_col, (int)sstr_length(ec->name));
    sstr_append_cstr(ctx->out, ",\"selectionRange\":");
    append_lsp_range(ctx->out, ec->name_line, ec->name_col, (int)sstr_length(ec->name));
    sstr_append_cstr(ctx->out, ",\"children\":[");

    struct enum_value *ev = ec->values;
    int cf = 1;
    while (ev) {
        if (!cf) sstr_append_of(ctx->out, ",", 1);
        cf = 0;
        sstr_append_cstr(ctx->out, "{\"name\":");
        lsp_json_escape_string(sstr_cstr(ev->name), ctx->out);
        sstr_append_cstr(ctx->out, ",\"kind\":22,\"range\":");
        append_lsp_range(ctx->out, ev->line, ev->col, (int)sstr_length(ev->name));
        sstr_append_cstr(ctx->out, ",\"selectionRange\":");
        append_lsp_range(ctx->out, ev->line, ev->col, (int)sstr_length(ev->name));
        sstr_append_of(ctx->out, "}", 1);
        ev = ev->next;
    }
    sstr_append_cstr(ctx->out, "]}");
}

static void emit_oneof_symbol_cb(void *key, void *value, void *ptr)
{
    (void)key;
    struct oneof_container *oc = (struct oneof_container *)value;
    struct docsym_ctx *ctx = (struct docsym_ctx *)ptr;
    if (!belongs_to_doc(oc->filename, ctx->doc_path))
        return;

    if (!ctx->first) sstr_append_of(ctx->out, ",", 1);
    ctx->first = 0;

    sstr_append_cstr(ctx->out, "{\"name\":");
    lsp_json_escape_string(sstr_cstr(oc->name), ctx->out);
    sstr_append_cstr(ctx->out, ",\"kind\":23,\"detail\":\"oneof\",\"range\":");
    append_lsp_range(ctx->out, oc->name_line, oc->name_col, (int)sstr_length(oc->name));
    sstr_append_cstr(ctx->out, ",\"selectionRange\":");
    append_lsp_range(ctx->out, oc->name_line, oc->name_col, (int)sstr_length(oc->name));
    sstr_append_cstr(ctx->out, ",\"children\":[");

    struct oneof_variant *v = oc->variants;
    int cf = 1;
    while (v) {
        if (!cf) sstr_append_of(ctx->out, ",", 1);
        cf = 0;
        sstr_append_cstr(ctx->out, "{\"name\":");
        lsp_json_escape_string(sstr_cstr(v->name), ctx->out);
        sstr_append_cstr(ctx->out, ",\"kind\":8,\"range\":");
        append_lsp_range(ctx->out, v->line, v->col, (int)sstr_length(v->name));
        sstr_append_cstr(ctx->out, ",\"selectionRange\":");
        append_lsp_range(ctx->out, v->line, v->col, (int)sstr_length(v->name));
        sstr_append_of(ctx->out, "}", 1);
        v = v->next;
    }
    sstr_append_cstr(ctx->out, "]}");
}

static sstr_t build_document_symbol_response(const struct lsp_json_value *id,
                                             struct lsp_state *state,
                                             struct lsp_json_value *params)
{
    struct lsp_json_value *td = params ? lsp_json_get(params, "textDocument") : NULL;
    const char *uri = td ? lsp_json_string(lsp_json_get(td, "uri")) : NULL;
    struct lsp_document *doc = lsp_find_doc(state, uri);
    if (!doc)
        return lsp_jsonrpc_response_val(id, "[]");

    char *owned_name = NULL;
    struct struct_parser *parser = parse_lsp_document(doc, &owned_name);
    if (!parser)
        return lsp_jsonrpc_response_val(id, "[]");

    sstr_t arr = sstr_new();
    sstr_append_of(arr, "[", 1);
    struct docsym_ctx ctx = { arr, owned_name, 1 };
    hash_map_for_each(parser->struct_map, emit_struct_symbol_cb, &ctx);
    hash_map_for_each(parser->enum_map, emit_enum_symbol_cb, &ctx);
    hash_map_for_each(parser->oneof_map, emit_oneof_symbol_cb, &ctx);
    sstr_append_of(arr, "]", 1);

    struct_parser_free(parser);
    free(owned_name);

    sstr_t resp = lsp_jsonrpc_response_val(id, sstr_cstr(arr));
    sstr_free(arr);
    return resp;
}

/* ---- Initialize response ---- */

static sstr_t build_initialize_response(const struct lsp_json_value *id)
{
    sstr_t caps = sstr_new();
    sstr_append_cstr(caps,
        "{"
        "\"capabilities\":{"
            "\"textDocumentSync\":{"
                "\"openClose\":true,"
                "\"change\":1,"
                "\"save\":{\"includeText\":true}"
            "},"
            "\"completionProvider\":{"
                "\"triggerCharacters\":[\"@\",\"#\",\"<\"]"
            "},"
            "\"hoverProvider\":true,"
            "\"definitionProvider\":true,"
            "\"documentSymbolProvider\":true"
        "},"
        "\"serverInfo\":{"
            "\"name\":\"json-gen-c-lsp\","
            "\"version\":");
    lsp_json_escape_string(JSON_GEN_C_VERSION, caps);
    sstr_append_cstr(caps, "}}");

    sstr_t resp = lsp_jsonrpc_response_val(id, sstr_cstr(caps));
    sstr_free(caps);
    return resp;
}

/* ---- Request dispatch ---- */

static void handle_message(FILE *out, struct lsp_state *state,
                           struct lsp_json_value *msg)
{
    if (!msg || msg->type != LSP_JSON_OBJECT) {
        sstr_t err = lsp_jsonrpc_error_val(NULL, -32600, "Invalid Request");
        lsp_jsonrpc_write(out, err);
        sstr_free(err);
        return;
    }

    const char *method = lsp_json_string(lsp_json_get(msg, "method"));
    struct lsp_json_value *id_val = lsp_json_get(msg, "id");
    int has_id = (id_val != NULL);
    struct lsp_json_value *params = lsp_json_get(msg, "params");

    if (!method) {
        if (has_id) {
            sstr_t err = lsp_jsonrpc_error_val(id_val, -32600, "Invalid Request");
            lsp_jsonrpc_write(out, err);
            sstr_free(err);
        }
        return;
    }

    if (strcmp(method, "initialize") == 0) {
        sstr_t resp = build_initialize_response(id_val);
        lsp_jsonrpc_write(out, resp);
        sstr_free(resp);
        state->initialized = 1;
        return;
    }

    if (strcmp(method, "initialized") == 0) {
        return;
    }

    if (strcmp(method, "shutdown") == 0) {
        sstr_t resp = lsp_jsonrpc_response_val(id_val, "null");
        lsp_jsonrpc_write(out, resp);
        sstr_free(resp);
        state->shutdown_requested = 1;
        return;
    }

    if (strcmp(method, "exit") == 0) {
        state->should_exit = 1;
        return;
    }

    /* ---- Text document notifications ---- */

    if (strcmp(method, "textDocument/didOpen") == 0 && params) {
        struct lsp_json_value *td = lsp_json_get(params, "textDocument");
        if (td) {
            const char *uri = lsp_json_string(lsp_json_get(td, "uri"));
            const char *text = lsp_json_string(lsp_json_get(td, "text"));
            struct lsp_document *doc = lsp_upsert_doc(state, uri, text);
            if (doc)
                validate_document(out, doc);
        }
        return;
    }

    if (strcmp(method, "textDocument/didChange") == 0 && params) {
        struct lsp_json_value *td = lsp_json_get(params, "textDocument");
        const char *uri = td ? lsp_json_string(lsp_json_get(td, "uri")) : NULL;
        struct lsp_json_value *changes = lsp_json_get(params, "contentChanges");
        if (uri && changes && changes->type == LSP_JSON_ARRAY && changes->u.array.count > 0) {
            struct lsp_json_value *last = &changes->u.array.items[changes->u.array.count - 1];
            const char *text = lsp_json_string(lsp_json_get(last, "text"));
            struct lsp_document *doc = lsp_upsert_doc(state, uri, text);
            if (doc)
                validate_document(out, doc);
        }
        return;
    }

    if (strcmp(method, "textDocument/didSave") == 0 && params) {
        struct lsp_json_value *td = lsp_json_get(params, "textDocument");
        const char *uri = td ? lsp_json_string(lsp_json_get(td, "uri")) : NULL;
        const char *text = lsp_json_string(lsp_json_get(params, "text"));
        struct lsp_document *doc = NULL;
        if (uri && text) {
            doc = lsp_upsert_doc(state, uri, text);
        } else if (uri) {
            doc = lsp_find_doc(state, uri);
        }
        if (doc)
            validate_document(out, doc);
        return;
    }

    if (strcmp(method, "textDocument/didClose") == 0 && params) {
        struct lsp_json_value *td = lsp_json_get(params, "textDocument");
        if (td) {
            const char *uri = lsp_json_string(lsp_json_get(td, "uri"));
            if (uri && lsp_remove_doc(state, uri)) {
                publish_diagnostics(out, uri, NULL);
            }
        }
        return;
    }

    /* ---- Requests ---- */

    if (strcmp(method, "textDocument/completion") == 0 && has_id) {
        sstr_t resp = build_completion_response(id_val, state, params);
        lsp_jsonrpc_write(out, resp);
        sstr_free(resp);
        return;
    }

    if (strcmp(method, "textDocument/hover") == 0 && has_id) {
        sstr_t resp = build_hover_response(id_val, state, params);
        lsp_jsonrpc_write(out, resp);
        sstr_free(resp);
        return;
    }

    if (strcmp(method, "textDocument/definition") == 0 && has_id) {
        sstr_t resp = build_definition_response(id_val, state, params);
        lsp_jsonrpc_write(out, resp);
        sstr_free(resp);
        return;
    }

    if (strcmp(method, "textDocument/documentSymbol") == 0 && has_id) {
        sstr_t resp = build_document_symbol_response(id_val, state, params);
        lsp_jsonrpc_write(out, resp);
        sstr_free(resp);
        return;
    }

    if (has_id) {
        sstr_t err = lsp_jsonrpc_error_val(id_val, -32601, "Method not found");
        lsp_jsonrpc_write(out, err);
        sstr_free(err);
    }
}

/* ---- Main server loop ---- */

int lsp_server_run(void)
{
    struct lsp_state state;
    lsp_state_init(&state);

    FILE *in = stdin;
    FILE *out = stdout;

#ifdef _WIN32
    _setmode(_fileno(in), _O_BINARY);
    _setmode(_fileno(out), _O_BINARY);
#endif

    while (!state.should_exit) {
        sstr_t msg_str = lsp_jsonrpc_read(in);
        if (!msg_str)
            break; /* EOF */

        struct lsp_json_value msg;
        if (lsp_json_parse(sstr_cstr(msg_str), (int)sstr_length(msg_str), &msg) == 0) {
            handle_message(out, &state, &msg);
            lsp_json_free(&msg);
        } else {
            sstr_t err = lsp_jsonrpc_error_val(NULL, -32700, "Parse error");
            lsp_jsonrpc_write(out, err);
            sstr_free(err);
        }
        sstr_free(msg_str);
    }

    int exit_code = state.shutdown_requested ? 0 : 1;
    lsp_state_cleanup(&state);
    /* Per LSP spec: exit code 0 if shutdown was requested, 1 otherwise. */
    return exit_code;
}
