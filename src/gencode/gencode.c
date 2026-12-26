#include "gencode/gencode.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "struct/struct_parse.h"
#include "utils/hash_map.h"
#include "utils/sstr.h"
#include "utils/hash.h"

#define DEPENDENCY_HASH_MAP_BUCKET_SIZE 4096

// Get the effective JSON key name for a field (json_name if set, otherwise name)
#define JSON_KEY(f) ((f)->json_name ? (f)->json_name : (f)->name)

// Append C string literal body (without surrounding quotes), escaping special chars.
static void append_c_escaped(sstr_t out, sstr_t s) {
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
            case '\b': sstr_append_cstr(out, "\\b"); break;
            case '\f': sstr_append_cstr(out, "\\f"); break;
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

// Emit: <indent>sstr_append_of(out, "<json-escaped-key-literal>", <exact_byte_len>);\n
static void emit_json_key_append(sstr_t out, const char* indent,
                                 sstr_t key, int prepend_comma) {
    sstr_t raw = sstr_new();
    if (prepend_comma) {
        sstr_append_of(raw, ",", 1);
    }
    sstr_append_of(raw, "\"", 1);
    sstr_json_escape_string_append(raw, key);
    sstr_append_of(raw, "\":", 2);

    sstr_append_cstr(out, indent);
    sstr_append_cstr(out, "sstr_append_of(out, \"");
    append_c_escaped(out, raw);
    sstr_printf_append(out, "\", %lu);\n", (unsigned long)sstr_length(raw));
    sstr_free(raw);
}

// Emit default-value initializer for a scalar field (works for both _init and _copy).
static void emit_field_default_assign(struct struct_field* field,
                                      const char* obj_var,
                                      const char* indent,
                                      sstr_t source,
                                      int check_oom) {
    switch (field->type) {
        case FIELD_TYPE_INT:
        case FIELD_TYPE_BOOL:
        case FIELD_TYPE_LONG:
        case FIELD_TYPE_INT8:
        case FIELD_TYPE_INT16:
        case FIELD_TYPE_INT32:
        case FIELD_TYPE_INT64:
        case FIELD_TYPE_UINT8:
        case FIELD_TYPE_UINT16:
        case FIELD_TYPE_UINT32:
        case FIELD_TYPE_UINT64:
            if (field->has_default) {
                if (field->type == FIELD_TYPE_INT64 &&
                    sstr_compare_c(field->default_value, "-9223372036854775808") == 0) {
                    sstr_printf_append(source, "%s%s->%S = (-9223372036854775807LL - 1);\n",
                                       indent, obj_var, field->name);
                } else if (field->type == FIELD_TYPE_INT64) {
                    sstr_printf_append(source, "%s%s->%S = %SLL;\n",
                                       indent, obj_var, field->name, field->default_value);
                } else if (field->type == FIELD_TYPE_UINT64) {
                    sstr_printf_append(source, "%s%s->%S = %SULL;\n",
                                       indent, obj_var, field->name, field->default_value);
                } else if (field->type == FIELD_TYPE_INT32 &&
                           sstr_compare_c(field->default_value, "-2147483648") == 0) {
                    sstr_printf_append(source, "%s%s->%S = (-2147483647 - 1);\n",
                                       indent, obj_var, field->name);
                } else if (field->type == FIELD_TYPE_UINT32) {
                    sstr_printf_append(source, "%s%s->%S = %SU;\n",
                                       indent, obj_var, field->name, field->default_value);
                } else {
                    sstr_printf_append(source, "%s%s->%S = %S;\n",
                                       indent, obj_var, field->name, field->default_value);
                }
            } else {
                sstr_printf_append(source, "%s%s->%S = 0;\n",
                                   indent, obj_var, field->name);
            }
            break;
        case FIELD_TYPE_FLOAT:
        case FIELD_TYPE_DOUBLE:
            if (field->has_default) {
                sstr_printf_append(source, "%s%s->%S = %S;\n",
                                   indent, obj_var, field->name, field->default_value);
            } else {
                sstr_printf_append(source, "%s%s->%S = 0.0;\n",
                                   indent, obj_var, field->name);
            }
            break;
        case FIELD_TYPE_SSTR:
            if (field->has_default) {
                sstr_printf_append(source, "%s%s->%S = sstr(\"",
                                   indent, obj_var, field->name);
                append_c_escaped(source, field->default_value);
                sstr_append_cstr(source, "\");\n");
                if (check_oom) {
                    sstr_printf_append(source,
                        "%sif (%s->%S == NULL) goto fail;\n",
                        indent, obj_var, field->name);
                }
            } else {
                sstr_printf_append(source, "%s%s->%S = NULL;\n",
                                   indent, obj_var, field->name);
            }
            break;
        case FIELD_TYPE_ENUM:
            if (field->has_default) {
                sstr_printf_append(source, "%s%s->%S = %S_%S;\n",
                                   indent, obj_var, field->name,
                                   field->type_name, field->default_value);
            } else {
                sstr_printf_append(source, "%s%s->%S = 0;\n",
                                   indent, obj_var, field->name);
            }
            break;
        default:
            break;
    }
}

// Get the C value type string for a map field's value.
// For struct-like values, prepends "struct ".
static void map_c_value_type(struct struct_field* field, sstr_t out) {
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

// Get the suffix name for map entry/container structs (e.g. "int", "sstr_t", "Person").
// For bool and enum, returns "int" since they share int representation.
static const char* map_suffix(struct struct_field* field) {
    if (field->map_value_type == FIELD_TYPE_ENUM ||
        field->map_value_type == FIELD_TYPE_BOOL) {
        return "int";
    }
    return sstr_cstr(field->map_value_type_name);
}

static int count_struct_fields(struct struct_container* st) {
    int count = 0;
    struct struct_field* field = st->fields;
    while (field) {
        count++;
        field = field->next;
    }
    return count;
}

static int field_mask_word_count_for_field_count(int field_count) {
    if (field_count <= 0) {
        return 1;
    }
    return (field_count + 63) / 64;
}

inline static unsigned int hash_2s(sstr_t key1, sstr_t key2) {
    unsigned int h = 0xbc9f1d34;
    h = hash_murmur(sstr_cstr(key1), sstr_length(key1), h);
    h = hash_murmur("#", 1, h);
    h = hash_murmur(sstr_cstr(key2), sstr_length(key2), h);
    return h;
}

static void gen_code_struct_marshal_array(struct struct_container* st,
                                          sstr_t source);

// header file for a single struct.
static void gen_code_struct_header(struct struct_container* st, sstr_t header) {
    // emit map entry/container struct definitions (idempotent via #ifndef guards)
    struct struct_field* mf = st->fields;
    while (mf) {
        if (mf->type == FIELD_TYPE_MAP) {
            const char* sfx = map_suffix(mf);
            sstr_printf_append(header,
                "#ifndef JSON_MAP_%s_DEFINED\n"
                "#define JSON_MAP_%s_DEFINED\n"
                "struct json_map_entry_%s { sstr_t key; ",
                sfx, sfx, sfx);
            sstr_t vtype = sstr_new();
            map_c_value_type(mf, vtype);
            sstr_append(header, vtype);
            sstr_free(vtype);
            sstr_printf_append(header,
                " value; };\n"
                "struct json_map_%s { struct json_map_entry_%s* entries; int len; };\n"
                "#endif\n\n",
                sfx, sfx);
        }
        mf = mf->next;
    }

    // struct definitions
    sstr_append_cstr(header, "struct ");
    sstr_append(header, st->name);
    sstr_append_cstr(header, " {\n");
    struct struct_field* field = st->fields;
    if (field == NULL) {
        sstr_append_cstr(header, "    int _dummy;\n");
    }
    while (field) {
        // fields
        sstr_append_cstr(header, "    ");
        if (field->is_deprecated) {
            sstr_printf_append(header,
                "JGENC_DEPRECATED(\"%S is deprecated\") ", field->name);
        }
        if (field->type == FIELD_TYPE_MAP) {
            const char* sfx = map_suffix(field);
            if (field->is_array && field->array_size == 0) {
                sstr_printf_append(header, "struct json_map_%s* %S;\n",
                                   sfx, field->name);
                sstr_printf_append(header, "    int %S_len;\n", field->name);
            } else {
                sstr_printf_append(header, "struct json_map_%s %S;\n",
                                   sfx, field->name);
            }
            if (field->is_optional || field->is_nullable) {
                sstr_printf_append(header, "    bool has_%S;\n", field->name);
            }
            field = field->next;
            continue;
        }
        if (field->type == FIELD_TYPE_STRUCT) {
            sstr_append_cstr(header, "struct ");
        }
        if (field->type == FIELD_TYPE_ONEOF) {
            sstr_append_cstr(header, "struct ");
        }
        if (field->type == FIELD_TYPE_ENUM) {
            // enums are stored as int
            sstr_append_cstr(header, "int");
        } else {
            sstr_append(header, field->type_name);
        }
        if (field->is_array && field->array_size > 0) {
            // fixed-size array: type name[N];
        } else if (field->is_array) {
            // dynamic array: set type to pointer
            sstr_append_cstr(header, "*");
        }
        sstr_append_cstr(header, " ");
        sstr_append(header, field->name);
        if (field->is_array && field->array_size > 0) {
            sstr_printf_append(header, "[%d]", field->array_size);
        }
        sstr_append_cstr(header, ";\n");

        if (field->is_optional || field->is_nullable) {
            sstr_printf_append(header, "    bool has_%S;\n", field->name);
        }

        if (field->is_array && field->array_size == 0) {
            // dynamic array: add a field_name_len integer field
            // to denote the size of array.
            sstr_printf_append(header, "    int %S_len;\n", field->name);
        }

        field = field->next;
    }
    sstr_append_cstr(header, "};\n\n");

    // init/uninit functions
    sstr_printf_append(header,
                       "/**\n"
                       " * @brief initialize function for struct %S\n"
                       " * it set all fields of obj to 0.\n"
                       " *\n"
                       " * @param obj the struct object to be initialized\n"
                       " */\n",
                       st->name);
    sstr_printf_append(header, "int %S_init(struct %S* obj);\n", st->name,
                       st->name);

    sstr_printf_append(
        header,
        "/**\n"
        " * @brief uninitialize function for struct %S\n"
        " * it set all fields of obj to 0, and free all\n"
        " * dynamically allocated memory of fields inside recursively.\n"
        " */\n",
        st->name);
    sstr_printf_append(header, "int %S_clear(struct %S* obj);\n", st->name,
                       st->name);

    sstr_printf_append(
        header,
        "/**\n"
        " * @brief Deep-copy a struct %S object.\n"
        " * Clears dest before copying. On failure, dest is left clearable.\n"
        " */\n",
        st->name);
    sstr_printf_append(header,
                       "int %S_copy(struct %S* dest, const struct %S* src);\n",
                       st->name, st->name, st->name);

    sstr_printf_append(
        header,
        "/**\n"
        " * @brief Move a struct %S object by transferring ownership.\n"
        " * Clears dest, transfers src storage, then leaves src clearable.\n"
        " */\n",
        st->name);
    sstr_printf_append(header,
                       "int %S_move(struct %S* dest, struct %S* src);\n",
                       st->name, st->name, st->name);

    // marshal/unmarshal functions
    sstr_printf_append(
        header,
        "/**\n"
        " * @brief Convert (marshal) struct %S to a well indented json "
        "string.\n"
        " * @param obj the struct object to be marshaled\n"
        " * @param indent the indentation spaces of the output json string\n"
        " * @param curindent the current indentation before call this "
        "function,\n"
        " * set it to 0 if for normal purpose.\n"
        " * @param out the output json string.\n"
        " */\n",
        st->name);
    sstr_printf_append(header,
                       "int json_marshal_indent_%S(struct %S* obj, int indent, "
                       "int curindent, sstr_t out);\n",
                       st->name, st->name);

    sstr_printf_append(
        header,
        "/**\n"
        " * @brief Convert (marshal) struct %S to a not indented json "
        "string.\n"
        " * @param obj the struct object to be marshaled\n"
        " * @param out the output json string.\n"
        " */\n",
        st->name);
    sstr_printf_append(header,
                       "#define json_marshal_%S(obj, out) "
                       "json_marshal_indent_%S(obj, 0, 0, out)\n",
                       st->name, st->name);

    sstr_printf_append(
        header,
        "/**\n"
        " * @brief Convert (marshal) an array of struct %S to a well indented "
        "json string.\n"
        " * @param obj the array of struct object to be marshaled\n"
        " * @param indent the indentation spaces of the output json string\n"
        " * @param curindent the current indentation before call this "
        "function,\n"
        " * set it to 0 if for normal purpose.\n"
        " * @param out the output json string.\n"
        " */\n",
        st->name);
    sstr_printf_append(header,
                       "int json_marshal_array_indent_%S(struct %S* obj, int "
                       "len, int indent, int curindent, sstr_t out);\n",
                       st->name, st->name);
    sstr_printf_append(
        header,
        "/**\n"
        " * @brief Convert (marshal) array of struct %S to a (un)indented json "
        "string.\n"
        " * @param obj the struct object to be marshaled\n"
        " * @param out the output json string.\n"
        " */\n",
        st->name);
    sstr_printf_append(header,
                       "#define json_marshal_array_%S(obj, len, out) "
                       "json_marshal_array_indent_%S(obj, len, 0, 0, out)\n",
                       st->name, st->name);

    sstr_printf_append(header,
                       "/**\n"
                       " * @brief Convert (unmarshal) a json string to an "
                       "object of struct %S.\n"
                       " * @param in the input json string.\n"
                       " * @param obj the output struct object.\n"
                       " */\n",
                       st->name);
    sstr_printf_append(header,
                       "int json_unmarshal_%S(sstr_t in, struct %S* obj);\n",
                       st->name, st->name);
    sstr_printf_append(header,
                       "/**\n"
                       " * @brief Convert (unmarshal) a json string to an "
                       "object of struct %S with structured error output.\n"
                       " * @param in the input json string.\n"
                       " * @param obj the output struct object.\n"
                       " * @param err optional error info filled on failure (may be NULL).\n"
                       " */\n",
                       st->name);
    sstr_printf_append(header,
                       "int json_unmarshal_%S_ex(sstr_t in, struct %S* obj, "
                       "struct json_error* err);\n",
                       st->name, st->name);
    sstr_printf_append(header,
                       "/**\n"
                       " * @brief Convert (unmarshal) a json string to an "
                       "object array of struct %S.\n"
                       " * @param in the input json string.\n"
                       " * @param obj the output struct object.\n"
                       " * @param len the output length of the array.\n"
                       " */\n",
                       st->name);
    sstr_printf_append(header,
                       "int json_unmarshal_array_%S(sstr_t in, struct %S** "
                       "obj, int* len);\n\n",
                       st->name, st->name);
}

static void gen_code_struct_selective_unmarshal_header(
    struct struct_container* st, sstr_t header) {
    int field_count = count_struct_fields(st);
    int field_mask_word_count =
        field_mask_word_count_for_field_count(field_count);
    int field_index = 0;
    struct struct_field* field = st->fields;

    sstr_printf_append(header, "enum %S_field_index {\n", st->name);
    while (field) {
        sstr_printf_append(header, "    %S_FIELD_%S = %d,\n", st->name,
                           field->name, field_index);
        field_index++;
        field = field->next;
    }
    sstr_printf_append(header, "    %S_FIELD_COUNT = %d\n};\n", st->name,
                       field_count);
    sstr_printf_append(header, "#define %S_FIELD_MASK_WORD_COUNT %d\n\n",
                       st->name, field_mask_word_count);
    sstr_printf_append(
        header,
        "/**\n"
        " * @brief Selectively unmarshal JSON into chosen fields of struct %S.\n"
        " * Unselected fields are left unchanged. Field constants use C field\n"
        " * names even when @json aliases change the JSON keys.\n"
        " *\n"
        " * @param in the input json string.\n"
        " * @param obj the output struct object.\n"
        " * @param field_mask field-mask words populated with\n"
        " *        JSON_GEN_C_FIELD_MASK_SET().\n"
        " * @param field_mask_word_count number of words in field_mask.\n"
        " */\n",
        st->name);
    sstr_printf_append(header,
                       "int json_unmarshal_selected_%S(sstr_t in, struct %S* "
                       "obj, const uint64_t* field_mask, "
                       "int field_mask_word_count);\n\n",
                       st->name, st->name);
}

static void gen_code_struct_unmarshal_struct(struct struct_container* st,
                                             sstr_t source) {
    sstr_printf_append(source,
                       "int json_unmarshal_%S_ex(sstr_t in, struct %S* obj, "
                       "struct json_error* err) {\n",
                       st->name, st->name);
    sstr_append_cstr(source,
                     "    if (err != NULL) {\n"
                     "        memset(err, 0, sizeof(*err));\n"
                     "    }\n"
                     "    struct json_pos pos;\n"
                     "    pos.col = 0; pos.line = 0; pos.offset = 0;\n"
                     "    struct json_parse_param param;\n"
                     "    param.instance_ptr = obj;\n"
                     "    param.field_name = \"\";\n"
                     "    param.in_array = 0;\n"
                     "    param.in_struct = 1;\n"
                     "    param.depth = 0;\n"
                     "    param.field_mask = NULL;\n"
                     "    param.field_mask_word_count = 0;\n"
                     "    param.nested_masks = NULL;\n"
                     "    param.nested_mask_count = 0;\n");
    sstr_printf_append(source, "    param.struct_name = \"%S\";\n", st->name);
    sstr_append_cstr(
        source,
        "    sstr_t txt = sstr_new();\n"
        "    int r = json_unmarshal_struct_internal(in, &pos, &param, txt);\n"
        "    if (r == 0) {\n"
        "        r = json_check_trailing_eof(in, &pos, txt);\n"
        "    }\n"
        "    if (r != 0) {\n"
        "        json_fill_error(err, r, &pos, txt);\n"
        "#ifdef JSON_DEBUG\n"
        "        printf(\"ERROR: %s\", sstr_cstr(txt));\n"
        "#endif\n"
        "    }\n"
        "    sstr_free(txt);\n"
        "    return r;\n"
        "}\n\n");
    sstr_printf_append(source,
                       "int json_unmarshal_%S(sstr_t in, struct %S* obj) {\n"
                       "    return json_unmarshal_%S_ex(in, obj, NULL);\n"
                       "}\n\n",
                       st->name, st->name, st->name);
}

static void gen_code_struct_unmarshal_array_struct(struct struct_container* st,
                                                   sstr_t source) {
    sstr_printf_append(source,
                       "int json_unmarshal_array_%S(sstr_t in, struct %S** "
                       "obj, int *len) {\n",
                       st->name, st->name);
    sstr_append_cstr(source,
                     "    *obj = NULL;\n"
                     "    *len = 0;\n"
                     "    sstr_t txt = sstr_new();\n"
                     "    struct json_pos pos;\n"
                     "    pos.col = 0; pos.line = 0; pos.offset = 0;\n"
                     "    struct json_parse_param ar_param;\n"
                     "    ar_param.instance_ptr = obj;\n"
                     "    ar_param.in_array = 1;\n"
                     "    ar_param.in_struct = 0;\n"
                     "    ar_param.depth = 0;\n"
                     "    ar_param.field_mask = NULL;\n"
                     "    ar_param.field_mask_word_count = 0;\n"
                     "    ar_param.nested_masks = NULL;\n"
                     "    ar_param.nested_mask_count = 0;\n");
    sstr_printf_append(source, "    ar_param.struct_name = \"%S\";\n",
                       st->name);
    sstr_append_cstr(source,
                     "    ar_param.field_name=\"\";\n"
                     "    int r = json_unmarshal_array_internal(in, &pos, "
                     "&ar_param, len, txt);\n"
                     "    if (r == 0) {\n"
                     "        r = json_check_trailing_eof(in, &pos, txt);\n"
                     "    }\n");
    sstr_printf_append(source,
                       "    if (r != 0) {\n"
                       "#ifdef JSON_DEBUG\n"
                       "        printf(\"ERROR: %%s\", sstr_cstr(txt));\n"
                       "#endif\n"
                       "        int i;\n"
                       "        for (i = 0; i < *len; ++i) {\n"
                       "            %S_clear(&(*obj)[i]);\n"
                       "        }\n"
                       "        JGENC_FREE(*obj);\n"
                       "        *obj = NULL;\n"
                       "        *len = 0;\n"
                       "    }\n",
                       st->name);

    sstr_append_cstr(source, "    sstr_free(txt);\n");
    sstr_append_cstr(source, "    return r;\n");
    sstr_append_cstr(source, "}\n\n");
}

static void gen_code_struct_unmarshal_selected_struct(
    struct struct_container* st, sstr_t source) {
    sstr_printf_append(
        source,
        "int json_unmarshal_selected_%S(sstr_t in, struct %S* obj, "
        "const uint64_t* field_mask, int field_mask_word_count) {\n",
        st->name, st->name);
    sstr_printf_append(
        source,
        "    if (field_mask == NULL || field_mask_word_count < "
        "%S_FIELD_MASK_WORD_COUNT) {\n"
        "        return -1;\n"
        "    }\n",
        st->name);
    sstr_append_cstr(source,
                     "    struct json_pos pos;\n"
                     "    pos.col = 0; pos.line = 0; pos.offset = 0;\n"
                     "    struct json_parse_param param;\n"
                     "    param.instance_ptr = obj;\n"
                     "    param.field_name = \"\";\n"
                     "    param.in_array = 0;\n"
                     "    param.in_struct = 1;\n"
                     "    param.depth = 0;\n"
                     "    param.field_mask = field_mask;\n"
                     "    param.field_mask_word_count = field_mask_word_count;\n"
                     "    param.nested_masks = NULL;\n"
                     "    param.nested_mask_count = 0;\n");
    sstr_printf_append(source, "    param.struct_name = \"%S\";\n", st->name);
    sstr_append_cstr(
        source,
        "    sstr_t txt = sstr_new();\n"
        "    int r = json_unmarshal_struct_internal(in, &pos, &param, txt);\n"
        "    if (r == 0) {\n"
        "        r = json_check_trailing_eof(in, &pos, txt);\n"
        "    }\n"
        "    if (r != 0) {\n"
        "#ifdef JSON_DEBUG\n"
        "        printf(\"ERROR: %s\", sstr_cstr(txt));\n"
        "#endif\n");
    sstr_printf_append(source, "        %S_clear(obj);\n", st->name);
    sstr_append_cstr(source,
                     "    }\n"
                     "    sstr_free(txt);\n"
                     "    return r;\n"
                     "}\n\n");
}

static void gen_code_struct_unmarshal_selected_deep_header(
    struct struct_container* st, sstr_t header) {
    sstr_printf_append(
        header,
        "/**\n"
        " * @brief Selectively unmarshal JSON with nested sub-field masks.\n"
        " * Like json_unmarshal_selected_%S but allows passing sub-masks\n"
        " * for nested struct fields via json_nested_mask.\n"
        " */\n",
        st->name);
    sstr_printf_append(
        header,
        "int json_unmarshal_selected_%S_deep(sstr_t in, struct %S* obj, "
        "const uint64_t* field_mask, int field_mask_word_count, "
        "const struct json_nested_mask* nested_masks, "
        "int nested_mask_count);\n\n",
        st->name, st->name);
}

static void gen_code_struct_unmarshal_selected_deep_struct(
    struct struct_container* st, sstr_t source) {
    sstr_printf_append(
        source,
        "int json_unmarshal_selected_%S_deep(sstr_t in, struct %S* obj, "
        "const uint64_t* field_mask, int field_mask_word_count, "
        "const struct json_nested_mask* nested_masks, "
        "int nested_mask_count) {\n",
        st->name, st->name);
    sstr_printf_append(
        source,
        "    if (field_mask == NULL || field_mask_word_count < "
        "%S_FIELD_MASK_WORD_COUNT ||\n"
        "        (nested_mask_count > 0 && nested_masks == NULL)) {\n"
        "        return -1;\n"
        "    }\n",
        st->name);
    sstr_append_cstr(source,
                     "    struct json_pos pos;\n"
                     "    pos.col = 0; pos.line = 0; pos.offset = 0;\n"
                     "    struct json_parse_param param;\n"
                     "    param.instance_ptr = obj;\n"
                     "    param.field_name = \"\";\n"
                     "    param.in_array = 0;\n"
                     "    param.in_struct = 1;\n"
                     "    param.depth = 0;\n"
                     "    param.field_mask = field_mask;\n"
                     "    param.field_mask_word_count = field_mask_word_count;\n"
                     "    param.nested_masks = nested_masks;\n"
                     "    param.nested_mask_count = nested_mask_count;\n");
    sstr_printf_append(source, "    param.struct_name = \"%S\";\n", st->name);
    sstr_append_cstr(
        source,
        "    sstr_t txt = sstr_new();\n"
        "    int r = json_unmarshal_struct_internal(in, &pos, &param, txt);\n"
        "    if (r == 0) {\n"
        "        r = json_check_trailing_eof(in, &pos, txt);\n"
        "    }\n"
        "    if (r != 0) {\n"
        "#ifdef JSON_DEBUG\n"
        "        printf(\"ERROR: %s\", sstr_cstr(txt));\n"
        "#endif\n");
    sstr_printf_append(source, "        %S_clear(obj);\n", st->name);
    sstr_append_cstr(source,
                     "    }\n"
                     "    sstr_free(txt);\n"
                     "    return r;\n"
                     "}\n\n");
}

// Table-driven numeric marshal: maps FIELD_TYPE_* to the sstr_append function,
// optional cast, and whether precision ("-1") is appended.
struct marshal_numeric_info {
    const char *append_fn;  // e.g. "sstr_append_int_str", NULL if not numeric
    const char *cast;       // e.g. "(int)", "" if no cast
    int has_precision;      // 1 for float/double
};

#define FIELD_TYPE_MAX 17
static const struct marshal_numeric_info marshal_numeric_table[FIELD_TYPE_MAX + 1] = {
    [FIELD_TYPE_INT]    = { "sstr_append_int_str",    "", 0 },
    [FIELD_TYPE_LONG]   = { "sstr_append_long_str",   "", 0 },
    [FIELD_TYPE_FLOAT]  = { "sstr_append_float_str",  "", 1 },
    [FIELD_TYPE_DOUBLE] = { "sstr_append_double_str", "", 1 },
    [FIELD_TYPE_SSTR]   = { NULL, NULL, 0 },
    [FIELD_TYPE_ENUM]   = { NULL, NULL, 0 },
    [FIELD_TYPE_STRUCT] = { NULL, NULL, 0 },
    [FIELD_TYPE_BOOL]   = { NULL, NULL, 0 },
    [FIELD_TYPE_MAP]    = { NULL, NULL, 0 },
    [FIELD_TYPE_INT8]   = { "sstr_append_int_str",    "(int)",  0 },
    [FIELD_TYPE_INT16]  = { "sstr_append_int_str",    "(int)",  0 },
    [FIELD_TYPE_INT32]  = { "sstr_append_int_str",    "(int)",  0 },
    [FIELD_TYPE_INT64]  = { "sstr_append_int64_str",  "",       0 },
    [FIELD_TYPE_UINT8]  = { "sstr_append_int_str",    "(int)",  0 },
    [FIELD_TYPE_UINT16] = { "sstr_append_int_str",    "(int)",  0 },
    [FIELD_TYPE_UINT32] = { "sstr_append_uint32_str", "",       0 },
    [FIELD_TYPE_UINT64] = { "sstr_append_uint64_str", "",       0 },
    [FIELD_TYPE_ONEOF]  = { NULL, NULL, 0 },
};

// Emit a numeric marshal line: "<indent><fn>(out, <cast><expr>[, -1]);\n"
// Returns 1 if emitted (numeric type), 0 if the type is not numeric.
static int emit_numeric_marshal(sstr_t source, int field_type,
                                const char *indent, const char *expr) {
    if (field_type < 0 || field_type > FIELD_TYPE_MAX) return 0;
    const struct marshal_numeric_info *info = &marshal_numeric_table[field_type];
    if (!info->append_fn) return 0;
    if (info->has_precision) {
        sstr_printf_append(source, "%s%s(out, %s%s, -1);\n",
                           indent, info->append_fn, info->cast, expr);
    } else {
        sstr_printf_append(source, "%s%s(out, %s%s);\n",
                           indent, info->append_fn, info->cast, expr);
    }
    return 1;
}

// Helper: emit code to marshal a single map entry value.
// `field_name` is the C field name, `val_suffix` is appended to obj->field_name
// to form the value expression (e.g. ".entries[_mk].value").
static void gen_marshal_map_value(struct struct_field* field,
                                  const char* field_name,
                                  const char* val_suffix,
                                  sstr_t source) {
    char expr[256];
    snprintf(expr, sizeof(expr), "obj->%s%s", field_name, val_suffix);

    if (emit_numeric_marshal(source, field->map_value_type, "            ", expr))
        return;

    switch (field->map_value_type) {
        case FIELD_TYPE_BOOL:
            sstr_printf_append(source,
                "            if (%s) {\n"
                "                sstr_append_of(out, \"true\", 4);\n"
                "            } else {\n"
                "                sstr_append_of(out, \"false\", 5);\n"
                "            }\n",
                expr);
            break;
        case FIELD_TYPE_SSTR:
            sstr_printf_append(source,
                "            sstr_append_of(out, \"\\\"\", 1);\n"
                "            sstr_json_escape_string_append(out, %s);\n"
                "            sstr_append_of(out, \"\\\"\", 1);\n",
                expr);
            break;
        case FIELD_TYPE_STRUCT:
        case FIELD_TYPE_ONEOF:
            sstr_printf_append(source,
                "            json_marshal_indent_%S(&%s, indent, curindent, out);\n",
                field->map_value_type_name, expr);
            break;
        case FIELD_TYPE_ENUM:
            sstr_printf_append(source,
                "            if (%s >= 0 && %s < %S_enum_count) {\n"
                "                sstr_append_of(out, \"\\\"\", 1);\n"
                "                sstr_append_cstr(out, %S_enum_strings[%s]);\n"
                "                sstr_append_of(out, \"\\\"\", 1);\n"
                "            } else {\n"
                "                sstr_append_int_str(out, %s);\n"
                "            }\n",
                expr, expr, field->map_value_type_name,
                field->map_value_type_name, expr, expr);
            break;
        default:
            break;
    }
}

// marshal function for a single struct
static void gen_code_struct_marshal_struct(struct struct_container* st,
                                           sstr_t source) {
    int has_optional = 0;
    {
        struct struct_field* f = st->fields;
        for (; f; f = f->next) {
            if (f->is_optional || f->is_nullable) { has_optional = 1; break; }
        }
    }

    sstr_printf_append(source,
                       "int json_marshal_indent_%S(struct %S* obj, int indent, "
                       "int curindent, sstr_t out) {\n",
                       st->name, st->name);
    sstr_append_cstr(source,
                     "    if (indent < 0) indent = 0;\n"
                     "    if (curindent < 0) curindent = 0;\n");
    if (st->fields == NULL) {
        sstr_append_cstr(source,
                         "    (void)obj;\n"
                         "    if (indent && sstr_length(out) && "
                         "sstr_cstr(out)[sstr_length(out)-1] != ':') {\n"
                         "        sstr_append_indent(out, curindent);\n"
                         "    }\n"
                         "    sstr_append_of(out, \"{}\", 2);\n"
                         "    return 0;\n}\n\n");
        return;
    }
    if (has_optional) {
        sstr_append_cstr(source, "    int _first = 1;\n");
    }
    sstr_append_cstr(source,
                     "    if (indent && sstr_length(out) && "
                     "sstr_cstr(out)[sstr_length(out)-1] != ':') {\n"
                     "        sstr_append_indent(out, curindent);\n"
                     "    }\n"
                     "    sstr_append_of(out, \"{\", 1);\n");
    if (!has_optional) {
        sstr_append_cstr(source,
                         "    sstr_append_of_if(out, \"\\n\", 1, indent);\n");
    }
    sstr_append_cstr(source, "    curindent += indent;\n");

    struct struct_field* field = st->fields;
    int is_first_field = 1;
    for (; field; field = field->next) {
        // When struct has optional fields, use comma-before pattern
        if (has_optional) {
            if (field->is_optional) {
                sstr_printf_append(source,
                    "    if (obj->has_%S) {\n", field->name);
            }
            sstr_append_cstr(source,
                "    if (!_first) { sstr_append_of(out, \",\", 1); }\n"
                "    sstr_append_of_if(out, \"\\n\", 1, indent);\n");
            sstr_append_cstr(source,
                "    sstr_append_indent(out, curindent);\n");
            emit_json_key_append(source, "    ", JSON_KEY(field), 0);
        } else if (is_first_field) {
            /* First field of non-optional struct: indent + key. */
            sstr_append_cstr(source,
                "    if (indent) { sstr_append_indent(out, curindent); }\n");
            emit_json_key_append(source, "    ", JSON_KEY(field), 0);
        } else {
            /* Subsequent field: compact path merges comma + key into one
               append; pretty path emits comma, newline, indent, key. */
            sstr_append_cstr(source,
                "    if (indent) {\n"
                "        sstr_append_of(out, \",\\n\", 2);\n"
                "        sstr_append_indent(out, curindent);\n");
            emit_json_key_append(source, "        ", JSON_KEY(field), 0);
            sstr_append_cstr(source, "    } else {\n");
            emit_json_key_append(source, "        ", JSON_KEY(field), 1);
            sstr_append_cstr(source, "    }\n");
        }
        is_first_field = 0;
        // Nullable-only: wrap value in null check
        if (has_optional && field->is_nullable && !field->is_optional) {
            sstr_printf_append(source,
                "    if (!obj->has_%S) {\n"
                "        sstr_append_of(out, \"null\", 4);\n"
                "    } else {\n", field->name);
        }

        if (field->type == FIELD_TYPE_MAP) {
            // Marshal map field(s) as JSON object(s)
            if (field->is_array && field->array_size == 0) {
                // array of maps: output [{ ... }, { ... }]
                sstr_append_cstr(source,
                    "    sstr_append_of(out, \"[\", 1);\n"
                    "    sstr_append_of_if(out, \"\\n\", 1, indent);\n"
                    "    curindent += indent;\n"
                    "    { int _aj;\n");
                sstr_printf_append(source,
                    "    for (_aj = 0; _aj < obj->%S_len; _aj++) {\n"
                    "        sstr_append_indent(out, curindent);\n"
                    "        sstr_append_of(out, \"{\", 1);\n"
                    "        sstr_append_of_if(out, \"\\n\", 1, indent);\n"
                    "        curindent += indent;\n"
                    "        { int _mk;\n",
                    field->name);
                sstr_printf_append(source,
                    "        for (_mk = 0; _mk < obj->%S[_aj].len; _mk++) {\n"
                    "            sstr_append_indent(out, curindent);\n"
                    "            sstr_append_of(out, \"\\\"\", 1);\n",
                    field->name);
                sstr_printf_append(source,
                    "            sstr_json_escape_string_append(out, obj->%S[_aj].entries[_mk].key);\n"
                    "            sstr_append_of(out, \"\\\":\", 2);\n",
                    field->name);
                // emit value marshal
                gen_marshal_map_value(field,
                    sstr_cstr(field->name), "[_aj].entries[_mk].value",
                    source);
                sstr_printf_append(source,
                    "            if (_mk < obj->%S[_aj].len - 1) sstr_append_of(out, \",\", 1);\n"
                    "            sstr_append_of_if(out, \"\\n\", 1, indent);\n"
                    "        } }\n"
                    "        curindent -= indent;\n"
                    "        sstr_append_indent(out, curindent);\n"
                    "        sstr_append_of(out, \"}\", 1);\n",
                    field->name);
                sstr_printf_append(source,
                    "        if (_aj < obj->%S_len - 1) sstr_append_of(out, \",\", 1);\n"
                    "        sstr_append_of_if(out, \"\\n\", 1, indent);\n"
                    "    } }\n"
                    "    curindent -= indent;\n"
                    "    sstr_append_indent(out, curindent);\n"
                    "    sstr_append_of(out, \"]\", 1);\n",
                    field->name);
            } else {
                // scalar map: output { "k1":v1, "k2":v2 }
                sstr_append_cstr(source,
                    "    sstr_append_of(out, \"{\", 1);\n"
                    "    sstr_append_of_if(out, \"\\n\", 1, indent);\n"
                    "    curindent += indent;\n"
                    "    { int _mk;\n");
                sstr_printf_append(source,
                    "    for (_mk = 0; _mk < obj->%S.len; _mk++) {\n"
                    "        sstr_append_indent(out, curindent);\n"
                    "        sstr_append_of(out, \"\\\"\", 1);\n",
                    field->name);
                sstr_printf_append(source,
                    "        sstr_json_escape_string_append(out, obj->%S.entries[_mk].key);\n"
                    "        sstr_append_of(out, \"\\\":\", 2);\n",
                    field->name);
                // emit value marshal
                gen_marshal_map_value(field,
                    sstr_cstr(field->name), ".entries[_mk].value",
                    source);
                sstr_printf_append(source,
                    "        if (_mk < obj->%S.len - 1) sstr_append_of(out, \",\", 1);\n"
                    "        sstr_append_of_if(out, \"\\n\", 1, indent);\n"
                    "    } }\n"
                    "    curindent -= indent;\n"
                    "    sstr_append_indent(out, curindent);\n"
                    "    sstr_append_of(out, \"}\", 1);\n",
                    field->name);
            }
            if (has_optional) {
                if (field->is_nullable && !field->is_optional) {
                    sstr_append_cstr(source, "    }\n");
                }
                sstr_append_cstr(source, "    _first = 0;\n");
                if (field->is_optional) {
                    sstr_append_cstr(source, "    }\n");
                }
            } else {
                if (field->next == NULL) {
                    sstr_append_cstr(
                        source, "    sstr_append_of_if(out, \"\\n\", 1, indent);\n");
                }
            }
            continue;
        }

        if (field->is_array) {
            if (field->type == FIELD_TYPE_BOOL) {
                if (field->array_size > 0) {
                    sstr_printf_append(source,
                        "    json_marshal_array_indent_bool(obj->%S, "
                        "%d, indent, curindent, out);\n",
                        field->name, field->array_size);
                } else {
                    sstr_printf_append(source,
                        "    json_marshal_array_indent_bool(obj->%S, "
                        "obj->%S_len, indent, curindent, out);\n",
                        field->name, field->name);
                }
            } else if (field->type == FIELD_TYPE_ENUM) {
                // enum arrays: marshal each element as a string
                sstr_append_cstr(source,
                    "    {\n"
                    "        int _ei;\n"
                    "        sstr_append_of(out, \"[\", 1);\n"
                    "        sstr_append_of_if(out, \"\\n\", 1, indent);\n"
                    "        curindent += indent;\n");
                if (field->array_size > 0) {
                    sstr_printf_append(source,
                        "        for (_ei = 0; _ei < %d; _ei++) {\n",
                        field->array_size);
                } else {
                    sstr_printf_append(source,
                        "        for (_ei = 0; _ei < obj->%S_len; _ei++) {\n",
                        field->name);
                }
                sstr_printf_append(source,
                    "            sstr_append_indent(out, curindent);\n"
                    "            if (obj->%S[_ei] >= 0 && obj->%S[_ei] < %S_enum_count) {\n"
                    "                sstr_append_of(out, \"\\\"\", 1);\n"
                    "                sstr_append_cstr(out, %S_enum_strings[obj->%S[_ei]]);\n"
                    "                sstr_append_of(out, \"\\\"\", 1);\n"
                    "            } else {\n"
                    "                sstr_append_int_str(out, obj->%S[_ei]);\n"
                    "            }\n",
                    field->name, field->name, field->type_name,
                    field->type_name, field->name,
                    field->name);
                if (field->array_size > 0) {
                    sstr_printf_append(source,
                        "            if (_ei < %d - 1) {\n",
                        field->array_size);
                } else {
                    sstr_printf_append(source,
                        "            if (_ei < obj->%S_len - 1) {\n",
                        field->name);
                }
                sstr_append_cstr(source,
                    "                sstr_append_of(out, \",\", 1);\n"
                    "            }\n"
                    "            sstr_append_of_if(out, \"\\n\", 1, indent);\n"
                    "        }\n");
                sstr_append_cstr(source,
                    "        curindent -= indent;\n"
                    "        sstr_append_indent(out, curindent);\n"
                    "        sstr_append_of(out, \"]\", 1);\n"
                    "    }\n");
            } else if (field->array_size > 0) {
                // fixed-size non-enum array
                sstr_printf_append(source,
                                   "    json_marshal_array_indent_%S(obj->%S, "
                                   "%d, indent, curindent, out);\n",
                                   field->type_name, field->name, field->array_size);
            } else {
                sstr_printf_append(source,
                                   "    json_marshal_array_indent_%S(obj->%S, "
                                   "obj->%S_len, indent, curindent, out);\n",
                                   field->type_name, field->name, field->name);
            }
            if (has_optional) {
                if (field->is_nullable && !field->is_optional) {
                    sstr_append_cstr(source, "    }\n");
                }
                sstr_append_cstr(source, "    _first = 0;\n");
                if (field->is_optional) {
                    sstr_append_cstr(source, "    }\n");
                }
            } else {
                if (field->next == NULL) {
                    sstr_append_cstr(
                        source, "    sstr_append_of_if(out, \"\\n\", 1, indent);\n");
                }
            }
            continue;
        }
        if (field->type == FIELD_TYPE_BOOL) {
            sstr_printf_append(source, "    if (obj->%S) {\n", field->name);
            sstr_append_cstr(source,
                             "        sstr_append_of(out, \"true\", 4);\n"
                             "    } else {\n"
                             "        sstr_append_of(out, \"false\", 5);\n"
                             "    }\n");
        } else {
            char expr[256];
            snprintf(expr, sizeof(expr), "obj->%s", sstr_cstr(field->name));
            if (!emit_numeric_marshal(source, field->type, "    ", expr)) {
                switch (field->type) {
                    case FIELD_TYPE_SSTR:
                        sstr_printf_append(
                            source,
                            "    sstr_append_of(out, \"\\\"\", 1);\n"
                            "    sstr_json_escape_string_append(out, %s);\n"
                            "    sstr_append_of(out, \"\\\"\", 1);\n",
                            expr);
                        break;
                    case FIELD_TYPE_STRUCT:
                    case FIELD_TYPE_ONEOF:
                        sstr_printf_append(source,
                                           "    json_marshal_indent_%S(&%s, "
                                           "indent, curindent, out);\n",
                                           field->type_name, expr);
                        break;
                    case FIELD_TYPE_ENUM:
                        sstr_printf_append(source,
                                           "    if (%s >= 0 && %s < %S_enum_count) {\n"
                                           "        sstr_append_of(out, \"\\\"\", 1);\n"
                                           "        sstr_append_cstr(out, %S_enum_strings[%s]);\n"
                                           "        sstr_append_of(out, \"\\\"\", 1);\n"
                                           "    } else {\n"
                                           "        sstr_append_int_str(out, %s);\n"
                                           "    }\n",
                                           expr, expr, field->type_name,
                                           field->type_name, expr, expr);
                        break;
                    default:
                        break;
                }
            }
        }

        if (has_optional) {
            if (field->is_nullable && !field->is_optional) {
                sstr_append_cstr(source, "    }\n");
            }
            sstr_append_cstr(source, "    _first = 0;\n");
            if (field->is_optional) {
                sstr_append_cstr(source, "    }\n");
            }
        } else {
            /* For non-optional structs the comma is merged into the
               start-of-next-field emit above; only the trailing newline
               after the last field is needed here. */
            if (field->next == NULL) {
                sstr_append_cstr(source,
                    "    sstr_append_of_if(out, \"\\n\", 1, indent);\n");
            }
        }
    }
    if (has_optional) {
        sstr_append_cstr(source,
                         "    if (!_first) { sstr_append_of_if(out, \"\\n\", 1, indent); }\n");
    }
    sstr_append_cstr(source, "    curindent -= indent;\n");
    if (has_optional) {
        sstr_append_cstr(source,
                         "    if (!_first) { sstr_append_indent(out, curindent); }\n");
    } else {
        sstr_append_cstr(source, "    sstr_append_indent(out, curindent);\n");
    }
    sstr_append_cstr(source,
                     "    sstr_append_of(out, \"}\", 1);\n"
                     "    return 0;\n}\n\n");
}

static void gen_code_struct_marshal_array(struct struct_container* st,
                                          sstr_t source) {
    sstr_printf_append(source,
                       "int json_marshal_array_indent_%S(struct %S* obj, int "
                       "len, int indent, int curindent, sstr_t out) {\n",
                       st->name, st->name);

    sstr_append_cstr(source,
                     "    int i;\n"
                     "    if (indent < 0) indent = 0;\n"
                     "    if (curindent < 0) curindent = 0;\n"
                     "    sstr_append_of(out, \"[\", 1);\n"
                     "    sstr_append_of_if(out, \"\\n\", 1, indent);\n"
                     "    curindent += indent;\n"
                     "    for (i = 0; i < len; i++) {\n");
    sstr_printf_append(
        source,
        "        json_marshal_indent_%S(&obj[i], indent, curindent, out);\n",
        st->name);
    sstr_append_cstr(source,
                     "        if (i < len - 1) {\n"
                     "            sstr_append_of(out, \",\", 1);\n"
                     "        }\n"
                     "        sstr_append_of_if(out, \"\\n\", 1, indent);\n"
                     "    }\n"
                     "    curindent -= indent;\n"
                     "    sstr_append_indent(out, curindent);\n"
                     "    sstr_append_of(out, \"]\", 1);\n"
                     "\n    return 0;\n}\n\n");
}

static void gen_code_scalar_marshal_array(sstr_t source) {
    // NOTE: move to json_parse.h
    (void)source;
}

// init functions for a single struct
static void gen_code_struct_init(struct struct_container* st, sstr_t source) {
    sstr_printf_append(source, "int %S_init(struct %S*obj) {\n", st->name,
                       st->name);
    if (st->fields == NULL) {
        sstr_append_cstr(source, "    obj->_dummy = 0;\n    return 0;\n}\n\n");
        return;
    }
    struct struct_field* field = st->fields;
    for (; field; field = field->next) {
        if (field->is_optional || field->is_nullable) {
            sstr_printf_append(source, "    obj->has_%S = false;\n", field->name);
        }
        if (field->type == FIELD_TYPE_MAP) {
            if (field->is_array && field->array_size == 0) {
                sstr_printf_append(source, "    obj->%S = NULL;\n", field->name);
                sstr_printf_append(source, "    obj->%S_len = 0;\n", field->name);
            } else {
                sstr_printf_append(source, "    obj->%S.entries = NULL;\n", field->name);
                sstr_printf_append(source, "    obj->%S.len = 0;\n", field->name);
            }
            continue;
        }
        if (field->is_array && field->array_size > 0) {
            // fixed-size array initialization
            if (field->type == FIELD_TYPE_SSTR) {
                sstr_printf_append(source, "    {\n        int _i;\n        for (_i = 0; _i < %d; _i++) {\n", field->array_size);
                sstr_printf_append(source, "            obj->%S[_i] = NULL;\n", field->name);
                sstr_append_cstr(source, "        }\n    }\n");
            } else if (field->type == FIELD_TYPE_STRUCT) {
                sstr_printf_append(source, "    {\n        int _i;\n        for (_i = 0; _i < %d; _i++) {\n", field->array_size);
                sstr_printf_append(source, "            %S_init(&obj->%S[_i]);\n", field->type_name, field->name);
                sstr_append_cstr(source, "        }\n    }\n");
            } else if (field->type == FIELD_TYPE_ONEOF) {
                sstr_printf_append(source, "    {\n        int _i;\n        for (_i = 0; _i < %d; _i++) {\n", field->array_size);
                sstr_printf_append(source, "            %S_init(&obj->%S[_i]);\n", field->type_name, field->name);
                sstr_append_cstr(source, "        }\n    }\n");
            } else {
                sstr_printf_append(source, "    memset(obj->%S, 0, sizeof(obj->%S));\n", field->name, field->name);
            }
            continue;
        }
        if (field->is_array) {
            // dynamic array: an extra integer field XXX_len denoting the size
            // of the array.
            sstr_printf_append(source, "    obj->%S = NULL;\n", field->name);
            sstr_printf_append(source, "    obj->%S_len = 0;\n", field->name);
            continue;
        }
        if (field->type == FIELD_TYPE_STRUCT || field->type == FIELD_TYPE_ONEOF) {
            sstr_printf_append(source, "    %S_init(&obj->%S);\n",
                               field->type_name, field->name);
        } else {
            emit_field_default_assign(field, "obj", "    ", source, 0);
        }
    }
    sstr_append_cstr(source, "    return 0;\n}\n\n");
}

// clear function for a single struct
// Helper: emit code to clear a single map container accessed via `expr`
// (e.g. "obj->field" or "obj->field[_mj]").
// Uses loop var `_mi`. Caller ensures surrounding braces if needed.
static void gen_clear_map_entries(struct struct_field* field, const char* expr,
                                  sstr_t source) {
    sstr_printf_append(source,
        "        { int _mi;\n"
        "        for (_mi = 0; _mi < %s.len; _mi++) {\n"
        "            sstr_free(%s.entries[_mi].key);\n",
        expr, expr);
    if (field->map_value_type == FIELD_TYPE_SSTR) {
        sstr_printf_append(source,
            "            sstr_free(%s.entries[_mi].value);\n", expr);
    } else if (field->map_value_type == FIELD_TYPE_STRUCT) {
        sstr_printf_append(source,
            "            %S_clear(&%s.entries[_mi].value);\n",
            field->map_value_type_name, expr);
    } else if (field->map_value_type == FIELD_TYPE_ONEOF) {
        sstr_printf_append(source,
            "            %S_clear(&%s.entries[_mi].value);\n",
            field->map_value_type_name, expr);
    }
    sstr_printf_append(source,
        "        }\n"
        "        JGENC_FREE(%s.entries);\n"
        "        %s.entries = NULL;\n"
        "        %s.len = 0; }\n",
        expr, expr, expr);
}

static void gen_code_struct_clear(struct struct_container* st, sstr_t source) {
    sstr_printf_append(source, "int %S_clear(struct %S*obj) {\n", st->name,
                       st->name);
    if (st->fields == NULL) {
        sstr_append_cstr(source, "    obj->_dummy = 0;\n    return 0;\n}\n\n");
        return;
    }
    int have_i = 0;
    struct struct_field* field = st->fields;
    for (; field; field = field->next) {
        if (field->is_optional || field->is_nullable) {
            sstr_printf_append(source, "    obj->has_%S = false;\n", field->name);
        }
        if (field->type == FIELD_TYPE_MAP) {
            if (field->is_array && field->array_size == 0) {
                // array of maps: outer loop over map containers
                char expr[256];
                snprintf(expr, sizeof(expr), "obj->%s[_mj]", sstr_cstr(field->name));
                sstr_printf_append(source,
                    "    { int _mj;\n"
                    "    for (_mj = 0; _mj < obj->%S_len; _mj++) {\n",
                    field->name);
                gen_clear_map_entries(field, expr, source);
                sstr_printf_append(source,
                    "    }\n"
                    "    JGENC_FREE(obj->%S);\n"
                    "    obj->%S = NULL;\n"
                    "    obj->%S_len = 0; }\n",
                    field->name, field->name, field->name);
            } else {
                // scalar map: clear entries directly
                char expr[256];
                snprintf(expr, sizeof(expr), "obj->%s", sstr_cstr(field->name));
                gen_clear_map_entries(field, expr, source);
            }
            continue;
        }
        if (field->is_array && field->array_size > 0) {
            // fixed-size array: clear elements in-place, no free
            if (field->type == FIELD_TYPE_STRUCT ||
                field->type == FIELD_TYPE_ONEOF ||
                field->type == FIELD_TYPE_SSTR) {
                if (!have_i) {
                    have_i = 1;
                    sstr_append_cstr(source, "    int i;\n");
                }
                sstr_printf_append(source,
                                   "    for (i = 0; i < %d; i++) {\n",
                                   field->array_size);
                if (field->type == FIELD_TYPE_STRUCT ||
                    field->type == FIELD_TYPE_ONEOF) {
                    sstr_printf_append(source,
                                       "       %S_clear(&obj->%S[i]);\n",
                                       field->type_name, field->name);
                } else {
                    sstr_printf_append(
                        source, "       sstr_free(obj->%S[i]);\n", field->name);
                    sstr_printf_append(
                        source, "       obj->%S[i] = NULL;\n", field->name);
                }
                sstr_append_cstr(source, "    }\n");
            } else {
                sstr_printf_append(source, "    memset(obj->%S, 0, sizeof(obj->%S));\n",
                                   field->name, field->name);
            }
            continue;
        }
        if (field->is_array) {
            // dynamic array: free array, and set XXX_len=0
            if (field->type == FIELD_TYPE_STRUCT ||
                field->type == FIELD_TYPE_ONEOF ||
                field->type == FIELD_TYPE_SSTR) {
                if (!have_i) {
                    have_i = 1;
                    sstr_append_cstr(source, "    int i;\n");
                }
                sstr_printf_append(source,
                                   "    for (i = 0; i < obj->%S_len; i++) {\n",
                                   field->name);
                if (field->type == FIELD_TYPE_STRUCT ||
                    field->type == FIELD_TYPE_ONEOF) {
                    sstr_printf_append(source,
                                       "       %S_clear(&obj->%S[i]);\n",
                                       field->type_name, field->name);
                } else {
                    sstr_printf_append(
                        source, "       sstr_free(obj->%S[i]);\n", field->name);
                }
                sstr_append_cstr(source, "    }\n");
            }
            sstr_printf_append(source, "    JGENC_FREE(obj->%S);\n", field->name);
            sstr_printf_append(source, "    obj->%S = NULL;\n", field->name);
            sstr_printf_append(source, "    obj->%S_len = 0;\n", field->name);
            continue;
        }

        switch (field->type) {
            case FIELD_TYPE_INT:
            case FIELD_TYPE_BOOL:
            case FIELD_TYPE_LONG:
            case FIELD_TYPE_INT8:
            case FIELD_TYPE_INT16:
            case FIELD_TYPE_INT32:
            case FIELD_TYPE_INT64:
            case FIELD_TYPE_UINT8:
            case FIELD_TYPE_UINT16:
            case FIELD_TYPE_UINT32:
            case FIELD_TYPE_UINT64:
            case FIELD_TYPE_ENUM:
                sstr_printf_append(source, "    obj->%S = 0;\n", field->name);
                break;
            case FIELD_TYPE_FLOAT:
            case FIELD_TYPE_DOUBLE:
                sstr_printf_append(source, "    obj->%S = 0.0;\n", field->name);
                break;
            case FIELD_TYPE_SSTR:
                sstr_printf_append(source, "    sstr_free(obj->%S);\n",
                                   field->name);
                sstr_printf_append(source, "    obj->%S = NULL;\n",
                                   field->name);
                break;
            case FIELD_TYPE_STRUCT:
            case FIELD_TYPE_ONEOF:
                sstr_printf_append(source, "    %S_clear(&obj->%S);\n",
                                   field->type_name, field->name);
                break;
        }
    }
    sstr_append_cstr(source, "    return 0;\n}\n\n");
}

static int field_copy_can_fail(struct struct_field* field) {
    if (field->type == FIELD_TYPE_MAP) {
        return 1;
    }
    if (field->is_array && field->array_size == 0) {
        return 1;
    }
    switch (field->type) {
        case FIELD_TYPE_SSTR:
        case FIELD_TYPE_STRUCT:
        case FIELD_TYPE_ONEOF:
            return 1;
        default:
            return 0;
    }
}

static int struct_copy_can_fail(struct struct_container* st) {
    struct struct_field* field = st->fields;
    while (field) {
        if (field_copy_can_fail(field)) {
            return 1;
        }
        field = field->next;
    }
    return 0;
}

static void field_value_c_type(struct struct_field* field, sstr_t out) {
    if (field->type == FIELD_TYPE_STRUCT || field->type == FIELD_TYPE_ONEOF) {
        sstr_append_cstr(out, "struct ");
        sstr_append(out, field->type_name);
    } else if (field->type == FIELD_TYPE_ENUM) {
        sstr_append_cstr(out, "int");
    } else {
        sstr_append(out, field->type_name);
    }
}

static void emit_copy_sstr_value(sstr_t source, const char* indent,
                                 const char* dest_expr,
                                 const char* src_expr) {
    sstr_printf_append(source,
        "%s%s = NULL;\n"
        "%sif (%s != NULL) {\n"
        "%s    %s = sstr_dup(%s);\n"
        "%s    if (%s == NULL) goto fail;\n"
        "%s}\n",
        indent, dest_expr,
        indent, src_expr,
        indent, dest_expr, src_expr,
        indent, dest_expr,
        indent);
}

static void emit_copy_value(sstr_t source, int value_type, sstr_t type_name,
                            const char* indent, const char* dest_expr,
                            const char* src_expr) {
    switch (value_type) {
        case FIELD_TYPE_SSTR:
            emit_copy_sstr_value(source, indent, dest_expr, src_expr);
            break;
        case FIELD_TYPE_STRUCT:
        case FIELD_TYPE_ONEOF:
            sstr_printf_append(source,
                "%sif (%S_copy(&%s, &%s) != 0) goto fail;\n",
                indent, type_name, dest_expr, src_expr);
            break;
        default:
            sstr_printf_append(source, "%s%s = %s;\n", indent, dest_expr,
                               src_expr);
            break;
    }
}

static void emit_copy_map_container(struct struct_field* field,
                                    const char* dest_expr,
                                    const char* src_expr,
                                    const char* indent,
                                    sstr_t source) {
    const char* sfx = map_suffix(field);
    sstr_printf_append(source,
        "%s%s.entries = NULL;\n"
        "%s%s.len = 0;\n"
        "%sif (%s.len > 0) {\n"
        "%s    %s.entries = (struct json_map_entry_%s*)JGENC_MALLOC(sizeof(struct json_map_entry_%s) * (size_t)%s.len);\n"
        "%s    if (%s.entries == NULL) goto fail;\n"
        "%s    memset(%s.entries, 0, sizeof(struct json_map_entry_%s) * (size_t)%s.len);\n"
        "%s    %s.len = %s.len;\n"
        "%s    { int _mi;\n"
        "%s    for (_mi = 0; _mi < %s.len; _mi++) {\n",
        indent, dest_expr,
        indent, dest_expr,
        indent, src_expr,
        indent, dest_expr, sfx, sfx, src_expr,
        indent, dest_expr,
        indent, dest_expr, sfx, src_expr,
        indent, dest_expr, src_expr,
        indent,
        indent, src_expr);

    char dest_key[256];
    char src_key[256];
    snprintf(dest_key, sizeof(dest_key), "%s.entries[_mi].key", dest_expr);
    snprintf(src_key, sizeof(src_key), "%s.entries[_mi].key", src_expr);
    emit_copy_sstr_value(source, "        ", dest_key, src_key);

    char dest_value[256];
    char src_value[256];
    snprintf(dest_value, sizeof(dest_value), "%s.entries[_mi].value", dest_expr);
    snprintf(src_value, sizeof(src_value), "%s.entries[_mi].value", src_expr);
    emit_copy_value(source, field->map_value_type, field->map_value_type_name,
                    "        ", dest_value, src_value);

    sstr_printf_append(source,
        "%s    } }\n"
        "%s}\n",
        indent, indent);
}

static void emit_copy_dynamic_array(struct struct_field* field, sstr_t source,
                                    const char* indent) {
    sstr_t ctype = sstr_new();
    field_value_c_type(field, ctype);

    if (field->type == FIELD_TYPE_MAP) {
        const char* sfx = map_suffix(field);
        sstr_printf_append(source,
            "%s%s->%S = NULL;\n"
            "%s%s->%S_len = 0;\n"
            "%sif (src->%S_len > 0) {\n"
            "%s    %s->%S = (struct json_map_%s*)JGENC_MALLOC(sizeof(struct json_map_%s) * (size_t)src->%S_len);\n"
            "%s    if (%s->%S == NULL) goto fail;\n"
            "%s    memset(%s->%S, 0, sizeof(struct json_map_%s) * (size_t)src->%S_len);\n"
            "%s    %s->%S_len = src->%S_len;\n"
            "%s    { int _mj;\n"
            "%s    for (_mj = 0; _mj < src->%S_len; _mj++) {\n",
            indent, "dest", field->name,
            indent, "dest", field->name,
            indent, field->name,
            indent, "dest", field->name, sfx, sfx, field->name,
            indent, "dest", field->name,
            indent, "dest", field->name, sfx, field->name,
            indent, "dest", field->name, field->name,
            indent,
            indent, field->name);

        char dest_expr[256];
        char src_expr[256];
        snprintf(dest_expr, sizeof(dest_expr), "dest->%s[_mj]", sstr_cstr(field->name));
        snprintf(src_expr, sizeof(src_expr), "src->%s[_mj]", sstr_cstr(field->name));
        emit_copy_map_container(field, dest_expr, src_expr, "        ", source);
        sstr_printf_append(source,
            "%s    } }\n"
            "%s}\n",
            indent, indent);
        sstr_free(ctype);
        return;
    }

    sstr_printf_append(source,
        "%sdest->%S = NULL;\n"
        "%sdest->%S_len = 0;\n"
        "%sif (src->%S_len > 0) {\n"
        "%s    dest->%S = (%S*)JGENC_MALLOC(sizeof(%S) * (size_t)src->%S_len);\n"
        "%s    if (dest->%S == NULL) goto fail;\n",
        indent, field->name,
        indent, field->name,
        indent, field->name,
        indent, field->name, ctype, ctype, field->name,
        indent, field->name);

    if (field->type == FIELD_TYPE_SSTR ||
        field->type == FIELD_TYPE_STRUCT ||
        field->type == FIELD_TYPE_ONEOF) {
        sstr_printf_append(source,
            "%s    memset(dest->%S, 0, sizeof(%S) * (size_t)src->%S_len);\n"
            "%s    dest->%S_len = src->%S_len;\n"
            "%s    { int _i;\n"
            "%s    for (_i = 0; _i < src->%S_len; _i++) {\n",
            indent, field->name, ctype, field->name,
            indent, field->name, field->name,
            indent,
            indent, field->name);
        char dest_expr[256];
        char src_expr[256];
        snprintf(dest_expr, sizeof(dest_expr), "dest->%s[_i]", sstr_cstr(field->name));
        snprintf(src_expr, sizeof(src_expr), "src->%s[_i]", sstr_cstr(field->name));
        emit_copy_value(source, field->type, field->type_name, "        ",
                        dest_expr, src_expr);
        sstr_printf_append(source,
            "%s    } }\n",
            indent);
    } else {
        sstr_printf_append(source,
            "%s    memcpy(dest->%S, src->%S, sizeof(%S) * (size_t)src->%S_len);\n"
            "%s    dest->%S_len = src->%S_len;\n",
            indent, field->name, field->name, ctype, field->name,
            indent, field->name, field->name);
    }
    sstr_printf_append(source, "%s}\n", indent);
    sstr_free(ctype);
}

static void emit_copy_fixed_array(struct struct_field* field, sstr_t source,
                                  const char* indent) {
    if (field->type == FIELD_TYPE_SSTR ||
        field->type == FIELD_TYPE_STRUCT ||
        field->type == FIELD_TYPE_ONEOF) {
        sstr_printf_append(source,
            "%s{ int _i;\n"
            "%sfor (_i = 0; _i < %d; _i++) {\n",
            indent, indent, field->array_size);
        char dest_expr[256];
        char src_expr[256];
        snprintf(dest_expr, sizeof(dest_expr), "dest->%s[_i]", sstr_cstr(field->name));
        snprintf(src_expr, sizeof(src_expr), "src->%s[_i]", sstr_cstr(field->name));
        emit_copy_value(source, field->type, field->type_name, "    ",
                        dest_expr, src_expr);
        sstr_printf_append(source,
            "%s}\n"
            "%s}\n",
            indent, indent);
    } else {
        sstr_printf_append(source,
            "%smemcpy(dest->%S, src->%S, sizeof(dest->%S));\n",
            indent, field->name, field->name, field->name);
    }
}

static void emit_copy_field_body(struct struct_field* field, sstr_t source,
                                 const char* indent) {
    if (field->type == FIELD_TYPE_MAP) {
        if (field->is_array && field->array_size == 0) {
            emit_copy_dynamic_array(field, source, indent);
        } else {
            char dest_expr[256];
            char src_expr[256];
            snprintf(dest_expr, sizeof(dest_expr), "dest->%s", sstr_cstr(field->name));
            snprintf(src_expr, sizeof(src_expr), "src->%s", sstr_cstr(field->name));
            emit_copy_map_container(field, dest_expr, src_expr, indent, source);
        }
        return;
    }
    if (field->is_array && field->array_size > 0) {
        emit_copy_fixed_array(field, source, indent);
        return;
    }
    if (field->is_array) {
        emit_copy_dynamic_array(field, source, indent);
        return;
    }

    char dest_expr[256];
    char src_expr[256];
    snprintf(dest_expr, sizeof(dest_expr), "dest->%s", sstr_cstr(field->name));
    snprintf(src_expr, sizeof(src_expr), "src->%s", sstr_cstr(field->name));
    emit_copy_value(source, field->type, field->type_name, indent, dest_expr,
                    src_expr);
}

static void gen_code_struct_copy(struct struct_container* st, sstr_t source) {
    int can_fail = struct_copy_can_fail(st);
    sstr_printf_append(source,
        "int %S_copy(struct %S* dest, const struct %S* src) {\n"
        "    if (dest == NULL || src == NULL) {\n"
        "        return -1;\n"
        "    }\n"
        "    if (dest == src) {\n"
        "        return 0;\n"
        "    }\n"
        "    %S_clear(dest);\n",
        st->name, st->name, st->name, st->name);

    struct struct_field* field = st->fields;
    while (field) {
        if (field->is_optional || field->is_nullable) {
            sstr_printf_append(source,
                "    if (src->has_%S) {\n",
                field->name);
            emit_copy_field_body(field, source, "        ");
            sstr_printf_append(source,
                "        dest->has_%S = true;\n"
                "    }",
                field->name);
            if (field->has_default) {
                sstr_append_cstr(source, " else {\n");
                emit_field_default_assign(field, "dest", "        ", source, 1);
                sstr_append_cstr(source, "    }\n");
            } else {
                sstr_append_cstr(source, "\n");
            }
        } else {
            emit_copy_field_body(field, source, "    ");
        }
        field = field->next;
    }

    sstr_append_cstr(source, "    return 0;\n");
    if (can_fail) {
        sstr_printf_append(source,
            "fail:\n"
            "    %S_clear(dest);\n"
            "    return -1;\n",
            st->name);
    }
    sstr_append_cstr(source, "}\n\n");
}

static void gen_code_struct_move(struct struct_container* st, sstr_t source) {
    sstr_printf_append(source,
        "int %S_move(struct %S* dest, struct %S* src) {\n"
        "    if (dest == NULL || src == NULL) {\n"
        "        return -1;\n"
        "    }\n"
        "    if (dest == src) {\n"
        "        return 0;\n"
        "    }\n"
        "    %S_clear(dest);\n"
        "    memcpy(dest, src, sizeof(struct %S));\n"
        "    memset(src, 0, sizeof(struct %S));\n"
        "    return 0;\n"
        "}\n\n",
        st->name, st->name, st->name, st->name, st->name, st->name);
}

// =====================================================================
// oneof (tagged union) code generation
// =====================================================================

static void gen_oneof_header(struct oneof_container* oc, sstr_t header) {
    // Tag enum
    sstr_printf_append(header, "enum %S_tag {\n", oc->name);
    struct oneof_variant* v = oc->variants;
    while (v) {
        if (v->is_deprecated) {
            sstr_printf_append(header,
                "    %S_%S JGENC_DEPRECATED_ENUM(\"%S_%S is deprecated\") = %d",
                oc->name, v->name, oc->name, v->name, v->index);
        } else {
            sstr_printf_append(header, "    %S_%S = %d",
                               oc->name, v->name, v->index);
        }
        if (v->next) sstr_append_cstr(header, ",");
        sstr_append_cstr(header, "\n");
        v = v->next;
    }
    sstr_append_cstr(header, "};\n\n");

    // Union struct
    sstr_printf_append(header, "struct %S {\n", oc->name);
    sstr_printf_append(header, "    enum %S_tag tag;\n", oc->name);
    sstr_append_cstr(header, "    union {\n");
    v = oc->variants;
    while (v) {
        if (v->is_deprecated) {
            sstr_printf_append(header,
                "        JGENC_DEPRECATED(\"%S is deprecated\") struct %S %S;\n",
                v->name, v->struct_type_name, v->name);
        } else {
            sstr_printf_append(header, "        struct %S %S;\n",
                               v->struct_type_name, v->name);
        }
        v = v->next;
    }
    sstr_append_cstr(header, "    } value;\n");
    sstr_append_cstr(header, "};\n\n");

    // Function declarations
    sstr_printf_append(header, "void %S_init(struct %S* obj);\n", oc->name, oc->name);
    sstr_printf_append(header, "void %S_clear(struct %S* obj);\n", oc->name, oc->name);
    sstr_printf_append(header,
        "int %S_copy(struct %S* dest, const struct %S* src);\n",
        oc->name, oc->name, oc->name);
    sstr_printf_append(header,
        "int %S_move(struct %S* dest, struct %S* src);\n",
        oc->name, oc->name, oc->name);
    sstr_printf_append(header,
        "int json_marshal_indent_%S(struct %S* obj, int indent, int curindent, sstr_t out);\n",
        oc->name, oc->name);
    sstr_printf_append(header,
        "int json_unmarshal_%S(sstr_t in, struct %S* obj);\n",
        oc->name, oc->name);
    sstr_printf_append(header,
        "int json_marshal_array_indent_%S(struct %S* obj, int len, int indent, int curindent, sstr_t out);\n",
        oc->name, oc->name);
    sstr_printf_append(header,
        "int json_unmarshal_array_%S(sstr_t in, struct %S** obj, int* len);\n",
        oc->name, oc->name);
    // Convenience macros
    sstr_printf_append(header,
        "#define json_marshal_%S(obj, out) json_marshal_indent_%S(obj, 0, 0, out)\n",
        oc->name, oc->name);
    sstr_printf_append(header,
        "#define json_marshal_array_%S(obj, len, out) json_marshal_array_indent_%S(obj, len, 0, 0, out)\n\n",
        oc->name, oc->name);
}

static void gen_oneof_tag_strings(struct oneof_container* oc, sstr_t source) {
    // Tag name strings (used as variant_names by the runtime)
    sstr_printf_append(source, "static const char* %S_tag_strings[] JGENC_UNUSED = {", oc->name);
    struct oneof_variant* v = oc->variants;
    int first = 1;
    while (v) {
        if (!first) sstr_append_cstr(source, ", ");
        sstr_printf_append(source, "\"%S\"", v->name);
        first = 0;
        v = v->next;
    }
    if (first) {
        sstr_append_cstr(source, "NULL");
    }
    sstr_append_cstr(source, "};\n");
    sstr_printf_append(source, "static const int %S_tag_count JGENC_UNUSED = %d;\n",
                       oc->name, oc->count);

    // Variant struct name strings (used by runtime for dispatch)
    sstr_printf_append(source, "static const char* %S_variant_structs[] JGENC_UNUSED = {", oc->name);
    v = oc->variants;
    first = 1;
    while (v) {
        if (!first) sstr_append_cstr(source, ", ");
        sstr_printf_append(source, "\"%S\"", v->struct_type_name);
        first = 0;
        v = v->next;
    }
    if (first) {
        sstr_append_cstr(source, "NULL");
    }
    sstr_append_cstr(source, "};\n\n");
}

static void gen_oneof_init(struct oneof_container* oc, sstr_t source) {
    sstr_printf_append(source,
        "void %S_init(struct %S* obj) {\n"
        "    memset(obj, 0, sizeof(struct %S));\n",
        oc->name, oc->name, oc->name);
    if (oc->variants) {
        sstr_printf_append(source,
            "    %S_init(&obj->value.%S);\n",
            oc->variants->struct_type_name, oc->variants->name);
    }
    sstr_append_cstr(source, "}\n\n");
}

static void gen_oneof_clear(struct oneof_container* oc, sstr_t source) {
    sstr_printf_append(source,
        "void %S_clear(struct %S* obj) {\n"
        "    switch (obj->tag) {\n",
        oc->name, oc->name);
    struct oneof_variant* v = oc->variants;
    while (v) {
        sstr_printf_append(source,
            "        case %S_%S: %S_clear(&obj->value.%S); break;\n",
            oc->name, v->name, v->struct_type_name, v->name);
        v = v->next;
    }
    sstr_printf_append(source,
        "    }\n"
        "    memset(obj, 0, sizeof(struct %S));\n"
        "}\n\n",
        oc->name);
}

static void gen_oneof_copy(struct oneof_container* oc, sstr_t source) {
    sstr_printf_append(source,
        "int %S_copy(struct %S* dest, const struct %S* src) {\n"
        "    if (dest == NULL || src == NULL) {\n"
        "        return -1;\n"
        "    }\n"
        "    if (dest == src) {\n"
        "        return 0;\n"
        "    }\n"
        "    %S_clear(dest);\n"
        "    dest->tag = src->tag;\n"
        "    switch (src->tag) {\n",
        oc->name, oc->name, oc->name, oc->name);
    struct oneof_variant* v = oc->variants;
    while (v) {
        sstr_printf_append(source,
            "        case %S_%S:\n"
            "            if (%S_copy(&dest->value.%S, &src->value.%S) != 0) goto fail;\n"
            "            break;\n",
            oc->name, v->name,
            v->struct_type_name, v->name, v->name);
        v = v->next;
    }
    sstr_append_cstr(source,
        "        default:\n"
        "            goto fail;\n"
        "    }\n"
        "    return 0;\n"
        "fail:\n");
    sstr_printf_append(source,
        "    %S_clear(dest);\n"
        "    return -1;\n"
        "}\n\n",
        oc->name);
}

static void gen_oneof_move(struct oneof_container* oc, sstr_t source) {
    sstr_printf_append(source,
        "int %S_move(struct %S* dest, struct %S* src) {\n"
        "    if (dest == NULL || src == NULL) {\n"
        "        return -1;\n"
        "    }\n"
        "    if (dest == src) {\n"
        "        return 0;\n"
        "    }\n"
        "    %S_clear(dest);\n"
        "    memcpy(dest, src, sizeof(struct %S));\n"
        "    memset(src, 0, sizeof(struct %S));\n"
        "    return 0;\n"
        "}\n\n",
        oc->name, oc->name, oc->name, oc->name, oc->name, oc->name);
}

static void gen_oneof_marshal(struct oneof_container* oc, sstr_t source) {
    sstr_printf_append(source,
        "int json_marshal_indent_%S(struct %S* obj, int indent, "
        "int curindent, sstr_t out) {\n",
        oc->name, oc->name);
    sstr_printf_append(source,
        "    if ((int)obj->tag < 0 || (int)obj->tag >= %S_tag_count) {\n"
        "        return -1;\n"
        "    }\n"
        "    if (indent < 0) indent = 0;\n"
        "    if (curindent < 0) curindent = 0;\n"
        "    if (indent && sstr_length(out) && "
        "sstr_cstr(out)[sstr_length(out)-1] != ':') {\n"
        "        sstr_append_indent(out, curindent);\n"
        "    }\n"
        "    sstr_append_of(out, \"{\", 1);\n"
        "    sstr_append_of_if(out, \"\\n\", 1, indent);\n"
        "    curindent += indent;\n",
        oc->name);

    // Marshal tag field
    sstr_append_cstr(source, "    sstr_append_indent(out, curindent);\n");
    emit_json_key_append(source, "    ", oc->tag_field, 0);
    sstr_append_cstr(source, "    sstr_append_of(out, \"\\\"\", 1);\n");
    sstr_printf_append(source,
        "    sstr_append_cstr(out, %S_tag_strings[(int)obj->tag]);\n",
        oc->name);
    sstr_append_cstr(source, "    sstr_append_of(out, \"\\\"\", 1);\n");

    // Marshal variant fields via temp buffer using parent indent level
    sstr_append_cstr(source,
        "    {\n"
        "    int _vcur = curindent - indent;\n"
        "    if (_vcur < 0) _vcur = 0;\n"
        "    switch (obj->tag) {\n");
    struct oneof_variant* v = oc->variants;
    while (v) {
        sstr_printf_append(source,
            "        case %S_%S: {\n"
            "            sstr_t _tmp = sstr_new();\n"
            "            json_marshal_indent_%S(&obj->value.%S, indent, _vcur, _tmp);\n"
            "            if (sstr_length(_tmp) >= 2) {\n"
            "                const char* _s = sstr_cstr(_tmp);\n"
            "                size_t _tlen = sstr_length(_tmp);\n"
            "                size_t _start = 0, _end = _tlen - 1;\n"
            "                while (_start < _tlen && _s[_start] != '{') _start++;\n"
            "                while (_end > _start && _s[_end] != '}') _end--;\n"
            "                _start++;\n"
            "                while (_end > _start && _s[_end - 1] == ' ') _end--;\n"
            "                if (_end > _start && _s[_end - 1] == '\\n') _end--;\n"
            "                int _has_content = 0;\n"
            "                { size_t _ci;\n"
            "                for (_ci = _start; _ci < _end; _ci++) {\n"
            "                    char _cc = _s[_ci];\n"
            "                    if (_cc != ' ' && _cc != '\\t' && _cc != '\\r' && _cc != '\\n') {\n"
            "                        _has_content = 1;\n"
            "                        break;\n"
            "                    }\n"
            "                } }\n"
            "                if (_has_content) {\n"
            "                    sstr_append_of(out, \",\", 1);\n"
            "                    sstr_append_of(out, _s + _start, _end - _start);\n"
            "                }\n"
            "            }\n"
            "            sstr_free(_tmp);\n"
            "            break;\n"
            "        }\n",
            oc->name, v->name,
            v->struct_type_name, v->name);
        v = v->next;
    }
    sstr_append_cstr(source, "    }\n    }\n");

    // Close
    sstr_append_cstr(source,
        "    sstr_append_of_if(out, \"\\n\", 1, indent);\n"
        "    curindent -= indent;\n"
        "    sstr_append_indent(out, curindent);\n"
        "    sstr_append_of(out, \"}\", 1);\n"
        "    return 0;\n}\n\n");
}

static void gen_oneof_unmarshal(struct oneof_container* oc, sstr_t source) {
    sstr_printf_append(source,
        "int json_unmarshal_%S(sstr_t in, struct %S* obj) {\n"
        "    %S_clear(obj);\n"
        "    int _matched = -1;\n"
        "    struct json_pos pos;\n"
        "    pos.col = 0; pos.line = 0; pos.offset = 0;\n"
        "    sstr_t txt = sstr_new();\n"
        "    int tk;\n",
        oc->name, oc->name, oc->name);

    // Phase 1: scan for tag field
    sstr_append_cstr(source,
        "    tk = json_next_token(in, &pos, txt);\n"
        "    if (tk != JSON_TOKEN_LEFT_BRACE) { sstr_free(txt); return -1; }\n"
        "    int _expect_comma = 0;\n"
        "    while (1) {\n"
        "        tk = json_next_token(in, &pos, txt);\n"
        "        if (tk == JSON_TOKEN_RIGHT_BRACE) break;\n"
        "        if (tk == JSON_TOKEN_EOF || tk == JSON_ERROR) { sstr_free(txt); return -1; }\n"
        "        if (_expect_comma) {\n"
        "            if (tk != JSON_TOKEN_COMMA) { sstr_free(txt); return -1; }\n"
        "            tk = json_next_token(in, &pos, txt);\n"
        "            if (tk == JSON_TOKEN_RIGHT_BRACE || tk == JSON_TOKEN_EOF || tk == JSON_ERROR) {\n"
        "                sstr_free(txt); return -1;\n"
        "            }\n"
        "        }\n"
        "        if (tk != JSON_TOKEN_STRING) { sstr_free(txt); return -1; }\n"
        "        int _is_tag = (strcmp(sstr_cstr(txt), \"");
    append_c_escaped(source, oc->tag_field);
    sstr_append_cstr(source,
        "\") == 0);\n"
        "        tk = json_next_token(in, &pos, txt);\n"
        "        if (tk != JSON_TOKEN_COLON) { sstr_free(txt); return -1; }\n"
        "        if (_is_tag) {\n"
        "            tk = json_next_token(in, &pos, txt);\n"
        "            if (tk != JSON_TOKEN_STRING) { sstr_free(txt); return -1; }\n");
    sstr_printf_append(source,
        "            { int _i;\n"
        "            for (_i = 0; _i < %S_tag_count; _i++) {\n"
        "                if (strcmp(sstr_cstr(txt), %S_tag_strings[_i]) == 0) {\n"
        "                    _matched = _i;\n"
        "                    break;\n"
        "                }\n"
        "            } }\n"
        "            break;\n"
        "        } else {\n"
        "            if (json_unmarshal_ignore_value(in, &pos, txt) != 0) {\n"
        "                sstr_free(txt); return -1;\n"
        "            }\n"
        "            _expect_comma = 1;\n"
        "        }\n"
        "    }\n"
        "    sstr_free(txt);\n"
        "    if (_matched < 0) return -1;\n"
        "    obj->tag = (enum %S_tag)_matched;\n",
        oc->name, oc->name, oc->name);

    // Phase 2: init matched variant (applies defaults) then unmarshal
    sstr_append_cstr(source, "    switch (obj->tag) {\n");
    struct oneof_variant* v = oc->variants;
    while (v) {
        sstr_printf_append(source,
            "        case %S_%S: {\n"
            "            %S_init(&obj->value.%S);\n"
            "            int _r = json_unmarshal_%S(in, (struct %S*)&obj->value.%S);\n"
            "            if (_r != 0) { %S_clear(obj); return _r; }\n"
            "            return 0;\n"
            "        }\n",
            oc->name, v->name,
            v->struct_type_name, v->name,
            v->struct_type_name, v->struct_type_name, v->name,
            oc->name);
        v = v->next;
    }
    sstr_append_cstr(source,
        "        default: return -1;\n"
        "    }\n"
        "}\n\n");
}

static void gen_oneof_unmarshal_array(struct oneof_container* oc, sstr_t source) {
    sstr_printf_append(source,
        "int json_unmarshal_array_%S(sstr_t in, struct %S** obj, int* len) {\n",
        oc->name, oc->name);
    sstr_append_cstr(source,
        "    *len = 0;\n"
        "    *obj = NULL;\n"
        "    struct json_pos pos;\n"
        "    pos.col = 0; pos.line = 0; pos.offset = 0;\n"
        "    sstr_t txt = sstr_new();\n"
        "    int tk;\n"
        "    tk = json_next_token(in, &pos, txt);\n"
        "    if (tk != JSON_TOKEN_LEFT_BRACKET) { sstr_free(txt); return -1; }\n"
        "    int _cap = 0;\n"
        "    int _expect_comma = 0;\n"
        "    while (1) {\n"
        "        struct json_pos save = pos;\n"
        "        tk = json_next_token(in, &pos, txt);\n"
        "        if (tk == JSON_TOKEN_RIGHT_BRACKET) break;\n"
        "        if (tk == JSON_TOKEN_EOF || tk == JSON_ERROR) goto fail;\n"
        "        if (_expect_comma) {\n"
        "            if (tk != JSON_TOKEN_COMMA) goto fail;\n"
        "            save = pos;\n"
        "            tk = json_next_token(in, &pos, txt);\n"
        "            if (tk != JSON_TOKEN_LEFT_BRACE) goto fail;\n"
        "        } else {\n"
        "            if (tk != JSON_TOKEN_LEFT_BRACE) goto fail;\n"
        "        }\n"
        "        pos = save;\n"
        "        long _elem_start = pos.offset;\n"
        "        if (json_unmarshal_ignore_value(in, &pos, txt) != 0) goto fail;\n"
        "        long _elem_end = pos.offset;\n"
        "        if (*len >= _cap) {\n"
        "            _cap = _cap ? _cap * 2 : 4;\n");
    sstr_printf_append(source,
        "            struct %S* _new_obj = (struct %S*)JGENC_REALLOC(*obj, sizeof(struct %S) * (size_t)_cap);\n"
        "            if (_new_obj == NULL) goto fail;\n"
        "            *obj = _new_obj;\n",
        oc->name, oc->name, oc->name);
    sstr_append_cstr(source,
        "        }\n"
        "        sstr_t _elem = sstr_of(sstr_cstr(in) + _elem_start, (size_t)(_elem_end - _elem_start));\n");
    sstr_printf_append(source,
        "        memset(&(*obj)[*len], 0, sizeof(struct %S));\n"
        "        int _r = json_unmarshal_%S(_elem, &(*obj)[*len]);\n",
        oc->name, oc->name);
    sstr_append_cstr(source,
        "        sstr_free(_elem);\n"
        "        if (_r != 0) goto fail;\n"
        "        (*len)++;\n"
        "        _expect_comma = 1;\n"
        "    }\n"
        "    if (json_check_trailing_eof(in, &pos, txt) != 0) goto fail;\n"
        "    sstr_free(txt);\n"
        "    return 0;\n"
        "fail:\n");
    sstr_printf_append(source,
        "    { int _k;\n"
        "    for (_k = 0; _k < *len; _k++) {\n"
        "        %S_clear(&(*obj)[_k]);\n"
        "    } }\n"
        "    JGENC_FREE(*obj);\n"
        "    *obj = NULL;\n"
        "    *len = 0;\n"
        "    sstr_free(txt);\n"
        "    return -1;\n"
        "}\n\n",
        oc->name);
}

static void gen_oneof_marshal_array(struct oneof_container* oc, sstr_t source) {
    sstr_printf_append(source,
        "int json_marshal_array_indent_%S(struct %S* obj, int len, "
        "int indent, int curindent, sstr_t out) {\n",
        oc->name, oc->name);
    sstr_append_cstr(source,
        "    int i;\n"
        "    if (indent < 0) indent = 0;\n"
        "    if (curindent < 0) curindent = 0;\n"
        "    sstr_append_of(out, \"[\", 1);\n"
        "    sstr_append_of_if(out, \"\\n\", 1, indent);\n"
        "    curindent += indent;\n"
        "    for (i = 0; i < len; i++) {\n");
    sstr_printf_append(source,
        "        json_marshal_indent_%S(&obj[i], indent, curindent, out);\n",
        oc->name);
    sstr_append_cstr(source,
        "        if (i < len - 1) sstr_append_of(out, \",\", 1);\n"
        "        sstr_append_of_if(out, \"\\n\", 1, indent);\n"
        "    }\n"
        "    curindent -= indent;\n"
        "    sstr_append_indent(out, curindent);\n"
        "    sstr_append_of(out, \"]\", 1);\n"
        "    return 0;\n}\n\n");
}

static void gen_code_oneof(struct oneof_container* oc, sstr_t source, sstr_t header) {
    gen_oneof_header(oc, header);
    // tag_strings already generated early by gen_oneof_statics
    gen_oneof_init(oc, source);
    gen_oneof_clear(oc, source);
    gen_oneof_copy(oc, source);
    gen_oneof_move(oc, source);
    gen_oneof_marshal(oc, source);
    gen_oneof_unmarshal(oc, source);
    gen_oneof_unmarshal_array(oc, source);
    gen_oneof_marshal_array(oc, source);
}

// generate the struct codes
static void gen_code_struct(struct struct_container* st, sstr_t source,
                            sstr_t header) {
    // type definitions and function declares.
    gen_code_struct_header(st, header);
    gen_code_struct_selective_unmarshal_header(st, header);
    gen_code_struct_unmarshal_selected_deep_header(st, header);
    // XXX_init()
    gen_code_struct_init(st, source);
    // XXX_clear()
    gen_code_struct_clear(st, source);
    // XXX_copy()
    gen_code_struct_copy(st, source);
    // XXX_move()
    gen_code_struct_move(st, source);
    // json_marshal_XXX()
    gen_code_struct_marshal_struct(st, source);
    // json_unmarshal_XXX()
    gen_code_struct_unmarshal_struct(st, source);
    // json_unmarshal_selected_XXX()
    gen_code_struct_unmarshal_selected_struct(st, source);
    // json_unmarshal_selected_XXX_deep()
    gen_code_struct_unmarshal_selected_deep_struct(st, source);
    // json_unmarshal_array_XXX()
    gen_code_struct_unmarshal_array_struct(st, source);
    // json_marshal_array_XXX()
    gen_code_struct_marshal_array(st, source);
}

// Generate oneof static data (tag strings, variant struct names) early,
// before the offset map, so offset entries can reference them.
static void gen_oneof_statics_fn(void* key, void* value, void* ptr) {
    (void)key;
    struct oneof_container* oc = (struct oneof_container*)value;
    sstr_t source = (sstr_t)ptr;
    gen_oneof_tag_strings(oc, source);
}

static void gen_oneof_statics(struct hash_map* oneof_map, sstr_t source) {
    hash_map_for_each(oneof_map, gen_oneof_statics_fn, source);
}

static void count_fields_fd(void* key, void* value, void* ptr) {
    (void)key;
    struct struct_container* st = (struct struct_container*)value;
    int* count = (int*)ptr;
    struct struct_field* field = st->fields;
    while (field) {
        if (field->type == FIELD_TYPE_MAP && field->is_array && field->array_size == 0) {
            // map arrays have an extra _len field
            (*count)++;
        } else if (field->is_array && field->array_size == 0) {
            // dynamic arrays have an extra _len field
            (*count)++;
        }
        (*count)++;
        field = field->next;
    }
}

struct gen_fields_list_fn_param {
    sstr_t source;
    sstr_t header;
    struct hash_map* oneof_map;
    int hash_size;
    int* hash_arr;
    int f_cnt;
};

static void gen_hash_arr(sstr_t struct_name, sstr_t field_name,
                         struct gen_fields_list_fn_param* param) {
    // gen field hash
    unsigned int hash_r = hash_2s(struct_name, field_name);
    int hash_i = hash_r % param->hash_size;
    while (param->hash_arr[hash_i] != -1) {
        hash_i++;
        if (hash_i >= param->hash_size) {
            hash_i = 0;
        }
    }
    param->hash_arr[hash_i] = param->f_cnt++;
}

static void gen_struct_init_wrappers_fn(void* key, void* value, void* ptr) {
    (void)key;
    struct struct_container* st = (struct struct_container*)value;
    sstr_t source = (sstr_t)ptr;
    sstr_printf_append(source,
        "static void _jgenc_init_%S(void* p) { %S_init((struct %S*)p); }\n",
        st->name, st->name, st->name);
}

static void gen_fields_list_fn(void* key, void* value, void* ptr) {
    (void)key;
    struct struct_container* st = (struct struct_container*)value;
    struct gen_fields_list_fn_param* param =
        (struct gen_fields_list_fn_param*)ptr;
    struct struct_field* field = st->fields;
    int field_index = 0;

    sstr_printf_append(param->source,
                       "    {0, sizeof(struct %S), %d, \"\", \"\", \"%S\", 0"
                       ", NULL, 0, 0, 0, 0, 0, 0, -1, NULL, NULL, 0, 0, -1, &_jgenc_init_%S},\n",
                       st->name, FIELD_TYPE_STRUCT, st->name, st->name);
    sstr_t empty_s = sstr_new();
    gen_hash_arr(st->name, empty_s, param);
    sstr_free(empty_s);

    while (field) {
        sstr_t esc_key = sstr_new();
        append_c_escaped(esc_key, JSON_KEY(field));
        // field list
        if (field->type == FIELD_TYPE_MAP) {
            const char* sfx = map_suffix(field);
            const char* enum_strings_expr = "NULL";
            const char* enum_count_expr = "0";
            sstr_t es_buf = NULL;
            sstr_t ec_buf = NULL;
            struct oneof_container* map_oc = NULL;
            if (field->map_value_type == FIELD_TYPE_ENUM) {
                es_buf = sstr_dup(field->map_value_type_name);
                sstr_append_cstr(es_buf, "_enum_strings");
                enum_strings_expr = sstr_cstr(es_buf);
                ec_buf = sstr_dup(field->map_value_type_name);
                sstr_append_cstr(ec_buf, "_enum_count");
                enum_count_expr = sstr_cstr(ec_buf);
            } else if (field->map_value_type == FIELD_TYPE_ONEOF) {
                void* oc_val = NULL;
                if (param->oneof_map &&
                    hash_map_find(param->oneof_map, field->map_value_type_name, &oc_val) == HASH_MAP_OK) {
                    map_oc = (struct oneof_container*)oc_val;
                }
                es_buf = sstr_dup(field->map_value_type_name);
                sstr_append_cstr(es_buf, "_tag_strings");
                enum_strings_expr = sstr_cstr(es_buf);
                ec_buf = sstr_dup(field->map_value_type_name);
                sstr_append_cstr(ec_buf, "_tag_count");
                enum_count_expr = sstr_cstr(ec_buf);
            }
            int map_is_arr = (field->is_array && field->array_size == 0) ? 1 : 0;
            sstr_printf_append(param->source,
                "    {offsetof(struct %S, %S), sizeof(struct json_map_%s), "
                "%d, \"%S\", \"%S\", \"%S\", %d, %s, %s, 0, %d, "
                "sizeof(struct json_map_entry_%s), "
                "(int)offsetof(struct json_map_entry_%s, value)",
                st->name, field->name, sfx,
                FIELD_TYPE_MAP, field->map_value_type_name,
                esc_key, st->name, map_is_arr,
                enum_strings_expr, enum_count_expr,
                field->map_value_type, sfx, sfx);
            if (field->is_optional || field->is_nullable) {
                sstr_printf_append(
                    param->source,
                    ", %d, offsetof(struct %S, has_%S)",
                    field->is_nullable, st->name, field->name);
            } else {
                sstr_append_cstr(param->source, ", 0, -1");
            }
            if (map_oc) {
                sstr_t esc_tag = sstr_new();
                append_c_escaped(esc_tag, map_oc->tag_field);
                sstr_printf_append(param->source,
                    ", \"%S\", %S_variant_structs, "
                    "(int)offsetof(struct %S, tag), "
                    "(int)offsetof(struct %S, value), %d, NULL},\n",
                    esc_tag, field->map_value_type_name,
                    field->map_value_type_name, field->map_value_type_name,
                    field_index);
                sstr_free(esc_tag);
            } else {
                sstr_printf_append(
                    param->source,
                    ", NULL, NULL, 0, 0, %d, NULL},\n", field_index);
            }
            gen_hash_arr(st->name, JSON_KEY(field), param);
            if (map_is_arr) {
                // _len field
                sstr_printf_append(param->source,
                    "    {offsetof(struct %S, %S_len), sizeof(int), "
                    "%d, \"int\", \"%S_len\", \"%S\", 0, NULL, 0, 0, 0, 0, 0, "
                    "0, -1, NULL, NULL, 0, 0, -1, NULL},\n",
                    st->name, field->name, FIELD_TYPE_INT,
                    esc_key, st->name);
                sstr_t tmp = sstr_dup(JSON_KEY(field));
                sstr_append_cstr(tmp, "_len");
                gen_hash_arr(st->name, tmp, param);
                sstr_free(tmp);
            }
            if (es_buf) sstr_free(es_buf);
            if (ec_buf) sstr_free(ec_buf);
        } else if (field->type == FIELD_TYPE_STRUCT) {
            sstr_printf_append(param->source,
                               "    {offsetof(struct %S, %S), sizeof(struct "
                               "%S), %d, \"%S\", \"%S\", "
                               "\"%S\", %d, NULL, 0, %d, 0, 0, 0",
                               st->name, field->name, field->type_name,
                               field->type, field->type_name, esc_key,
                               st->name, field->is_array, field->array_size);
            if (field->is_optional || field->is_nullable) {
                sstr_printf_append(
                    param->source,
                    ", %d, offsetof(struct %S, has_%S), NULL, NULL, 0, 0, "
                    "%d, NULL},\n",
                    field->is_nullable, st->name, field->name, field_index);
            } else {
                sstr_printf_append(param->source,
                                   ", 0, -1, NULL, NULL, 0, 0, %d, NULL},\n",
                                   field_index);
            }
            gen_hash_arr(st->name, JSON_KEY(field), param);
        } else if (field->type == FIELD_TYPE_ONEOF) {
            // Look up the oneof container to get tag_field info
            void* oc_val = NULL;
            struct oneof_container* oc = NULL;
            if (param->oneof_map &&
                hash_map_find(param->oneof_map, field->type_name, &oc_val) == HASH_MAP_OK) {
                oc = (struct oneof_container*)oc_val;
            }
            sstr_printf_append(param->source,
                               "    {offsetof(struct %S, %S), sizeof(struct "
                               "%S), %d, \"%S\", \"%S\", "
                               "\"%S\", %d, %S_tag_strings, %S_tag_count, %d, 0, 0, 0",
                               st->name, field->name, field->type_name,
                               field->type, field->type_name, esc_key,
                               st->name, field->is_array,
                               field->type_name, field->type_name,
                               field->array_size);
            if (field->is_optional || field->is_nullable) {
                sstr_printf_append(param->source, ", %d, offsetof(struct %S, has_%S)",
                                   field->is_nullable, st->name, field->name);
            } else {
                sstr_append_cstr(param->source, ", 0, -1");
            }
            // oneof-specific fields
            if (oc) {
                sstr_t esc_tag = sstr_new();
                append_c_escaped(esc_tag, oc->tag_field);
                sstr_printf_append(param->source,
                    ", \"%S\", %S_variant_structs"
                    ", (int)offsetof(struct %S, tag)"
                    ", (int)offsetof(struct %S, value), %d, NULL},\n",
                    esc_tag, field->type_name,
                    field->type_name, field->type_name, field_index);
                sstr_free(esc_tag);
            } else {
                sstr_printf_append(param->source,
                                   ", NULL, NULL, 0, 0, %d, NULL},\n", field_index);
            }
            gen_hash_arr(st->name, JSON_KEY(field), param);
        } else if (field->type == FIELD_TYPE_ENUM) {
            sstr_printf_append(
                param->source,
                "    {offsetof(struct %S, %S), sizeof(int), %d, \"%S\", \"%S\", "
                "\"%S\", %d, %S_enum_strings, %S_enum_count, %d, 0, 0, 0",
                st->name, field->name, field->type,
                field->type_name, esc_key,
                st->name, field->is_array,
                field->type_name, field->type_name, field->array_size);
            if (field->is_optional || field->is_nullable) {
                sstr_printf_append(
                    param->source,
                    ", %d, offsetof(struct %S, has_%S), NULL, NULL, 0, 0, "
                    "%d, NULL},\n",
                    field->is_nullable, st->name, field->name, field_index);
            } else {
                sstr_printf_append(param->source,
                                   ", 0, -1, NULL, NULL, 0, 0, %d, NULL},\n",
                                   field_index);
            }
            gen_hash_arr(st->name, JSON_KEY(field), param);
        } else {
            sstr_printf_append(
                param->source,
                "    {offsetof(struct %S, %S), sizeof(%S), %d, \"%S\", \"%S\", "
                "\"%S\", %d, NULL, 0, %d, 0, 0, 0",
                st->name, field->name, field->type_name, field->type,
                field->type_name, esc_key, st->name, field->is_array,
                field->array_size);
            if (field->is_optional || field->is_nullable) {
                sstr_printf_append(
                    param->source,
                    ", %d, offsetof(struct %S, has_%S), NULL, NULL, 0, 0, "
                    "%d, NULL},\n",
                    field->is_nullable, st->name, field->name, field_index);
            } else {
                sstr_printf_append(param->source,
                                   ", 0, -1, NULL, NULL, 0, 0, %d, NULL},\n",
                                   field_index);
            }
            gen_hash_arr(st->name, JSON_KEY(field), param);
        }
        if (field->type != FIELD_TYPE_MAP && field->is_array && field->array_size == 0) {
            // dynamic array: generate _len field entry
            sstr_printf_append(param->source, "    {offsetof(struct %S, %S_len), sizeof(int), "
                               "%d, \"int\", \"%S_len\", "
                               "\"%S\", %d, NULL, 0, 0, 0, 0, 0, 0, -1, NULL, NULL, 0, 0, -1, NULL},\n",
                               st->name, field->name, FIELD_TYPE_INT,
                               esc_key, st->name, 0);
            sstr_t tmp = sstr_dup(JSON_KEY(field));
            sstr_append_cstr(tmp, "_len");
            gen_hash_arr(st->name, tmp, param);
            sstr_free(tmp);
        }

        sstr_free(esc_key);
        field_index++;
        field = field->next;
    }
}

// generate enum type definition and constants for each enum in the header
static void gen_enum_header_fn(void* key, void* value, void* ptr) {
    (void)key;
    struct enum_container* ec = (struct enum_container*)value;
    sstr_t header = (sstr_t)ptr;

    // Generate C enum type
    sstr_printf_append(header, "enum %S {\n", ec->name);
    struct enum_value* v = ec->values;
    if (v == NULL) {
        sstr_printf_append(header, "    %S__EMPTY = 0\n", ec->name);
    }
    while (v) {
        if (v->is_deprecated) {
            sstr_printf_append(header,
                "    %S_%S JGENC_DEPRECATED_ENUM(\"%S_%S is deprecated\") = %d",
                ec->name, v->name, ec->name, v->name, v->index);
        } else {
            sstr_printf_append(header, "    %S_%S = %d",
                               ec->name, v->name, v->index);
        }
        if (v->next) {
            sstr_append_cstr(header, ",");
        }
        sstr_append_cstr(header, "\n");
        v = v->next;
    }
    sstr_append_cstr(header, "};\n\n");
}

static void gen_enum_headers(struct hash_map* enum_map, sstr_t header) {
    hash_map_for_each(enum_map, gen_enum_header_fn, header);
}

// generate enum string arrays for each enum
static void gen_enum_string_fn(void* key, void* value, void* ptr) {
    (void)key;
    struct enum_container* ec = (struct enum_container*)value;
    sstr_t source = (sstr_t)ptr;

    sstr_printf_append(source, "static const char* %S_enum_strings[] JGENC_UNUSED = {",
                       ec->name);
    struct enum_value* v = ec->values;
    int first = 1;
    while (v) {
        if (!first) {
            sstr_append_cstr(source, ", ");
        }
        sstr_printf_append(source, "\"%S\"", v->name);
        first = 0;
        v = v->next;
    }
    if (first) {
        sstr_append_cstr(source, "NULL");
    }
    sstr_append_cstr(source, "};\n");
    sstr_printf_append(source, "static const int %S_enum_count JGENC_UNUSED = %d;\n\n",
                       ec->name, ec->count);
}

static void gen_enum_strings(struct hash_map* enum_map, sstr_t source) {
    hash_map_for_each(enum_map, gen_enum_string_fn, source);
}

static void gen_code_offset_map(struct hash_map* struct_map,
                                struct hash_map* oneof_map,
                                sstr_t source, sstr_t header) {
    hash_map_for_each(struct_map, gen_struct_init_wrappers_fn, source);
    sstr_append_cstr(source, "\n");

    int total_fields = 0;
    hash_map_for_each(struct_map, count_fields_fd, &total_fields);
    sstr_printf_append(source, "#define JSON_FIELD_OFFSET_ITEM_SIZE %d\n",
                       total_fields + struct_map->size + 1);
    sstr_append_cstr(source,
                     "struct json_field_offset_item {\n"
                     "    int offset;\n"
                     "    int type_size;\n"
                     "    int field_type;\n"
                     "    const char* field_type_name;\n"
                     "    const char* field_name;\n"
                     "    const char* struct_name;\n"
                     "    int is_array;\n"
                     "    const char** enum_strings;\n"
                     "    int enum_count;\n"
                     "    int array_size;\n"
                     "    int map_value_type;\n"
                     "    int map_entry_size;\n"
                     "    int map_value_offset;\n"
                     "    int is_nullable;\n"
                     "    int has_field_offset;\n"
                     "    const char* oneof_tag_field;\n"
                     "    const char** oneof_variant_structs;\n"
                     "    int oneof_tag_offset;\n"
                     "    int oneof_value_offset;\n"
                     "    int field_index;\n"
                     "    void (*init_fn)(void*);\n"
                     "};\n\n");
    sstr_printf_append(
        source,
        "struct json_field_offset_item "
        "json_field_offset_item[JSON_FIELD_OFFSET_ITEM_SIZE] = {\n");

    struct gen_fields_list_fn_param param;
    param.header = header;
    param.source = source;
    param.oneof_map = oneof_map;
    param.hash_size = (total_fields + struct_map->size) * 2 + 1;
    param.f_cnt = 0;
    param.hash_arr = (int*)malloc(sizeof(int) * (size_t)param.hash_size);
    memset(param.hash_arr, -1, sizeof(int) * (size_t)param.hash_size);
    hash_map_for_each(struct_map, gen_fields_list_fn, &param);
    sstr_append_cstr(source, "    {0, 0, 0, NULL, NULL, NULL, 0, NULL, 0, 0, 0, 0, 0, 0, -1, NULL, NULL, 0, 0, -1, NULL}};\n");

    sstr_printf_append(
        source, "int json_entry_hash_size = %d;\nint json_entry_hash[%d] = {",
        param.hash_size, param.hash_size);
    for (int i = 0; i < param.hash_size; i++) {
        char tmp_str[32];
        snprintf(tmp_str, sizeof(tmp_str), i == 0 ? "%d" : ", %d",
                 param.hash_arr[i]);
        sstr_append_cstr(source, tmp_str);
    }
    sstr_append_cstr(source, "};\n");
    free(param.hash_arr);
}

static void dummy_free(void* ptr) { (void)ptr; }

struct do_each_struct_gen_code_param {
    struct hash_map* dependency_map;
    sstr_t source;
    sstr_t header;
};

// generate code for each struct
static void do_each_struct_gen_code(void* key, void* value, void* ptr) {
    sstr_t k = (sstr_t)key;
    struct struct_container* v = (struct struct_container*)value;
    struct do_each_struct_gen_code_param* param =
        (struct do_each_struct_gen_code_param*)ptr;
    struct hash_map* dep_map = param->dependency_map;

    void* dv = NULL;

    // jsut return if the struct is already generated.
    int r = hash_map_find(dep_map, k, &dv);
    if (r == HASH_MAP_OK) {
        return;
    }

    // for each field, check if it is a struct type, and already
    // inserted into dependency map, if not, we cannot generate code
    // for this struct, just return.
    struct struct_field* iter = v->fields;
    while (iter) {
        if (iter->type == FIELD_TYPE_STRUCT) {
            int dep_status = hash_map_find(dep_map, iter->type_name, &dv);
            if (dep_status != HASH_MAP_OK) {
                return;
            }
        }
        if (iter->type == FIELD_TYPE_MAP &&
            (iter->map_value_type == FIELD_TYPE_STRUCT ||
             iter->map_value_type == FIELD_TYPE_ONEOF)) {
            int dep_status = hash_map_find(dep_map, iter->map_value_type_name, &dv);
            if (dep_status != HASH_MAP_OK) {
                return;
            }
        }
        if (iter->type == FIELD_TYPE_ONEOF) {
            int dep_status = hash_map_find(dep_map, iter->type_name, &dv);
            if (dep_status != HASH_MAP_OK) {
                return;
            }
        }
        iter = iter->next;
    }
    // all dependency is resolved
    gen_code_struct(v, param->source, param->header);

    // now the struct is generated, we can insert it into dependency map
    // to avoid generating it again.
    hash_map_insert(dep_map, sstr_dup(k), NULL);
}

int gencode_head_guard_begin(sstr_t head) {
    sstr_append_cstr(head,
                     "#ifndef JSON_GEN_C_H__\n#define JSON_GEN_C_H__\n\n");
    sstr_append_cstr(head, "#include \"sstr.h\"\n");
    sstr_append_cstr(head, "#include <stdbool.h>\n");
    sstr_append_cstr(head, "#include <stdint.h>\n");
    sstr_append_cstr(head, "#ifdef __cplusplus\n");
    sstr_append_cstr(head, "extern \"C\" {\n");
    sstr_append_cstr(head, "#endif\n\n");
    sstr_append_cstr(
        head,
        "#ifndef JGENC_DEPRECATED\n"
        "  #if defined(__GNUC__) || defined(__clang__)\n"
        "    #define JGENC_DEPRECATED(msg) __attribute__((deprecated(msg)))\n"
        "  #else\n"
        "    #define JGENC_DEPRECATED(msg)\n"
        "  #endif\n"
        "#endif\n\n"
        "/* Enum constant deprecation (GCC/Clang only; placed after identifier) */\n"
        "#ifndef JGENC_DEPRECATED_ENUM\n"
        "  #if defined(__GNUC__) || defined(__clang__)\n"
        "    #define JGENC_DEPRECATED_ENUM(msg) __attribute__((deprecated(msg)))\n"
        "  #else\n"
        "    #define JGENC_DEPRECATED_ENUM(msg)\n"
        "  #endif\n"
        "#endif\n\n");
    sstr_append_cstr(
        head,
        "#ifndef JSON_GEN_C_ERROR_DEFINED\n"
        "#define JSON_GEN_C_ERROR_DEFINED\n"
        "struct json_error {\n"
        "    int code;\n"
        "    int line;\n"
        "    int col;\n"
        "    long offset;\n"
        "    char message[256];\n"
        "};\n"
        "#endif\n\n");
    sstr_append_cstr(
        head,
        "#ifndef JGENC_MALLOC\n"
        "/**\n"
        " * @brief Override the memory allocator used by generated JSON code.\n"
        " *\n"
        " * Pass NULL for any parameter to keep the default (stdlib).\n"
        " * Not thread-safe — call once during program initialisation.\n"
        " */\n"
        "void json_gen_c_set_alloc(void* (*malloc_fn)(size_t),\n"
        "                          void* (*realloc_fn)(void*, size_t),\n"
        "                          void  (*free_fn)(void*));\n"
        "#endif\n\n");
    sstr_append_cstr(
        head,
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
        "        (UINT64_C(1) << ((field_index) % 64u))) != 0)\n\n"
        "#ifndef JSON_NESTED_MASK_DEFINED\n"
        "#define JSON_NESTED_MASK_DEFINED\n"
        "struct json_nested_mask {\n"
        "    int field_index;\n"
        "    const uint64_t* mask;\n"
        "    int mask_word_count;\n"
        "    const struct json_nested_mask* sub_masks;\n"
        "    int sub_mask_count;\n"
        "};\n"
        "#endif\n\n");
    sstr_append_cstr(
        head,
        "/**\n"
        " * @brief Convert (marshal) array of int to indented json string.\n"
        " * @param obj The array of ints.\n"
        " * @param len length of array obj.\n"
        " * @param indent The indent space of json string.\n"
        " * @param curindent The current indent space of json string before calling "
        "this function, \n"
        " * set to 0 if you don't know what it means.\n"
        " * @param out The output json string.\n"
        " */\n"
        "int json_marshal_array_indent_int(int* obj, int len, int indent, int "
        "curindent, sstr_t out);\n"
        "int json_marshal_array_indent_bool(int* obj, int len, int indent, int "
        "curindent, sstr_t out);\n"
        "/**\n"
        " * @brief Convert (marshal) array of longs to indented json string.\n"
        " * @param obj The array of longs.\n"
        " * @param len length of array obj.\n"
        " * @param indent The indent space of json string.\n"
        " * @param curindent The current indent space of json string before calling "
        "this function, \n"
        " * set to 0 if you don't know what it means.\n"
        " * @param out The output json string.\n"
        " */\n"
        "int json_marshal_array_indent_long(long* obj, int len, int indent, "
        "int "
        "curindent, sstr_t out);\n"
        "/**\n"
        " * @brief Convert (marshal) array of floats to indented json string.\n"
        " * @param obj The array of floats.\n"
        " * @param len length of array obj.\n"
        " * @param indent The indent space of json string.\n"
        " * @param curindent The current indent space of json string before calling "
        "this function, \n"
        " * set to 0 if you don't know what it means.\n"
        " * @param out The output json string.\n"
        " */\n"
        "int json_marshal_array_indent_float(float* obj, int len, int indent, "
        "int curindent, sstr_t out);\n"
        "/**\n"
        " * @brief Convert (marshal) array of double to indented json string.\n"
        " * @param obj The array of doubles.\n"
        " * @param len length of array obj.\n"
        " * @param indent The indent space of json string.\n"
        " * @param curindent The current indent space of json string before calling "
        "this function, \n"
        " * set to 0 if you don't know what it means.\n"
        " * @param out The output json string.\n"
        " */\n"
        "int json_marshal_array_indent_double(double* obj, int len, int "
        "indent, "
        "int curindent, sstr_t "
        "out);\n"
        "/**\n"
        " * @brief Convert (marshal) array of sstr_t to indented json string.\n"
        " * @param obj The array of sstr_t's.\n"
        " * @param len length of array obj.\n"
        " * @param indent The indent space of json string.\n"
        " * @param curindent The current indent space of json string before calling "
        "this function, \n"
        " * set to 0 if you don't know what it means.\n"
        " * @param out The output json string.\n"
        " */\n"
        "int json_marshal_array_indent_sstr_t(sstr_t* obj, int len, int "
        "indent, "
        "int curindent, sstr_t "
        "out);\n"
        "int json_marshal_array_indent_int8_t(int8_t* obj, int len, int "
        "indent, int curindent, sstr_t out);\n"
        "int json_marshal_array_indent_int16_t(int16_t* obj, int len, int "
        "indent, int curindent, sstr_t out);\n"
        "int json_marshal_array_indent_int32_t(int32_t* obj, int len, int "
        "indent, int curindent, sstr_t out);\n"
        "int json_marshal_array_indent_int64_t(int64_t* obj, int len, int "
        "indent, int curindent, sstr_t out);\n"
        "int json_marshal_array_indent_uint8_t(uint8_t* obj, int len, int "
        "indent, int curindent, sstr_t out);\n"
        "int json_marshal_array_indent_uint16_t(uint16_t* obj, int len, int "
        "indent, int curindent, sstr_t out);\n"
        "int json_marshal_array_indent_uint32_t(uint32_t* obj, int len, int "
        "indent, int curindent, sstr_t out);\n"
        "int json_marshal_array_indent_uint64_t(uint64_t* obj, int len, int "
        "indent, int curindent, sstr_t out);\n\n"
        "#define json_marshal_array_int(obj, len, out) "
        "json_marshal_array_indent_int(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_bool(obj, len, out) "
        "json_marshal_array_indent_bool(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_long(obj, len, out) "
        "json_marshal_array_indent_long(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_float(obj, len, out) "
        "json_marshal_array_indent_float(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_double(obj, len, out) "
        "json_marshal_array_indent_double(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_sstr_t(obj, len, out) "
        "json_marshal_array_indent_sstr_t(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_int8_t(obj, len, out) "
        "json_marshal_array_indent_int8_t(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_int16_t(obj, len, out) "
        "json_marshal_array_indent_int16_t(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_int32_t(obj, len, out) "
        "json_marshal_array_indent_int32_t(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_int64_t(obj, len, out) "
        "json_marshal_array_indent_int64_t(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_uint8_t(obj, len, out) "
        "json_marshal_array_indent_uint8_t(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_uint16_t(obj, len, out) "
        "json_marshal_array_indent_uint16_t(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_uint32_t(obj, len, out) "
        "json_marshal_array_indent_uint32_t(obj, len, 0, 0, out)\n"
        "#define json_marshal_array_uint64_t(obj, len, out) "
        "json_marshal_array_indent_uint64_t(obj, len, 0, 0, out)\n\n"

        "/**\n"
        " * @brief Convert (unmarshal) json string to array of int.\n"
        " * @param content The json string.\n"
        " * @param ptr A pointer to array of int.\n"
        " * @param len A pointer to int variable to store length of array.\n"
        " */\n"
        "int json_unmarshal_array_int(sstr_t content, int** ptr, int* "
        "len);\n"
        "/**\n"
        " * @brief Convert (unmarshal) json string to array of long.\n"
        " * @param content The json string.\n"
        " * @param ptr A pointer to array of long.\n"
        " * @param len A pointer to int variable to store length of array.\n"
        " */\n"
        "int json_unmarshal_array_long(sstr_t content, long** ptr, int* "
        "len);\n"
        "/**\n"
        " * @brief Convert (unmarshal) json string to array of double.\n"
        " * @param content The json string.\n"
        " * @param ptr A pointer to array of double.\n"
        " * @param len A pointer to int variable to store length of array.\n"
        " */\n"
        "int json_unmarshal_array_double(sstr_t content, double** ptr, "
        "int* "
        "len);\n"
        "/**\n"
        " * @brief Convert (unmarshal) json string to array of float.\n"
        " * @param content The json string.\n"
        " * @param ptr A pointer to array of floats.\n"
        " * @param len A pointer to int variable to store length of array.\n"
        " */\n"
        "int json_unmarshal_array_float(sstr_t content, float** ptr, "
        "int* "
        "len);\n"
        "/**\n"
        " * @brief Convert (unmarshal) json string to array of sstr_t.\n"
        " * @param content The json string.\n"
        " * @param ptr A pointer to array of sstr_t.\n"
        " * @param len A pointer to int variable to store length of array.\n"
        " */\n"
        "int json_unmarshal_array_sstr_t(sstr_t content, sstr_t** ptr, "
        "int* "
        "len);\n"
        "int json_unmarshal_array_int8_t(sstr_t content, int8_t** ptr, "
        "int* len);\n"
        "int json_unmarshal_array_int16_t(sstr_t content, int16_t** ptr, "
        "int* len);\n"
        "int json_unmarshal_array_int32_t(sstr_t content, int32_t** ptr, "
        "int* len);\n"
        "int json_unmarshal_array_int64_t(sstr_t content, int64_t** ptr, "
        "int* len);\n"
        "int json_unmarshal_array_uint8_t(sstr_t content, uint8_t** ptr, "
        "int* len);\n"
        "int json_unmarshal_array_uint16_t(sstr_t content, uint16_t** ptr, "
        "int* len);\n"
        "int json_unmarshal_array_uint32_t(sstr_t content, uint32_t** ptr, "
        "int* len);\n"
        "int json_unmarshal_array_uint64_t(sstr_t content, uint64_t** ptr, "
        "int* len);\n\n");

    return 0;
}

int gencode_head_guard_end(sstr_t head) {
    sstr_printf_append(head, "\n#ifdef __cplusplus\n}\n#endif\n\n#endif\n\n");

    return 0;
}

#include "extra_codes.inc"
int gencode_source_begin(sstr_t source) {
    sstr_printf_append(source,
                       "#include \"%s\"\n\n#include <stdio.h>\n"
                       "#include <stdlib.h>\n#include <string.h>\n\n",
                       OUTPUT_H_FILENAME);

    /* Suppress deprecation warnings inside the generated implementation.
       User code that accesses deprecated struct members will still warn. */
    sstr_append_cstr(source,
        "#if defined(__GNUC__) || defined(__clang__)\n"
        "  #pragma GCC diagnostic ignored \"-Wdeprecated-declarations\"\n"
        "#elif defined(_MSC_VER)\n"
        "  #pragma warning(disable: 4996)\n"
        "#endif\n\n"
        "#ifndef JGENC_UNUSED\n"
        "  #if defined(__GNUC__) || defined(__clang__)\n"
        "    #define JGENC_UNUSED __attribute__((unused))\n"
        "  #else\n"
        "    #define JGENC_UNUSED\n"
        "  #endif\n"
        "#endif\n\n");

    /* Emit allocator indirection macros early, so both gencode-emitted
       struct code and the json_parse.c template can use JGENC_*. */
    sstr_append_cstr(source,
        "#ifndef JGENC_MALLOC\n"
        "static void* (*jgenc_malloc_fn_)(size_t)                        = NULL;\n"
        "static void* (*jgenc_realloc_fn_)(void*, size_t)                = NULL;\n"
        "static void  (*jgenc_free_fn_)(void*)                           = NULL;\n"
        "\n"
        "static inline void* jgenc_malloc_dispatch_(size_t sz) {\n"
        "    return jgenc_malloc_fn_ ? jgenc_malloc_fn_(sz) : malloc(sz);\n"
        "}\n"
        "static inline void* jgenc_realloc_dispatch_(void* p, size_t sz) {\n"
        "    return jgenc_realloc_fn_ ? jgenc_realloc_fn_(p, sz) : realloc(p, sz);\n"
        "}\n"
        "static inline void jgenc_free_dispatch_(void* p) {\n"
        "    if (jgenc_free_fn_) jgenc_free_fn_(p); else free(p);\n"
        "}\n"
        "\n"
        "#define JGENC_MALLOC(sz)      jgenc_malloc_dispatch_(sz)\n"
        "#define JGENC_REALLOC(p, sz)  jgenc_realloc_dispatch_((p), (sz))\n"
        "#define JGENC_FREE(p)         jgenc_free_dispatch_(p)\n"
        "\n"
        "void json_gen_c_set_alloc(void* (*malloc_fn)(size_t),\n"
        "                           void* (*realloc_fn)(void*, size_t),\n"
        "                           void  (*free_fn)(void*)) {\n"
        "    jgenc_malloc_fn_  = malloc_fn;\n"
        "    jgenc_realloc_fn_ = realloc_fn;\n"
        "    jgenc_free_fn_    = free_fn;\n"
        "}\n"
        "#else\n"
        "/* Custom compile-time macros supplied */\n"
        "#endif\n"
        "#ifndef JGENC_REALLOC\n"
        "#define JGENC_REALLOC(p, sz) realloc((p), (sz))\n"
        "#endif\n"
        "#ifndef JGENC_FREE\n"
        "#define JGENC_FREE(p) free(p)\n"
        "#endif\n\n");

    sstr_append_of(source, json_parse_h, (size_t)json_parse_h_len);
    gen_code_scalar_marshal_array(source);
    return 0;
}

int gencode_source_end(sstr_t source) {
    sstr_append_of(source, json_parse_c, (size_t)json_parse_c_len);
    return 0;
}

// callback + param for generating oneofs in dependency order
struct do_each_oneof_gen_code_param {
    struct hash_map* dependency_map;
    struct hash_map* struct_map;
    sstr_t source;
    sstr_t header;
};

static void do_each_oneof_gen_code(void* key, void* value, void* ptr) {
    sstr_t k = (sstr_t)key;
    struct oneof_container* oc = (struct oneof_container*)value;
    struct do_each_oneof_gen_code_param* param =
        (struct do_each_oneof_gen_code_param*)ptr;
    struct hash_map* dep_map = param->dependency_map;
    void* dv = NULL;

    // skip if already generated
    int r = hash_map_find(dep_map, k, &dv);
    if (r == HASH_MAP_OK) {
        return;
    }

    // each variant references a struct type; all must already be generated
    struct oneof_variant* v = oc->variants;
    while (v) {
        r = hash_map_find(dep_map, v->struct_type_name, &dv);
        if (r != HASH_MAP_OK) {
            return;
        }
        v = v->next;
    }

    gen_code_oneof(oc, param->source, param->header);
    hash_map_insert(dep_map, sstr_dup(k), NULL);
}

int gencode_source(struct hash_map* struct_map, struct hash_map* enum_map,
                   struct hash_map* oneof_map, sstr_t source, sstr_t header) {
    // to ensure the order struct definition on header file, we use a hash map
    // to store the struct names that already defined in header file.
    // if a struct is not in the hash map, we test all field of it, if any field
    // is a struct and not in the hash map, we skip it to the next loop. If all
    // fields in the struct are already in the hash map, we generate the code of
    // the struct.
    struct hash_map* dependency_map =
        hash_map_new(DEPENDENCY_HASH_MAP_BUCKET_SIZE, sstr_key_hash,
                     sstr_key_cmp, sstr_key_free, dummy_free);
    if (dependency_map == NULL) {
        return -1;
    }

    int i;
    struct do_each_struct_gen_code_param param;
    param.dependency_map = dependency_map;
    param.source = source;
    param.header = header;

    // generate header guards and all common functions declarations.
    gencode_head_guard_begin(header);

    // generate enum type definitions and constants in header
    gen_enum_headers(enum_map, header);

    // includes, and all common functions, scalar type parsing codes.
    gencode_source_begin(source);

    // generate enum string arrays (must be before offset map which references them)
    gen_enum_strings(enum_map, source);

    // generate oneof static data (tag strings, variant struct names)
    // must be before offset map which references them
    gen_oneof_statics(oneof_map, source);

    // generate a hashmap to store the structs name, fields, types, and the
    // offset of each field on the struct. the json parser codes need this
    // information to store the parsed data.
    gen_code_offset_map(struct_map, oneof_map, source, header);

    // Generate structs and oneofs in dependency order.
    // Each pass tries to generate all structs whose deps are met, then
    // all oneofs whose variant struct deps are met.
    int total = struct_map->size + oneof_map->size;
    struct do_each_oneof_gen_code_param oneof_param;
    oneof_param.dependency_map = dependency_map;
    oneof_param.struct_map = struct_map;
    oneof_param.source = source;
    oneof_param.header = header;

    for (i = 0; i < total; ++i) {
        hash_map_for_each(struct_map, do_each_struct_gen_code, &param);
        hash_map_for_each(oneof_map, do_each_oneof_gen_code, &oneof_param);
        if (dependency_map->size >= total) {
            break;
        }
    }
    // check for unresolved dependencies
    if (dependency_map->size < total) {
        printf("msize = %d, d size=%d\n", total,
               dependency_map->size);
        fprintf(stderr, "struct/oneof dependency circle detected\n");
        hash_map_free(dependency_map);
        return -1;
    }

    gencode_head_guard_end(header);
    // append json_parse.c
    gencode_source_end(source);

    hash_map_free(dependency_map);
    return 0;
}
