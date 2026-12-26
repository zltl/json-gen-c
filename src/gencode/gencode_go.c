/**
 * @file gencode_go.c
 * @brief Generate a Go source file (.go) with native encoding/json-compatible
 * structs and type-safe enums from the parsed schema. The output is a single
 * self-contained Go file using only the standard library (Go 1.18+).
 */

#include "gencode/gencode.h"
#include "struct/struct_parse.h"
#include "utils/hash_map.h"
#include "utils/sstr.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* ========================================================================= */
/* Type mapping & escaping                                                   */
/* ========================================================================= */

static const char* go_type_for(int field_type) {
    switch (field_type) {
        case FIELD_TYPE_INT:    return "int32";
        case FIELD_TYPE_LONG:   return "int64";
        case FIELD_TYPE_FLOAT:  return "float32";
        case FIELD_TYPE_DOUBLE: return "float64";
        case FIELD_TYPE_BOOL:   return "bool";
        case FIELD_TYPE_SSTR:   return "string";
        case FIELD_TYPE_INT8:   return "int8";
        case FIELD_TYPE_INT16:  return "int16";
        case FIELD_TYPE_INT32:  return "int32";
        case FIELD_TYPE_INT64:  return "int64";
        case FIELD_TYPE_UINT8:  return "uint8";
        case FIELD_TYPE_UINT16: return "uint16";
        case FIELD_TYPE_UINT32: return "uint32";
        case FIELD_TYPE_UINT64: return "uint64";
        default:                return NULL;
    }
}

/* Append content escaped for a Go double-quoted string literal (no quotes). */
static void go_append_escaped_str(sstr_t out, sstr_t s) {
    if (!s) return;
    const unsigned char* p = (const unsigned char*)sstr_cstr(s);
    size_t len = sstr_length(s);
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = p[i];
        switch (c) {
            case '\"': sstr_append_cstr(out, "\\\""); break;
            case '\\': sstr_append_cstr(out, "\\\\"); break;
            case '\n': sstr_append_cstr(out, "\\n"); break;
            case '\r': sstr_append_cstr(out, "\\r"); break;
            case '\t': sstr_append_cstr(out, "\\t"); break;
            default:
                if (c < 0x20 || c == 0x7f) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\x%02x", (unsigned int)c);
                    sstr_append_cstr(out, buf);
                } else {
                    sstr_append_of(out, (const char*)&c, 1);
                }
                break;
        }
    }
}

/* Emit a Go struct tag `json:"<key>[,omitempty]"`, using a double-quoted
 * string literal fallback if key contains a backtick or control char. */
static void go_append_json_tag(sstr_t out, sstr_t key, int omitempty) {
    int needs_quoted = 0;
    const unsigned char* p = (const unsigned char*)sstr_cstr(key);
    size_t len = sstr_length(key);
    for (size_t i = 0; i < len; ++i) {
        if (p[i] == '`' || p[i] == '\n' || p[i] == '\r' || p[i] < 0x20) {
            needs_quoted = 1;
            break;
        }
    }
    if (!needs_quoted) {
        sstr_append_cstr(out, "`json:\"");
        go_append_escaped_str(out, key);
        if (omitempty) sstr_append_cstr(out, ",omitempty");
        sstr_append_cstr(out, "\"`");
    } else {
        /* Build inner tag string: json:"<escaped>[,omitempty]" then Go-escape it */
        sstr_t inner = sstr_new();
        sstr_append_cstr(inner, "json:\"");
        go_append_escaped_str(inner, key);
        if (omitempty) sstr_append_cstr(inner, ",omitempty");
        sstr_append_cstr(inner, "\"");
        sstr_append_of(out, "\"", 1);
        go_append_escaped_str(out, inner);
        sstr_append_of(out, "\"", 1);
        sstr_free(inner);
    }
}

/* ========================================================================= */
/* Name helpers                                                              */
/* ========================================================================= */

/** Convert identifier to an exported Go identifier (starts with A-Z). */
static sstr_t go_exported_name(const char* name) {
    sstr_t out = sstr_new();
    if (!name || !name[0]) {
        sstr_append_cstr(out, "X");
        return out;
    }
    unsigned char c0 = (unsigned char)name[0];
    if (isalpha(c0)) {
        char upper = (char)toupper(c0);
        sstr_append_of(out, &upper, 1);
        sstr_append_cstr(out, name + 1);
    } else {
        /* Leading '_' or non-alpha: prefix with 'X' so it is exported */
        sstr_append_of(out, "X", 1);
        sstr_append_cstr(out, name);
    }
    return out;
}

