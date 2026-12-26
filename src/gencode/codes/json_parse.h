/*
TOKEN_STRING = "([^"] | \")*"
TOKEN_INT = -?(0|[1-9][0-9]*)
TOKEN_FLOAT = -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?
TOKEN_TRUE = true
TOKEN_FALSE = false
TOKEN_NULL = null
TOKEN_COMMA = ,
TOKEN_COLON = :
TOKEN_LEFT_BRACE = {
TOKEN_RIGHT_BRACE = }
TOKEN_LEFT_BRACKET = [
TOKEN_RIGHT_BRACKET = ]

---------------

JSON = STRUCT | ARRAY
STRUCT = { FIELD_LIST }
FIELD_LIST = FIELD | FIELD, FIELD_LIST | empty
FIELD = FIELD_KEY : FIELD_VALUE
FIELD_KEY = TOKEN_STRING
FIELD_VALUE = SCALAR_VALUE | STRUCT | ARRAY
SCALAR_VALUE = TOKEN_STRING | TOKEN_FLOAT | TOKEN_INT | TOKEN_BOOL | TOKEN_NULL
ELEMENT_LIST = FIELD_VALUE | FIELD_VALUE, ELEMENT_LIST | empty
ARRAY = [ ELEMENT_LIST ]
*/

enum json_token {
    JSON_ERROR = -1,
    JSON_TOKEN_EOF = 0,
    JSON_TOKEN_STRING,
    JSON_TOKEN_INT,
    JSON_TOKEN_FLOAT,
    JSON_TOKEN_TRUE,
    JSON_TOKEN_FALSE,
    JSON_TOKEN_NULL,
    JSON_TOKEN_COMMA = ',',          // ,
    JSON_TOKEN_COLON = ':',          // :
    JSON_TOKEN_LEFT_BRACE = '{',     // {
    JSON_TOKEN_RIGHT_BRACE = '}',    // }
    JSON_TOKEN_LEFT_BRACKET = '[',   // [
    JSON_TOKEN_RIGHT_BRACKET = ']',  // ]
};

// field type id
// !NOTE: MUST SAME AS IN src/struct/struct_parse.h
#define FIELD_TYPE_INT 0
#define FIELD_TYPE_LONG 1
#define FIELD_TYPE_FLOAT 2
#define FIELD_TYPE_DOUBLE 3
#define FIELD_TYPE_SSTR 4
#define FIELD_TYPE_ENUM 5
#define FIELD_TYPE_STRUCT 6
#define FIELD_TYPE_BOOL 7
#define FIELD_TYPE_MAP 8
#define FIELD_TYPE_INT8 9
#define FIELD_TYPE_INT16 10
#define FIELD_TYPE_INT32 11
#define FIELD_TYPE_INT64 12
#define FIELD_TYPE_UINT8 13
#define FIELD_TYPE_UINT16 14
#define FIELD_TYPE_UINT32 15
#define FIELD_TYPE_UINT64 16
#define FIELD_TYPE_ONEOF 17

#ifndef JSON_MAX_DEPTH
#define JSON_MAX_DEPTH 256
#endif

#include <stdint.h>

#ifndef JSON_NESTED_MASK_DEFINED
#define JSON_NESTED_MASK_DEFINED
struct json_nested_mask {
    int field_index;
    const uint64_t* mask;
    int mask_word_count;
    const struct json_nested_mask* sub_masks;
    int sub_mask_count;
};
#endif

#ifndef JSON_GEN_C_ERROR_DEFINED
#define JSON_GEN_C_ERROR_DEFINED
struct json_error {
    int code;
    int line;
    int col;
    long offset;
    char message[256];
};
#endif

struct json_parse_param {
    void* instance_ptr;
    int in_array;
    int in_struct;
    int depth;
    const char* struct_name;
    const char* field_name;
    const uint64_t* field_mask;
    int field_mask_word_count;
    const struct json_nested_mask* nested_masks;
    int nested_mask_count;
};

struct json_pos {
    int line;
    int col;
    long offset;
};

static int json_next_token_(sstr_t content, struct json_pos* pos, sstr_t txt);
static int json_next_token(sstr_t content, struct json_pos* pos, sstr_t txt);
static int json_check_trailing_eof(sstr_t content, struct json_pos* pos,
                                   sstr_t txt);
static void json_fill_error(struct json_error* err, int code,
                            const struct json_pos* pos, sstr_t txt);
static int json_unmarshal_struct_internal(sstr_t content, struct json_pos* pos,
                                          struct json_parse_param* param,
                                          sstr_t txt);
static int json_unmarshal_array_internal(sstr_t content, struct json_pos* pos,
                                         struct json_parse_param* param,
                                         int* len, sstr_t txt);
static int json_unmarshal_array_internal_sstr_t(sstr_t content,
                                                struct json_pos* pos,
                                                sstr_t** ptr, int* ptrlen,
                                                sstr_t txt);
static int json_unmarshal_array_internal_int(sstr_t content,
                                             struct json_pos* pos, int** ptr,
                                             int* ptrlen, sstr_t txt);
