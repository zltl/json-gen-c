/**
 * @file gencode_msgpack.c
 * @brief Generate MessagePack pack/unpack C code from parsed schema.
 *
 * Parallel to gencode.c (JSON) but emits binary MessagePack codec
 * using the msgpack_codec.h/c embedded runtime.
 */

#include "gencode/gencode.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "struct/struct_parse.h"
#include "utils/hash_map.h"
#include "utils/sstr.h"

#define DEPENDENCY_HASH_MAP_BUCKET_SIZE 4096

/* The effective wire key sstr_t for a field: @json alias if set, else C name. */
#define WIRE_KEY_SSTR(f) ((f)->json_name ? (f)->json_name : (f)->name)

/* ── helpers ─────────────────────────────────────────────────────────── */

static void mp_append_c_escaped(sstr_t out, sstr_t s) {
    if (!s) return;
    const unsigned char *p = (const unsigned char *)sstr_cstr(s);
    size_t len = sstr_length(s);
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = p[i];
        switch (c) {
        case '\"': sstr_append_cstr(out, "\\\""); break;
        case '\\': sstr_append_cstr(out, "\\\\"); break;
        case '\n': sstr_append_cstr(out, "\\n"); break;
        case '\r': sstr_append_cstr(out, "\\r"); break;
        case '\t': sstr_append_cstr(out, "\\t"); break;
        case '\b': sstr_append_cstr(out, "\\b"); break;
        case '\f': sstr_append_cstr(out, "\\f"); break;
        default:
            if (c < 0x20 || c == 0x7f) {
                char buf[8];
                snprintf(buf, sizeof(buf), "\\x%02x", (unsigned int)c);
                sstr_append_cstr(out, buf);
            } else {
                sstr_append_of(out, (const char *)&c, 1);
            }
            break;
        }
    }
}

static void mp_map_c_value_type(struct struct_field *field, sstr_t out) {
    if (field->map_value_type == FIELD_TYPE_STRUCT ||
        field->map_value_type == FIELD_TYPE_ONEOF) {
        sstr_append_cstr(out, "struct ");
        sstr_append(out, field->map_value_type_name);
    } else if (field->map_value_type == FIELD_TYPE_ENUM ||
               field->map_value_type == FIELD_TYPE_BOOL) {
        sstr_append_cstr(out, "int");
    } else {
        sstr_append(out, field->map_value_type_name);
    }
}

static const char *mp_map_suffix(struct struct_field *field) {
    if (field->map_value_type == FIELD_TYPE_ENUM ||
        field->map_value_type == FIELD_TYPE_BOOL) {
        return "int";
    }
    return sstr_cstr(field->map_value_type_name);
}

static int mp_count_struct_fields(struct struct_container *st) {
    int count = 0;
    struct struct_field *f = st->fields;
    while (f) { count++; f = f->next; }
    return count;
}

static void mp_field_value_c_type(struct struct_field *field, sstr_t out) {
    if (field->type == FIELD_TYPE_STRUCT || field->type == FIELD_TYPE_ONEOF) {
        sstr_append_cstr(out, "struct ");
        sstr_append(out, field->type_name);
    } else if (field->type == FIELD_TYPE_MAP) {
        sstr_printf_append(out, "struct map_container_%s", mp_map_suffix(field));
    } else if (field->type == FIELD_TYPE_ENUM || field->type == FIELD_TYPE_BOOL) {
        sstr_append_cstr(out, "int");
    } else {
        sstr_append(out, field->type_name);
    }
}

static void mp_emit_default_assign(struct struct_field *f, const char *obj_var,
                                   const char *indent, sstr_t source,
                                   int check_oom) {
    if (!f->default_value) return;
    if (f->type == FIELD_TYPE_SSTR) {
        sstr_printf_append(source,
            "%sif (%s->%s == NULL) %s->%s = sstr_new();\n",
            indent, obj_var, sstr_cstr(f->name), obj_var, sstr_cstr(f->name));
        if (check_oom) {
            sstr_printf_append(source,
                "%sif (%s->%s == NULL) goto fail;\n",
                indent, obj_var, sstr_cstr(f->name));
        }
        sstr_printf_append(source, "%ssstr_clear(%s->%s);\n",
            indent, obj_var, sstr_cstr(f->name));
        sstr_printf_append(source, "%ssstr_append_cstr(%s->%s, \"",
            indent, obj_var, sstr_cstr(f->name));
        mp_append_c_escaped(source, f->default_value);
        sstr_append_cstr(source, "\");\n");
    } else if (f->type == FIELD_TYPE_ENUM) {
        sstr_printf_append(source, "%s%s->%s = %s_%s;\n",
            indent, obj_var, sstr_cstr(f->name),
            sstr_cstr(f->type_name), sstr_cstr(f->default_value));
    } else if (f->type == FIELD_TYPE_INT64 &&
               sstr_compare_c(f->default_value, "-9223372036854775808") == 0) {
        sstr_printf_append(source, "%s%s->%s = (-9223372036854775807LL - 1);\n",
            indent, obj_var, sstr_cstr(f->name));
    } else if (f->type == FIELD_TYPE_INT64) {
        sstr_printf_append(source, "%s%s->%s = %sLL;\n",
            indent, obj_var, sstr_cstr(f->name), sstr_cstr(f->default_value));
    } else if (f->type == FIELD_TYPE_UINT64) {
        sstr_printf_append(source, "%s%s->%s = %sULL;\n",
            indent, obj_var, sstr_cstr(f->name), sstr_cstr(f->default_value));
    } else if (f->type == FIELD_TYPE_INT32 &&
               sstr_compare_c(f->default_value, "-2147483648") == 0) {
        sstr_printf_append(source, "%s%s->%s = (-2147483647 - 1);\n",
            indent, obj_var, sstr_cstr(f->name));
    } else if (f->type == FIELD_TYPE_UINT32) {
        sstr_printf_append(source, "%s%s->%s = %sU;\n",
            indent, obj_var, sstr_cstr(f->name), sstr_cstr(f->default_value));
    } else {
        sstr_printf_append(source, "%s%s->%s = %s;\n",
            indent, obj_var, sstr_cstr(f->name), sstr_cstr(f->default_value));
    }
}

/* ── header generation ──────────────────────────────────────────────── */

static void mp_gen_struct_header(struct struct_container *st, sstr_t header) {
    /* Map container/entry types (idempotent guards) */
    struct struct_field *field = st->fields;
    while (field) {
        if (field->type == FIELD_TYPE_MAP) {
            sstr_t vtype = sstr_new();
            mp_map_c_value_type(field, vtype);
            const char *sfx = mp_map_suffix(field);
            sstr_printf_append(
                header,
                "#ifndef _MAP_ENTRY_%s_DEFINED_\n"
                "#define _MAP_ENTRY_%s_DEFINED_\n"
                "struct map_entry_%s {\n"
                "    sstr_t key;\n"
                "    %s value;\n"
                "};\n"
                "struct map_container_%s {\n"
                "    struct map_entry_%s *entries;\n"
                "    int len;\n"
                "};\n"
                "#endif\n\n",
                sfx, sfx, sfx, sstr_cstr(vtype), sfx, sfx);
            sstr_free(vtype);
        }
        field = field->next;
    }

    /* struct definition */
    sstr_printf_append(header, "struct %s {\n", sstr_cstr(st->name));
    field = st->fields;
    if (field == NULL) {
        sstr_append_cstr(header, "    int _dummy;\n");
    }
    while (field) {
        if (field->is_optional || field->is_nullable) {
            sstr_printf_append(header, "    bool has_%s;\n",
                               sstr_cstr(field->name));
        }
        if (field->is_deprecated) {
            sstr_append_cstr(header,
                "    JGENC_DEPRECATED(\"field is deprecated\") ");
        } else {
            sstr_append_cstr(header, "    ");
        }
        const char *ptr_suffix = (field->is_array && field->array_size == 0) ? "*" : "";
        if (field->type == FIELD_TYPE_MAP) {
            sstr_printf_append(header, "struct map_container_%s %s%s",
                               mp_map_suffix(field), ptr_suffix, sstr_cstr(field->name));
        } else if (field->type == FIELD_TYPE_STRUCT || field->type == FIELD_TYPE_ONEOF) {
            sstr_printf_append(header, "struct %s %s%s",
                               sstr_cstr(field->type_name),
                               ptr_suffix, sstr_cstr(field->name));
        } else if (field->type == FIELD_TYPE_ENUM || field->type == FIELD_TYPE_BOOL) {
            sstr_printf_append(header, "int %s%s", ptr_suffix, sstr_cstr(field->name));
        } else {
            sstr_printf_append(header, "%s %s%s",
                               sstr_cstr(field->type_name),
                               ptr_suffix, sstr_cstr(field->name));
        }
        if (field->is_array && field->array_size > 0) {
            sstr_printf_append(header, "[%d]", field->array_size);
        }
        sstr_append_cstr(header, ";\n");

        if (field->is_array && field->array_size == 0) {
            sstr_printf_append(header, "    int %s_len;\n",
                               sstr_cstr(field->name));
        }
        field = field->next;
    }
    sstr_append_cstr(header, "};\n\n");

    /* init / clear / copy / move / pack / unpack declarations */
    const char *sn = sstr_cstr(st->name);
    sstr_printf_append(
        header,
        "int %s_init(struct %s *obj);\n"
        "int %s_clear(struct %s *obj);\n"
        "int %s_copy(struct %s *dest, const struct %s *src);\n"
        "int %s_move(struct %s *dest, struct %s *src);\n"
        "int msgpack_pack_%s(struct %s *obj, sstr_t out);\n"
        "int msgpack_unpack_%s(const unsigned char *data, size_t len, struct %s *obj);\n"
        "int msgpack_pack_array_%s(struct %s *obj, int count, sstr_t out);\n"
        "int msgpack_unpack_array_%s(const unsigned char *data, size_t len, struct %s **obj, int *count);\n\n",
        sn, sn, sn, sn, sn, sn, sn, sn, sn, sn,
        sn, sn, sn, sn, sn, sn, sn, sn);

    /* field index enum + mask word count */
    int field_count = mp_count_struct_fields(st);
    sstr_printf_append(header, "enum %s_field_index {\n", sn);
    field = st->fields;
    int idx = 0;
    while (field) {
        sstr_printf_append(header, "    %s_FIELD_%s = %d,\n",
                           sn, sstr_cstr(field->name), idx);
        idx++;
        field = field->next;
    }
    sstr_printf_append(header, "    %s_FIELD_COUNT = %d\n};\n", sn, field_count);
    int mask_words = (field_count <= 0) ? 1 : ((field_count + 63) / 64);
    sstr_printf_append(header, "#define %s_FIELD_MASK_WORD_COUNT %d\n\n",
                       sn, mask_words);
}