static sstr_t json_key_sstr(struct struct_field* f) {
    if (f->json_name && sstr_length(f->json_name) > 0)
        return f->json_name;
    return f->name;
}

/** Build the full Go type string for a field (without pointer wrapping). */
static sstr_t go_field_type(struct struct_field* f) {
    sstr_t ty = sstr_new();

    if (f->type == FIELD_TYPE_MAP) {
        const char* val_ty = go_type_for(f->map_value_type);
        sstr_append_cstr(ty, "map[string]");
        if (val_ty) {
            sstr_append_cstr(ty, val_ty);
        } else {
            sstr_t exp = go_exported_name(sstr_cstr(f->map_value_type_name));
            sstr_append(ty, exp);
            sstr_free(exp);
        }
    } else {
        const char* simple = go_type_for(f->type);
        if (simple) {
            sstr_append_cstr(ty, simple);
        } else {
            sstr_t exp = go_exported_name(sstr_cstr(f->type_name));
            sstr_append(ty, exp);
            sstr_free(exp);
        }
    }

    if (f->is_array) {
        sstr_t wrapped = sstr_new();
        if (f->array_size > 0) {
            sstr_printf_append(wrapped, "[%d]", f->array_size);
        } else {
            sstr_append_cstr(wrapped, "[]");
        }
        sstr_append(wrapped, ty);
        sstr_free(ty);
        ty = wrapped;
    }

    return ty;
}

/* ========================================================================= */
/* Context & feature scan                                                    */
/* ========================================================================= */

struct go_emit_ctx {
    sstr_t output;
    struct hash_map* struct_map;
    struct hash_map* enum_map;
    struct hash_map* oneof_map;
    struct hash_map* dep_map;
};

static int struct_has_defaults_recursive(struct struct_container* sc,
                                         struct hash_map* struct_map,
                                         int depth) {
    if (!sc || depth > 64) return 0;
    struct struct_field* f = sc->fields;
    while (f) {
        if (f->has_default) return 1;
        if (f->type == FIELD_TYPE_STRUCT && !f->is_array &&
            !f->is_optional && !f->is_nullable && struct_map) {
            void* v = NULL;
            if (hash_map_find(struct_map, f->type_name, &v) == HASH_MAP_OK) {
                if (struct_has_defaults_recursive((struct struct_container*)v,
                                                  struct_map, depth + 1)) {
                    return 1;
                }
            }
        }
        f = f->next;
    }
    return 0;
}

static void scan_needs_ptr_helper(void* key, void* value, void* ptr) {
    (void)key;
    struct struct_container* sc = (struct struct_container*)value;
    int* needed = (int*)ptr;
    struct struct_field* f = sc->fields;
    while (f) {
        if (f->has_default && (f->is_optional || f->is_nullable)) {
            *needed = 1;
            return;
        }
        f = f->next;
    }
}

/* ========================================================================= */
/* Emit enums                                                                */
/* ========================================================================= */

static void emit_enum(void* key, void* value, void* ctx_ptr) {
    (void)key;
    struct enum_container* ec = (struct enum_container*)value;
    sstr_t out = ((struct go_emit_ctx*)ctx_ptr)->output;
    sstr_t ename = go_exported_name(sstr_cstr(ec->name));

    sstr_append_cstr(out, "type ");
    sstr_append(out, ename);
    sstr_append_cstr(out, " string\n\nconst (\n");

    struct enum_value* ev = ec->values;
    while (ev) {
        if (ev->is_deprecated) {
            sstr_append_cstr(out, "\t// Deprecated: ");
            sstr_append(out, ename);
            sstr_append(out, ev->name);
            sstr_append_cstr(out, " is deprecated.\n");
        }
        sstr_append_cstr(out, "\t");
        sstr_append(out, ename);
        sstr_append(out, ev->name);
        sstr_append_cstr(out, " ");
        sstr_append(out, ename);
        sstr_append_cstr(out, " = \"");
        go_append_escaped_str(out, ev->name);
        sstr_append_cstr(out, "\"\n");
        ev = ev->next;
    }
    sstr_append_cstr(out, ")\n\n");
    sstr_free(ename);
}