static int json_unmarshal_array_internal_long(sstr_t content,
                                              struct json_pos* pos, long** ptr,
                                              int* ptrlen, sstr_t txt);
static int json_unmarshal_array_internal_float(sstr_t content,
                                               struct json_pos* pos,
                                               float** ptr, int* ptrlen,
                                               sstr_t txt);
static int json_unmarshal_array_internal_double(sstr_t content,
                                                struct json_pos* pos,
                                                double** ptr, int* ptrlen,
                                                sstr_t txt);
static int json_unmarshal_array_internal_int8_t(sstr_t content,
                                                struct json_pos* pos,
                                                int8_t** ptr, int* ptrlen,
                                                sstr_t txt);
static int json_unmarshal_array_internal_int16_t(sstr_t content,
                                                 struct json_pos* pos,
                                                 int16_t** ptr, int* ptrlen,
                                                 sstr_t txt);
static int json_unmarshal_array_internal_int32_t(sstr_t content,
                                                 struct json_pos* pos,
                                                 int32_t** ptr, int* ptrlen,
                                                 sstr_t txt);
static int json_unmarshal_array_internal_int64_t(sstr_t content,
                                                 struct json_pos* pos,
                                                 int64_t** ptr, int* ptrlen,
                                                 sstr_t txt);
static int json_unmarshal_array_internal_uint8_t(sstr_t content,
                                                 struct json_pos* pos,
                                                 uint8_t** ptr, int* ptrlen,
                                                 sstr_t txt);
static int json_unmarshal_array_internal_uint16_t(sstr_t content,
                                                  struct json_pos* pos,
                                                  uint16_t** ptr, int* ptrlen,
                                                  sstr_t txt);
static int json_unmarshal_array_internal_uint32_t(sstr_t content,
                                                  struct json_pos* pos,
                                                  uint32_t** ptr, int* ptrlen,
                                                  sstr_t txt);
static int json_unmarshal_array_internal_uint64_t(sstr_t content,
                                                  struct json_pos* pos,
                                                  uint64_t** ptr, int* ptrlen,
                                                  sstr_t txt);
static int json_unmarshal_oneof_internal(sstr_t content, struct json_pos* pos,
                                         void* instance,
                                         const char* tag_field,
                                         const char** variant_names,
                                         const char** variant_struct_names,
                                         int variant_count,
                                         int tag_offset, int value_offset,
                                         int depth, sstr_t txt);
static int json_unmarshal_array_internal_oneof(
    sstr_t content, struct json_pos* pos,
    void** arr_pp, int* ptrlen, int element_size,
    const char* tag_field,
    const char** variant_names,
    const char** variant_struct_names,
    int variant_count,
    int tag_offset, int value_offset,
    int depth, sstr_t txt);
static int json_unmarshal_ignore_value(sstr_t content, struct json_pos* pos,
                                       sstr_t txt);

int json_marshal_array_indent_int(int* obj, int len, int indent, int curindent,
                                  sstr_t out) {
    int i;
    if (indent < 0) indent = 0;
    if (curindent < 0) curindent = 0;
    sstr_append_of(out, "[", 1);
    sstr_append_of_if(out, "\n", 1, indent);
    curindent += indent;
    for (i = 0; i < len; i++) {
        sstr_append_indent(out, (size_t)curindent);
        sstr_append_int_str(out, obj[i]);
        if (i != len - 1) {
            sstr_append_of(out, ",", 1);
        }
        sstr_append_of_if(out, "\n", 1, indent);
    }
    curindent -= indent;
    sstr_append_indent(out, (size_t)curindent);
    sstr_append_of(out, "]", 1);
    return 0;
}

int json_marshal_array_indent_bool(int* obj, int len, int indent, int curindent,
                                   sstr_t out) {
    int i;
    if (indent < 0) indent = 0;
    if (curindent < 0) curindent = 0;
    sstr_append_of(out, "[", 1);
    sstr_append_of_if(out, "\n", 1, indent);
    curindent += indent;
    for (i = 0; i < len; i++) {
        sstr_append_indent(out, (size_t)curindent);
        if (obj[i]) {
            sstr_append_of(out, "true", 4);
        } else {
            sstr_append_of(out, "false", 5);
        }
        if (i != len - 1) {
            sstr_append_of(out, ",", 1);
        }
        sstr_append_of_if(out, "\n", 1, indent);
    }
    curindent -= indent;
    sstr_append_indent(out, (size_t)curindent);
    sstr_append_of(out, "]", 1);
    return 0;
}

int json_marshal_array_indent_long(long* obj, int len, int indent,
                                   int curindent, sstr_t out) {
    int i;
    if (indent < 0) indent = 0;
    if (curindent < 0) curindent = 0;
    sstr_append_of(out, "[", 1);
    sstr_append_of_if(out, "\n", 1, indent);
    curindent += indent;
    for (i = 0; i < len; i++) {
        sstr_append_indent(out, (size_t)curindent);
        sstr_append_long_str(out, obj[i]);
        if (i != len - 1) {
            sstr_append_of(out, ",", 1);
        }
        sstr_append_of_if(out, "\n", 1, indent);
    }
    curindent -= indent;
    sstr_append_indent(out, (size_t)curindent);
    sstr_append_of(out, "]", 1);
    return 0;
}