/* ── enum headers ───────────────────────────────────────────────────── */

static void mp_gen_enum_header_fn(void *key, void *value, void *ptr) {
    (void)key;
    struct enum_container *ec = (struct enum_container *)value;
    sstr_t header = (sstr_t)ptr;

    sstr_printf_append(header, "enum %s {\n", sstr_cstr(ec->name));
    struct enum_value *ev = ec->values;
    int i = 0;
    while (ev) {
        if (ev->is_deprecated) {
            sstr_printf_append(header,
                "    %s_%s JGENC_DEPRECATED_ENUM(\"deprecated\") = %d,\n",
                sstr_cstr(ec->name), sstr_cstr(ev->name), i);
        } else {
            sstr_printf_append(header, "    %s_%s = %d,\n",
                               sstr_cstr(ec->name), sstr_cstr(ev->name), i);
        }
        i++;
        ev = ev->next;
    }
    sstr_printf_append(header, "    %s_enum_count = %d\n};\n\n",
                       sstr_cstr(ec->name), i);
}

/* ── enum string arrays ─────────────────────────────────────────────── */

static void mp_gen_enum_string_fn(void *key, void *value, void *ptr) {
    (void)key;
    struct enum_container *ec = (struct enum_container *)value;
    sstr_t source = (sstr_t)ptr;

    sstr_printf_append(source, "static const char *%s_enum_strings[] MP_UNUSED = {",
                       sstr_cstr(ec->name));
    struct enum_value *ev = ec->values;
    int first = 1;
    int count = 0;
    while (ev) {
        sstr_printf_append(source, "%s\"%s\"", first ? "" : ", ",
                           sstr_cstr(ev->name));
        first = 0;
        count++;
        ev = ev->next;
    }
    if (first) sstr_append_cstr(source, "NULL");
    sstr_append_cstr(source, "};\n");
    sstr_printf_append(source, "static const int %s_enum_str_count MP_UNUSED = %d;\n\n",
                       sstr_cstr(ec->name), count);
}

/* ── oneof header ───────────────────────────────────────────────────── */

static void mp_gen_oneof_header(struct oneof_container *oc, sstr_t header) {
    const char *on = sstr_cstr(oc->name);
    sstr_printf_append(header, "enum %s_tag {\n", on);
    struct oneof_variant *var = oc->variants;
    int i = 0;
    while (var) {
        if (var->is_deprecated) {
            sstr_printf_append(header,
                "    %s_%s JGENC_DEPRECATED_ENUM(\"deprecated\") = %d,\n",
                on, sstr_cstr(var->name), i);
        } else {
            sstr_printf_append(header, "    %s_%s = %d,\n",
                               on, sstr_cstr(var->name), i);
        }
        i++;
        var = var->next;
    }
    sstr_printf_append(header, "    %s_tag_count = %d\n};\n\n", on, i);

    sstr_printf_append(header, "struct %s {\n    enum %s_tag tag;\n    union {\n",
                       on, on);
    var = oc->variants;
    if (var == NULL) {
        sstr_append_cstr(header, "        int _dummy;\n");
    }
    while (var) {
        if (var->is_deprecated) {
            sstr_printf_append(header,
                "        JGENC_DEPRECATED(\"variant is deprecated\") struct %s %s;\n",
                sstr_cstr(var->struct_type_name), sstr_cstr(var->name));
        } else {
            sstr_printf_append(header, "        struct %s %s;\n",
                               sstr_cstr(var->struct_type_name), sstr_cstr(var->name));
        }
        var = var->next;
    }
    sstr_append_cstr(header, "    } value;\n};\n\n");

    sstr_printf_append(
        header,
        "int %s_init(struct %s *obj);\n"
        "int %s_clear(struct %s *obj);\n"
        "int %s_copy(struct %s *dest, const struct %s *src);\n"
        "int %s_move(struct %s *dest, struct %s *src);\n"
        "int msgpack_pack_%s(struct %s *obj, sstr_t out);\n"
        "int msgpack_unpack_%s(const unsigned char *data, size_t len, struct %s *obj);\n"
        "int msgpack_pack_array_%s(struct %s *obj, int count, sstr_t out);\n"
        "int msgpack_unpack_array_%s(const unsigned char *data, size_t len, struct %s **obj, int *count);\n\n",
        on, on, on, on, on, on, on, on, on, on,
        on, on, on, on, on, on, on, on);
}

/* ── oneof tag strings ──────────────────────────────────────────────── */

static void mp_gen_oneof_tag_strings(struct oneof_container *oc, sstr_t source) {
    sstr_printf_append(source, "static const char *%s_tag_strings[] MP_UNUSED = {",
                       sstr_cstr(oc->name));
    struct oneof_variant *var = oc->variants;
    int first = 1;
    while (var) {
        sstr_printf_append(source, "%s\"%s\"", first ? "" : ", ",
                           sstr_cstr(var->name));
        first = 0;
        var = var->next;
    }
    if (first) sstr_append_cstr(source, "NULL");
    sstr_append_cstr(source, "};\n\n");
}

static void mp_gen_oneof_statics_fn(void *key, void *value, void *ptr) {
    (void)key;
    struct oneof_container *oc = (struct oneof_container *)value;
    sstr_t source = (sstr_t)ptr;
    mp_gen_oneof_tag_strings(oc, source);
}

/* ── init / clear ───────────────────────────────────────────────────── */

static void mp_gen_struct_init(struct struct_container *st, sstr_t source) {
    const char *sn = sstr_cstr(st->name);
    sstr_printf_append(source,
        "int %s_init(struct %s *obj) {\n"
        "    memset(obj, 0, sizeof(struct %s));\n",
        sn, sn, sn);

    struct struct_field *f = st->fields;
    while (f) {
        if (f->is_array && f->array_size > 0) {
            if (f->type == FIELD_TYPE_SSTR) {
                sstr_printf_append(source,
                    "    for (int _i = 0; _i < %d; _i++) {\n"
                    "        obj->%s[_i] = sstr_new();\n"
                    "    }\n", f->array_size, sstr_cstr(f->name));
            } else if (f->type == FIELD_TYPE_STRUCT || f->type == FIELD_TYPE_ONEOF) {
                sstr_printf_append(source,
                    "    for (int _i = 0; _i < %d; _i++) {\n"
                    "        %s_init(&obj->%s[_i]);\n"
                    "    }\n", f->array_size,
                    sstr_cstr(f->type_name), sstr_cstr(f->name));
            }
            f = f->next;
            continue;
        }
        if (f->is_array) {
            f = f->next;
            continue;
        }
        if (f->type == FIELD_TYPE_SSTR) {
            sstr_printf_append(source, "    obj->%s = sstr_new();\n",
                               sstr_cstr(f->name));
        }
        if (f->default_value) {
            mp_emit_default_assign(f, "obj", "    ", source, 0);
        }
        if (f->type == FIELD_TYPE_STRUCT || f->type == FIELD_TYPE_ONEOF) {
            sstr_printf_append(source, "    %s_init(&obj->%s);\n",
                               sstr_cstr(f->type_name), sstr_cstr(f->name));
        }
        f = f->next;
    }
    sstr_append_cstr(source, "    return 0;\n}\n\n");
}

static void mp_gen_clear_map_entries(struct struct_field *field,
                                     const char *expr, sstr_t source) {
    sstr_printf_append(source,
        "    for (int _mi = 0; _mi < %s.len; _mi++) {\n"
        "        sstr_free(%s.entries[_mi].key);\n",
        expr, expr);
    if (field->map_value_type == FIELD_TYPE_SSTR) {
        sstr_printf_append(source,
            "        sstr_free(%s.entries[_mi].value);\n", expr);
    } else if (field->map_value_type == FIELD_TYPE_STRUCT ||
               field->map_value_type == FIELD_TYPE_ONEOF) {
        sstr_printf_append(source,
            "        %s_clear(&%s.entries[_mi].value);\n",
            sstr_cstr(field->map_value_type_name), expr);
    }
    sstr_printf_append(source,
        "    }\n"
        "    JGENC_FREE(%s.entries);\n"
        "    %s.entries = NULL;\n"
        "    %s.len = 0;\n",
        expr, expr, expr);
}

static void mp_gen_struct_clear(struct struct_container *st, sstr_t source) {
    const char *sn = sstr_cstr(st->name);
    sstr_printf_append(source, "int %s_clear(struct %s *obj) {\n", sn, sn);

    struct struct_field *f = st->fields;
    if (f == NULL) {
        sstr_append_cstr(source, "    obj->_dummy = 0;\n    return 0;\n}\n\n");
        return;
    }

    while (f) {
        char base[256];
        snprintf(base, sizeof(base), "obj->%s", sstr_cstr(f->name));

        if (f->is_optional || f->is_nullable) {
            sstr_printf_append(source, "    obj->has_%s = false;\n",
                               sstr_cstr(f->name));
        }

        if (f->type == FIELD_TYPE_SSTR && !f->is_array) {
            sstr_printf_append(source, "    sstr_free(%s);\n    %s = NULL;\n",
                               base, base);
        } else if ((f->type == FIELD_TYPE_STRUCT || f->type == FIELD_TYPE_ONEOF) && !f->is_array) {
            sstr_printf_append(source, "    %s_clear(&%s);\n",
                               sstr_cstr(f->type_name), base);
        } else if (f->type == FIELD_TYPE_MAP && !f->is_array) {
            mp_gen_clear_map_entries(f, base, source);
        } else if (f->is_array && f->array_size == 0) {
            if (f->type == FIELD_TYPE_SSTR) {
                sstr_printf_append(source,
                    "    for (int _i = 0; _i < obj->%s_len; _i++) {\n"
                    "        sstr_free(%s[_i]);\n"
                    "    }\n", sstr_cstr(f->name), base);
            } else if (f->type == FIELD_TYPE_STRUCT || f->type == FIELD_TYPE_ONEOF) {
                sstr_printf_append(source,
                    "    for (int _i = 0; _i < obj->%s_len; _i++) {\n"
                    "        %s_clear(&%s[_i]);\n"
                    "    }\n", sstr_cstr(f->name),
                    sstr_cstr(f->type_name), base);
            } else if (f->type == FIELD_TYPE_MAP) {
                sstr_printf_append(source,
                    "    for (int _i = 0; _i < obj->%s_len; _i++) {\n",
                    sstr_cstr(f->name));
                char idx_expr[300];
                snprintf(idx_expr, sizeof(idx_expr), "%s[_i]", base);
                mp_gen_clear_map_entries(f, idx_expr, source);
                sstr_append_cstr(source, "    }\n");
            }
            sstr_printf_append(source,
                "    JGENC_FREE(%s);\n"
                "    %s = NULL;\n"
                "    obj->%s_len = 0;\n",
                base, base, sstr_cstr(f->name));
        } else if (f->is_array && f->array_size > 0) {
            if (f->type == FIELD_TYPE_SSTR) {
                sstr_printf_append(source,
                    "    for (int _i = 0; _i < %d; _i++) {\n"
                    "        sstr_free(%s[_i]);\n"
                    "        %s[_i] = NULL;\n"
                    "    }\n", f->array_size, base, base);
            } else if (f->type == FIELD_TYPE_STRUCT || f->type == FIELD_TYPE_ONEOF) {
                sstr_printf_append(source,
                    "    for (int _i = 0; _i < %d; _i++) {\n"
                    "        %s_clear(&%s[_i]);\n"
                    "    }\n", f->array_size,
                    sstr_cstr(f->type_name), base);
            } else {
                sstr_printf_append(source, "    memset(%s, 0, sizeof(%s));\n",
                                   base, base);
            }
        } else {
            if (f->type == FIELD_TYPE_FLOAT || f->type == FIELD_TYPE_DOUBLE) {
                sstr_printf_append(source, "    %s = 0.0;\n", base);
            } else {
                sstr_printf_append(source, "    %s = 0;\n", base);
            }
        }
        f = f->next;
    }
    sstr_append_cstr(source, "    return 0;\n}\n\n");
}