/* ========================================================================= */
/* Emit structs                                                              */
/* ========================================================================= */

static void emit_struct(struct struct_container* sc, struct go_emit_ctx* ctx) {
    sstr_t out = ctx->output;
    sstr_t sname = go_exported_name(sstr_cstr(sc->name));

    sstr_append_cstr(out, "type ");
    sstr_append(out, sname);
    sstr_append_cstr(out, " struct {\n");
    sstr_free(sname);

    struct struct_field* f = sc->fields;
    while (f) {
        int needs_ptr = f->is_optional || f->is_nullable;
        /* In Go, slices (dynamic arrays) and maps are already nilable, whereas
         * fixed arrays [N]T and scalars/structs/enums are value types and need * */
        int is_nilable = (f->type == FIELD_TYPE_MAP && !f->is_array) ||
                         (f->is_array && f->array_size == 0);

        sstr_t fname = go_exported_name(sstr_cstr(f->name));
        if (f->is_deprecated) {
            sstr_append_cstr(out, "\t// Deprecated: ");
            sstr_append(out, fname);
            sstr_append_cstr(out, " is deprecated.\n");
        }
        sstr_append_cstr(out, "\t");
        sstr_append(out, fname);
        sstr_append_cstr(out, " ");
        sstr_free(fname);

        sstr_t ty = go_field_type(f);
        if (needs_ptr && !is_nilable) {
            sstr_append_cstr(out, "*");
        }
        sstr_append(out, ty);
        sstr_free(ty);

        sstr_append_cstr(out, " ");
        go_append_json_tag(out, json_key_sstr(f), f->is_optional);
        sstr_append_cstr(out, "\n");
        f = f->next;
    }

    sstr_append_cstr(out, "}\n\n");
}

/* ========================================================================= */
/* Emit default constructors                                                 */
/* ========================================================================= */

static void emit_default_func(struct struct_container* sc, struct go_emit_ctx* ctx) {
    if (!struct_has_defaults_recursive(sc, ctx->struct_map, 0)) return;
    sstr_t out = ctx->output;
    sstr_t sname = go_exported_name(sstr_cstr(sc->name));

    sstr_append_cstr(out, "// New");
    sstr_append(out, sname);
    sstr_append_cstr(out, " creates a ");
    sstr_append(out, sname);
    sstr_append_cstr(out, " with default values.\nfunc New");
    sstr_append(out, sname);
    sstr_append_cstr(out, "() ");
    sstr_append(out, sname);
    sstr_append_cstr(out, " {\n\treturn ");
    sstr_append(out, sname);
    sstr_append_cstr(out, "{\n");
    sstr_free(sname);

    struct struct_field* f = sc->fields;
    while (f) {
        if (f->has_default) {
            sstr_t fname = go_exported_name(sstr_cstr(f->name));
            sstr_append_cstr(out, "\t\t");
            sstr_append(out, fname);
            sstr_append_cstr(out, ": ");
            sstr_free(fname);

            const char* dv = sstr_cstr(f->default_value);
            int is_opt = f->is_optional || f->is_nullable;

            if (is_opt) {
                sstr_append_cstr(out, "_jgcPtr(");
            }

            if (f->type == FIELD_TYPE_SSTR) {
                sstr_append_of(out, "\"", 1);
                go_append_escaped_str(out, f->default_value);
                sstr_append_of(out, "\"", 1);
            } else if (f->type == FIELD_TYPE_BOOL) {
                sstr_append_cstr(out, dv);
            } else if (f->type == FIELD_TYPE_ENUM) {
                sstr_t et = go_exported_name(sstr_cstr(f->type_name));
                sstr_append(out, et);
                sstr_append_cstr(out, dv);
                sstr_free(et);
            } else {
                const char* gty = go_type_for(f->type);
                if (is_opt && gty) {
                    sstr_append_cstr(out, gty);
                    sstr_append_of(out, "(", 1);
                    sstr_append_cstr(out, dv);
                    sstr_append_of(out, ")", 1);
                } else {
                    sstr_append_cstr(out, dv);
                }
            }

            if (is_opt) {
                sstr_append_of(out, ")", 1);
            }
            sstr_append_cstr(out, ",\n");
        } else if (f->type == FIELD_TYPE_STRUCT && !f->is_array &&
                   !f->is_optional && !f->is_nullable) {
            void* sub = NULL;
            if (hash_map_find(ctx->struct_map, f->type_name, &sub) == HASH_MAP_OK &&
                struct_has_defaults_recursive((struct struct_container*)sub,
                                              ctx->struct_map, 1)) {
                sstr_t fname = go_exported_name(sstr_cstr(f->name));
                sstr_t tname = go_exported_name(sstr_cstr(f->type_name));
                sstr_append_cstr(out, "\t\t");
                sstr_append(out, fname);
                sstr_append_cstr(out, ": New");
                sstr_append(out, tname);
                sstr_append_cstr(out, "(),\n");
                sstr_free(fname);
                sstr_free(tname);
            }
        }
        f = f->next;
    }

    sstr_append_cstr(out, "\t}\n}\n\n");
}