int json_marshal_array_indent_float(float* obj, int len, int indent,
                                    int curindent, sstr_t out) {
    int i;
    if (indent < 0) indent = 0;
    if (curindent < 0) curindent = 0;
    sstr_append_of(out, "[", 1);
    sstr_append_of_if(out, "\n", 1, indent);
    curindent += indent;
    for (i = 0; i < len; i++) {
        sstr_append_indent(out, (size_t)curindent);
        sstr_append_float_str(out, obj[i], -1);
        if (i != len - 1) {
            sstr_append_of(out, ",", 1);
        }
        sstr_append_of_if(out, "\n", 1, indent);
    }
    curindent -= indent;
    sstr_append_indent(out, (size_t)curindent);
    sstr_append_of(out, "]", 1);
    return 0;
}

int json_marshal_array_indent_double(double* obj, int len, int indent,
                                     int curindent, sstr_t out) {
    int i;
    if (indent < 0) indent = 0;
    if (curindent < 0) curindent = 0;
    sstr_append_of(out, "[", 1);
    sstr_append_of_if(out, "\n", 1, indent);
    curindent += indent;
    for (i = 0; i < len; i++) {
        sstr_append_indent(out, (size_t)curindent);
        sstr_append_double_str(out, obj[i], -1);
        if (i != len - 1) {
            sstr_append_of(out, ",", 1);
        }
        sstr_append_of_if(out, "\n", 1, indent);
    }
    curindent -= indent;
    sstr_append_indent(out, (size_t)curindent);
    sstr_append_of(out, "]", 1);
    return 0;
}

int json_marshal_array_indent_sstr_t(sstr_t* obj, int len, int indent,
                                     int curindent, sstr_t out) {
    int i;
    if (indent < 0) indent = 0;
    if (curindent < 0) curindent = 0;
    sstr_append_of(out, "[", 1);
    sstr_append_of_if(out, "\n", 1, indent);
    curindent += indent;
    for (i = 0; i < len; i++) {
        sstr_append_indent(out, (size_t)curindent);
        sstr_append_of(out, "\"", 1);
        sstr_json_escape_string_append(out, obj[i]);
        sstr_append_of(out, "\"", 1);
        if (i != len - 1) {
            sstr_append_of(out, ",", 1);
        }
        sstr_append_of_if(out, "\n", 1, indent);
    }
    curindent -= indent;
    sstr_append_indent(out, (size_t)curindent);
    sstr_append_of(out, "]", 1);
    return 0;
}

#define DEFINE_MARSHAL_ARRAY_INDENT_INTTYPE(TYPE, APPEND_FN, CAST)             \
int json_marshal_array_indent_##TYPE(TYPE* obj, int len, int indent,           \
                                     int curindent, sstr_t out) {              \
    int i;                                                                     \
    if (indent < 0) indent = 0;                                                \
    if (curindent < 0) curindent = 0;                                          \
    sstr_append_of(out, "[", 1);                                               \
    sstr_append_of_if(out, "\n", 1, indent);                                   \
    curindent += indent;                                                        \
    for (i = 0; i < len; i++) {                                                \
        sstr_append_indent(out, (size_t)curindent);                            \
        APPEND_FN(out, (CAST)obj[i]);                                          \
        if (i != len - 1) {                                                    \
            sstr_append_of(out, ",", 1);                                       \
        }                                                                      \
        sstr_append_of_if(out, "\n", 1, indent);                               \
    }                                                                          \
    curindent -= indent;                                                        \
    sstr_append_indent(out, (size_t)curindent);                                \
    sstr_append_of(out, "]", 1);                                               \
    return 0;                                                                  \
}

DEFINE_MARSHAL_ARRAY_INDENT_INTTYPE(int8_t, sstr_append_int_str, int)
DEFINE_MARSHAL_ARRAY_INDENT_INTTYPE(int16_t, sstr_append_int_str, int)
DEFINE_MARSHAL_ARRAY_INDENT_INTTYPE(int32_t, sstr_append_int_str, int)
DEFINE_MARSHAL_ARRAY_INDENT_INTTYPE(int64_t, sstr_append_int64_str, int64_t)
DEFINE_MARSHAL_ARRAY_INDENT_INTTYPE(uint8_t, sstr_append_int_str, int)
DEFINE_MARSHAL_ARRAY_INDENT_INTTYPE(uint16_t, sstr_append_int_str, int)
DEFINE_MARSHAL_ARRAY_INDENT_INTTYPE(uint32_t, sstr_append_uint32_str, uint32_t)
DEFINE_MARSHAL_ARRAY_INDENT_INTTYPE(uint64_t, sstr_append_uint64_str, uint64_t)
