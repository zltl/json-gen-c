/**
 * @file gencode_rust.c
 * @brief Generate a Rust module (.rs) with native serde-compatible structs
 * and enums from the parsed schema. The output is a single self-contained
 * Rust file that uses serde + serde_json for JSON serialization.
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

static const char* rust_type_for(int field_type) {
    switch (field_type) {
        case FIELD_TYPE_INT:    return "i32";
        case FIELD_TYPE_LONG:   return "i64";
        case FIELD_TYPE_FLOAT:  return "f32";
        case FIELD_TYPE_DOUBLE: return "f64";
        case FIELD_TYPE_BOOL:   return "bool";
        case FIELD_TYPE_SSTR:   return "String";
        case FIELD_TYPE_INT8:   return "i8";
        case FIELD_TYPE_INT16:  return "i16";
        case FIELD_TYPE_INT32:  return "i32";
        case FIELD_TYPE_INT64:  return "i64";
        case FIELD_TYPE_UINT8:  return "u8";
        case FIELD_TYPE_UINT16: return "u16";
        case FIELD_TYPE_UINT32: return "u32";
        case FIELD_TYPE_UINT64: return "u64";
        default:                return NULL;
    }
}

static int is_numeric_type(int ft) {
    return (ft >= FIELD_TYPE_INT && ft <= FIELD_TYPE_DOUBLE)
        || (ft >= FIELD_TYPE_INT8 && ft <= FIELD_TYPE_UINT64);
}

static void rust_append_escaped_str(sstr_t out, sstr_t s) {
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
                    char buf[12];
                    snprintf(buf, sizeof(buf), "\\u{%02x}", (unsigned int)c);
                    sstr_append_cstr(out, buf);
                } else {
                    sstr_append_of(out, (const char*)&c, 1);
                }
                break;
        }
    }
}

/* Keywords that cannot be used even with r# raw identifiers in Rust. */
static int is_rust_nonraw_kw(const char* s) {
    return strcmp(s, "self") == 0 || strcmp(s, "Self") == 0 ||
           strcmp(s, "super") == 0 || strcmp(s, "crate") == 0;
}

static int is_rust_keyword(const char* s) {
    static const char* const kws[] = {
        "as", "async", "await", "break", "const", "continue", "crate", "dyn",
        "else", "enum", "extern", "false", "fn", "for", "if", "impl", "in",
        "let", "loop", "match", "mod", "move", "mut", "pub", "ref", "return",
        "self", "Self", "static", "struct", "super", "trait", "true", "type",
        "unsafe", "use", "where", "while",
        /* Reserved keywords */
        "abstract", "become", "box", "do", "final", "macro", "override",
        "priv", "try", "typeof", "unsized", "virtual", "yield",
        NULL
    };
    for (int i = 0; kws[i]; ++i) {
        if (strcmp(s, kws[i]) == 0) return 1;
    }
    return 0;
}

/* Emit a Rust identifier safely. Sets *renamed_out = 1 if identifier was
 * altered (e.g. "self" -> "self_") so caller emits #[serde(rename = ...)]. */
static void rust_append_ident(sstr_t out, const char* name, int* renamed_out) {
    if (renamed_out) *renamed_out = 0;
    if (is_rust_nonraw_kw(name)) {
        sstr_append_cstr(out, name);
        sstr_append_of(out, "_", 1);
        if (renamed_out) *renamed_out = 1;
    } else if (is_rust_keyword(name)) {
        sstr_append_cstr(out, "r#");
        sstr_append_cstr(out, name);
    } else {
        sstr_append_cstr(out, name);
    }
}

static void rust_append_variant_ident(sstr_t out, const char* name) {
    if (!name || !name[0]) {
        sstr_append_cstr(out, "Variant");
        return;
    }
    sstr_t cand = sstr_new();
    unsigned char c0 = (unsigned char)name[0];
    if (isalpha(c0)) {
        char up = (char)toupper(c0);
        sstr_append_of(cand, &up, 1);
        sstr_append_cstr(cand, name + 1);
    } else {
        sstr_append_cstr(cand, "V");
        sstr_append_cstr(cand, name);
    }
    rust_append_ident(out, sstr_cstr(cand), NULL);
    sstr_free(cand);
}