/* ========================================================================= */
/* Emit oneofs (tagged unions)                                               */
/* ========================================================================= */

static void emit_oneof(struct oneof_container* oc, struct go_emit_ctx* ctx) {
    sstr_t out = ctx->output;
    sstr_t oname = go_exported_name(sstr_cstr(oc->name));

    /* Wrapper struct */
    sstr_append_cstr(out, "type ");
    sstr_append(out, oname);
    sstr_append_cstr(out, " struct {\n");
    sstr_append_cstr(out, "\tTag string `json:\"-\"`\n");

    struct oneof_variant* v = oc->variants;
    while (v) {
        sstr_t fname = go_exported_name(sstr_cstr(v->name));
        sstr_t vtype = go_exported_name(sstr_cstr(v->struct_type_name));
        if (v->is_deprecated) {
            sstr_append_cstr(out, "\t// Deprecated: ");
            sstr_append(out, fname);
            sstr_append_cstr(out, " is deprecated.\n");
        }
        sstr_append_cstr(out, "\t");
        sstr_append(out, fname);
        sstr_append_cstr(out, " *");
        sstr_append(out, vtype);
        sstr_append_cstr(out, " `json:\"-\"`\n");
        sstr_free(fname);
        sstr_free(vtype);
        v = v->next;
    }
    sstr_append_cstr(out, "}\n\n");

    /* MarshalJSON */
    sstr_append_cstr(out, "func (o ");
    sstr_append(out, oname);
    sstr_append_cstr(out, ") MarshalJSON() ([]byte, error) {\n\tswitch o.Tag {\n");

    v = oc->variants;
    while (v) {
        sstr_t fname = go_exported_name(sstr_cstr(v->name));
        sstr_t vtype = go_exported_name(sstr_cstr(v->struct_type_name));
        sstr_append_cstr(out, "\tcase \"");
        go_append_escaped_str(out, v->name);
        sstr_append_cstr(out, "\":\n\t\tif o.");
        sstr_append(out, fname);
        sstr_append_cstr(out, " == nil {\n\t\t\treturn json.Marshal(map[string]string{\"");
        go_append_escaped_str(out, oc->tag_field);
        sstr_append_cstr(out, "\": \"");
        go_append_escaped_str(out, v->name);
        sstr_append_cstr(out, "\"})\n\t\t}\n");

        /* Use _jgcAlias / JgcTag__ to avoid colliding with variant fields
         * named Type or structs named Alias. */
        sstr_append_cstr(out, "\t\ttype _jgcAlias ");
        sstr_append(out, vtype);
        sstr_append_cstr(out, "\n\t\treturn json.Marshal(&struct {\n\t\t\tJgcTag__ string ");
        go_append_json_tag(out, oc->tag_field, 0);
        sstr_append_cstr(out, "\n\t\t\t*_jgcAlias\n\t\t}{JgcTag__: \"");
        go_append_escaped_str(out, v->name);
        sstr_append_cstr(out, "\", _jgcAlias: (*_jgcAlias)(o.");
        sstr_append(out, fname);
        sstr_append_cstr(out, ")})\n");

        sstr_free(fname);
        sstr_free(vtype);
        v = v->next;
    }

    sstr_append_cstr(out, "\t}\n\treturn nil, fmt.Errorf(\"unknown ");
    sstr_append(out, oname);
    sstr_append_cstr(out, " tag: %s\", o.Tag)\n}\n\n");

    /* UnmarshalJSON */
    sstr_append_cstr(out, "func (o *");
    sstr_append(out, oname);
    sstr_append_cstr(out, ") UnmarshalJSON(data []byte) error {\n"
                          "\t*o = ");
    sstr_append(out, oname);
    sstr_append_cstr(out, "{}\n"
                          "\tif string(data) == \"null\" {\n"
                          "\t\treturn nil\n"
                          "\t}\n"
                          "\tvar raw struct {\n"
                          "\t\tJgcTag__ string ");
    go_append_json_tag(out, oc->tag_field, 0);
    sstr_append_cstr(out, "\n\t}\n"
                          "\tif err := json.Unmarshal(data, &raw); err != nil {\n"
                          "\t\treturn err\n"
                          "\t}\n"
                          "\to.Tag = raw.JgcTag__\n"
                          "\tswitch raw.JgcTag__ {\n");

    v = oc->variants;
    while (v) {
        sstr_t fname = go_exported_name(sstr_cstr(v->name));
        sstr_t vtype = go_exported_name(sstr_cstr(v->struct_type_name));
        sstr_append_cstr(out, "\tcase \"");
        go_append_escaped_str(out, v->name);
        sstr_append_cstr(out, "\":\n");

        void* vst = NULL;
        int has_vdef = (hash_map_find(ctx->struct_map, v->struct_type_name, &vst) == HASH_MAP_OK &&
                        struct_has_defaults_recursive((struct struct_container*)vst,
                                                      ctx->struct_map, 0));
        if (has_vdef) {
            sstr_append_cstr(out, "\t\tval := New");
            sstr_append(out, vtype);
            sstr_append_cstr(out, "()\n\t\to.");
            sstr_append(out, fname);
            sstr_append_cstr(out, " = &val\n");
        } else {
            sstr_append_cstr(out, "\t\to.");
            sstr_append(out, fname);
            sstr_append_cstr(out, " = &");
            sstr_append(out, vtype);
            sstr_append_cstr(out, "{}\n");
        }
        sstr_append_cstr(out, "\t\treturn json.Unmarshal(data, o.");
        sstr_append(out, fname);
        sstr_append_cstr(out, ")\n");
        sstr_free(fname);
        sstr_free(vtype);
        v = v->next;
    }

    sstr_append_cstr(out, "\tdefault:\n\t\treturn fmt.Errorf(\"unknown ");
    sstr_append(out, oname);
    sstr_append_cstr(out, " tag: %s\", raw.JgcTag__)\n\t}\n}\n\n");
    sstr_free(oname);
}