/* ── copy / move ────────────────────────────────────────────────────── */

static int mp_field_copy_can_fail(struct struct_field *field) {
    if (field->type == FIELD_TYPE_MAP) return 1;
    if (field->is_array && field->array_size == 0) return 1;
    if (field->type == FIELD_TYPE_SSTR ||
        field->type == FIELD_TYPE_STRUCT ||
        field->type == FIELD_TYPE_ONEOF) return 1;
    return 0;
}

static int mp_struct_copy_can_fail(struct struct_container *st) {
    struct struct_field *f = st->fields;
    while (f) {
        if (mp_field_copy_can_fail(f)) return 1;
        f = f->next;
    }
    return 0;
}

static void mp_emit_copy_sstr(sstr_t source, const char *indent,
                              const char *dst_e, const char *src_e) {
    sstr_printf_append(source,
        "%s%s = NULL;\n"
        "%sif (%s != NULL) {\n"
        "%s    %s = sstr_dup(%s);\n"
        "%s    if (%s == NULL) goto fail;\n"
        "%s}\n",
        indent, dst_e, indent, src_e, indent, dst_e, src_e,
        indent, dst_e, indent);
}

static void mp_emit_copy_value(sstr_t source, int value_type, sstr_t type_name,
                               const char *indent, const char *dst_e,
                               const char *src_e) {
    if (value_type == FIELD_TYPE_SSTR) {
        mp_emit_copy_sstr(source, indent, dst_e, src_e);
    } else if (value_type == FIELD_TYPE_STRUCT || value_type == FIELD_TYPE_ONEOF) {
        sstr_printf_append(source,
            "%sif (%s_copy(&%s, &%s) != 0) goto fail;\n",
            indent, sstr_cstr(type_name), dst_e, src_e);
    } else {
        sstr_printf_append(source, "%s%s = %s;\n", indent, dst_e, src_e);
    }
}

static void mp_emit_copy_map_container(struct struct_field *field,
                                       const char *dst_e, const char *src_e,
                                       const char *indent, sstr_t source) {
    const char *sfx = mp_map_suffix(field);
    sstr_printf_append(source,
        "%s%s.entries = NULL;\n"
        "%s%s.len = 0;\n"
        "%sif (%s.len > 0) {\n"
        "%s    %s.entries = (struct map_entry_%s *)JGENC_MALLOC(sizeof(struct map_entry_%s) * (size_t)%s.len);\n"
        "%s    if (%s.entries == NULL) goto fail;\n"
        "%s    memset(%s.entries, 0, sizeof(struct map_entry_%s) * (size_t)%s.len);\n"
        "%s    %s.len = %s.len;\n"
        "%s    for (int _mi = 0; _mi < %s.len; _mi++) {\n",
        indent, dst_e, indent, dst_e, indent, src_e,
        indent, dst_e, sfx, sfx, src_e,
        indent, dst_e, indent, dst_e, sfx, src_e,
        indent, dst_e, src_e, indent, src_e);

    char dk[256], sk[256], dv[256], sv[256];
    snprintf(dk, sizeof(dk), "%s.entries[_mi].key", dst_e);
    snprintf(sk, sizeof(sk), "%s.entries[_mi].key", src_e);
    mp_emit_copy_sstr(source, "        ", dk, sk);
    snprintf(dv, sizeof(dv), "%s.entries[_mi].value", dst_e);
    snprintf(sv, sizeof(sv), "%s.entries[_mi].value", src_e);
    mp_emit_copy_value(source, field->map_value_type, field->map_value_type_name,
                       "        ", dv, sv);
    sstr_printf_append(source, "%s    }\n%s}\n", indent, indent);
}

static void mp_emit_copy_field(struct struct_field *field, sstr_t source,
                               const char *indent) {
    const char *fn = sstr_cstr(field->name);
    if (field->type == FIELD_TYPE_MAP && !field->is_array) {
        char de[256], se[256];
        snprintf(de, sizeof(de), "dest->%s", fn);
        snprintf(se, sizeof(se), "src->%s", fn);
        mp_emit_copy_map_container(field, de, se, indent, source);
        return;
    }
    if (field->is_array && field->array_size > 0) {
        if (field->type == FIELD_TYPE_SSTR ||
            field->type == FIELD_TYPE_STRUCT ||
            field->type == FIELD_TYPE_ONEOF) {
            sstr_printf_append(source,
                "%sfor (int _i = 0; _i < %d; _i++) {\n", indent, field->array_size);
            char de[256], se[256];
            snprintf(de, sizeof(de), "dest->%s[_i]", fn);
            snprintf(se, sizeof(se), "src->%s[_i]", fn);
            mp_emit_copy_value(source, field->type, field->type_name, "        ", de, se);
            sstr_printf_append(source, "%s}\n", indent);
        } else {
            sstr_printf_append(source, "%smemcpy(dest->%s, src->%s, sizeof(dest->%s));\n",
                               indent, fn, fn, fn);
        }
        return;
    }
    if (field->is_array) {
        sstr_t ctype = sstr_new();
        mp_field_value_c_type(field, ctype);
        const char *ct = sstr_cstr(ctype);
        sstr_printf_append(source,
            "%sdest->%s = NULL;\n"
            "%sdest->%s_len = 0;\n"
            "%sif (src->%s_len > 0) {\n"
            "%s    dest->%s = (%s *)JGENC_MALLOC(sizeof(%s) * (size_t)src->%s_len);\n"
            "%s    if (dest->%s == NULL) goto fail;\n",
            indent, fn, indent, fn, indent, fn,
            indent, fn, ct, ct, fn, indent, fn);
        if (field->type == FIELD_TYPE_MAP) {
            sstr_printf_append(source,
                "%s    memset(dest->%s, 0, sizeof(%s) * (size_t)src->%s_len);\n"
                "%s    dest->%s_len = src->%s_len;\n"
                "%s    for (int _mj = 0; _mj < src->%s_len; _mj++) {\n",
                indent, fn, ct, fn, indent, fn, fn, indent, fn);
            char de[256], se[256];
            snprintf(de, sizeof(de), "dest->%s[_mj]", fn);
            snprintf(se, sizeof(se), "src->%s[_mj]", fn);
            mp_emit_copy_map_container(field, de, se, "        ", source);
            sstr_printf_append(source, "%s    }\n", indent);
        } else if (field->type == FIELD_TYPE_SSTR ||
                   field->type == FIELD_TYPE_STRUCT ||
                   field->type == FIELD_TYPE_ONEOF) {
            sstr_printf_append(source,
                "%s    memset(dest->%s, 0, sizeof(%s) * (size_t)src->%s_len);\n"
                "%s    dest->%s_len = src->%s_len;\n"
                "%s    for (int _i = 0; _i < src->%s_len; _i++) {\n",
                indent, fn, ct, fn, indent, fn, fn, indent, fn);
            char de[256], se[256];
            snprintf(de, sizeof(de), "dest->%s[_i]", fn);
            snprintf(se, sizeof(se), "src->%s[_i]", fn);
            mp_emit_copy_value(source, field->type, field->type_name, "        ", de, se);
            sstr_printf_append(source, "%s    }\n", indent);
        } else {
            sstr_printf_append(source,
                "%s    memcpy(dest->%s, src->%s, sizeof(%s) * (size_t)src->%s_len);\n"
                "%s    dest->%s_len = src->%s_len;\n",
                indent, fn, fn, ct, fn, indent, fn, fn);
        }
        sstr_printf_append(source, "%s}\n", indent);
        sstr_free(ctype);
        return;
    }
    char de[256], se[256];
    snprintf(de, sizeof(de), "dest->%s", fn);
    snprintf(se, sizeof(se), "src->%s", fn);
    mp_emit_copy_value(source, field->type, field->type_name, indent, de, se);
}

static void mp_gen_struct_copy(struct struct_container *st, sstr_t source) {
    const char *sn = sstr_cstr(st->name);
    int can_fail = mp_struct_copy_can_fail(st);
    sstr_printf_append(source,
        "int %s_copy(struct %s *dest, const struct %s *src) {\n"
        "    if (dest == NULL || src == NULL) return -1;\n"
        "    if (dest == src) return 0;\n"
        "    %s_clear(dest);\n",
        sn, sn, sn, sn);
    struct struct_field *f = st->fields;
    while (f) {
        if (f->is_optional || f->is_nullable) {
            sstr_printf_append(source, "    if (src->has_%s) {\n", sstr_cstr(f->name));
            mp_emit_copy_field(f, source, "        ");
            sstr_printf_append(source, "        dest->has_%s = true;\n    }", sstr_cstr(f->name));
            if (f->has_default) {
                sstr_append_cstr(source, " else {\n");
                mp_emit_default_assign(f, "dest", "        ", source, 1);
                sstr_append_cstr(source, "    }\n");
            } else {
                sstr_append_cstr(source, "\n");
            }
        } else {
            mp_emit_copy_field(f, source, "    ");
        }
        f = f->next;
    }
    sstr_append_cstr(source, "    return 0;\n");
    if (can_fail) {
        sstr_printf_append(source,
            "fail:\n"
            "    %s_clear(dest);\n"
            "    return -1;\n", sn);
    }
    sstr_append_cstr(source, "}\n\n");
}