static sstr_t json_key_sstr(struct struct_field* f) {
    if (f->json_name && sstr_length(f->json_name) > 0) {
        return f->json_name;
    }
    return f->name;
}

/** Return the full Rust type string for a field (without Option wrapping). */
static sstr_t rust_field_type(struct struct_field* f) {
    sstr_t ty = sstr_new();

    if (f->type == FIELD_TYPE_MAP) {
        const char* val_ty = rust_type_for(f->map_value_type);
        sstr_append_cstr(ty, "HashMap<String, ");
        if (val_ty) {
            sstr_append_cstr(ty, val_ty);
        } else {
            rust_append_ident(ty, sstr_cstr(f->map_value_type_name), NULL);
        }
        sstr_append_cstr(ty, ">");
    } else {
        const char* simple = rust_type_for(f->type);
        if (simple) {
            sstr_append_cstr(ty, simple);
        } else {
            rust_append_ident(ty, sstr_cstr(f->type_name), NULL);
        }
    }

    if (f->is_array) {
        sstr_t wrapped = sstr_new();
        if (f->array_size > 0) {
            sstr_printf_append(wrapped, "[%s; %d]", sstr_cstr(ty), f->array_size);
        } else {
            sstr_append_cstr(wrapped, "Vec<");
            sstr_append(wrapped, ty);
            sstr_append_cstr(wrapped, ">");
        }
        sstr_free(ty);
        ty = wrapped;
    }

    return ty;
}

/* ========================================================================= */
/* Schema feature scan                                                       */
/* ========================================================================= */

struct rust_scan_ctx {
    int uses_map;
    int has_big_array;
    int has_opt_big_array;
};

static void scan_struct_features(void* key, void* value, void* ptr) {
    (void)key;
    struct struct_container* sc = (struct struct_container*)value;
    struct rust_scan_ctx* ctx = (struct rust_scan_ctx*)ptr;
    struct struct_field* f = sc->fields;
    while (f) {
        if (f->type == FIELD_TYPE_MAP) ctx->uses_map = 1;
        if (f->is_array && f->array_size > 32) {
            if (f->is_optional || f->is_nullable) {
                ctx->has_opt_big_array = 1;
            } else {
                ctx->has_big_array = 1;
            }
        }
        f = f->next;
    }
}