/* ========================================================================= */
/* Dependency-ordered emission                                               */
/* ========================================================================= */

static void dummy_free(void* ptr) { (void)ptr; }

static int is_emitted(struct hash_map* dep_map, const char* name) {
    void* v = NULL;
    sstr_t key = sstr(name);
    int found = hash_map_find(dep_map, key, &v) == HASH_MAP_OK;
    sstr_free(key);
    return found;
}

static void mark_emitted(struct hash_map* dep_map, const char* name) {
    hash_map_insert(dep_map, sstr(name), NULL);
}

static int struct_deps_ready(struct struct_container* sc, struct hash_map* dep_map) {
    struct struct_field* f = sc->fields;
    while (f) {
        if (f->type == FIELD_TYPE_STRUCT || f->type == FIELD_TYPE_ONEOF) {
            if (!is_emitted(dep_map, sstr_cstr(f->type_name)))
                return 0;
        }
        if (f->type == FIELD_TYPE_MAP &&
            (f->map_value_type == FIELD_TYPE_STRUCT ||
             f->map_value_type == FIELD_TYPE_ONEOF)) {
            if (!is_emitted(dep_map, sstr_cstr(f->map_value_type_name)))
                return 0;
        }
        f = f->next;
    }
    return 1;
}

static int oneof_deps_ready(struct oneof_container* oc, struct hash_map* dep_map) {
    struct oneof_variant* v = oc->variants;
    while (v) {
        if (!is_emitted(dep_map, sstr_cstr(v->struct_type_name)))
            return 0;
        v = v->next;
    }
    return 1;
}