static void mp_gen_struct_move(struct struct_container *st, sstr_t source) {
    const char *sn = sstr_cstr(st->name);
    sstr_printf_append(source,
        "int %s_move(struct %s *dest, struct %s *src) {\n"
        "    if (dest == NULL || src == NULL) return -1;\n"
        "    if (dest == src) return 0;\n"
        "    %s_clear(dest);\n"
        "    memcpy(dest, src, sizeof(struct %s));\n"
        "    memset(src, 0, sizeof(struct %s));\n"
        "    return 0;\n}\n\n",
        sn, sn, sn, sn, sn, sn);
}

/* ── oneof init / clear / copy / move ───────────────────────────────── */

static void mp_gen_oneof_init(struct oneof_container *oc, sstr_t source) {
    const char *on = sstr_cstr(oc->name);
    sstr_printf_append(source,
        "int %s_init(struct %s *obj) {\n"
        "    memset(obj, 0, sizeof(struct %s));\n"
        "    return 0;\n}\n\n",
        on, on, on);
}

static void mp_gen_oneof_clear(struct oneof_container *oc, sstr_t source) {
    const char *on = sstr_cstr(oc->name);
    sstr_printf_append(source,
        "int %s_clear(struct %s *obj) {\n"
        "    switch (obj->tag) {\n",
        on, on);
    struct oneof_variant *var = oc->variants;
    while (var) {
        sstr_printf_append(source,
            "    case %s_%s:\n"
            "        %s_clear(&obj->value.%s);\n"
            "        break;\n",
            on, sstr_cstr(var->name),
            sstr_cstr(var->struct_type_name), sstr_cstr(var->name));
        var = var->next;
    }
    sstr_printf_append(source,
        "    default: break;\n"
        "    }\n"
        "    memset(obj, 0, sizeof(struct %s));\n"
        "    return 0;\n}\n\n", on);
}

static void mp_gen_oneof_copy(struct oneof_container *oc, sstr_t source) {
    const char *on = sstr_cstr(oc->name);
    sstr_printf_append(source,
        "int %s_copy(struct %s *dest, const struct %s *src) {\n"
        "    if (dest == NULL || src == NULL) return -1;\n"
        "    if (dest == src) return 0;\n"
        "    %s_clear(dest);\n"
        "    dest->tag = src->tag;\n"
        "    switch (src->tag) {\n",
        on, on, on, on);
    struct oneof_variant *var = oc->variants;
    while (var) {
        sstr_printf_append(source,
            "    case %s_%s:\n"
            "        if (%s_copy(&dest->value.%s, &src->value.%s) != 0) goto fail;\n"
            "        break;\n",
            on, sstr_cstr(var->name),
            sstr_cstr(var->struct_type_name), sstr_cstr(var->name), sstr_cstr(var->name));
        var = var->next;
    }
    sstr_printf_append(source,
        "    default:\n"
        "        goto fail;\n"
        "    }\n"
        "    return 0;\n"
        "fail:\n"
        "    %s_clear(dest);\n"
        "    return -1;\n}\n\n", on);
}

static void mp_gen_oneof_move(struct oneof_container *oc, sstr_t source) {
    const char *on = sstr_cstr(oc->name);
    sstr_printf_append(source,
        "int %s_move(struct %s *dest, struct %s *src) {\n"
        "    if (dest == NULL || src == NULL) return -1;\n"
        "    if (dest == src) return 0;\n"
        "    %s_clear(dest);\n"
        "    memcpy(dest, src, sizeof(struct %s));\n"
        "    memset(src, 0, sizeof(struct %s));\n"
        "    return 0;\n}\n\n",
        on, on, on, on, on, on);
}

/* ── pack (marshal) ─────────────────────────────────────────────────── */

static void mp_gen_pack_scalar(struct struct_field *f, const char *accessor,
                               sstr_t source) {
    switch (f->type) {
    case FIELD_TYPE_INT:
    case FIELD_TYPE_INT8:
    case FIELD_TYPE_INT16:
    case FIELD_TYPE_INT32:
    case FIELD_TYPE_LONG:
    case FIELD_TYPE_INT64:
        sstr_printf_append(source, "    mp_pack_int(out, (int64_t)%s);\n", accessor);
        break;
    case FIELD_TYPE_UINT8:
    case FIELD_TYPE_UINT16:
    case FIELD_TYPE_UINT32:
    case FIELD_TYPE_UINT64:
        sstr_printf_append(source, "    mp_pack_uint(out, (uint64_t)%s);\n", accessor);
        break;
    case FIELD_TYPE_FLOAT:
        sstr_printf_append(source, "    mp_pack_float(out, %s);\n", accessor);
        break;
    case FIELD_TYPE_DOUBLE:
        sstr_printf_append(source, "    mp_pack_double(out, %s);\n", accessor);
        break;
    case FIELD_TYPE_BOOL:
        sstr_printf_append(source, "    mp_pack_bool(out, %s);\n", accessor);
        break;
    case FIELD_TYPE_SSTR:
        sstr_printf_append(source, "    mp_pack_sstr(out, %s);\n", accessor);
        break;
    case FIELD_TYPE_ENUM:
        sstr_printf_append(source,
            "    if (%s >= 0 && %s < %s_enum_str_count) {\n"
            "        const char *_es = %s_enum_strings[%s];\n"
            "        mp_pack_str(out, _es, (uint32_t)strlen(_es));\n"
            "    } else {\n"
            "        mp_pack_int(out, (int64_t)%s);\n"
            "    }\n",
            accessor, accessor, sstr_cstr(f->type_name),
            sstr_cstr(f->type_name), accessor, accessor);
        break;
    case FIELD_TYPE_STRUCT:
    case FIELD_TYPE_ONEOF:
        sstr_printf_append(source,
            "    if (msgpack_pack_%s(&%s, out) < 0) return -1;\n",
            sstr_cstr(f->type_name), accessor);
        break;
    default:
        break;
    }
}

static void mp_gen_pack_map_value(struct struct_field *field,
                                  const char *val_access, sstr_t source) {
    switch (field->map_value_type) {
    case FIELD_TYPE_INT:
    case FIELD_TYPE_INT8: case FIELD_TYPE_INT16: case FIELD_TYPE_INT32:
    case FIELD_TYPE_LONG: case FIELD_TYPE_INT64:
        sstr_printf_append(source, "        mp_pack_int(out, (int64_t)%s);\n", val_access);
        break;
    case FIELD_TYPE_UINT8: case FIELD_TYPE_UINT16: case FIELD_TYPE_UINT32:
    case FIELD_TYPE_UINT64:
        sstr_printf_append(source, "        mp_pack_uint(out, (uint64_t)%s);\n", val_access);
        break;
    case FIELD_TYPE_FLOAT:
        sstr_printf_append(source, "        mp_pack_float(out, %s);\n", val_access);
        break;
    case FIELD_TYPE_DOUBLE:
        sstr_printf_append(source, "        mp_pack_double(out, %s);\n", val_access);
        break;
    case FIELD_TYPE_BOOL:
        sstr_printf_append(source, "        mp_pack_bool(out, %s);\n", val_access);
        break;
    case FIELD_TYPE_SSTR:
        sstr_printf_append(source, "        mp_pack_sstr(out, %s);\n", val_access);
        break;
    case FIELD_TYPE_STRUCT:
    case FIELD_TYPE_ONEOF:
        sstr_printf_append(source,
            "        if (msgpack_pack_%s(&%s, out) < 0) return -1;\n",
            sstr_cstr(field->map_value_type_name), val_access);
        break;
    case FIELD_TYPE_ENUM:
        sstr_printf_append(source,
            "        if (%s >= 0 && %s < %s_enum_str_count) {\n"
            "            const char *_es = %s_enum_strings[%s];\n"
            "            mp_pack_str(out, _es, (uint32_t)strlen(_es));\n"
            "        } else {\n"
            "            mp_pack_int(out, (int64_t)%s);\n"
            "        }\n",
            val_access, val_access, sstr_cstr(field->map_value_type_name),
            sstr_cstr(field->map_value_type_name), val_access, val_access);
        break;
    default:
        break;
    }
}

static void mp_gen_pack_map_container(struct struct_field *f,
                                      const char *map_access, sstr_t source) {
    sstr_printf_append(source,
        "    if (%s.len < 0) return -1;\n"
        "    mp_pack_map_header(out, (uint32_t)%s.len);\n"
        "    for (int _mk = 0; _mk < %s.len; _mk++) {\n"
        "        mp_pack_sstr(out, %s.entries[_mk].key);\n",
        map_access, map_access, map_access, map_access);
    char val_acc[320];
    snprintf(val_acc, sizeof(val_acc), "%s.entries[_mk].value", map_access);
    mp_gen_pack_map_value(f, val_acc, source);
    sstr_append_cstr(source, "    }\n");
}