static void emit_big_array_helpers(sstr_t out, int has_big, int has_opt_big) {
    if (!has_big && !has_opt_big) return;

    if (has_big || has_opt_big) {
        sstr_append_cstr(out,
            "mod _jgc_big_array {\n"
            "    use serde::{Deserialize, Deserializer, Serialize, Serializer};\n"
            "    use serde::de::{Error, SeqAccess, Visitor};\n"
            "    use serde::ser::SerializeTuple;\n"
            "    use std::fmt;\n"
            "    use std::marker::PhantomData;\n\n"
            "    pub fn serialize<S, T, const N: usize>(data: &[T; N], ser: S) -> Result<S::Ok, S::Error>\n"
            "    where S: Serializer, T: Serialize {\n"
            "        let mut tup = ser.serialize_tuple(N)?;\n"
            "        for item in data { tup.serialize_element(item)?; }\n"
            "        tup.end()\n"
            "    }\n\n"
            "    pub fn deserialize<'de, D, T, const N: usize>(de: D) -> Result<[T; N], D::Error>\n"
            "    where D: Deserializer<'de>, T: Deserialize<'de> {\n"
            "        struct ArrVisitor<T, const N: usize>(PhantomData<T>);\n"
            "        impl<'de, T: Deserialize<'de>, const N: usize> Visitor<'de> for ArrVisitor<T, N> {\n"
            "            type Value = [T; N];\n"
            "            fn expecting(&self, f: &mut fmt::Formatter) -> fmt::Result {\n"
            "                write!(f, \"an array of length {}\", N)\n"
            "            }\n"
            "            fn visit_seq<A: SeqAccess<'de>>(self, mut seq: A) -> Result<[T; N], A::Error> {\n"
            "                let mut v = Vec::with_capacity(N);\n"
            "                for i in 0..N {\n"
            "                    v.push(seq.next_element()?.ok_or_else(|| Error::invalid_length(i, &self))?);\n"
            "                }\n"
            "                v.try_into().map_err(|_| Error::custom(\"array length mismatch\"))\n"
            "            }\n"
            "        }\n"
            "        de.deserialize_tuple(N, ArrVisitor::<T, N>(PhantomData))\n"
            "    }\n"
            "}\n\n");
    }

    if (has_opt_big) {
        sstr_append_cstr(out,
            "mod _jgc_opt_big_array {\n"
            "    use serde::{Deserialize, Deserializer, Serialize, Serializer};\n\n"
            "    #[derive(Serialize, Deserialize)]\n"
            "    struct Helper<T, const N: usize>(#[serde(with = \"super::_jgc_big_array\")] [T; N])\n"
            "    where T: Serialize;\n\n"
            "    pub fn serialize<S, T, const N: usize>(data: &Option<[T; N]>, ser: S) -> Result<S::Ok, S::Error>\n"
            "    where S: Serializer, T: Serialize {\n"
            "        match data {\n"
            "            Some(arr) => super::_jgc_big_array::serialize(arr, ser),\n"
            "            None => ser.serialize_none(),\n"
            "        }\n"
            "    }\n\n"
            "    pub fn deserialize<'de, D, T, const N: usize>(de: D) -> Result<Option<[T; N]>, D::Error>\n"
            "    where D: Deserializer<'de>, T: Deserialize<'de> {\n"
            "        struct OptHelper<T, const N: usize>([T; N]);\n"
            "        impl<'de, T: Deserialize<'de>, const N: usize> Deserialize<'de> for OptHelper<T, N> {\n"
            "            fn deserialize<D2: Deserializer<'de>>(d: D2) -> Result<Self, D2::Error> {\n"
            "                super::_jgc_big_array::deserialize(d).map(OptHelper)\n"
            "            }\n"
            "        }\n"
            "        Option::<OptHelper<T, N>>::deserialize(de).map(|opt| opt.map(|h| h.0))\n"
            "    }\n"
            "}\n\n");
    }
}

/* ========================================================================= */
/* Default value helpers                                                     */
/* ========================================================================= */

static void emit_default_expr(sstr_t out, struct struct_field* f) {
    const char* dv = sstr_cstr(f->default_value);
    if (f->type == FIELD_TYPE_BOOL) {
        sstr_append_cstr(out, dv);
    } else if (f->type == FIELD_TYPE_SSTR) {
        sstr_append_cstr(out, "String::from(\"");
        rust_append_escaped_str(out, f->default_value);
        sstr_append_cstr(out, "\")");
    } else if (f->type == FIELD_TYPE_ENUM) {
        rust_append_ident(out, sstr_cstr(f->type_name), NULL);
        sstr_append_cstr(out, "::");
        rust_append_ident(out, dv, NULL);
    } else if (f->type == FIELD_TYPE_FLOAT) {
        sstr_append_cstr(out, dv);
        sstr_append_cstr(out, "_f32");
    } else if (f->type == FIELD_TYPE_DOUBLE) {
        sstr_append_cstr(out, dv);
        sstr_append_cstr(out, "_f64");
    } else {
        sstr_append_cstr(out, dv);
    }
}

/* ========================================================================= */
/* Emit enums                                                                */
/* ========================================================================= */

struct enum_emit_ctx {
    sstr_t output;
};