struct dep_emit_ctx {
    struct go_emit_ctx* gen;
    int emitted_any;
};

static void try_emit_struct(void* key, void* value, void* ctx_ptr) {
    sstr_t k = (sstr_t)key;
    struct struct_container* sc = (struct struct_container*)value;
    struct dep_emit_ctx* ctx = (struct dep_emit_ctx*)ctx_ptr;

    if (is_emitted(ctx->gen->dep_map, sstr_cstr(k))) return;
    if (!struct_deps_ready(sc, ctx->gen->dep_map)) return;

    emit_struct(sc, ctx->gen);
    emit_default_func(sc, ctx->gen);
    mark_emitted(ctx->gen->dep_map, sstr_cstr(k));
    ctx->emitted_any = 1;
}

static void try_emit_oneof(void* key, void* value, void* ctx_ptr) {
    sstr_t k = (sstr_t)key;
    struct oneof_container* oc = (struct oneof_container*)value;
    struct dep_emit_ctx* ctx = (struct dep_emit_ctx*)ctx_ptr;

    if (is_emitted(ctx->gen->dep_map, sstr_cstr(k))) return;
    if (!oneof_deps_ready(oc, ctx->gen->dep_map)) return;

    emit_oneof(oc, ctx->gen);
    mark_emitted(ctx->gen->dep_map, sstr_cstr(k));
    ctx->emitted_any = 1;
}

static void mark_enum_emitted(void* key, void* value, void* ctx_ptr) {
    (void)value;
    sstr_t name = (sstr_t)key;
    struct hash_map* dep_map = (struct hash_map*)ctx_ptr;
    mark_emitted(dep_map, sstr_cstr(name));
}

/* ========================================================================= */
/* Public entry point                                                        */
/* ========================================================================= */

int gencode_go(struct hash_map* struct_map, struct hash_map* enum_map,
               struct hash_map* oneof_map, const char* package_name,
               sstr_t output) {
    struct hash_map* dep_map =
        hash_map_new(256, sstr_key_hash, sstr_key_cmp, sstr_key_free,
                     dummy_free);
    if (dep_map == NULL) return -1;

    struct go_emit_ctx ctx;
    ctx.output = output;
    ctx.struct_map = struct_map;
    ctx.enum_map = enum_map;
    ctx.oneof_map = oneof_map;
    ctx.dep_map = dep_map;

    sstr_append_cstr(output,
        "// Auto-generated Go source — DO NOT EDIT.\n"
        "// Generated by json-gen-c with --go.\n\npackage ");
    sstr_append_cstr(output, package_name);
    sstr_append_cstr(output, "\n\n");

    if (oneof_map->size > 0) {
        sstr_append_cstr(output,
            "import (\n"
            "\t\"encoding/json\"\n"
            "\t\"fmt\"\n"
            ")\n\n");
    }

    int need_ptr = 0;
    hash_map_for_each(struct_map, scan_needs_ptr_helper, &need_ptr);
    if (need_ptr) {
        sstr_append_cstr(output,
            "// Generic pointer helper for optional/nullable default values.\n"
            "func _jgcPtr[T any](v T) *T { return &v }\n\n");
    }

    hash_map_for_each(enum_map, emit_enum, &ctx);
    hash_map_for_each(enum_map, mark_enum_emitted, dep_map);

    int total = (int)struct_map->size + (int)oneof_map->size;
    for (int round = 0; round < total; ++round) {
        struct dep_emit_ctx dctx;
        dctx.gen = &ctx;
        dctx.emitted_any = 0;

        hash_map_for_each(struct_map, try_emit_struct, &dctx);
        hash_map_for_each(oneof_map, try_emit_oneof, &dctx);

        if ((int)dep_map->size >= total + (int)enum_map->size) break;
        if (!dctx.emitted_any) break;
    }

    int emitted_total = (int)dep_map->size - (int)enum_map->size;
    hash_map_free(dep_map);

    if (emitted_total < total) {
        fprintf(stderr, "Error: could not resolve all type dependencies for Go generation\n");
        return -1;
    }

    return 0;
}