static void mp_gen_pack_struct(struct struct_container *st, sstr_t source) {
    const char *sn = sstr_cstr(st->name);
    sstr_printf_append(source,
        "int msgpack_pack_%s(struct %s *obj, sstr_t out) {\n", sn, sn);

    if (st->fields == NULL) {
        sstr_append_cstr(source,
            "    (void)obj;\n"
            "    mp_pack_map_header(out, 0);\n"
            "    return 0;\n}\n\n");
        return;
    }

    int has_optional = 0;
    struct struct_field *f = st->fields;
    int total_fields = 0;
    while (f) { total_fields++; if (f->is_optional) has_optional = 1; f = f->next; }

    if (has_optional) {
        sstr_printf_append(source, "    int _nfields = %d;\n", total_fields);
        f = st->fields;
        while (f) {
            if (f->is_optional) {
                sstr_printf_append(source,
                    "    if (!obj->has_%s) _nfields--;\n", sstr_cstr(f->name));
            }
            f = f->next;
        }
        sstr_append_cstr(source, "    mp_pack_map_header(out, (uint32_t)_nfields);\n");
    } else {
        sstr_printf_append(source,
            "    mp_pack_map_header(out, %d);\n", total_fields);
    }

    f = st->fields;
    while (f) {
        sstr_t wk = WIRE_KEY_SSTR(f);
        size_t key_len = sstr_length(wk);

        if (f->is_optional) {
            sstr_printf_append(source, "    if (obj->has_%s) {\n",
                               sstr_cstr(f->name));
        }

        sstr_append_cstr(source, "    mp_pack_str(out, \"");
        mp_append_c_escaped(source, wk);
        sstr_printf_append(source, "\", %lu);\n", (unsigned long)key_len);

        if (f->is_nullable) {
            sstr_printf_append(source,
                "    if (!obj->has_%s) {\n"
                "        mp_pack_nil(out);\n"
                "    } else {\n",
                sstr_cstr(f->name));
        }

        char accessor[256];
        snprintf(accessor, sizeof(accessor), "obj->%s", sstr_cstr(f->name));

        if (f->type == FIELD_TYPE_MAP && !f->is_array) {
            mp_gen_pack_map_container(f, accessor, source);
        } else if (f->type == FIELD_TYPE_MAP && f->is_array) {
            sstr_printf_append(source,
                "    if (obj->%s_len < 0) return -1;\n"
                "    mp_pack_array_header(out, (uint32_t)obj->%s_len);\n"
                "    for (int _ai = 0; _ai < obj->%s_len; _ai++) {\n",
                sstr_cstr(f->name), sstr_cstr(f->name), sstr_cstr(f->name));
            char elem_acc[300];
            snprintf(elem_acc, sizeof(elem_acc), "%s[_ai]", accessor);
            mp_gen_pack_map_container(f, elem_acc, source);
            sstr_append_cstr(source, "    }\n");
        } else if (f->is_array) {
            if (f->array_size > 0) {
                sstr_printf_append(source,
                    "    mp_pack_array_header(out, %d);\n"
                    "    for (int _ai = 0; _ai < %d; _ai++) {\n",
                    f->array_size, f->array_size);
            } else {
                sstr_printf_append(source,
                    "    if (obj->%s_len < 0) return -1;\n"
                    "    mp_pack_array_header(out, (uint32_t)obj->%s_len);\n"
                    "    for (int _ai = 0; _ai < obj->%s_len; _ai++) {\n",
                    sstr_cstr(f->name), sstr_cstr(f->name), sstr_cstr(f->name));
            }
            char elem_acc[300];
            snprintf(elem_acc, sizeof(elem_acc), "%s[_ai]", accessor);
            struct struct_field elem_f = *f;
            elem_f.is_array = 0;
            mp_gen_pack_scalar(&elem_f, elem_acc, source);
            sstr_append_cstr(source, "    }\n");
        } else {
            mp_gen_pack_scalar(f, accessor, source);
        }

        if (f->is_nullable) {
            sstr_append_cstr(source, "    }\n");
        }
        if (f->is_optional) {
            sstr_append_cstr(source, "    }\n");
        }
        f = f->next;
    }
    sstr_append_cstr(source, "    return 0;\n}\n\n");
}

/* ── unpack (unmarshal) ─────────────────────────────────────────────── */

static void mp_gen_unpack_scalar(struct struct_field *f, const char *accessor,
                                 sstr_t source) {
    switch (f->type) {
    case FIELD_TYPE_INT:
        sstr_printf_append(source,
            "    { int64_t _v; if (mp_unpack_number_as_int64(_r, &_v) < 0 || _v < INT_MIN || _v > INT_MAX) return -1;\n"
            "      %s = (int)_v; }\n", accessor);
        break;
    case FIELD_TYPE_INT8:
        sstr_printf_append(source,
            "    { int64_t _v; if (mp_unpack_number_as_int64(_r, &_v) < 0 || _v < INT8_MIN || _v > INT8_MAX) return -1;\n"
            "      %s = (int8_t)_v; }\n", accessor);
        break;
    case FIELD_TYPE_INT16:
        sstr_printf_append(source,
            "    { int64_t _v; if (mp_unpack_number_as_int64(_r, &_v) < 0 || _v < INT16_MIN || _v > INT16_MAX) return -1;\n"
            "      %s = (int16_t)_v; }\n", accessor);
        break;
    case FIELD_TYPE_INT32:
        sstr_printf_append(source,
            "    { int64_t _v; if (mp_unpack_number_as_int64(_r, &_v) < 0 || _v < INT32_MIN || _v > INT32_MAX) return -1;\n"
            "      %s = (int32_t)_v; }\n", accessor);
        break;
    case FIELD_TYPE_LONG:
        sstr_printf_append(source,
            "    { int64_t _v; if (mp_unpack_number_as_int64(_r, &_v) < 0 || _v < LONG_MIN || _v > LONG_MAX) return -1;\n"
            "      %s = (long)_v; }\n", accessor);
        break;
    case FIELD_TYPE_INT64:
        sstr_printf_append(source,
            "    { int64_t _v; if (mp_unpack_int64(_r, &_v) < 0) return -1;\n"
            "      %s = _v; }\n", accessor);
        break;
    case FIELD_TYPE_UINT8:
        sstr_printf_append(source,
            "    { uint64_t _v; if (mp_unpack_number_as_uint64(_r, &_v) < 0 || _v > UINT8_MAX) return -1;\n"
            "      %s = (uint8_t)_v; }\n", accessor);
        break;
    case FIELD_TYPE_UINT16:
        sstr_printf_append(source,
            "    { uint64_t _v; if (mp_unpack_number_as_uint64(_r, &_v) < 0 || _v > UINT16_MAX) return -1;\n"
            "      %s = (uint16_t)_v; }\n", accessor);
        break;
    case FIELD_TYPE_UINT32:
        sstr_printf_append(source,
            "    { uint64_t _v; if (mp_unpack_number_as_uint64(_r, &_v) < 0 || _v > UINT32_MAX) return -1;\n"
            "      %s = (uint32_t)_v; }\n", accessor);
        break;
    case FIELD_TYPE_UINT64:
        sstr_printf_append(source,
            "    { uint64_t _v; if (mp_unpack_uint64(_r, &_v) < 0) return -1;\n"
            "      %s = _v; }\n", accessor);
        break;
    case FIELD_TYPE_FLOAT:
        sstr_printf_append(source,
            "    { double _v; if (mp_unpack_number_as_double(_r, &_v) < 0) return -1;\n"
            "      %s = (float)_v; }\n", accessor);
        break;
    case FIELD_TYPE_DOUBLE:
        sstr_printf_append(source,
            "    { double _v; if (mp_unpack_number_as_double(_r, &_v) < 0) return -1;\n"
            "      %s = _v; }\n", accessor);
        break;
    case FIELD_TYPE_BOOL:
        sstr_printf_append(source,
            "    { int _v; if (mp_unpack_bool(_r, &_v) < 0) return -1;\n"
            "      %s = _v; }\n", accessor);
        break;
    case FIELD_TYPE_SSTR:
        sstr_printf_append(source,
            "    { const char *_s; uint32_t _sl;\n"
            "      if (mp_unpack_str(_r, &_s, &_sl) < 0) return -1;\n"
            "      if (%s == NULL) { %s = sstr_new(); if (%s == NULL) return -1; }\n"
            "      sstr_clear(%s);\n"
            "      sstr_append_of(%s, _s, _sl); }\n",
            accessor, accessor, accessor, accessor, accessor);
        break;
    case FIELD_TYPE_ENUM:
        sstr_printf_append(source,
            "    { const char *_s; uint32_t _sl;\n"
            "      int _pk = mp_peek(_r);\n"
            "      if (_pk < 0) return -1;\n"
            "      if (_pk == MP_NIL) { mp_unpack_nil(_r); %s = 0; }\n"
            "      else if (_pk <= MP_FIXINT_MAX || _pk >= MP_NEG_FIXINT ||\n"
            "               (_pk >= MP_UINT8 && _pk <= MP_INT64)) {\n"
            "          int64_t _v; if (mp_unpack_number_as_int64(_r, &_v) < 0 || _v < INT_MIN || _v > INT_MAX) return -1;\n"
            "          %s = (int)_v;\n"
            "      } else if (mp_unpack_str(_r, &_s, &_sl) == 0) {\n"
            "          int _found = 0;\n"
            "          for (int _ei = 0; _ei < %s_enum_str_count; _ei++) {\n"
            "              if (_sl == (uint32_t)strlen(%s_enum_strings[_ei]) &&\n"
            "                  memcmp(_s, %s_enum_strings[_ei], _sl) == 0) {\n"
            "                  %s = _ei; _found = 1; break;\n"
            "              }\n"
            "          }\n"
            "          if (!_found) return -1;\n"
            "      } else { return -1; }\n"
            "    }\n",
            accessor, accessor,
            sstr_cstr(f->type_name), sstr_cstr(f->type_name),
            sstr_cstr(f->type_name), accessor);
        break;
    case FIELD_TYPE_STRUCT:
        sstr_printf_append(source,
            "    { %s_clear(&%s); %s_init(&%s);\n"
            "      if (msgpack_unpack_r_%s(_r, &%s, _depth + 1) < 0) return -1; }\n",
            sstr_cstr(f->type_name), accessor,
            sstr_cstr(f->type_name), accessor,
            sstr_cstr(f->type_name), accessor);
        break;
    case FIELD_TYPE_ONEOF:
        sstr_printf_append(source,
            "    { if (msgpack_unpack_r_%s(_r, &%s, _depth + 1) < 0) return -1; }\n",
            sstr_cstr(f->type_name), accessor);
        break;
    default:
        sstr_append_cstr(source, "    if (mp_unpack_skip(_r) < 0) return -1;\n");
        break;
    }
}

static void mp_gen_unpack_map_value(struct struct_field *field,
                                    const char *val_access, sstr_t source) {
    struct struct_field tmp = *field;
    tmp.type = field->map_value_type;
    tmp.type_name = field->map_value_type_name;
    tmp.is_array = 0;
    switch (field->map_value_type) {
    case FIELD_TYPE_INT: case FIELD_TYPE_INT8: case FIELD_TYPE_INT16:
    case FIELD_TYPE_INT32: case FIELD_TYPE_LONG: case FIELD_TYPE_INT64:
    case FIELD_TYPE_UINT8: case FIELD_TYPE_UINT16: case FIELD_TYPE_UINT32:
    case FIELD_TYPE_UINT64: case FIELD_TYPE_FLOAT: case FIELD_TYPE_DOUBLE:
    case FIELD_TYPE_BOOL: case FIELD_TYPE_SSTR: case FIELD_TYPE_ENUM:
    case FIELD_TYPE_STRUCT: case FIELD_TYPE_ONEOF:
        mp_gen_unpack_scalar(&tmp, val_access, source);
        break;
    default:
        sstr_append_cstr(source, "            if (mp_unpack_skip(_r) < 0) return -1;\n");
        break;
    }
}