static void emit_enum(void* key, void* value, void* ctx_ptr) {
    (void)key;
    struct enum_container* ec = (struct enum_container*)value;
    struct enum_emit_ctx* ctx = (struct enum_emit_ctx*)ctx_ptr;
    sstr_t out = ctx->output;

    sstr_append_cstr(out, "#[allow(non_camel_case_types)]\n");
    sstr_append_cstr(out, "#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]\n");
    sstr_append_cstr(out, "pub enum ");
    rust_append_ident(out, sstr_cstr(ec->name), NULL);
    sstr_append_cstr(out, " {\n");

    struct enum_value* ev = ec->values;
    while (ev) {
        if (ev->is_deprecated) {
            sstr_append_cstr(out, "    #[deprecated]\n");
        }
        sstr_t vid = sstr_new();
        int renamed = 0;
        rust_append_ident(vid, sstr_cstr(ev->name), &renamed);
        if (renamed) {
            sstr_append_cstr(out, "    #[serde(rename = \"");
            rust_append_escaped_str(out, ev->name);
            sstr_append_cstr(out, "\")]\n");
        }
        sstr_append_cstr(out, "    ");
        sstr_append(out, vid);
        sstr_append_cstr(out, ",\n");
        sstr_free(vid);
        ev = ev->next;
    }

    sstr_append_cstr(out, "}\n\n");

    if (ec->values != NULL) {
        sstr_append_cstr(out, "impl Default for ");
        rust_append_ident(out, sstr_cstr(ec->name), NULL);
        sstr_append_cstr(out, " {\n    fn default() -> Self { Self::");
        rust_append_ident(out, sstr_cstr(ec->values->name), NULL);
        sstr_append_cstr(out, " }\n}\n\n");
    }
}

/* ========================================================================= */
/* Emit structs                                                              */
/* ========================================================================= */

struct rust_gen_ctx {
    sstr_t output;
    struct hash_map* enum_map;
    struct hash_map* oneof_map;
    struct hash_map* dep_map;
};

static void emit_struct(struct struct_container* sc, struct rust_gen_ctx* ctx) {
    sstr_t out = ctx->output;
    int has_defaults = 0;
    int has_big_array = 0;

    {
        struct struct_field* scan = sc->fields;
        while (scan) {
            if (scan->has_default) has_defaults = 1;
            if (scan->is_array && scan->array_size > 32) has_big_array = 1;
            scan = scan->next;
        }
    }

    if (!has_defaults && !has_big_array) {
        sstr_append_cstr(out, "#[derive(Debug, Clone, PartialEq, Default, Serialize, Deserialize)]\n");
    } else {
        sstr_append_cstr(out, "#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]\n");
    }
    sstr_append_cstr(out, "pub struct ");
    rust_append_ident(out, sstr_cstr(sc->name), NULL);
    sstr_append_cstr(out, " {\n");

    struct struct_field* f = sc->fields;
    while (f) {
        int needs_option = f->is_optional || f->is_nullable;
        int ident_renamed = 0;
        sstr_t fid = sstr_new();
        rust_append_ident(fid, sstr_cstr(f->name), &ident_renamed);

        int needs_rename = ident_renamed ||
                           (f->json_name && sstr_length(f->json_name) > 0);
        int is_big = (f->is_array && f->array_size > 32);

        if (needs_rename || f->is_optional || needs_option || f->has_default || is_big) {
            sstr_append_cstr(out, "    #[serde(");
            int first_attr = 1;
            if (needs_rename) {
                sstr_append_cstr(out, "rename = \"");
                rust_append_escaped_str(out, json_key_sstr(f));
                sstr_append_cstr(out, "\"");
                first_attr = 0;
            }
            if (f->is_optional) {
                if (!first_attr) sstr_append_cstr(out, ", ");
                sstr_append_cstr(out, "skip_serializing_if = \"Option::is_none\"");
                first_attr = 0;
            }
            if (f->has_default) {
                if (!first_attr) sstr_append_cstr(out, ", ");
                sstr_append_cstr(out, "default = \"default__");
                sstr_append(out, sc->name);
                sstr_append_cstr(out, "__");
                sstr_append(out, f->name);
                sstr_append_cstr(out, "\"");
                first_attr = 0;
            } else if (needs_option) {
                if (!first_attr) sstr_append_cstr(out, ", ");
                sstr_append_cstr(out, "default");
                first_attr = 0;
            }
            if (is_big) {
                if (!first_attr) sstr_append_cstr(out, ", ");
                sstr_append_cstr(out, needs_option
                    ? "with = \"_jgc_opt_big_array\""
                    : "with = \"_jgc_big_array\"");
                first_attr = 0;
            }
            sstr_append_cstr(out, ")]\n");
        }

        if (f->is_deprecated) {
            sstr_append_cstr(out, "    #[deprecated]\n");
        }

        sstr_append_cstr(out, "    pub ");
        sstr_append(out, fid);
        sstr_append_cstr(out, ": ");
        sstr_free(fid);

        sstr_t ty = rust_field_type(f);
        if (needs_option) {
            sstr_append_cstr(out, "Option<");
            sstr_append(out, ty);
            sstr_append_cstr(out, ">");
        } else {
            sstr_append(out, ty);
        }
        sstr_free(ty);

        sstr_append_cstr(out, ",\n");
        f = f->next;
    }

    sstr_append_cstr(out, "}\n\n");

    if (has_defaults || has_big_array) {
        sstr_append_cstr(out, "impl Default for ");
        rust_append_ident(out, sstr_cstr(sc->name), NULL);
        sstr_append_cstr(out, " {\n    fn default() -> Self {\n        Self {\n");

        f = sc->fields;
        while (f) {
            sstr_append_cstr(out, "            ");
            rust_append_ident(out, sstr_cstr(f->name), NULL);
            sstr_append_cstr(out, ": ");

            if (f->is_optional || f->is_nullable) {
                if (f->has_default) {
                    sstr_append_cstr(out, "Some(");
                    emit_default_expr(out, f);
                    sstr_append_cstr(out, ")");
                } else {
                    sstr_append_cstr(out, "None");
                }
            } else if (f->has_default) {
                emit_default_expr(out, f);
            } else if (f->is_array && f->array_size > 32) {
                sstr_append_cstr(out, "std::array::from_fn(|_| Default::default())");
            } else if (f->is_array && f->array_size > 0) {
                sstr_append_cstr(out, "Default::default()");
            } else if (f->is_array) {
                sstr_append_cstr(out, "Vec::new()");
            } else if (f->type == FIELD_TYPE_MAP) {
                sstr_append_cstr(out, "HashMap::new()");
            } else if (f->type == FIELD_TYPE_SSTR) {
                sstr_append_cstr(out, "String::new()");
            } else if (f->type == FIELD_TYPE_BOOL) {
                sstr_append_cstr(out, "false");
            } else if (is_numeric_type(f->type)) {
                sstr_append_cstr(out, "0");
                if (f->type == FIELD_TYPE_FLOAT)
                    sstr_append_cstr(out, ".0_f32");
                else if (f->type == FIELD_TYPE_DOUBLE)
                    sstr_append_cstr(out, ".0_f64");
            } else {
                sstr_append_cstr(out, "Default::default()");
            }

            sstr_append_cstr(out, ",\n");
            f = f->next;
        }

        sstr_append_cstr(out, "        }\n    }\n}\n\n");

        /* Emit standalone default functions for serde */
        f = sc->fields;
        while (f) {
            if (f->has_default) {
                int needs_option = f->is_optional || f->is_nullable;
                sstr_append_cstr(out, "#[allow(non_snake_case)]\nfn default__");
                sstr_append(out, sc->name);
                sstr_append_cstr(out, "__");
                sstr_append(out, f->name);
                sstr_append_cstr(out, "() -> ");
                sstr_t ty = rust_field_type(f);
                if (needs_option) {
                    sstr_append_cstr(out, "Option<");
                    sstr_append(out, ty);
                    sstr_append_cstr(out, "> { Some(");
                    emit_default_expr(out, f);
                    sstr_append_cstr(out, ") }\n\n");
                } else {
                    sstr_append(out, ty);
                    sstr_append_cstr(out, " { ");
                    emit_default_expr(out, f);
                    sstr_append_cstr(out, " }\n\n");
                }
                sstr_free(ty);
            }
            f = f->next;
        }
    }
}

/* ========================================================================= */
/* Emit oneofs (tagged unions)                                               */
/* ========================================================================= */