static void mp_gen_unpack_map_container(struct struct_field *f,
                                        const char *map_access, sstr_t source) {
    const char *sfx = mp_map_suffix(f);
    sstr_printf_append(source,
        "            { uint32_t _mc;\n"
        "              if (mp_unpack_map_header(_r, &_mc) < 0) return -1;\n"
        "              if ((size_t)_mc > (_r->len - _r->pos) / 2 ||\n"
        "                  mp_check_alloc_count((size_t)_mc, sizeof(struct map_entry_%s)) < 0) return -1;\n"
        "              if (_mc > 0) {\n"
        "                  %s.entries = (struct map_entry_%s *)JGENC_MALLOC(sizeof(struct map_entry_%s) * (size_t)_mc);\n"
        "                  if (!%s.entries) return -1;\n"
        "                  memset(%s.entries, 0, sizeof(struct map_entry_%s) * (size_t)_mc);\n"
        "              }\n"
        "              for (uint32_t _mi = 0; _mi < _mc; _mi++) {\n"
        "                  const char *_mk; uint32_t _mkl;\n"
        "                  if (mp_unpack_str(_r, &_mk, &_mkl) < 0) return -1;\n"
        "                  %s.entries[_mi].key = sstr_of(_mk, _mkl);\n"
        "                  if (!%s.entries[_mi].key) return -1;\n"
        "                  %s.len = (int)(_mi + 1);\n",
        sfx, map_access, sfx, sfx, map_access, map_access, sfx,
        map_access, map_access, map_access);
    if (f->map_value_type == FIELD_TYPE_SSTR) {
        sstr_printf_append(source,
            "                  %s.entries[_mi].value = sstr_new();\n"
            "                  if (!%s.entries[_mi].value) return -1;\n",
            map_access, map_access);
    }
    char val_acc[320];
    snprintf(val_acc, sizeof(val_acc), "%s.entries[_mi].value", map_access);
    mp_gen_unpack_map_value(f, val_acc, source);
    sstr_append_cstr(source, "              }\n            }\n");
}

static void mp_gen_clear_field_for_overwrite(struct struct_field *f,
                                             const char *accessor,
                                             sstr_t source) {
    if (f->type == FIELD_TYPE_MAP && !f->is_array) {
        mp_gen_clear_map_entries(f, accessor, source);
    } else if (f->is_array && f->array_size == 0) {
        if (f->type == FIELD_TYPE_SSTR) {
            sstr_printf_append(source,
                "            for (int _ci = 0; _ci < obj->%s_len; _ci++) sstr_free(%s[_ci]);\n",
                sstr_cstr(f->name), accessor);
        } else if (f->type == FIELD_TYPE_STRUCT || f->type == FIELD_TYPE_ONEOF) {
            sstr_printf_append(source,
                "            for (int _ci = 0; _ci < obj->%s_len; _ci++) %s_clear(&%s[_ci]);\n",
                sstr_cstr(f->name), sstr_cstr(f->type_name), accessor);
        } else if (f->type == FIELD_TYPE_MAP) {
            sstr_printf_append(source,
                "            for (int _ci = 0; _ci < obj->%s_len; _ci++) {\n",
                sstr_cstr(f->name));
            char idx_e[300];
            snprintf(idx_e, sizeof(idx_e), "%s[_ci]", accessor);
            mp_gen_clear_map_entries(f, idx_e, source);
            sstr_append_cstr(source, "            }\n");
        }
        sstr_printf_append(source,
            "            JGENC_FREE(%s); %s = NULL; obj->%s_len = 0;\n",
            accessor, accessor, sstr_cstr(f->name));
    }
}

static void mp_gen_unpack_struct(struct struct_container *st, sstr_t source) {
    const char *sn = sstr_cstr(st->name);
    sstr_printf_append(source,
        "static int msgpack_unpack_r_%s(struct mp_reader *_r, struct %s *obj, int _depth) {\n"
        "    if (_depth > MSGPACK_MAX_DEPTH) return -1;\n"
        "    uint32_t _nfields;\n"
        "    if (mp_unpack_map_header(_r, &_nfields) < 0) return -1;\n"
        "    if ((size_t)_nfields > (_r->len - _r->pos) / 2) return -1;\n",
        sn, sn);

    if (st->fields == NULL) {
        sstr_append_cstr(source,
            "    (void)obj;\n"
            "    for (uint32_t _fi = 0; _fi < _nfields; _fi++) {\n"
            "        const char *_key; uint32_t _klen;\n"
            "        if (mp_unpack_str(_r, &_key, &_klen) < 0) return -1;\n"
            "        if (mp_unpack_skip(_r) < 0) return -1;\n"
            "    }\n"
            "    return 0;\n}\n\n");
    } else {
        sstr_append_cstr(source,
            "    for (uint32_t _fi = 0; _fi < _nfields; _fi++) {\n"
            "        const char *_key; uint32_t _klen;\n"
            "        if (mp_unpack_str(_r, &_key, &_klen) < 0) return -1;\n");

        struct struct_field *f = st->fields;
        int first = 1;
        while (f) {
            sstr_t wk = WIRE_KEY_SSTR(f);
            size_t wk_len = sstr_length(wk);
            sstr_printf_append(source,
                "        %sif (_klen == %lu && memcmp(_key, \"",
                first ? "" : "} else ", (unsigned long)wk_len);
            mp_append_c_escaped(source, wk);
            sstr_printf_append(source, "\", %lu) == 0) {\n", (unsigned long)wk_len);
            first = 0;

            char accessor[256];
            snprintf(accessor, sizeof(accessor), "obj->%s", sstr_cstr(f->name));

            if (f->is_nullable) {
                sstr_printf_append(source,
                    "            if (mp_peek(_r) == MP_NIL) {\n"
                    "                mp_unpack_nil(_r);\n"
                    "                obj->has_%s = false;\n",
                    sstr_cstr(f->name));
                mp_gen_clear_field_for_overwrite(f, accessor, source);
                if (f->type == FIELD_TYPE_SSTR && !f->is_array) {
                    sstr_printf_append(source, "                if (%s) sstr_clear(%s);\n", accessor, accessor);
                } else if ((f->type == FIELD_TYPE_STRUCT || f->type == FIELD_TYPE_ONEOF) && !f->is_array) {
                    sstr_printf_append(source, "                %s_clear(&%s);\n", sstr_cstr(f->type_name), accessor);
                }
                sstr_printf_append(source,
                    "            } else {\n"
                    "                obj->has_%s = true;\n",
                    sstr_cstr(f->name));
            } else if (f->is_optional) {
                sstr_printf_append(source, "            obj->has_%s = true;\n",
                                   sstr_cstr(f->name));
            }

            if (f->type == FIELD_TYPE_MAP && !f->is_array) {
                mp_gen_clear_field_for_overwrite(f, accessor, source);
                mp_gen_unpack_map_container(f, accessor, source);
            } else if (f->is_array) {
                if (f->array_size > 0) {
                    sstr_printf_append(source,
                        "            { uint32_t _ac;\n"
                        "              if (mp_unpack_array_header(_r, &_ac) < 0) return -1;\n"
                        "              if ((size_t)_ac > _r->len - _r->pos) return -1;\n"
                        "              for (uint32_t _ai = 0; _ai < _ac && _ai < %d; _ai++) {\n",
                        f->array_size);
                } else {
                    mp_gen_clear_field_for_overwrite(f, accessor, source);
                    sstr_t ct = sstr_new();
                    mp_field_value_c_type(f, ct);
                    sstr_printf_append(source,
                        "            { uint32_t _ac;\n"
                        "              if (mp_unpack_array_header(_r, &_ac) < 0) return -1;\n"
                        "              if ((size_t)_ac > _r->len - _r->pos ||\n"
                        "                  mp_check_alloc_count((size_t)_ac, sizeof(%s)) < 0) return -1;\n"
                        "              if (_ac > 0) {\n"
                        "                  %s = (%s *)JGENC_MALLOC(sizeof(%s) * (size_t)_ac);\n"
                        "                  if (!%s) return -1;\n"
                        "                  memset(%s, 0, sizeof(%s) * (size_t)_ac);\n"
                        "              }\n"
                        "              for (uint32_t _ai = 0; _ai < _ac; _ai++) {\n"
                        "                  obj->%s_len = (int)(_ai + 1);\n",
                        sstr_cstr(ct), accessor, sstr_cstr(ct), sstr_cstr(ct),
                        accessor, accessor, sstr_cstr(ct), sstr_cstr(f->name));
                    sstr_free(ct);
                }

                char elem_acc[300];
                snprintf(elem_acc, sizeof(elem_acc), "%s[_ai]", accessor);
                if (f->type == FIELD_TYPE_MAP) {
                    mp_gen_unpack_map_container(f, elem_acc, source);
                } else {
                    struct struct_field elem_f = *f;
                    elem_f.is_array = 0;
                    mp_gen_unpack_scalar(&elem_f, elem_acc, source);
                }

                if (f->array_size > 0) {
                    sstr_printf_append(source,
                        "              }\n"
                        "              for (uint32_t _ai = %d; _ai < _ac; _ai++) {\n"
                        "                  if (mp_unpack_skip(_r) < 0) return -1;\n"
                        "              }\n"
                        "            }\n",
                        f->array_size);
                } else {
                    sstr_append_cstr(source, "              }\n            }\n");
                }
            } else {
                mp_gen_unpack_scalar(f, accessor, source);
            }

            if (f->is_nullable) {
                sstr_append_cstr(source, "            }\n");
            }
            f = f->next;
        }

        sstr_append_cstr(source,
            "        } else {\n"
            "            if (mp_unpack_skip(_r) < 0) return -1;\n"
            "        }\n"
            "    }\n"
            "    return 0;\n}\n\n");
    }

    sstr_printf_append(source,
        "int msgpack_unpack_%s(const unsigned char *data, size_t len, struct %s *obj) {\n"
        "    struct mp_reader _r;\n"
        "    if (mp_reader_init(&_r, data, len) < 0) return -1;\n"
        "    return msgpack_unpack_r_%s(&_r, obj, 0);\n}\n\n",
        sn, sn, sn);
}

/* ── pack/unpack array wrappers ─────────────────────────────────────── */

static void mp_gen_pack_array(struct struct_container *st, sstr_t source) {
    const char *sn = sstr_cstr(st->name);
    sstr_printf_append(source,
        "int msgpack_pack_array_%s(struct %s *obj, int count, sstr_t out) {\n"
        "    if (count < 0) return -1;\n"
        "    mp_pack_array_header(out, (uint32_t)count);\n"
        "    for (int _i = 0; _i < count; _i++) {\n"
        "        if (msgpack_pack_%s(&obj[_i], out) < 0) return -1;\n"
        "    }\n"
        "    return 0;\n}\n\n",
        sn, sn, sn);
}