static void emit_oneof(struct oneof_container* oc, struct rust_gen_ctx* ctx) {
    sstr_t out = ctx->output;

    sstr_append_cstr(out, "#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]\n");
    sstr_append_cstr(out, "#[serde(tag = \"");
    rust_append_escaped_str(out, oc->tag_field);
    sstr_append_cstr(out, "\")]\n");

    sstr_append_cstr(out, "pub enum ");
    rust_append_ident(out, sstr_cstr(oc->name), NULL);
    sstr_append_cstr(out, " {\n");

    struct oneof_variant* v = oc->variants;
    while (v) {
        if (v->is_deprecated) {
            sstr_append_cstr(out, "    #[deprecated]\n");
        }
        sstr_append_cstr(out, "    #[serde(rename = \"");
        rust_append_escaped_str(out, v->name);
        sstr_append_cstr(out, "\")]\n    ");
        rust_append_variant_ident(out, sstr_cstr(v->name));
        sstr_append_cstr(out, "(");
        rust_append_ident(out, sstr_cstr(v->struct_type_name), NULL);
        sstr_append_cstr(out, "),\n");
        v = v->next;
    }

    sstr_append_cstr(out, "}\n\n");

    if (oc->variants != NULL) {
        sstr_append_cstr(out, "impl Default for ");
        rust_append_ident(out, sstr_cstr(oc->name), NULL);
        sstr_append_cstr(out, " {\n    fn default() -> Self {\n        Self::");
        rust_append_variant_ident(out, sstr_cstr(oc->variants->name));
        sstr_append_cstr(out, "(Default::default())\n    }\n}\n\n");
    }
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

static int struct_deps_ready(struct struct_container* sc,
                             struct hash_map* dep_map) {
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

struct dep_emit_struct_ctx {
    struct rust_gen_ctx* gen;
    int emitted_any;
};

static void try_emit_struct(void* key, void* value, void* ctx_ptr) {
    sstr_t k = (sstr_t)key;
    struct struct_container* sc = (struct struct_container*)value;
    struct dep_emit_struct_ctx* ctx = (struct dep_emit_struct_ctx*)ctx_ptr;

    if (is_emitted(ctx->gen->dep_map, sstr_cstr(k))) return;
    if (!struct_deps_ready(sc, ctx->gen->dep_map)) return;

    emit_struct(sc, ctx->gen);
    mark_emitted(ctx->gen->dep_map, sstr_cstr(k));
    ctx->emitted_any = 1;
}

static void try_emit_oneof(void* key, void* value, void* ctx_ptr) {
    sstr_t k = (sstr_t)key;
    struct oneof_container* oc = (struct oneof_container*)value;
    struct dep_emit_struct_ctx* ctx = (struct dep_emit_struct_ctx*)ctx_ptr;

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

int gencode_rust(struct hash_map* struct_map, struct hash_map* enum_map,
                 struct hash_map* oneof_map, sstr_t output) {
    struct hash_map* dep_map =
        hash_map_new(256, sstr_key_hash, sstr_key_cmp, sstr_key_free,
                     dummy_free);
    if (dep_map == NULL) return -1;

    struct rust_scan_ctx scan = {0, 0, 0};
    hash_map_for_each(struct_map, scan_struct_features, &scan);

    struct rust_gen_ctx ctx;
    ctx.output = output;
    ctx.enum_map = enum_map;
    ctx.oneof_map = oneof_map;
    ctx.dep_map = dep_map;

    sstr_append_cstr(output,
        "// Auto-generated Rust module — DO NOT EDIT.\n"
        "// Generated by json-gen-c with --rust.\n\n"
        "#![allow(dead_code, deprecated, non_snake_case, non_camel_case_types)]\n\n"
        "use serde::{Deserialize, Serialize};\n");
    if (scan.uses_map) {
        sstr_append_cstr(output, "use std::collections::HashMap;\n");
    }
    sstr_append_cstr(output, "\n");

    emit_big_array_helpers(output, scan.has_big_array, scan.has_opt_big_array);

    struct enum_emit_ctx ectx;
    ectx.output = output;
    hash_map_for_each(enum_map, emit_enum, &ectx);
    hash_map_for_each(enum_map, mark_enum_emitted, dep_map);

    int total = struct_map->size + oneof_map->size;
    for (int round = 0; round < total; ++round) {
        struct dep_emit_struct_ctx dctx;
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
        fprintf(stderr, "Error: could not resolve all type dependencies for Rust generation\n");
        return -1;
    }

    return 0;
}