static void mp_gen_unpack_array(struct struct_container *st, sstr_t source) {
    const char *sn = sstr_cstr(st->name);
    sstr_printf_append(source,
        "int msgpack_unpack_array_%s(const unsigned char *data, size_t len, struct %s **obj, int *count) {\n"
        "    *obj = NULL;\n"
        "    *count = 0;\n"
        "    struct mp_reader _r;\n"
        "    if (mp_reader_init(&_r, data, len) < 0) return -1;\n"
        "    uint32_t _ac;\n"
        "    if (mp_unpack_array_header(&_r, &_ac) < 0) return -1;\n"
        "    if (_ac == 0) return 0;\n"
        "    if ((size_t)_ac > _r.len - _r.pos ||\n"
        "        mp_check_alloc_count((size_t)_ac, sizeof(struct %s)) < 0) return -1;\n"
        "    *obj = (struct %s *)JGENC_MALLOC(sizeof(struct %s) * (size_t)_ac);\n"
        "    if (!*obj) return -1;\n"
        "    memset(*obj, 0, sizeof(struct %s) * (size_t)_ac);\n"
        "    for (uint32_t _i = 0; _i < _ac; _i++) {\n"
        "        %s_init(&(*obj)[_i]);\n"
        "        if (msgpack_unpack_r_%s(&_r, &(*obj)[_i], 0) < 0) {\n"
        "            for (uint32_t _j = 0; _j <= _i; _j++) %s_clear(&(*obj)[_j]);\n"
        "            JGENC_FREE(*obj); *obj = NULL; *count = 0;\n"
        "            return -1;\n"
        "        }\n"
        "        *count = (int)(_i + 1);\n"
        "    }\n"
        "    return 0;\n}\n\n",
        sn, sn, sn, sn, sn, sn, sn, sn, sn);
}

/* ── oneof pack/unpack ──────────────────────────────────────────────── */

static void mp_gen_oneof_pack(struct oneof_container *oc, sstr_t source) {
    const char *on = sstr_cstr(oc->name);
    sstr_t tf = oc->tag_field ? oc->tag_field : sstr("type");
    int own_tf = (oc->tag_field == NULL);

    sstr_printf_append(source,
        "int msgpack_pack_%s(struct %s *obj, sstr_t out) {\n"
        "    if ((int)obj->tag < 0 || (int)obj->tag >= %s_tag_count) return -1;\n"
        "    sstr_t _tmp = sstr_new();\n"
        "    switch (obj->tag) {\n",
        on, on, on);

    struct oneof_variant *var = oc->variants;
    while (var) {
        sstr_printf_append(source,
            "    case %s_%s:\n"
            "        if (msgpack_pack_%s(&obj->value.%s, _tmp) < 0) { sstr_free(_tmp); return -1; }\n"
            "        break;\n",
            on, sstr_cstr(var->name),
            sstr_cstr(var->struct_type_name), sstr_cstr(var->name));
        var = var->next;
    }

    sstr_append_cstr(source,
        "    default:\n"
        "        sstr_free(_tmp);\n"
        "        return -1;\n"
        "    }\n"
        "    struct mp_reader _cr;\n"
        "    if (mp_reader_init(&_cr, (const unsigned char *)sstr_cstr(_tmp), sstr_length(_tmp)) < 0) {\n"
        "        sstr_free(_tmp); return -1;\n"
        "    }\n"
        "    uint32_t _vc = 0;\n"
        "    if (sstr_length(_tmp) > 0 && mp_unpack_map_header(&_cr, &_vc) < 0) {\n"
        "        sstr_free(_tmp); return -1;\n"
        "    }\n"
        "    mp_pack_map_header(out, 1 + _vc);\n"
        "    mp_pack_str(out, \"");
    mp_append_c_escaped(source, tf);
    sstr_printf_append(source, "\", %lu);\n", (unsigned long)sstr_length(tf));
    sstr_printf_append(source,
        "    { const char *_ts = %s_tag_strings[(int)obj->tag];\n"
        "      mp_pack_str(out, _ts, (uint32_t)strlen(_ts)); }\n"
        "    if (sstr_length(_tmp) > 0 && _cr.pos < sstr_length(_tmp)) {\n"
        "        sstr_append_of(out, sstr_cstr(_tmp) + _cr.pos, sstr_length(_tmp) - _cr.pos);\n"
        "    }\n"
        "    sstr_free(_tmp);\n"
        "    return 0;\n}\n\n",
        on);

    if (own_tf) sstr_free(tf);
}

static void mp_gen_oneof_unpack(struct oneof_container *oc, sstr_t source) {
    const char *on = sstr_cstr(oc->name);
    sstr_t tf = oc->tag_field ? oc->tag_field : sstr("type");
    int own_tf = (oc->tag_field == NULL);
    size_t tag_len = sstr_length(tf);

    sstr_printf_append(source,
        "static int msgpack_unpack_r_%s(struct mp_reader *_r, struct %s *obj, int _depth) {\n"
        "    if (_depth > MSGPACK_MAX_DEPTH) return -1;\n"
        "    %s_clear(obj);\n"
        "    size_t _start = _r->pos;\n"
        "    uint32_t _nf;\n"
        "    if (mp_unpack_map_header(_r, &_nf) < 0) return -1;\n"
        "    if ((size_t)_nf > (_r->len - _r->pos) / 2) return -1;\n"
        "    int _tag = -1;\n"
        "    for (uint32_t _i = 0; _i < _nf; _i++) {\n"
        "        const char *_k; uint32_t _kl;\n"
        "        if (mp_unpack_str(_r, &_k, &_kl) < 0) return -1;\n"
        "        if (_kl == %lu && memcmp(_k, \"",
        on, on, on, (unsigned long)tag_len);
    mp_append_c_escaped(source, tf);
    sstr_printf_append(source,
        "\", %lu) == 0) {\n"
        "            const char *_ts; uint32_t _tsl;\n"
        "            if (mp_unpack_str(_r, &_ts, &_tsl) < 0) return -1;\n"
        "            for (int _ti = 0; _ti < %s_tag_count; _ti++) {\n"
        "                if (_tsl == (uint32_t)strlen(%s_tag_strings[_ti]) &&\n"
        "                    memcmp(_ts, %s_tag_strings[_ti], _tsl) == 0) {\n"
        "                    _tag = _ti; break;\n"
        "                }\n"
        "            }\n"
        "        } else {\n"
        "            if (mp_unpack_skip(_r) < 0) return -1;\n"
        "        }\n"
        "    }\n"
        "    if (_tag < 0) return -1;\n"
        "    obj->tag = (enum %s_tag)_tag;\n"
        "    _r->pos = _start;\n"
        "    switch (obj->tag) {\n",
        (unsigned long)tag_len, on, on, on, on);

    struct oneof_variant *var = oc->variants;
    while (var) {
        sstr_printf_append(source,
            "    case %s_%s:\n"
            "        %s_init(&obj->value.%s);\n"
            "        if (msgpack_unpack_r_%s(_r, &obj->value.%s, _depth + 1) < 0) {\n"
            "            %s_clear(obj);\n"
            "            return -1;\n"
            "        }\n"
            "        break;\n",
            on, sstr_cstr(var->name),
            sstr_cstr(var->struct_type_name), sstr_cstr(var->name),
            sstr_cstr(var->struct_type_name), sstr_cstr(var->name),
            on);
        var = var->next;
    }
    sstr_printf_append(source,
        "    default: return -1;\n"
        "    }\n"
        "    return 0;\n}\n\n"
        "int msgpack_unpack_%s(const unsigned char *data, size_t len, struct %s *obj) {\n"
        "    struct mp_reader _r;\n"
        "    if (mp_reader_init(&_r, data, len) < 0) return -1;\n"
        "    return msgpack_unpack_r_%s(&_r, obj, 0);\n}\n\n",
        on, on, on);

    if (own_tf) sstr_free(tf);
}

static void mp_gen_oneof_pack_array(struct oneof_container *oc, sstr_t source) {
    const char *on = sstr_cstr(oc->name);
    sstr_printf_append(source,
        "int msgpack_pack_array_%s(struct %s *obj, int count, sstr_t out) {\n"
        "    if (count < 0) return -1;\n"
        "    mp_pack_array_header(out, (uint32_t)count);\n"
        "    for (int _i = 0; _i < count; _i++) {\n"
        "        if (msgpack_pack_%s(&obj[_i], out) < 0) return -1;\n"
        "    }\n"
        "    return 0;\n}\n\n",
        on, on, on);
}

static void mp_gen_oneof_unpack_array(struct oneof_container *oc, sstr_t source) {
    const char *on = sstr_cstr(oc->name);
    sstr_printf_append(source,
        "int msgpack_unpack_array_%s(const unsigned char *data, size_t len, struct %s **obj, int *count) {\n"
        "    *obj = NULL;\n"
        "    *count = 0;\n"
        "    struct mp_reader _r;\n"
        "    if (mp_reader_init(&_r, data, len) < 0) return -1;\n"
        "    uint32_t _ac;\n"
        "    if (mp_unpack_array_header(&_r, &_ac) < 0) return -1;\n"
        "    if (_ac == 0) return 0;\n"
        "    if ((size_t)_ac > _r.len - _r.pos ||\n"
        "        mp_check_alloc_count((size_t)_ac, sizeof(struct %s)) < 0) return -1;\n"
        "    *obj = (struct %s *)JGENC_MALLOC(sizeof(struct %s) * (size_t)_ac);\n"
        "    if (!*obj) return -1;\n"
        "    memset(*obj, 0, sizeof(struct %s) * (size_t)_ac);\n"
        "    for (uint32_t _i = 0; _i < _ac; _i++) {\n"
        "        %s_init(&(*obj)[_i]);\n"
        "        if (msgpack_unpack_r_%s(&_r, &(*obj)[_i], 0) < 0) {\n"
        "            for (uint32_t _j = 0; _j <= _i; _j++) %s_clear(&(*obj)[_j]);\n"
        "            JGENC_FREE(*obj); *obj = NULL; *count = 0;\n"
        "            return -1;\n"
        "        }\n"
        "        *count = (int)(_i + 1);\n"
        "    }\n"
        "    return 0;\n}\n\n",
        on, on, on, on, on, on, on, on, on);
}

/* ── per-struct / per-oneof codegen ─────────────────────────────────── */

static void mp_gen_code_struct(struct struct_container *st, sstr_t source,
                               sstr_t header) {
    mp_gen_struct_header(st, header);
    mp_gen_struct_init(st, source);
    mp_gen_struct_clear(st, source);
    mp_gen_struct_copy(st, source);
    mp_gen_struct_move(st, source);
    mp_gen_pack_struct(st, source);
    mp_gen_unpack_struct(st, source);
    mp_gen_pack_array(st, source);
    mp_gen_unpack_array(st, source);
}

static void mp_gen_code_oneof(struct oneof_container *oc, sstr_t source,
                              sstr_t header) {
    mp_gen_oneof_header(oc, header);
    mp_gen_oneof_init(oc, source);
    mp_gen_oneof_clear(oc, source);
    mp_gen_oneof_copy(oc, source);
    mp_gen_oneof_move(oc, source);
    mp_gen_oneof_pack(oc, source);
    mp_gen_oneof_unpack(oc, source);
    mp_gen_oneof_pack_array(oc, source);
    mp_gen_oneof_unpack_array(oc, source);
}

/* ── dependency-order iteration ─────────────────────────────────────── */

static void mp_dummy_free(void *ptr) { (void)ptr; }

struct mp_gen_struct_param {
    struct hash_map *dependency_map;
    sstr_t source;
    sstr_t header;
};

static void mp_do_each_struct(void *key, void *value, void *ptr) {
    sstr_t k = (sstr_t)key;
    struct struct_container *st = (struct struct_container *)value;
    struct mp_gen_struct_param *p = (struct mp_gen_struct_param *)ptr;

    void *dv = NULL;
    if (hash_map_find(p->dependency_map, k, &dv) == HASH_MAP_OK) return;

    struct struct_field *f = st->fields;
    while (f) {
        if (f->type == FIELD_TYPE_STRUCT || f->type == FIELD_TYPE_ONEOF ||
            (f->type == FIELD_TYPE_MAP &&
             (f->map_value_type == FIELD_TYPE_STRUCT ||
              f->map_value_type == FIELD_TYPE_ONEOF))) {
            sstr_t dep = (f->type == FIELD_TYPE_MAP) ? f->map_value_type_name : f->type_name;
            if (hash_map_find(p->dependency_map, dep, &dv) != HASH_MAP_OK) return;
        }
        f = f->next;
    }
    mp_gen_code_struct(st, p->source, p->header);
    hash_map_insert(p->dependency_map, sstr_dup(k), NULL);
}

struct mp_gen_oneof_param {
    struct hash_map *dependency_map;
    struct hash_map *struct_map;
    sstr_t source;
    sstr_t header;
};

static void mp_do_each_oneof(void *key, void *value, void *ptr) {
    sstr_t k = (sstr_t)key;
    struct oneof_container *oc = (struct oneof_container *)value;
    struct mp_gen_oneof_param *p = (struct mp_gen_oneof_param *)ptr;

    void *dv = NULL;
    if (hash_map_find(p->dependency_map, k, &dv) == HASH_MAP_OK) return;

    struct oneof_variant *var = oc->variants;
    while (var) {
        if (hash_map_find(p->dependency_map, var->struct_type_name, &dv) != HASH_MAP_OK) return;
        var = var->next;
    }
    mp_gen_code_oneof(oc, p->source, p->header);
    hash_map_insert(p->dependency_map, sstr_dup(k), NULL);
}

/* ── header preamble/epilogue ───────────────────────────────────────── */

static void mp_head_begin(sstr_t head) {
    sstr_append_cstr(head,
        "#ifndef MSGPACK_GEN_C_H__\n#define MSGPACK_GEN_C_H__\n\n"
        "#include \"sstr.h\"\n"
        "#include <stdbool.h>\n"
        "#include <stdint.h>\n"
        "#include <string.h>\n"
        "#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n");

    sstr_append_cstr(head,
        "#ifndef JGENC_DEPRECATED\n"
        "  #if defined(__GNUC__) || defined(__clang__)\n"
        "    #define JGENC_DEPRECATED(msg) __attribute__((deprecated(msg)))\n"
        "  #else\n"
        "    #define JGENC_DEPRECATED(msg)\n"
        "  #endif\n"
        "#endif\n\n"
        "#ifndef JGENC_DEPRECATED_ENUM\n"
        "  #if defined(__GNUC__) || defined(__clang__)\n"
        "    #define JGENC_DEPRECATED_ENUM(msg) __attribute__((deprecated(msg)))\n"
        "  #else\n"
        "    #define JGENC_DEPRECATED_ENUM(msg)\n"
        "  #endif\n"
        "#endif\n\n");

    sstr_append_cstr(head,
        "#ifndef JGENC_MALLOC\n"
        "void json_gen_c_set_alloc(void* (*malloc_fn)(size_t),\n"
        "                          void* (*realloc_fn)(void*, size_t),\n"
        "                          void  (*free_fn)(void*));\n"
        "#endif\n\n");

    sstr_append_cstr(head,
        "#define JSON_GEN_C_FIELD_MASK_WORD_COUNT(field_count) \\\n"
        "    (((field_count) <= 0) ? 1 : (((field_count) + 63) / 64))\n"
        "#define JSON_GEN_C_FIELD_MASK_SET(mask_words, field_index) \\\n"
        "    ((mask_words)[(field_index) / 64u] |= \\\n"
        "        (UINT64_C(1) << ((field_index) % 64u)))\n"
        "#define JSON_GEN_C_FIELD_MASK_CLEAR(mask_words, field_index) \\\n"
        "    ((mask_words)[(field_index) / 64u] &= \\\n"
        "        ~(UINT64_C(1) << ((field_index) % 64u)))\n"
        "#define JSON_GEN_C_FIELD_MASK_TEST(mask_words, field_index) \\\n"
        "    (((mask_words)[(field_index) / 64u] & \\\n"
        "        (UINT64_C(1) << ((field_index) % 64u))) != 0)\n\n");
}

static void mp_head_end(sstr_t head) {
    sstr_append_cstr(head,
        "#ifdef __cplusplus\n}\n#endif\n\n"
        "#endif /* MSGPACK_GEN_C_H__ */\n");
}

/* ── source preamble/epilogue ───────────────────────────────────────── */

#include "extra_codes_msgpack.inc"

static void mp_source_begin(sstr_t source) {
    sstr_append_cstr(source,
        "#include \"msgpack.gen.h\"\n\n"
        "#include <limits.h>\n"
        "#include <stdio.h>\n"
        "#include <stdlib.h>\n"
        "#include <string.h>\n"
        "#include <stdint.h>\n\n");

    sstr_append_cstr(source,
        "#if defined(__GNUC__) || defined(__clang__)\n"
        "#pragma GCC diagnostic ignored \"-Wdeprecated-declarations\"\n"
        "#elif defined(_MSC_VER)\n"
        "#pragma warning(disable: 4996)\n"
        "#endif\n\n");

    sstr_append_cstr(source,
        "#ifndef JGENC_MALLOC\n"
        "static void* (*jgenc_malloc_fn_)(size_t) = NULL;\n"
        "static void* (*jgenc_realloc_fn_)(void*, size_t) = NULL;\n"
        "static void  (*jgenc_free_fn_)(void*) = NULL;\n\n"
        "static inline void* jgenc_malloc_dispatch_(size_t s) {\n"
        "    return jgenc_malloc_fn_ ? jgenc_malloc_fn_(s) : malloc(s);\n"
        "}\n"
        "static inline void* jgenc_realloc_dispatch_(void *p, size_t s) {\n"
        "    return jgenc_realloc_fn_ ? jgenc_realloc_fn_(p, s) : realloc(p, s);\n"
        "}\n"
        "static inline void jgenc_free_dispatch_(void *p) {\n"
        "    if (jgenc_free_fn_) jgenc_free_fn_(p); else free(p);\n"
        "}\n\n"
        "#define JGENC_MALLOC(s)    jgenc_malloc_dispatch_(s)\n"
        "#define JGENC_REALLOC(p,s) jgenc_realloc_dispatch_((p),(s))\n"
        "#define JGENC_FREE(p)      jgenc_free_dispatch_(p)\n\n"
        "void json_gen_c_set_alloc(void* (*malloc_fn)(size_t),\n"
        "                          void* (*realloc_fn)(void*, size_t),\n"
        "                          void  (*free_fn)(void*)) {\n"
        "    jgenc_malloc_fn_  = malloc_fn;\n"
        "    jgenc_realloc_fn_ = realloc_fn;\n"
        "    jgenc_free_fn_    = free_fn;\n"
        "}\n"
        "#else\n"
        "#ifndef JGENC_REALLOC\n#define JGENC_REALLOC(p,s) realloc((p),(s))\n#endif\n"
        "#ifndef JGENC_FREE\n#define JGENC_FREE(p) free(p)\n#endif\n"
        "#endif\n\n");

    /* Embed msgpack_codec.h + msgpack_codec.c */
    sstr_append_of(source, (const char *)msgpack_codec_h,
                   (size_t)msgpack_codec_h_len);
    sstr_append_cstr(source, "\n");
    sstr_append_of(source, (const char *)msgpack_codec_c,
                   (size_t)msgpack_codec_c_len);
    sstr_append_cstr(source, "\n");
}

/* ── public entry point ─────────────────────────────────────────────── */

int gencode_msgpack_source(struct hash_map *struct_map, struct hash_map *enum_map,
                           struct hash_map *oneof_map, sstr_t source, sstr_t header) {
    struct hash_map *dep_map = hash_map_new(DEPENDENCY_HASH_MAP_BUCKET_SIZE,
        sstr_key_hash, sstr_key_cmp, sstr_key_free, mp_dummy_free);
    if (!dep_map) return -1;

    mp_head_begin(header);
    hash_map_for_each(enum_map, mp_gen_enum_header_fn, header);

    mp_source_begin(source);
    hash_map_for_each(enum_map, mp_gen_enum_string_fn, source);
    hash_map_for_each(oneof_map, mp_gen_oneof_statics_fn, source);

    struct mp_gen_struct_param sp = { dep_map, source, header };
    struct mp_gen_oneof_param op = { dep_map, struct_map, source, header };
    int total = struct_map->size + oneof_map->size;

    for (int i = 0; i < total; i++) {
        hash_map_for_each(struct_map, mp_do_each_struct, &sp);
        hash_map_for_each(oneof_map, mp_do_each_oneof, &op);
        if (dep_map->size >= total) break;
    }
    if (dep_map->size < total) {
        fprintf(stderr, "struct/oneof dependency circle detected\n");
        hash_map_free(dep_map);
        return -1;
    }

    mp_head_end(header);
    hash_map_free(dep_map);
    return 0;
}
