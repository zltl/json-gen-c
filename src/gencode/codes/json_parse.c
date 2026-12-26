#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sstr.h"

/* Self-contained status codes so generated json.gen.c compiles standalone
   without any dependency on internal json-gen-c repository headers. */
#ifndef JSON_GEN_SUCCESS
#define JSON_GEN_SUCCESS 0
#define JSON_GEN_ERROR_MEMORY (-2)
#define JSON_GEN_ERROR_PARSE (-4)
#define JSON_GEN_ERROR_NOT_FOUND (-8)
#endif

/* Fast character classification lookup table (RFC 8259 whitespace: SP, HT, LF, CR).
   Bit 0 = whitespace, Bit 1 = digit. */
static const unsigned char json_char_class_[256] = {
    /* 0x00-0x08 */ 0,0,0,0,0,0,0,0,0,
    /* 0x09 \t  */ 1,
    /* 0x0A \n  */ 1,
    /* 0x0B \v  */ 0,
    /* 0x0C \f  */ 0,
    /* 0x0D \r  */ 1,
    /* 0x0E-0x1F */ 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /* 0x20 ' ' */ 1,
    /* 0x21-0x2F */ 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    /* 0x30 '0' - 0x39 '9' */ 2,2,2,2,2,2,2,2,2,2,
    /* 0x3A-0xFF: all zero (remaining 198 entries) */
};
#define JSON_IS_SPACE(c) (json_char_class_[(unsigned char)(c)] & 1)
#define JSON_IS_DIGIT(c) (json_char_class_[(unsigned char)(c)] & 2)

/* Allocator indirection — users may override before including generated code.
 *
 * Compile-time: define JGENC_MALLOC/JGENC_REALLOC/JGENC_FREE before including
 * the generated .c file, e.g. -DJGENC_MALLOC=my_malloc.
 *
 * Run-time: call json_gen_c_set_alloc() to redirect allocations without
 * recompiling.  When custom macros are defined the runtime API is disabled.
 */
#ifndef JGENC_MALLOC
static void* (*jgenc_malloc_fn_)(size_t)                        = NULL;
static void* (*jgenc_realloc_fn_)(void*, size_t)                = NULL;
static void  (*jgenc_free_fn_)(void*)                           = NULL;

static inline void* jgenc_malloc_dispatch_(size_t sz) {
    return jgenc_malloc_fn_ ? jgenc_malloc_fn_(sz) : malloc(sz);
}
static inline void* jgenc_realloc_dispatch_(void* p, size_t sz) {
    return jgenc_realloc_fn_ ? jgenc_realloc_fn_(p, sz) : realloc(p, sz);
}
static inline void jgenc_free_dispatch_(void* p) {
    if (jgenc_free_fn_) jgenc_free_fn_(p); else free(p);
}

#define JGENC_MALLOC(sz)      jgenc_malloc_dispatch_(sz)
#define JGENC_REALLOC(p, sz)  jgenc_realloc_dispatch_((p), (sz))
#define JGENC_FREE(p)         jgenc_free_dispatch_(p)

/**
 * @brief Override the memory allocator used by generated JSON code at runtime.
 *
 * Pass NULL for any parameter to keep the default (stdlib) implementation.
 * This function is NOT thread-safe — call it once during program
 * initialisation, before any marshal / unmarshal calls.
 */
void json_gen_c_set_alloc(void* (*malloc_fn)(size_t),
                           void* (*realloc_fn)(void*, size_t),
                           void  (*free_fn)(void*)) {
    jgenc_malloc_fn_  = malloc_fn;
    jgenc_realloc_fn_ = realloc_fn;
    jgenc_free_fn_    = free_fn;
}
#else
/* Custom compile-time macros — runtime API disabled */
#endif
#ifndef JGENC_REALLOC
#define JGENC_REALLOC(p, sz) realloc((p), (sz))
#endif
#ifndef JGENC_FREE
#define JGENC_FREE(p) free(p)
#endif

/* ---------------------------------------------------------------
 * Inline fast-path helpers for sstr operations.
 *
 * The sstr library lives in a separate translation unit, so none of
 * its tiny accessor functions (sstr_cstr, sstr_clear, sstr_append_of)
 * can be inlined by the compiler.  The struct layout is defined in
 * sstr.h, so we can build fast-path macros here that the compiler
 * will inline at every call-site in the generated runtime.
 *
 * These eliminate the function-call overhead that profiling showed
 * accounts for ~27% of total unmarshal time (sstr_cstr 8.9%,
 * sstr_append_zero 8.5%, ptoken 7.2%, sstr_append_of 6.1%,
 * sstr_clear 4.1%).
 * --------------------------------------------------------------- */

/* Inline sstr_cstr: return pointer to the raw char data (handles SHORT, LONG, and REF). */
#define SSTR_I_(s)  ((struct sstr_s*)(s))
#define SSTR_CSTR_(s) \
    (SSTR_I_(s)->type == SSTR_TYPE_SHORT \
        ? SSTR_I_(s)->un.short_str \
        : (SSTR_I_(s)->type == SSTR_TYPE_LONG \
            ? SSTR_I_(s)->un.long_str.data \
            : SSTR_I_(s)->un.ref_str.data))

/* Inline sstr_clear for the hot path (token buffer is always SHORT or LONG). */
static inline void sstr_clear_fast_(sstr_t s) {
    struct sstr_s* ss = (struct sstr_s*)s;
    if (ss->type == SSTR_TYPE_SHORT) {
        ss->length = 0;
        ss->un.short_str[0] = '\0';
    } else if (ss->type == SSTR_TYPE_LONG && ss->un.long_str.data != NULL) {
        /* Keep the allocated buffer; just reset length. */
        ss->length = 0;
        ss->un.long_str.data[0] = '\0';
    } else {
        sstr_clear(s);
    }
}

/* Inline sstr_append_of: fast path for SHORT/LONG strings with spare capacity. */
static inline void sstr_append_of_fast_(sstr_t s, const void* data, size_t len) {
    if (len == 0) return;
    struct sstr_s* ss = (struct sstr_s*)s;
    if (ss->type == SSTR_TYPE_SHORT && ss->length + len <= SHORT_STR_CAPACITY) {
        memcpy(ss->un.short_str + ss->length, data, len);
        ss->length += len;
        ss->un.short_str[ss->length] = '\0';
        return;
    }
    if (ss->type == SSTR_TYPE_LONG && ss->un.long_str.data != NULL &&
        ss->un.long_str.capacity >= ss->length + len) {
        memcpy(ss->un.long_str.data + ss->length, data, len);
        ss->length += len;
        ss->un.long_str.data[ss->length] = '\0';
        return;
    }
    sstr_append_of(s, data, len);
}

/*
  hash map to describe structs like:

    hash(structname, fieldname) --> index of json_field_offset_item
                                      |
                                -------
                                |
                                v
    json_field_offset_item:  [] [index of item] [] [] [] []
                                       |
                                       -----
                                           |
                                           v
    json_field_offset_item: [item] [item] [item] item
                                          |:
                                            {
                                                offset, type_size ...
                                            }

    json parser need this information to get the location of each field,
    then store value to the right location.
*/
extern struct json_field_offset_item json_field_offset_item[];
extern int json_entry_hash_size;
extern int json_entry_hash[];

static unsigned int hash_s(const char* data, size_t n, unsigned int seed) {
    // unsigned int seed = 0xbc9f1d34;
    // Similar to murmur hash
    const unsigned int m = 0xc6a4a793;
    const unsigned int r = 24;
    const char* limit = data + n;
    assert(n <= (size_t)UINT_MAX);
    unsigned int h = seed ^ ((unsigned int)n * m);

    // Pick up four bytes at a time (alignment- and endian-safe)
    while (data + 4 <= limit) {
        unsigned int w =
            ((unsigned int)(unsigned char)data[0]) |
            ((unsigned int)(unsigned char)data[1] << 8) |
            ((unsigned int)(unsigned char)data[2] << 16) |
            ((unsigned int)(unsigned char)data[3] << 24);
        data += 4;
        h += w;
        h *= m;
        h ^= (h >> 16);
    }

    // Pick up remaining bytes
    switch (limit - data) {
        case 3:
            h += (unsigned char)(data[2]) << 16;
            /* fall through */
        case 2:
            h += (unsigned char)(data[1]) << 8;
            /* fall through */
        case 1:
            h += (unsigned char)(data[0]);
            h *= m;
            h ^= (h >> r);
            break;
    }
    return h;
}

static unsigned int hash_2s_c(const char* key1, const char* key2) {
    unsigned int h = 0xbc9f1d34;
    h = hash_s(key1, strlen(key1), h);
    h = hash_s("#", 1, h);
    h = hash_s(key2, strlen(key2), h);
    return h;
}

/* Pre-hashed variant: caller supplies the partial hash that already includes
   the struct_name portion, so we only hash the "#" separator + field name. */
static unsigned int hash_2s_prehash(unsigned int st_hash, const char* key2,
                                     size_t key2_len) {
    unsigned int h = st_hash;
    h = hash_s("#", 1, h);
    h = hash_s(key2, key2_len, h);
    return h;
}

// find the index of json_field_offset_item by structname and field name
static struct json_field_offset_item* json_field_offset_item_find(
    const char* st, const char* field) {
    if (json_entry_hash_size <= 0) {
        return NULL;
    }
    unsigned int h = hash_2s_c(st, field) % (unsigned int)json_entry_hash_size;
    for (int probes = 0; probes < json_entry_hash_size; ++probes) {
        int id = json_entry_hash[h];
        if (id < 0) {
            return NULL;
        }
        struct json_field_offset_item* item = &json_field_offset_item[id];
        if (strcmp(st, item->struct_name) == 0 &&
            strcmp(field, item->field_name) == 0) {
            return item;
        }
        h++;
        if ((int)h >= json_entry_hash_size) {
            h = 0;
        }
    }
    return NULL;
}

/* Lookup using pre-hashed struct name; accepts non-NUL-terminated key slice. */
static struct json_field_offset_item* json_field_offset_item_find_ph(
    unsigned int st_hash, const char* st, const char* field,
    size_t field_len) {
    if (json_entry_hash_size <= 0) {
        return NULL;
    }
    unsigned int h =
        hash_2s_prehash(st_hash, field, field_len) %
        (unsigned int)json_entry_hash_size;
    for (int probes = 0; probes < json_entry_hash_size; ++probes) {
        int id = json_entry_hash[h];
        if (id < 0) {
            return NULL;
        }
        struct json_field_offset_item* item = &json_field_offset_item[id];
        if (strcmp(st, item->struct_name) == 0 &&
            strlen(item->field_name) == field_len &&
            memcmp(item->field_name, field, field_len) == 0) {
            return item;
        }
        h++;
        if ((int)h >= json_entry_hash_size) {
            h = 0;
        }
    }
    return NULL;
}

/// print tokens, for debug
static char* ptoken(int type, sstr_t txt) {
    switch (type) {
        case JSON_TOKEN_LEFT_BRACKET:
            return "[";
        case JSON_TOKEN_RIGHT_BRACKET:
            return "]";
        case JSON_TOKEN_LEFT_BRACE:
            return "{";
        case JSON_TOKEN_RIGHT_BRACE:
            return "}";
        case JSON_TOKEN_COMMA:
            return ",";
        case JSON_TOKEN_COLON:
            return ":";
        case JSON_TOKEN_TRUE:
            return "true";
        case JSON_TOKEN_FALSE:
            return "false";
        case JSON_TOKEN_NULL:
            return "null";
        case JSON_TOKEN_STRING:
        case JSON_TOKEN_INT:
        case JSON_TOKEN_FLOAT:
            return SSTR_CSTR_(txt);
        case JSON_TOKEN_EOF:
            return "-EOF-";
        case JSON_ERROR:
            return "-ERROR-";
        default:
            return "-UNKOWN-";
    }
    return "";
}

// print error messages, for debugs
#define PERROR(pos, msg, ...) \
    sstr_printf("line %d col %d: error: " msg, pos->line, pos->col, ##__VA_ARGS__)

static int json_next_token_(sstr_t content, struct json_pos* pos, sstr_t txt);

static int json_next_token(sstr_t content, struct json_pos* pos, sstr_t txt) {
    int tk = json_next_token_(content, pos, txt);
#ifdef JSON_DEBUG
    printf("TOKEN>%s /line %d col %d\n", ptoken(tk, txt), pos->line, pos->col);
#endif
    return tk;
}

/* parse 4 digit hexadecimal number, returning -1 on invalid hex digit */
static int parse_hex4(const unsigned char* const input) {
    unsigned int h = 0;
    size_t i = 0;

    for (i = 0; i < 4; i++) {
        if ((input[i] >= '0') && (input[i] <= '9')) {
            h += (unsigned int)(input[i] - '0');
        } else if ((input[i] >= 'A') && (input[i] <= 'F')) {
            h += (unsigned int)(10 + input[i] - 'A');
        } else if ((input[i] >= 'a') && (input[i] <= 'f')) {
            h += (unsigned int)(10 + input[i] - 'a');
        } else {
            return -1;
        }

        if (i < 3) {
            h = h << 4;
        }
    }

    return (int)h;
}

// uXXXX [\uxxxx]
static int utf16_literal_to_utf8(sstr_t content, struct json_pos* pos,
                                 sstr_t txt) {
    char* data = SSTR_CSTR_(content);
    long i = pos->offset;
    long len = (long)sstr_length(content);
    if (i + 5 >= len) {
        sstr_clear(txt);
        sstr_append_cstr(txt,
                         "expected escape UTF-16 sequence, "
                         "but reached end of json string");
        return JSON_ERROR;
    }
    i++;
    int first_raw = parse_hex4((const unsigned char*)&data[i]);
    if (first_raw < 0) {
        sstr_clear(txt);
        sstr_append_cstr(txt, "invalid hex digit in \\uXXXX escape sequence");
        return JSON_ERROR;
    }
    unsigned int first_code = (unsigned int)first_raw;
    unsigned int codepoint = 0;
    i += 4;
    pos->col += 5;
    pos->offset += 5;
    /* check that the code is valid */
    if ((first_code >= 0xDC00) && (first_code <= 0xDFFF)) {
        sstr_clear(txt);
        sstr_append_cstr(txt,
                         "expected escape UTF-16 sequence, but found invalid");
        return JSON_ERROR;
    }
    // UTF16 surrogate pair
    if ((first_code >= 0xD800) && (first_code <= 0xDBFF)) {
        if (i + 6 >= len) {
            sstr_clear(txt);
            sstr_append_cstr(txt, "UTF16 surrogate pair expected, but EOF");
            return JSON_ERROR;
        }
        if ((data[i] != '\\') || (data[i + 1] != 'u')) {
            sstr_clear(txt);
            sstr_append_cstr(
                txt, "UTF16 surrogate pair expected, but not found \\uXXXX");
            return JSON_ERROR;
        }
        int second_raw = parse_hex4((const unsigned char*)&data[i + 2]);
        if (second_raw < 0 || second_raw < 0xDC00 || second_raw > 0xDFFF) {
            sstr_clear(txt);
            sstr_append_cstr(
                txt, "expected escape UTF-16 second_code, but found invalid");
            return JSON_ERROR;
        }
        unsigned int second_code = (unsigned int)second_raw;
        /* calculate the unicode codepoint from the surrogate pair */
        codepoint =
            0x10000 + (((first_code & 0x3FF) << 10) | (second_code & 0x3FF));
        pos->col += 6;
        pos->offset += 6;
    } else {
        codepoint = first_code;
    }

    int utf8_length = 0;
    unsigned char first_byte_mark = 0;
    /* encode as UTF-8
     * takes at maximum 4 bytes to encode:
     * 11110xxx 10xxxxxx 10xxxxxx 10xxxxxx */
    if (codepoint < 0x80) {
        /* normal ascii, encoding 0xxxxxxx */
        utf8_length = 1;
    } else if (codepoint < 0x800) {
        /* two bytes, encoding 110xxxxx 10xxxxxx */
        utf8_length = 2;
        first_byte_mark = 0xC0; /* 11000000 */
    } else if (codepoint < 0x10000) {
        /* three bytes, encoding 1110xxxx 10xxxxxx 10xxxxxx */
        utf8_length = 3;
        first_byte_mark = 0xE0; /* 11100000 */
    } else if (codepoint <= 0x10FFFF) {
        /* four bytes, encoding 1110xxxx 10xxxxxx 10xxxxxx 10xxxxxx */
        utf8_length = 4;
        first_byte_mark = 0xF0; /* 11110000 */
    } else {
        /* invalid unicode codepoint */
        sstr_clear(txt);
        sstr_append_cstr(txt,
                         "invalid unicode codepoint, cannot convert to utf8");
        return JSON_ERROR;
    }
    int utf8_position;
    unsigned char output_pointer[4];
    for (utf8_position = (unsigned char)(utf8_length - 1); utf8_position > 0;
         utf8_position--) {
        /* 10xxxxxx */
        output_pointer[utf8_position] =
            (unsigned char)((codepoint | 0x80) & 0xBF);
        codepoint >>= 6;
    }
    /* encode first byte */
    if (utf8_length > 1) {
        (output_pointer)[0] =
            (unsigned char)((codepoint | first_byte_mark) & 0xFF);
    } else {
        (output_pointer)[0] = (unsigned char)(codepoint & 0x7F);
    }
    sstr_append_of(txt, output_pointer, utf8_length);
    return 0;
}

/**
 * @brief Parse a JSON string token with proper bounds checking
 * @param content JSON content string
 * @param pos Current parsing position
 * @param txt Output string buffer
 * @return Token type or JSON_ERROR on failure
 */
static int json_parse_string_token(sstr_t content, struct json_pos* pos,
                                   sstr_t txt) {
    long len = sstr_length(content);
    long i;
    char* data = SSTR_CSTR_(content);
    
    // Validate input parameters
    if (data == NULL || txt == NULL || pos == NULL) {
        return JSON_ERROR;
    }
    
    i = pos->offset;

    // Validate bounds before accessing data[i]
    if (i >= len) {
        sstr_clear(txt);
        sstr_t e = PERROR(pos, "unexpected end of input when expecting string");
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }

    // data[i] should be '"' - validate this
    if (data[i] != '"') {
        sstr_clear(txt);
        sstr_t e = PERROR(pos, "expected '\"' at start of string, got '%c'", data[i]);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }
    
    // Move past opening quote
    i++;
    pos->col++;

    sstr_clear_fast_(txt);
    while (i < len && data[i] != '"') {
        if (data[i] == '\\') {
            // Handle escape sequence with proper bounds checking
            if (i + 1 >= len) {
                sstr_clear(txt);
                sstr_t e = PERROR(pos,
                                  "expected escape sequence, but reached "
                                  "end of json string");
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }
            i++;
            pos->col++;

            switch (data[i]) {
                case 'b':
                    sstr_append_of_fast_(txt, "\b", 1);
                    i++;
                    pos->col++;
                    break;
                case 'f':
                    sstr_append_of_fast_(txt, "\f", 1);
                    i++;
                    pos->col++;
                    break;
                case 'n':
                    sstr_append_of_fast_(txt, "\n", 1);
                    i++;
                    pos->col++;
                    break;
                case 'r':
                    sstr_append_of_fast_(txt, "\r", 1);
                    i++;
                    pos->col++;
                    break;
                case 't':
                    sstr_append_of_fast_(txt, "\t", 1);
                    i++;
                    pos->col++;
                    break;
                case '\"':
                    sstr_append_of_fast_(txt, "\"", 1);
                    i++;
                    pos->col++;
                    break;
                case '\\':
                    sstr_append_of_fast_(txt, "\\", 1);
                    i++;
                    pos->col++;
                    break;
                case '/':
                    sstr_append_of_fast_(txt, "/", 1);
                    i++;
                    pos->col++;
                    break;
                /* UTF-16 literal */
                case 'u': {
                    pos->offset = i;
                    sstr_t tmp = sstr_new();
                    int r = utf16_literal_to_utf8(content, pos, tmp);
                    if (r != 0) {
                        sstr_clear(txt);
                        sstr_append(txt, tmp);
                        sstr_free(tmp);
                        return JSON_ERROR;
                    }
                    sstr_append(txt, tmp);
                    sstr_free(tmp);
                    i = pos->offset;
                    break;
                }
                default: {
                    sstr_clear(txt);
                    sstr_t e =
                        PERROR(pos, "unknown escape sequence '\\%c'", data[i]);
                    sstr_append(txt, e);
                    sstr_free(e);
                    return JSON_ERROR;
                }
            }
        } else {
            long j = i;
            while (j < len && data[j] != '"' && data[j] != '\\') {
                unsigned char ch = (unsigned char)data[j];
                if (ch < 0x20 && ch != '\n' && ch != '\r' && ch != '\t') {
                    sstr_clear(txt);
                    sstr_t e = PERROR(pos, "unescaped control character 0x%02x in string",
                                      (unsigned int)ch);
                    sstr_append(txt, e);
                    sstr_free(e);
                    return JSON_ERROR;
                }
                if (ch == '\n') {
                    pos->line++;
                    pos->col = 0;
                } else {
                    pos->col++;
                }
                j++;
            }
            sstr_append_of_fast_(txt, data + i, (size_t)(j - i));
            i = j;
        }
    }
    if (i >= len || data[i] != '\"') {
        sstr_clear(txt);
        sstr_t e = PERROR(pos, "unterminated JSON string");
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }
    pos->offset = i + 1;
    pos->col++;

    return JSON_TOKEN_STRING;
}

static inline int json_skip_space_comments(sstr_t content, struct json_pos* pos) {
    long len = (long)sstr_length(content);
    long i = pos->offset;
    char* data = SSTR_CSTR_(content);

    int skiped = 0;

    do {
        skiped = 0;
        // trim spaces
        while (i < len && JSON_IS_SPACE(data[i])) {
            if (data[i] == '\n') {
                pos->line++;
                pos->col = 0;
            } else {
                pos->col++;
            }
            i++;
            pos->offset = i;
            skiped = 1;
        }
        // skip one line comment
        if (i + 1 < len && data[i] == '/' && data[i + 1] == '/') {
            i += 2;
            while (i < len && data[i] != '\n') {
                i++;
            }
            if (i < len && data[i] == '\n') {
                i++;
                pos->line++;
                pos->col = 0;
            }
            pos->offset = i;
            skiped = 1;
        }
        // skip multiple line comments
        if (i + 1 < len && data[i] == '/' && data[i + 1] == '*') {
            i += 2;
            pos->col += 2;
            int closed = 0;
            while (i + 1 < len) {
                if (data[i] == '*' && data[i + 1] == '/') {
                    i += 2;
                    pos->col += 2;
                    closed = 1;
                    break;
                }
                if (data[i] == '\n') {
                    pos->line++;
                    pos->col = 0;
                } else {
                    pos->col++;
                }
                i++;
            }
            if (!closed) {
                pos->offset = len;
                return -1;
            }
            pos->offset = i;
            skiped = 1;
        }
    } while (skiped);

    return 0;
}

static int json_next_token_(sstr_t content, struct json_pos* pos, sstr_t txt) {
    long len = (long)sstr_length(content);
    long i = pos->offset;
    char* data = SSTR_CSTR_(content);

    sstr_clear_fast_(txt);

    if (data == NULL || i >= len) {
        return JSON_TOKEN_EOF;
    }
    if (json_skip_space_comments(content, pos) < 0) {
        sstr_t e = PERROR(pos, "unterminated block comment");
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }
    i = pos->offset;
    if (i >= len) {
        return JSON_TOKEN_EOF;
    }

    int ch = data[i];
    switch (ch) {
        case '\"':
            return json_parse_string_token(content, pos, txt);
        case '[':
        case ']':
        case '{':
        case '}':
        case ':':
        case ',': {
            i++;
            pos->col++;
            pos->offset = i;
            return ch;
        }
        default:  // int, float, bool, null
            break;
    }
    // parse RFC 8259 JSON number
    int tk = JSON_TOKEN_INT;
    sstr_clear_fast_(txt);
    long start_pos = i;
    if (JSON_IS_DIGIT(ch) || ch == '-') {
        if (ch == '-') {
            i++;
            pos->col++;
            if (i >= len || !JSON_IS_DIGIT(data[i])) {
                pos->offset = i;
                sstr_t e = PERROR(pos, "invalid number: missing digits after '-'");
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }
        }
        if (data[i] == '0') {
            i++;
            pos->col++;
            if (i < len && JSON_IS_DIGIT(data[i])) {
                pos->offset = i;
                sstr_t e = PERROR(pos, "invalid number: leading zero not allowed");
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }
        } else {
            while (i < len && JSON_IS_DIGIT(data[i])) {
                i++;
                pos->col++;
            }
        }
        if (i < len && data[i] == '.') {
            tk = JSON_TOKEN_FLOAT;
            i++;
            pos->col++;
            if (i >= len || !JSON_IS_DIGIT(data[i])) {
                pos->offset = i;
                sstr_t e = PERROR(pos, "invalid number: missing fractional digits after '.'");
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }
            while (i < len && JSON_IS_DIGIT(data[i])) {
                i++;
                pos->col++;
            }
        }
        // Handle scientific notation (e/E followed by optional +/- and digits)
        if (i < len && (data[i] == 'e' || data[i] == 'E')) {
            tk = JSON_TOKEN_FLOAT;
            i++;
            pos->col++;
            if (i < len && (data[i] == '+' || data[i] == '-')) {
                i++;
                pos->col++;
            }
            if (i >= len || !JSON_IS_DIGIT(data[i])) {
                pos->offset = i;
                sstr_t e = PERROR(pos, "invalid number: missing exponent digits");
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }
            while (i < len && JSON_IS_DIGIT(data[i])) {
                i++;
                pos->col++;
            }
        }
        sstr_append_of_fast_(txt, data + start_pos, (size_t)(i - start_pos));
        pos->offset = i;
        return tk;
    }
    // parse true, false, null — detect by first char + fixed length
    long keyword_start = i;
    if (ch == 't' && i + 4 <= len && memcmp(data + i, "true", 4) == 0 &&
        (i + 4 >= len || !isalpha((unsigned char)data[i + 4]))) {
        i += 4;
        pos->col += 4;
        pos->offset = i;
        sstr_append_of_fast_(txt, "true", 4);
        return JSON_TOKEN_TRUE;
    }
    if (ch == 'f' && i + 5 <= len && memcmp(data + i, "false", 5) == 0 &&
        (i + 5 >= len || !isalpha((unsigned char)data[i + 5]))) {
        i += 5;
        pos->col += 5;
        pos->offset = i;
        sstr_append_of_fast_(txt, "false", 5);
        return JSON_TOKEN_FALSE;
    }
    if (ch == 'n' && i + 4 <= len && memcmp(data + i, "null", 4) == 0 &&
        (i + 4 >= len || !isalpha((unsigned char)data[i + 4]))) {
        i += 4;
        pos->col += 4;
        pos->offset = i;
        sstr_append_of_fast_(txt, "null", 4);
        return JSON_TOKEN_NULL;
    }
    // Unknown token — always advance at least 1 byte to avoid stalling
    if (isalpha((unsigned char)data[i])) {
        while (i < len && isalpha((unsigned char)data[i])) {
            i++;
            pos->col++;
        }
    } else {
        i++;
        pos->col++;
    }
    sstr_append_of_fast_(txt, data + keyword_start, (size_t)(i - keyword_start));
    pos->offset = i;

    sstr_t e = PERROR(pos, "unexpected token '%s'", SSTR_CSTR_(txt));
    sstr_clear(txt);
    sstr_append(txt, e);
    sstr_free(e);
    return JSON_ERROR;
}

static int json_check_trailing_eof(sstr_t content, struct json_pos* pos,
                                   sstr_t txt) {
    if (json_skip_space_comments(content, pos) < 0) {
        sstr_t e = PERROR(pos, "unterminated block comment");
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }
    if (pos->offset < (long)sstr_length(content)) {
        sstr_t e = PERROR(pos, "unexpected trailing data after JSON value");
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }
    return 0;
}

static void json_fill_error(struct json_error* err, int code,
                            const struct json_pos* pos, sstr_t txt) {
    if (err == NULL) return;
    err->code = code;
    err->line = pos ? pos->line + 1 : 0;
    err->col = pos ? pos->col + 1 : 0;
    err->offset = pos ? pos->offset : 0;
    if (code == 0) {
        err->message[0] = '\0';
        return;
    }
    if (txt != NULL && sstr_length(txt) > 0) {
        size_t n = sstr_length(txt);
        if (n >= sizeof(err->message)) n = sizeof(err->message) - 1;
        memcpy(err->message, SSTR_CSTR_(txt), n);
        err->message[n] = '\0';
    } else {
        snprintf(err->message, sizeof(err->message), "JSON parse error");
    }
}

// parse integer, set integer value to *val, put error string to txt.
// parse bool true to 1, and false to 0.
// ============================================================
// Signed integer unmarshal macro (handles all signed int types)
// ============================================================
#define DEFINE_UNMARSHAL_SCALAR_SIGNED(TYPE, CONV_TYPE, CONV_FN, MIN_VAL, MAX_VAL) \
static int json_unmarshal_scalar_##TYPE(sstr_t content, struct json_pos* pos,  \
                                        TYPE* val, sstr_t txt) {              \
    int tk = json_next_token(content, pos, txt);                               \
    if (tk == JSON_TOKEN_FALSE) {                                              \
        *val = 0;                                                              \
    } else if (tk == JSON_TOKEN_TRUE) {                                        \
        *val = 1;                                                              \
    } else if (tk != JSON_TOKEN_INT) {                                         \
        sstr_t e = PERROR(pos, "expected integer but got '%s'",                \
                          ptoken(tk, txt));                                     \
        sstr_clear(txt);                                                       \
        sstr_append(txt, e);                                                   \
        sstr_free(e);                                                          \
        return JSON_ERROR;                                                     \
    } else {                                                                   \
        char* endptr = NULL;                                                   \
        errno = 0;                                                             \
        CONV_TYPE temp_val = CONV_FN(SSTR_CSTR_(txt), &endptr, 10);           \
        if (errno == ERANGE || endptr == NULL || *endptr != '\0' ||            \
            temp_val > (MAX_VAL) || temp_val < (MIN_VAL)) {                    \
            sstr_t e = PERROR(pos, #TYPE " value out of range: '%s'",          \
                              SSTR_CSTR_(txt));                                \
            sstr_clear(txt);                                                   \
            sstr_append(txt, e);                                               \
            sstr_free(e);                                                      \
            return JSON_ERROR;                                                 \
        }                                                                      \
        *val = (TYPE)temp_val;                                                 \
    }                                                                          \
    return 0;                                                                  \
}

DEFINE_UNMARSHAL_SCALAR_SIGNED(int, long, strtol, INT_MIN, INT_MAX)
DEFINE_UNMARSHAL_SCALAR_SIGNED(long, long, strtol, LONG_MIN, LONG_MAX)
DEFINE_UNMARSHAL_SCALAR_SIGNED(int8_t, long, strtol, INT8_MIN, INT8_MAX)
DEFINE_UNMARSHAL_SCALAR_SIGNED(int16_t, long, strtol, INT16_MIN, INT16_MAX)
DEFINE_UNMARSHAL_SCALAR_SIGNED(int32_t, long, strtol, INT32_MIN, INT32_MAX)
DEFINE_UNMARSHAL_SCALAR_SIGNED(int64_t, long long, strtoll, INT64_MIN, INT64_MAX)

// ============================================================
// Floating-point unmarshal macro
// ============================================================
#define DEFINE_UNMARSHAL_SCALAR_FLOAT(TYPE, CONV_FN, MAX_VAL)                  \
static int json_unmarshal_scalar_##TYPE(sstr_t content, struct json_pos* pos,  \
                                        TYPE* val, sstr_t txt) {              \
    int tk = json_next_token(content, pos, txt);                               \
    if (tk != JSON_TOKEN_FLOAT && tk != JSON_TOKEN_INT) {                      \
        sstr_t e = PERROR(pos, "expected floating number but got '%s'",        \
                          ptoken(tk, txt));                                     \
        sstr_clear(txt);                                                       \
        sstr_append(txt, e);                                                   \
        sstr_free(e);                                                          \
        return JSON_ERROR;                                                     \
    } else {                                                                   \
        char* endptr = NULL;                                                   \
        errno = 0;                                                             \
        TYPE temp_val = CONV_FN(SSTR_CSTR_(txt), &endptr);                    \
        if (!(temp_val >= -(MAX_VAL) && temp_val <= (MAX_VAL)) ||              \
            endptr == NULL || *endptr != '\0') {                               \
            sstr_t e = PERROR(pos, #TYPE " format or range invalid: '%s'",     \
                              SSTR_CSTR_(txt));                                \
            sstr_clear(txt);                                                   \
            sstr_append(txt, e);                                               \
            sstr_free(e);                                                      \
            return JSON_ERROR;                                                 \
        }                                                                      \
        *val = temp_val;                                                       \
    }                                                                          \
    return 0;                                                                  \
}

DEFINE_UNMARSHAL_SCALAR_FLOAT(float, strtof, FLT_MAX)
DEFINE_UNMARSHAL_SCALAR_FLOAT(double, strtod, DBL_MAX)

/* Zero-copy fast path for plain JSON strings with no backslash escapes or
 * control characters (< 0x20). Leaves *pos unchanged and returns 0 on anything
 * requiring the full lexer (comments, escapes, null, syntax errors). */
static inline int json_read_unescaped_string_slice(sstr_t content,
                                                   struct json_pos* pos,
                                                   const char** out_ptr,
                                                   size_t* out_len) {
    const char* data = SSTR_CSTR_(content);
    long len = (long)sstr_length(content);
    long i = pos->offset;
    int line = pos->line;
    int col = pos->col;
    while (i < len && JSON_IS_SPACE(data[i])) {
        if (data[i] == '\n') {
            line++;
            col = 0;
        } else {
            col++;
        }
        i++;
    }
    if (i >= len || data[i] != '"') {
        return 0;
    }
    long start = i + 1;
    long j = start;
    while (j < len) {
        unsigned char ch = (unsigned char)data[j];
        if (ch == '"') {
            pos->offset = j + 1;
            pos->line = line;
            pos->col = col + (int)(j + 1 - i);
            *out_ptr = data + start;
            *out_len = (size_t)(j - start);
            return 1;
        }
        if (ch == '\\' || ch < 0x20) {
            return 0;
        }
        j++;
    }
    return 0;
}

// parse string value, create an sstr_t instance and set it to *val, put error
// string to txt if error occur.
static int json_unmarshal_scalar_sstr_t(sstr_t content, struct json_pos* pos,
                                        sstr_t* val, sstr_t txt) {
    const char* sp = NULL;
    size_t slen = 0;
    if (json_read_unescaped_string_slice(content, pos, &sp, &slen)) {
        sstr_t dup = sstr_of(sp, slen);
        if (dup == NULL) {
            return JSON_GEN_ERROR_MEMORY;
        }
        if (*val != NULL) {
            sstr_free(*val);
        }
        *val = dup;
        return 0;
    }
    int tk = json_next_token(content, pos, txt);
    if (tk == JSON_TOKEN_NULL) {
        if (*val != NULL) {
            sstr_free(*val);
            *val = NULL;
        }
        return 0;
    } else if (tk != JSON_TOKEN_STRING) {
        sstr_t e = PERROR(pos, "expected string but got '%s'", ptoken(tk, txt));
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    } else {
        sstr_t dup = sstr_dup(txt);
        if (dup == NULL) {
            return JSON_GEN_ERROR_MEMORY;
        }
        if (*val != NULL) {
            sstr_free(*val);
        }
        *val = dup;
    }
    return 0;
}

// parse enum value: read a JSON string and look up the corresponding int index
// in the enum_strings array. Falls back to parsing as int if not a string.
static int json_unmarshal_scalar_enum(sstr_t content, struct json_pos* pos,
                                      int* val, const char** enum_strings,
                                      int enum_count, sstr_t txt) {
    int tk = json_next_token(content, pos, txt);
    if (tk == JSON_TOKEN_STRING) {
        const char* s = SSTR_CSTR_(txt);
        size_t slen = sstr_length(txt);
        for (int i = 0; i < enum_count; i++) {
            if (strlen(enum_strings[i]) == slen &&
                memcmp(s, enum_strings[i], slen) == 0) {
                *val = i;
                return 0;
            }
        }
        sstr_t e = PERROR(pos, "unknown enum value '%s'", s);
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    } else if (tk == JSON_TOKEN_INT) {
        char* endptr = NULL;
        errno = 0;
        long temp_val = strtol(SSTR_CSTR_(txt), &endptr, 10);
        if (errno == ERANGE || endptr == NULL || *endptr != '\0' ||
            temp_val > INT_MAX || temp_val < INT_MIN) {
            sstr_t e = PERROR(pos, "enum integer value out of range: '%s'", SSTR_CSTR_(txt));
            sstr_clear(txt);
            sstr_append(txt, e);
            sstr_free(e);
            return JSON_ERROR;
        }
        *val = (int)temp_val;
        return 0;
    } else {
        sstr_t e = PERROR(pos, "expected string or integer for enum but got '%s'", ptoken(tk, txt));
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }
}

// ============================================================
// Unsigned integer unmarshal macro (handles all unsigned int types)
// ============================================================
#define DEFINE_UNMARSHAL_SCALAR_UNSIGNED(TYPE, CONV_TYPE, CONV_FN, MAX_VAL)     \
static int json_unmarshal_scalar_##TYPE(sstr_t content, struct json_pos* pos,  \
                                        TYPE* val, sstr_t txt) {              \
    int tk = json_next_token(content, pos, txt);                               \
    if (tk == JSON_TOKEN_FALSE) {                                              \
        *val = 0;                                                              \
    } else if (tk == JSON_TOKEN_TRUE) {                                        \
        *val = 1;                                                              \
    } else if (tk != JSON_TOKEN_INT) {                                         \
        sstr_t e = PERROR(pos, "expected integer but got '%s'",                \
                          ptoken(tk, txt));                                     \
        sstr_clear(txt);                                                       \
        sstr_append(txt, e);                                                   \
        sstr_free(e);                                                          \
        return JSON_ERROR;                                                     \
    } else {                                                                   \
        const char* s = SSTR_CSTR_(txt);                                      \
        while (*s == ' ') s++;                                                 \
        if (*s == '-') {                                                       \
            sstr_t e = PERROR(pos, #TYPE " cannot be negative: '%s'",          \
                              SSTR_CSTR_(txt));                                \
            sstr_clear(txt);                                                   \
            sstr_append(txt, e);                                               \
            sstr_free(e);                                                      \
            return JSON_ERROR;                                                 \
        }                                                                      \
        char* endptr = NULL;                                                   \
        errno = 0;                                                             \
        CONV_TYPE temp_val = CONV_FN(SSTR_CSTR_(txt), &endptr, 10);           \
        if (errno == ERANGE || endptr == NULL || *endptr != '\0' ||            \
            temp_val > (MAX_VAL)) {                                            \
            sstr_t e = PERROR(pos, #TYPE " value out of range: '%s'",          \
                              SSTR_CSTR_(txt));                                \
            sstr_clear(txt);                                                   \
            sstr_append(txt, e);                                               \
            sstr_free(e);                                                      \
            return JSON_ERROR;                                                 \
        }                                                                      \
        *val = (TYPE)temp_val;                                                 \
    }                                                                          \
    return 0;                                                                  \
}

DEFINE_UNMARSHAL_SCALAR_UNSIGNED(uint8_t, unsigned long, strtoul, UINT8_MAX)
DEFINE_UNMARSHAL_SCALAR_UNSIGNED(uint16_t, unsigned long, strtoul, UINT16_MAX)
DEFINE_UNMARSHAL_SCALAR_UNSIGNED(uint32_t, unsigned long, strtoul, UINT32_MAX)
DEFINE_UNMARSHAL_SCALAR_UNSIGNED(uint64_t, unsigned long long, strtoull, UINT64_MAX)

// Peek if the next non-whitespace/comment char is ']'. If so, consume it and return 1.
static inline int json_try_consume_rbracket(sstr_t content,
                                            struct json_pos* pos) {
    struct json_pos peek = *pos;
    if (json_skip_space_comments(content, &peek) < 0) {
        return -1;
    }
    if (peek.offset < (long)sstr_length(content) &&
        SSTR_CSTR_(content)[peek.offset] == ']') {
        peek.offset++;
        peek.col++;
        *pos = peek;
        return 1;
    }
    return 0;
}

// unmarshal array of enum values
static int json_unmarshal_array_internal_enum(sstr_t content,
                                              struct json_pos* pos,
                                              int** ptr, int* ptrlen,
                                              const char** enum_strings,
                                              int enum_count,
                                              sstr_t txt) {
    int tk = json_next_token(content, pos, txt);
    if (tk == JSON_TOKEN_NULL) {
        *ptr = NULL;
        *ptrlen = 0;
        return 0;
    }
    if (tk != JSON_TOKEN_LEFT_BRACKET) {
        sstr_t e = PERROR(pos, "expected '[' but got '%s'", ptoken(tk, txt));
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }
    int empty = json_try_consume_rbracket(content, pos);
    if (empty < 0) return JSON_ERROR;
    if (empty == 1) {
        *ptr = NULL;
        *ptrlen = 0;
        return 0;
    }
    int cap = 4;
    int len = 0;
    int* arr = (int*)JGENC_MALLOC(sizeof(int) * (size_t)cap);
    if (arr == NULL) return JSON_GEN_ERROR_MEMORY;
    while (1) {
        if (len >= cap) {
            cap *= 2;
            int* new_arr = (int*)JGENC_REALLOC(arr, sizeof(int) * (size_t)cap);
            if (new_arr == NULL) {
                JGENC_FREE(arr);
                return JSON_GEN_ERROR_MEMORY;
            }
            arr = new_arr;
        }
        int r = json_unmarshal_scalar_enum(content, pos, &arr[len],
                                           enum_strings, enum_count, txt);
        if (r != 0) {
            JGENC_FREE(arr);
            return r;
        }
        len++;
        int sep = json_next_token(content, pos, txt);
        if (sep == JSON_TOKEN_RIGHT_BRACKET) {
            break;
        }
        if (sep == JSON_TOKEN_COMMA) {
            continue;
        }
        JGENC_FREE(arr);
        sstr_t e = PERROR(pos, "expected ',' or ']' in enum array");
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }
    *ptr = arr;
    *ptrlen = len;
    return 0;
}

/* Zero-copy raw-byte JSON value skipper.
 * Scans strings, numbers, literals, objects, and arrays directly in `content`
 * without copying any bytes into `txt` or making heap allocations.
 * Enforces JSON_MAX_DEPTH and validates matching braces/brackets & escapes. */
static int json_skip_string_raw(const char* data, long len,
                                struct json_pos* pos) {
    long i = pos->offset;
    int line = pos->line;
    int col = pos->col;
    if (i >= len || data[i] != '"') return -1;
    i++;
    col++;
    while (i < len) {
        unsigned char c = (unsigned char)data[i];
        if (c == '"') {
            pos->offset = i + 1;
            pos->line = line;
            pos->col = col + 1;
            return 0;
        }
        if (c == '\\') {
            if (i + 1 >= len) return -1;
            unsigned char esc = (unsigned char)data[i + 1];
            if (esc == 'u') {
                if (i + 5 >= len) return -1;
                if (parse_hex4((const unsigned char*)&data[i + 2]) < 0) {
                    return -1;
                }
                i += 6;
                col += 6;
            } else if (esc == '"' || esc == '\\' || esc == '/' ||
                       esc == 'b' || esc == 'f' || esc == 'n' ||
                       esc == 'r' || esc == 't') {
                i += 2;
                col += 2;
            } else {
                return -1;
            }
            continue;
        }
        if (c < 0x20 && c != '\n' && c != '\r' && c != '\t') return -1;
        if (c == '\n') {
            line++;
            col = 0;
        } else {
            col++;
        }
        i++;
    }
    return -1;
}

static int json_skip_primitive_raw(const char* data, long len,
                                   struct json_pos* pos) {
    long i = pos->offset;
    if (i >= len) return -1;
    char ch = data[i];
    if (ch == 't') {
        if (i + 4 <= len && memcmp(data + i, "true", 4) == 0 &&
            (i + 4 >= len || !isalpha((unsigned char)data[i + 4]))) {
            pos->offset = i + 4;
            pos->col += 4;
            return 0;
        }
        return -1;
    }
    if (ch == 'f') {
        if (i + 5 <= len && memcmp(data + i, "false", 5) == 0 &&
            (i + 5 >= len || !isalpha((unsigned char)data[i + 5]))) {
            pos->offset = i + 5;
            pos->col += 5;
            return 0;
        }
        return -1;
    }
    if (ch == 'n') {
        if (i + 4 <= len && memcmp(data + i, "null", 4) == 0 &&
            (i + 4 >= len || !isalpha((unsigned char)data[i + 4]))) {
            pos->offset = i + 4;
            pos->col += 4;
            return 0;
        }
        return -1;
    }
    if (ch == '-' || JSON_IS_DIGIT(ch)) {
        long start = i;
        if (ch == '-') {
            i++;
            if (i >= len || !JSON_IS_DIGIT(data[i])) return -1;
        }
        if (data[i] == '0') {
            i++;
            if (i < len && JSON_IS_DIGIT(data[i])) return -1;
        } else {
            while (i < len && JSON_IS_DIGIT(data[i])) i++;
        }
        if (i < len && data[i] == '.') {
            i++;
            if (i >= len || !JSON_IS_DIGIT(data[i])) return -1;
            while (i < len && JSON_IS_DIGIT(data[i])) i++;
        }
        if (i < len && (data[i] == 'e' || data[i] == 'E')) {
            i++;
            if (i < len && (data[i] == '+' || data[i] == '-')) i++;
            if (i >= len || !JSON_IS_DIGIT(data[i])) return -1;
            while (i < len && JSON_IS_DIGIT(data[i])) i++;
        }
        pos->col += (int)(i - start);
        pos->offset = i;
        return 0;
    }
    return -1;
}

static int json_unmarshal_ignore_value(sstr_t content, struct json_pos* pos,
                                       sstr_t txt) {
    /* Fast path for skipping plain unescaped string values (common in selective parse). */
    const char* skip_p;
    size_t skip_l;
    if (json_read_unescaped_string_slice(content, pos, &skip_p, &skip_l)) {
        return 0;
    }

    /* Iterative state machine with explicit container stack (no recursion).
       Bit value 1 = object '{', 0 = array '['. */
    unsigned char stack[JSON_MAX_DEPTH + 1];
    int depth = 0;
    const char* data = SSTR_CSTR_(content);
    long len = (long)sstr_length(content);
    /* Expecting: 0 = value, 1 = comma-or-close, 2 = object-key-or-close */
    int state = 0;

    for (;;) {
        if (pos->offset < len) {
            char c0 = data[pos->offset];
            if (JSON_IS_SPACE(c0) || c0 == '/') {
                if (json_skip_space_comments(content, pos) < 0) {
                    goto fail;
                }
            }
        }
        if (pos->offset >= len) {
            goto fail;
        }
        char ch = data[pos->offset];

        if (state == 0) {
            if (ch == '"') {
                if (json_skip_string_raw(data, len, pos) < 0) goto fail;
                if (depth == 0) return 0;
                state = 1;
            } else if (ch == '{') {
                if (depth >= JSON_MAX_DEPTH) goto fail;
                stack[depth++] = 1;
                pos->offset++;
                pos->col++;
                /* Check empty object '{}' */
                if (json_skip_space_comments(content, pos) < 0) goto fail;
                if (pos->offset < len && data[pos->offset] == '}') {
                    pos->offset++;
                    pos->col++;
                    depth--;
                    if (depth == 0) return 0;
                    state = 1;
                } else {
                    state = 2;
                }
            } else if (ch == '[') {
                if (depth >= JSON_MAX_DEPTH) goto fail;
                stack[depth++] = 0;
                pos->offset++;
                pos->col++;
                /* Check empty array '[]' */
                if (json_skip_space_comments(content, pos) < 0) goto fail;
                if (pos->offset < len && data[pos->offset] == ']') {
                    pos->offset++;
                    pos->col++;
                    depth--;
                    if (depth == 0) return 0;
                    state = 1;
                } else {
                    state = 0;
                }
            } else {
                if (json_skip_primitive_raw(data, len, pos) < 0) goto fail;
                if (depth == 0) return 0;
                state = 1;
            }
        } else if (state == 2) {
            /* Expecting object key string followed by ':' */
            if (ch != '"') goto fail;
            if (json_skip_string_raw(data, len, pos) < 0) goto fail;
            if (json_skip_space_comments(content, pos) < 0) goto fail;
            if (pos->offset >= len || data[pos->offset] != ':') goto fail;
            pos->offset++;
            pos->col++;
            state = 0;
        } else {
            /* state == 1: expecting ',' or closing '}' / ']' */
            int is_obj = stack[depth - 1];
            if (ch == (is_obj ? '}' : ']')) {
                pos->offset++;
                pos->col++;
                depth--;
                if (depth == 0) return 0;
                state = 1;
            } else if (ch == ',') {
                pos->offset++;
                pos->col++;
                state = is_obj ? 2 : 0;
            } else {
                goto fail;
            }
        }
    }

fail: {
    sstr_t e = PERROR(pos, "malformed JSON value while skipping");
    sstr_clear(txt);
    sstr_append(txt, e);
    sstr_free(e);
    return JSON_ERROR;
}
}

static int json_field_is_selected(const struct json_parse_param* param,
                                  const struct json_field_offset_item* fi) {
    int word_index;
    if (param->field_mask == NULL) {
        return 1;
    }
    if (fi->field_index < 0) {
        return 0;
    }
    word_index = fi->field_index / 64;
    if (word_index >= param->field_mask_word_count) {
        return 0;
    }
    return (param->field_mask[word_index] &
            (UINT64_C(1) << (fi->field_index % 64))) != 0;
}

static void json_clear_struct_value(void* instance_ptr, const char* struct_name);

static const struct json_nested_mask* json_find_nested_mask(
        const struct json_parse_param* param, int field_index) {
    int i;
    if (param->nested_masks == NULL || param->nested_mask_count <= 0) {
        return NULL;
    }
    for (i = 0; i < param->nested_mask_count; i++) {
        if (param->nested_masks[i].field_index == field_index) {
            return &param->nested_masks[i];
        }
    }
    return NULL;
}

static struct json_field_offset_item* json_array_length_field(
    const struct json_field_offset_item* fi) {
    /* Build "field_name_len" on the stack to avoid sstr_t allocation. */
    size_t name_len = strlen(fi->field_name);
    size_t buf_len = name_len + 4; /* "_len" */
    char buf[256];
    if (buf_len >= sizeof(buf)) {
        /* Fallback for very long names — should never happen in practice. */
        sstr_t s = sstr(fi->field_name);
        sstr_append_cstr(s, "_len");
        struct json_field_offset_item* r =
            json_field_offset_item_find(fi->struct_name, sstr_cstr(s));
        sstr_free(s);
        return r;
    }
    memcpy(buf, fi->field_name, name_len);
    memcpy(buf + name_len, "_len", 5); /* includes '\0' */
    return json_field_offset_item_find(fi->struct_name, buf);
}

static void json_clear_oneof_value(void* value_ptr,
                                   const struct json_field_offset_item* fi);

static void json_clear_map_value(void* value_ptr,
                                 const struct json_field_offset_item* fi) {
    switch (fi->map_value_type) {
        case FIELD_TYPE_SSTR:
            sstr_free(*(sstr_t*)value_ptr);
            *(sstr_t*)value_ptr = NULL;
            break;
        case FIELD_TYPE_STRUCT:
            json_clear_struct_value(value_ptr, fi->field_type_name);
            break;
        case FIELD_TYPE_ONEOF:
            json_clear_oneof_value(value_ptr, fi);
            break;
        default:
            break;
    }
}

static void json_clear_map_container(void* map_ptr,
                                     const struct json_field_offset_item* fi) {
    char* entries = *(char**)map_ptr;
    int len = *(int*)((char*)map_ptr + sizeof(void*));
    int i;

    for (i = 0; i < len; i++) {
        char* entry = entries + (size_t)i * fi->map_entry_size;
        sstr_free(*(sstr_t*)entry);
        json_clear_map_value(entry + fi->map_value_offset, fi);
    }
    JGENC_FREE(entries);
    *(char**)map_ptr = NULL;
    *(int*)((char*)map_ptr + sizeof(void*)) = 0;
}

static void json_clear_oneof_value(void* value_ptr,
                                   const struct json_field_offset_item* fi) {
    int tag;

    if (fi->oneof_variant_structs != NULL && fi->enum_count > 0) {
        tag = *(int*)((char*)value_ptr + fi->oneof_tag_offset);
        if (tag >= 0 && tag < fi->enum_count) {
            json_clear_struct_value((char*)value_ptr + fi->oneof_value_offset,
                                    fi->oneof_variant_structs[tag]);
        }
    }
    memset(value_ptr, 0, (size_t)fi->type_size);
}

static void json_clear_field_value(void* instance_ptr,
                                   const struct json_field_offset_item* fi) {
    char* field_ptr = (char*)instance_ptr + fi->offset;
    int i;

    if (fi->field_type == FIELD_TYPE_MAP) {
        if (fi->is_array) {
            struct json_field_offset_item* len_fi = json_array_length_field(fi);
            int len = len_fi ? *(int*)((char*)instance_ptr + len_fi->offset) : 0;
            char* arr = *(char**)field_ptr;
            for (i = 0; i < len; i++) {
                json_clear_map_container(arr + (size_t)i * fi->type_size, fi);
            }
            JGENC_FREE(arr);
            *(char**)field_ptr = NULL;
            if (len_fi) {
                *(int*)((char*)instance_ptr + len_fi->offset) = 0;
            }
        } else {
            json_clear_map_container(field_ptr, fi);
        }
        if (fi->has_field_offset >= 0) {
            *(bool*)((char*)instance_ptr + fi->has_field_offset) = false;
        }
        return;
    }

    if (fi->is_array && fi->array_size > 0) {
        if (fi->field_type == FIELD_TYPE_SSTR) {
            for (i = 0; i < fi->array_size; i++) {
                sstr_free(((sstr_t*)field_ptr)[i]);
                ((sstr_t*)field_ptr)[i] = NULL;
            }
        } else if (fi->field_type == FIELD_TYPE_STRUCT) {
            for (i = 0; i < fi->array_size; i++) {
                json_clear_struct_value(field_ptr + (size_t)i * fi->type_size,
                                        fi->field_type_name);
            }
        } else if (fi->field_type == FIELD_TYPE_ONEOF) {
            for (i = 0; i < fi->array_size; i++) {
                json_clear_oneof_value(field_ptr + (size_t)i * fi->type_size, fi);
            }
        } else if (fi->field_type == FIELD_TYPE_FLOAT) {
            for (i = 0; i < fi->array_size; i++) {
                ((float*)field_ptr)[i] = 0.0f;
            }
        } else if (fi->field_type == FIELD_TYPE_DOUBLE) {
            for (i = 0; i < fi->array_size; i++) {
                ((double*)field_ptr)[i] = 0.0;
            }
        } else {
            memset(field_ptr, 0, (size_t)fi->type_size * (size_t)fi->array_size);
        }
        if (fi->has_field_offset >= 0) {
            *(bool*)((char*)instance_ptr + fi->has_field_offset) = false;
        }
        return;
    }

    if (fi->is_array) {
        struct json_field_offset_item* len_fi = json_array_length_field(fi);
        int len = len_fi ? *(int*)((char*)instance_ptr + len_fi->offset) : 0;
        char* arr = *(char**)field_ptr;

        if (fi->field_type == FIELD_TYPE_SSTR) {
            for (i = 0; i < len; i++) {
                sstr_free(((sstr_t*)arr)[i]);
            }
        } else if (fi->field_type == FIELD_TYPE_STRUCT) {
            for (i = 0; i < len; i++) {
                json_clear_struct_value(arr + (size_t)i * fi->type_size,
                                        fi->field_type_name);
            }
        } else if (fi->field_type == FIELD_TYPE_ONEOF) {
            for (i = 0; i < len; i++) {
                json_clear_oneof_value(arr + (size_t)i * fi->type_size, fi);
            }
        }

        JGENC_FREE(arr);
        *(char**)field_ptr = NULL;
        if (len_fi) {
            *(int*)((char*)instance_ptr + len_fi->offset) = 0;
        }
        if (fi->has_field_offset >= 0) {
            *(bool*)((char*)instance_ptr + fi->has_field_offset) = false;
        }
        return;
    }

    switch (fi->field_type) {
        case FIELD_TYPE_FLOAT:
            *(float*)field_ptr = 0.0f;
            break;
        case FIELD_TYPE_DOUBLE:
            *(double*)field_ptr = 0.0;
            break;
        case FIELD_TYPE_SSTR:
            sstr_free(*(sstr_t*)field_ptr);
            *(sstr_t*)field_ptr = NULL;
            break;
        case FIELD_TYPE_STRUCT:
            json_clear_struct_value(field_ptr, fi->field_type_name);
            break;
        case FIELD_TYPE_ONEOF:
            json_clear_oneof_value(field_ptr, fi);
            break;
        default:
            memset(field_ptr, 0, (size_t)fi->type_size);
            break;
    }
    if (fi->has_field_offset >= 0) {
        *(bool*)((char*)instance_ptr + fi->has_field_offset) = false;
    }
}

static void json_clear_struct_value(void* instance_ptr, const char* struct_name) {
    int i;
    for (i = 0; json_field_offset_item[i].field_name != NULL; i++) {
        struct json_field_offset_item* fi = &json_field_offset_item[i];
        if (fi->field_index < 0) {
            continue;
        }
        if (strcmp(fi->struct_name, struct_name) != 0) {
            continue;
        }
        json_clear_field_value(instance_ptr, fi);
    }
}

/**
 * @brief Scan a JSON object for a specific string-valued key without consuming
 *        the object.  Used by oneof (tagged union) unmarshal to discover the
 *        discriminator value before dispatching to the correct variant.
 *
 * On entry *pos must point just past the opening '{' of the object.
 * On return *pos is restored to that same location regardless of success or
 * failure.
 *
 * @param content   Full JSON input string.
 * @param pos       Current parse position (saved/restored).
 * @param tag_field The JSON key name to look for (e.g. "type").
 * @param out_value On success, receives the string value of the tag field.
 *                  Caller must free with sstr_free().
 * @param txt       Error / debug message buffer.
 * @return 0 on success, -1 on error (tag key not found or parse error).
 */
static int json_scan_tag_value(sstr_t content, struct json_pos* pos,
                               const char* tag_field, sstr_t out_value,
                               sstr_t txt) {
    struct json_pos saved = *pos;
    int found = 0;
    int expect_comma = 0;

    while (1) {
        int tk = json_next_token(content, pos, txt);
        if (tk == JSON_TOKEN_RIGHT_BRACE || tk == JSON_TOKEN_EOF ||
            tk == JSON_ERROR) {
            break;
        }
        if (expect_comma) {
            if (tk != JSON_TOKEN_COMMA) break;
            tk = json_next_token(content, pos, txt);
        }
        if (tk != JSON_TOKEN_STRING) {
            break;
        }
        int is_tag = (strcmp(SSTR_CSTR_(txt), tag_field) == 0);

        int colon_tk = json_next_token(content, pos, txt);
        if (colon_tk != JSON_TOKEN_COLON) {
            break;
        }

        if (is_tag) {
            int val_tk = json_next_token(content, pos, txt);
            if (val_tk == JSON_TOKEN_STRING) {
                sstr_append(out_value, txt);
                found = 1;
            }
            break;
        }
        if (json_unmarshal_ignore_value(content, pos, txt) != 0) {
            break;
        }
        expect_comma = 1;
    }

    *pos = saved;
    if (!found) {
        sstr_t e = PERROR(pos, "oneof: tag field \"%s\" not found", tag_field);
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return -1;
    }
    return 0;
}

static int json_unmarshal_oneof_internal(sstr_t content, struct json_pos* pos,
                                         void* instance,
                                         const char* tag_field,
                                         const char** variant_names,
                                         const char** variant_struct_names,
                                         int variant_count,
                                         int tag_offset, int value_offset,
                                         int depth, sstr_t txt) {
    struct json_pos saved = *pos;

    int tk = json_next_token(content, pos, txt);
    if (tk == JSON_TOKEN_EOF || tk == JSON_ERROR) {
        return -1;
    }
    if (tk != JSON_TOKEN_LEFT_BRACE) {
        sstr_t e = PERROR(pos, "oneof: expected '{' but got '%s'", ptoken(tk, txt));
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return -1;
    }

    sstr_t tag_value = sstr_new();
    if (tag_value == NULL) return JSON_GEN_ERROR_MEMORY;
    int r = json_scan_tag_value(content, pos, tag_field, tag_value, txt);
    if (r < 0) {
        sstr_free(tag_value);
        return -1;
    }

    int matched = -1;
    int i;
    for (i = 0; i < variant_count; i++) {
        if (strcmp(sstr_cstr(tag_value), variant_names[i]) == 0) {
            matched = i;
            break;
        }
    }
    if (matched < 0) {
        sstr_t e = PERROR(pos, "oneof: unknown tag value \"%s\"",
                          sstr_cstr(tag_value));
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        sstr_free(tag_value);
        return -1;
    }
    sstr_free(tag_value);

    *(int*)((char*)instance + tag_offset) = matched;

    /* Initialize matched variant with its declared default values */
    struct json_field_offset_item* vmeta =
        json_field_offset_item_find(variant_struct_names[matched], "");
    if (vmeta != NULL && vmeta->init_fn != NULL) {
        vmeta->init_fn((char*)instance + value_offset);
    }

    *pos = saved;

    struct json_parse_param sub;
    sub.instance_ptr = (char*)instance + value_offset;
    sub.in_array = 0;
    sub.in_struct = 1;
    sub.depth = depth + 1;
    sub.struct_name = variant_struct_names[matched];
    sub.field_name = "";
    sub.field_mask = NULL;
    sub.field_mask_word_count = 0;
    sub.nested_masks = NULL;
    sub.nested_mask_count = 0;
    r = json_unmarshal_struct_internal(content, pos, &sub, txt);
    if (r != 0) {
        return -1;
    }
    return 0;
}

static int json_unmarshal_array_internal_oneof(
    sstr_t content, struct json_pos* pos,
    void** arr_pp, int* ptrlen, int element_size,
    const char* tag_field,
    const char** variant_names,
    const char** variant_struct_names,
    int variant_count,
    int tag_offset, int value_offset,
    int depth, sstr_t txt) {

    int tk = json_next_token(content, pos, txt);
    if (tk == JSON_TOKEN_NULL) {
        *arr_pp = NULL;
        *ptrlen = 0;
        return 0;
    }
    if (tk != JSON_TOKEN_LEFT_BRACKET) {
        sstr_t e = PERROR(pos, "expected '[' but got %s", ptoken(tk, txt));
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return -1;
    }

    int empty = json_try_consume_rbracket(content, pos);
    if (empty < 0) return -1;
    if (empty == 1) {
        *arr_pp = NULL;
        *ptrlen = 0;
        return 0;
    }

    char* arr = NULL;
    int len = 0;
    int cap = 0;

    while (1) {
        if (len >= cap) {
            cap = cap == 0 ? 4 : cap * 2;
            char* new_arr = (char*)JGENC_REALLOC(arr, (size_t)cap * (size_t)element_size);
            if (!new_arr) {
                for (int k = 0; k < len; ++k) {
                    char* el = arr + (size_t)k * (size_t)element_size;
                    int tag = *(int*)(el + tag_offset);
                    if (tag >= 0 && tag < variant_count) {
                        json_clear_struct_value(el + value_offset, variant_struct_names[tag]);
                    }
                }
                JGENC_FREE(arr);
                *arr_pp = NULL;
                *ptrlen = 0;
                return -1;
            }
            arr = new_arr;
        }
        char* elem_ptr = arr + (size_t)len * (size_t)element_size;
        memset(elem_ptr, 0, (size_t)element_size);
        *(int*)(elem_ptr + tag_offset) = -1;

        int r = json_unmarshal_oneof_internal(
            content, pos, elem_ptr,
            tag_field, variant_names, variant_struct_names,
            variant_count, tag_offset, value_offset, depth, txt);
        if (r != 0) {
            /* Clean up failing element (if tag was matched) and all prior elements */
            int fail_tag = *(int*)(elem_ptr + tag_offset);
            if (fail_tag >= 0 && fail_tag < variant_count) {
                json_clear_struct_value(elem_ptr + value_offset, variant_struct_names[fail_tag]);
            }
            for (int k = 0; k < len; ++k) {
                char* el = arr + (size_t)k * (size_t)element_size;
                int tag = *(int*)(el + tag_offset);
                if (tag >= 0 && tag < variant_count) {
                    json_clear_struct_value(el + value_offset, variant_struct_names[tag]);
                }
            }
            JGENC_FREE(arr);
            *arr_pp = NULL;
            *ptrlen = 0;
            return -1;
        }
        len++;

        int sep = json_next_token(content, pos, txt);
        if (sep == JSON_TOKEN_RIGHT_BRACKET) {
            break;
        }
        if (sep == JSON_TOKEN_COMMA) {
            continue;
        }
        for (int k = 0; k < len; ++k) {
            char* el = arr + (size_t)k * (size_t)element_size;
            int tag = *(int*)(el + tag_offset);
            if (tag >= 0 && tag < variant_count) {
                json_clear_struct_value(el + value_offset, variant_struct_names[tag]);
            }
        }
        JGENC_FREE(arr);
        *arr_pp = NULL;
        *ptrlen = 0;
        return -1;
    }

    if (len > 0 && len < cap) {
        char* shrunk = (char*)JGENC_REALLOC(arr, (size_t)len * (size_t)element_size);
        if (shrunk) arr = shrunk;
    }
    *arr_pp = arr;
    *ptrlen = len;
    return 0;
}

// ============================================================
// Array unmarshal macro (handles all scalar array types)
// ============================================================
#define DEFINE_UNMARSHAL_ARRAY_INTERNAL(TYPE)                                   \
static int json_unmarshal_array_internal_##TYPE(sstr_t content,                \
                                                struct json_pos* pos,          \
                                                TYPE** ptr, int* ptrlen,       \
                                                sstr_t txt) {                  \
    *ptr = NULL;                                                               \
    *ptrlen = 0;                                                               \
    int tk = json_next_token(content, pos, txt);                               \
    if (tk != JSON_TOKEN_LEFT_BRACKET) {                                       \
        sstr_t e = PERROR(pos, "expected '[' but got %s", ptoken(tk, txt));    \
        sstr_clear(txt);                                                       \
        sstr_append(txt, e);                                                   \
        sstr_free(e);                                                          \
        return JSON_ERROR;                                                     \
    }                                                                          \
    int empty = json_try_consume_rbracket(content, pos);                       \
    if (empty < 0) return JSON_ERROR;                                          \
    if (empty == 1) return 0;                                                  \
    int cap_ = 0;                                                              \
    while (1) {                                                                \
        TYPE res = 0;                                                          \
        int r = json_unmarshal_scalar_##TYPE(content, pos, &res, txt);         \
        if (r != 0) {                                                          \
            return r;                                                          \
        }                                                                      \
        if (*ptrlen >= cap_) {                                                 \
            cap_ = cap_ == 0 ? 4 : cap_ * 2;                                   \
            TYPE* np_ = (TYPE*)JGENC_REALLOC(*ptr, (size_t)cap_ * sizeof(TYPE));\
            if (!np_) return JSON_GEN_ERROR_MEMORY;                            \
            *ptr = np_;                                                        \
        }                                                                      \
        (*ptr)[*ptrlen] = res;                                                 \
        *ptrlen = *ptrlen + 1;                                                 \
        int tk2 = json_next_token(content, pos, txt);                          \
        if (tk2 == JSON_TOKEN_RIGHT_BRACKET) {                                 \
            return 0;                                                          \
        }                                                                      \
        if (tk2 == JSON_TOKEN_COMMA) {                                         \
            continue;                                                          \
        }                                                                      \
        sstr_t e = PERROR(pos, "expected ',' or ']' in array");                \
        sstr_clear(txt);                                                       \
        sstr_append(txt, e);                                                   \
        sstr_free(e);                                                          \
        return JSON_ERROR;                                                     \
    }                                                                          \
}

DEFINE_UNMARSHAL_ARRAY_INTERNAL(int)
DEFINE_UNMARSHAL_ARRAY_INTERNAL(long)
DEFINE_UNMARSHAL_ARRAY_INTERNAL(float)
DEFINE_UNMARSHAL_ARRAY_INTERNAL(double)

static int json_unmarshal_array_internal_sstr_t(sstr_t content,
                                                struct json_pos* pos,
                                                sstr_t** ptr, int* ptrlen,
                                                sstr_t txt) {
    *ptr = NULL;
    *ptrlen = 0;
    int tk = json_next_token(content, pos, txt);
    if (tk != JSON_TOKEN_LEFT_BRACKET) {
        sstr_t e = PERROR(pos, "expected '[' but got %s", ptoken(tk, txt));
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }

    int empty = json_try_consume_rbracket(content, pos);
    if (empty < 0) return JSON_ERROR;
    if (empty == 1) return 0;

    int cap_ = 0;
    while (1) {
        sstr_t res = NULL;
        int r = json_unmarshal_scalar_sstr_t(content, pos, &res, txt);
        if (r != 0) {
            return r;
        }
        if (*ptrlen >= cap_) {
            cap_ = cap_ == 0 ? 4 : cap_ * 2;
            sstr_t* np_ = (sstr_t*)JGENC_REALLOC(*ptr, (size_t)cap_ * sizeof(sstr_t));
            if (!np_) {
                sstr_free(res);
                return JSON_GEN_ERROR_MEMORY;
            }
            *ptr = np_;
        }
        (*ptr)[*ptrlen] = res;
        *ptrlen = *ptrlen + 1;
        int tk2 = json_next_token(content, pos, txt);
        if (tk2 == JSON_TOKEN_RIGHT_BRACKET) {
            return 0;
        }
        if (tk2 == JSON_TOKEN_COMMA) {
            continue;
        }
        sstr_t e = PERROR(pos, "expected ',' or ']' in string array");
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }
}

DEFINE_UNMARSHAL_ARRAY_INTERNAL(int8_t)
DEFINE_UNMARSHAL_ARRAY_INTERNAL(int16_t)
DEFINE_UNMARSHAL_ARRAY_INTERNAL(int32_t)
DEFINE_UNMARSHAL_ARRAY_INTERNAL(int64_t)
DEFINE_UNMARSHAL_ARRAY_INTERNAL(uint8_t)
DEFINE_UNMARSHAL_ARRAY_INTERNAL(uint16_t)
DEFINE_UNMARSHAL_ARRAY_INTERNAL(uint32_t)
DEFINE_UNMARSHAL_ARRAY_INTERNAL(uint64_t)

#define DEFINE_UNMARSHAL_ARRAY_PUBLIC(TYPE)                                     \
int json_unmarshal_array_##TYPE(sstr_t content, TYPE** ptr, int* len) {        \
    *ptr = NULL;                                                               \
    *len = 0;                                                                  \
    struct json_pos pos;                                                        \
    pos.line = 0;                                                              \
    pos.col = 0;                                                               \
    pos.offset = 0;                                                            \
    sstr_t txt = sstr_new();                                                   \
    int r = json_unmarshal_array_internal_##TYPE(content, &pos, ptr, len,      \
                                                  txt);                        \
    if (r == 0) {                                                              \
        r = json_check_trailing_eof(content, &pos, txt);                       \
    }                                                                          \
    if (r != 0) {                                                              \
        JGENC_FREE(*ptr);                                                      \
        *ptr = NULL;                                                           \
        *len = 0;                                                              \
    }                                                                          \
    sstr_free(txt);                                                            \
    return r;                                                                  \
}

DEFINE_UNMARSHAL_ARRAY_PUBLIC(int)
DEFINE_UNMARSHAL_ARRAY_PUBLIC(long)
DEFINE_UNMARSHAL_ARRAY_PUBLIC(float)
DEFINE_UNMARSHAL_ARRAY_PUBLIC(double)

int json_unmarshal_array_sstr_t(sstr_t content, sstr_t** ptr, int* len) {
    *ptr = NULL;
    *len = 0;
    struct json_pos pos;
    pos.line = 0;
    pos.col = 0;
    pos.offset = 0;
    sstr_t txt = sstr_new();
    int r = json_unmarshal_array_internal_sstr_t(content, &pos, ptr, len, txt);
    if (r == 0) {
        r = json_check_trailing_eof(content, &pos, txt);
    }
    if (r != 0) {
#ifdef JSON_DEBUG
        printf("ERROR: %s\n", sstr_cstr(txt));
#endif
        int i;
        for (i = 0; i < *len; ++i) {
            sstr_free((*ptr)[i]);
        }
        JGENC_FREE(*ptr);
        *ptr = NULL;
        *len = 0;
    }
    sstr_free(txt);
    return r;
}

DEFINE_UNMARSHAL_ARRAY_PUBLIC(int8_t)
DEFINE_UNMARSHAL_ARRAY_PUBLIC(int16_t)
DEFINE_UNMARSHAL_ARRAY_PUBLIC(int32_t)
DEFINE_UNMARSHAL_ARRAY_PUBLIC(int64_t)
DEFINE_UNMARSHAL_ARRAY_PUBLIC(uint8_t)
DEFINE_UNMARSHAL_ARRAY_PUBLIC(uint16_t)
DEFINE_UNMARSHAL_ARRAY_PUBLIC(uint32_t)
DEFINE_UNMARSHAL_ARRAY_PUBLIC(uint64_t)

static int json_unmarshal_struct_internal(sstr_t content, struct json_pos* pos,
                                          struct json_parse_param* param,
                                          sstr_t txt);

static int json_unmarshal_array_internal(sstr_t content, struct json_pos* pos,
                                         struct json_parse_param* param,
                                         int* len, sstr_t txt) {
    *len = 0;
    *(void**)param->instance_ptr = NULL;
    struct json_field_offset_item* field =
        json_field_offset_item_find(param->struct_name, "");
    if (field == NULL) {
        sstr_t e = PERROR(pos, "struct %s not found", param->struct_name);
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_GEN_ERROR_NOT_FOUND;
    }

    int tk = json_next_token(content, pos, txt);
    if (tk != JSON_TOKEN_LEFT_BRACKET) {
        sstr_t e = PERROR(pos, "expected '[' but got %s", ptoken(tk, txt));
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_GEN_ERROR_PARSE;
    }

    int empty = json_try_consume_rbracket(content, pos);
    if (empty < 0) return JSON_GEN_ERROR_PARSE;
    if (empty == 1) {
        return JSON_GEN_SUCCESS;
    }

    int cap_ = 0;
    while (1) {
        /* Grow array buffer in-place — avoids per-element malloc + memcpy + free */
        if (*len >= cap_) {
            cap_ = cap_ == 0 ? 4 : cap_ * 2;
            void* cur = *(void**)param->instance_ptr;
            void* pptr = cur ? JGENC_REALLOC(cur, (size_t)cap_ * (size_t)field->type_size)
                             : JGENC_MALLOC((size_t)cap_ * (size_t)field->type_size);
            if (pptr == NULL) {
                sstr_t e = PERROR(pos, "memory reallocation failed for array");
                sstr_clear(txt);
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_GEN_ERROR_MEMORY;
            }
            *(void**)param->instance_ptr = pptr;
        }

        char* elem_ptr = (char*)(*(void**)param->instance_ptr) +
                         (size_t)(*len) * (size_t)field->type_size;
        memset(elem_ptr, 0, (size_t)field->type_size);
        if (field->init_fn != NULL) {
            field->init_fn(elem_ptr);
        }

        struct json_parse_param sub_param;
        sub_param.instance_ptr = elem_ptr;
        sub_param.in_array = 0;
        sub_param.in_struct = 1;
        sub_param.depth = param->depth + 1;
        sub_param.struct_name = param->struct_name;
        sub_param.field_name = param->field_name;
        sub_param.field_mask = NULL;
        sub_param.field_mask_word_count = 0;
        sub_param.nested_masks = NULL;
        sub_param.nested_mask_count = 0;

        int r = json_unmarshal_struct_internal(content, pos, &sub_param, txt);
        if (r != 0) {
            /* Clear partially parsed element before returning error */
            json_clear_struct_value(elem_ptr, param->struct_name);
            return r < 0 ? r : JSON_GEN_ERROR_PARSE;
        }
        *len = *len + 1;

        int sep = json_next_token(content, pos, txt);
        if (sep == JSON_TOKEN_RIGHT_BRACKET) {
            return JSON_GEN_SUCCESS;
        }
        if (sep == JSON_TOKEN_COMMA) {
            continue;
        }
        sstr_t e = PERROR(pos, "expected ',' or ']' in struct array");
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_GEN_ERROR_PARSE;
    }
}

static int json_unmarshal_map_object(sstr_t content, struct json_pos* pos,
                                     void* map_ptr,
                                     const struct json_field_offset_item* fi,
                                     int depth, sstr_t txt) {
    int entry_size = fi->map_entry_size;
    int value_type = fi->map_value_type;
    int value_offset = fi->map_value_offset;
    const char* value_type_name = fi->field_type_name;

    int tk = json_next_token(content, pos, txt);
    if (tk == JSON_TOKEN_NULL) {
        return 0;
    }
    if (tk != JSON_TOKEN_LEFT_BRACE) {
        sstr_t e = PERROR(pos, "expected '{' for map but got '%s'",
                          ptoken(tk, txt));
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }

    char** entries_pp = (char**)map_ptr;
    int* len_p = (int*)((char*)map_ptr + sizeof(void*));
    int cap = *len_p;
    char* entries = *entries_pp;
    int expect_comma = 0;

    while (1) {
        tk = json_next_token(content, pos, txt);
        if (tk == JSON_TOKEN_RIGHT_BRACE) {
            break;
        }
        if (expect_comma) {
            if (tk != JSON_TOKEN_COMMA) {
                sstr_t e = PERROR(pos, "expected ',' or '}' in map but got '%s'",
                                  ptoken(tk, txt));
                sstr_clear(txt);
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }
            tk = json_next_token(content, pos, txt);
        }
        if (tk == JSON_TOKEN_EOF || tk == JSON_ERROR) {
            return JSON_ERROR;
        }
        if (tk != JSON_TOKEN_STRING) {
            sstr_t e = PERROR(pos, "expected string key in map but got '%s'",
                              ptoken(tk, txt));
            sstr_clear(txt);
            sstr_append(txt, e);
            sstr_free(e);
            return JSON_ERROR;
        }

        sstr_t key = sstr_dup(txt);
        if (key == NULL) {
            return JSON_GEN_ERROR_MEMORY;
        }

        tk = json_next_token(content, pos, txt);
        if (tk != JSON_TOKEN_COLON) {
            sstr_t e = PERROR(pos, "expected ':' in map but got '%s'",
                              ptoken(tk, txt));
            sstr_clear(txt);
            sstr_append(txt, e);
            sstr_free(e);
            sstr_free(key);
            return JSON_ERROR;
        }

        int idx = *len_p;
        if (idx >= cap) {
            cap = cap == 0 ? 4 : cap * 2;
            char* new_entries =
                (char*)JGENC_REALLOC(entries, (size_t)cap * (size_t)entry_size);
            if (!new_entries) {
                sstr_free(key);
                return JSON_GEN_ERROR_MEMORY;
            }
            entries = new_entries;
            *entries_pp = entries;
        }

        char* entry = entries + (size_t)idx * (size_t)entry_size;
        memset(entry, 0, (size_t)entry_size);
        *(sstr_t*)entry = key;
        void* val_ptr = entry + value_offset;

        int r = 0;
        switch (value_type) {
            case FIELD_TYPE_INT:
            case FIELD_TYPE_BOOL:
                r = json_unmarshal_scalar_int(content, pos, (int*)val_ptr, txt);
                break;
            case FIELD_TYPE_LONG:
                r = json_unmarshal_scalar_long(content, pos, (long*)val_ptr, txt);
                break;
            case FIELD_TYPE_INT8:
                r = json_unmarshal_scalar_int8_t(content, pos, (int8_t*)val_ptr, txt);
                break;
            case FIELD_TYPE_INT16:
                r = json_unmarshal_scalar_int16_t(content, pos, (int16_t*)val_ptr, txt);
                break;
            case FIELD_TYPE_INT32:
                r = json_unmarshal_scalar_int32_t(content, pos, (int32_t*)val_ptr, txt);
                break;
            case FIELD_TYPE_INT64:
                r = json_unmarshal_scalar_int64_t(content, pos, (int64_t*)val_ptr, txt);
                break;
            case FIELD_TYPE_UINT8:
                r = json_unmarshal_scalar_uint8_t(content, pos, (uint8_t*)val_ptr, txt);
                break;
            case FIELD_TYPE_UINT16:
                r = json_unmarshal_scalar_uint16_t(content, pos, (uint16_t*)val_ptr, txt);
                break;
            case FIELD_TYPE_UINT32:
                r = json_unmarshal_scalar_uint32_t(content, pos, (uint32_t*)val_ptr, txt);
                break;
            case FIELD_TYPE_UINT64:
                r = json_unmarshal_scalar_uint64_t(content, pos, (uint64_t*)val_ptr, txt);
                break;
            case FIELD_TYPE_FLOAT:
                r = json_unmarshal_scalar_float(content, pos, (float*)val_ptr, txt);
                break;
            case FIELD_TYPE_DOUBLE:
                r = json_unmarshal_scalar_double(content, pos, (double*)val_ptr, txt);
                break;
            case FIELD_TYPE_SSTR: {
                sstr_t s = NULL;
                r = json_unmarshal_scalar_sstr_t(content, pos, &s, txt);
                *(sstr_t*)val_ptr = s;
                break;
            }
            case FIELD_TYPE_ENUM:
                r = json_unmarshal_scalar_enum(content, pos, (int*)val_ptr,
                                               fi->enum_strings, fi->enum_count, txt);
                break;
            case FIELD_TYPE_STRUCT: {
                struct json_field_offset_item* smeta =
                    json_field_offset_item_find(value_type_name, "");
                if (smeta != NULL && smeta->init_fn != NULL) {
                    smeta->init_fn(val_ptr);
                }
                struct json_parse_param sub;
                sub.instance_ptr = val_ptr;
                sub.in_array = 0;
                sub.in_struct = 1;
                sub.depth = depth + 1;
                sub.struct_name = value_type_name;
                sub.field_name = "";
                sub.field_mask = NULL;
                sub.field_mask_word_count = 0;
                sub.nested_masks = NULL;
                sub.nested_mask_count = 0;
                r = json_unmarshal_struct_internal(content, pos, &sub, txt);
                break;
            }
            case FIELD_TYPE_ONEOF:
                r = json_unmarshal_oneof_internal(
                    content, pos, val_ptr,
                    fi->oneof_tag_field, fi->enum_strings,
                    fi->oneof_variant_structs, fi->enum_count,
                    fi->oneof_tag_offset, fi->oneof_value_offset,
                    depth + 1, txt);
                break;
            default:
                r = JSON_ERROR;
                break;
        }
        if (r != 0) {
            sstr_free(key);
            json_clear_map_value(val_ptr, fi);
            return r < 0 ? r : JSON_ERROR;
        }
        (*len_p)++;
        expect_comma = 1;
    }

    if (*len_p > 0 && *len_p < cap) {
        entries = (char*)JGENC_REALLOC(entries, (size_t)(*len_p) * (size_t)entry_size);
        if (entries) {
            *entries_pp = entries;
        }
    }
    return 0;
}

static int json_unmarshal_struct_internal(sstr_t content, struct json_pos* pos,
                                          struct json_parse_param* param,
                                          sstr_t txt) {
    if (param->depth > JSON_MAX_DEPTH) {
        sstr_t e = PERROR(pos, "maximum JSON nesting depth (%d) exceeded", JSON_MAX_DEPTH);
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }

    int tk = json_next_token(content, pos, txt);
    if (tk == JSON_TOKEN_EOF) {
        sstr_t e = PERROR(pos, "expected '{' but got empty input");
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }
    if (tk == JSON_ERROR) {
        return JSON_ERROR;
    }
    if (tk != JSON_TOKEN_LEFT_BRACE) {
        sstr_t e = PERROR(pos, "expected '{' but got '%s'", ptoken(tk, txt));
        sstr_clear(txt);
        sstr_append(txt, e);
        sstr_free(e);
        return JSON_ERROR;
    }

    unsigned int st_hash_ = hash_s(param->struct_name, strlen(param->struct_name),
                                   0xbc9f1d34);
    const char* cdata = SSTR_CSTR_(content);
    long clen = (long)sstr_length(content);

    int expect_comma = 0;
    while (1) {
        const char* key_ptr = NULL;
        size_t key_len = 0;

        /* Fast path for delimiter + unescaped key (avoids copying key into txt) */
        long fi_off = pos->offset;
        int fi_line = pos->line;
        int fi_col = pos->col;
        while (fi_off < clen && JSON_IS_SPACE(cdata[fi_off])) {
            if (cdata[fi_off] == '\n') { fi_line++; fi_col = 0; }
            else { fi_col++; }
            fi_off++;
        }
        if (fi_off < clen && cdata[fi_off] == '}') {
            pos->offset = fi_off + 1;
            pos->line = fi_line;
            pos->col = fi_col + 1;
            break;
        }
        int fast_key = 0;
        if (expect_comma) {
            if (fi_off < clen && cdata[fi_off] == ',') {
                struct json_pos after_comma;
                after_comma.offset = fi_off + 1;
                after_comma.line = fi_line;
                after_comma.col = fi_col + 1;
                if (json_read_unescaped_string_slice(content, &after_comma,
                                                     &key_ptr, &key_len)) {
                    *pos = after_comma;
                    fast_key = 1;
                }
            }
        } else if (fi_off < clen && cdata[fi_off] == '"') {
            pos->offset = fi_off;
            pos->line = fi_line;
            pos->col = fi_col;
            fast_key = json_read_unescaped_string_slice(content, pos,
                                                        &key_ptr, &key_len);
        }

        if (!fast_key) {
            tk = json_next_token(content, pos, txt);
            if (tk == JSON_ERROR) {
                return JSON_ERROR;
            }
            if (tk == JSON_TOKEN_EOF) {
                sstr_t e = PERROR(pos, "expected '}' but reached end of file");
                sstr_clear(txt);
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }
            if (tk == JSON_TOKEN_RIGHT_BRACE) {
                break;
            }
            if (expect_comma) {
                if (tk != JSON_TOKEN_COMMA) {
                    sstr_t e = PERROR(pos, "expected ',' or '}' but got '%s'",
                                      ptoken(tk, txt));
                    sstr_clear(txt);
                    sstr_append(txt, e);
                    sstr_free(e);
                    return JSON_ERROR;
                }
                tk = json_next_token(content, pos, txt);
                if (tk == JSON_TOKEN_RIGHT_BRACE) {
                    sstr_t e = PERROR(pos, "trailing comma not allowed before '}'");
                    sstr_clear(txt);
                    sstr_append(txt, e);
                    sstr_free(e);
                    return JSON_ERROR;
                }
            }

            if (tk != JSON_TOKEN_STRING) {
                sstr_t e = PERROR(pos, "expected field_name string but got '%s'",
                                  ptoken(tk, txt));
                sstr_clear(txt);
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }
            key_ptr = SSTR_CSTR_(txt);
            key_len = sstr_length(txt);
        }

        /* Fast path for ':' separator */
        long col_off = pos->offset;
        int col_line = pos->line;
        int col_col = pos->col;
        while (col_off < clen && JSON_IS_SPACE(cdata[col_off])) {
            if (cdata[col_off] == '\n') { col_line++; col_col = 0; }
            else { col_col++; }
            col_off++;
        }
        if (col_off < clen && cdata[col_off] == ':') {
            pos->offset = col_off + 1;
            pos->line = col_line;
            pos->col = col_col + 1;
        } else {
            tk = json_next_token(content, pos, txt);
            if (tk != JSON_TOKEN_COLON) {
                sstr_t e =
                    PERROR(pos, "expected ':' but got '%s'", ptoken(tk, txt));
                sstr_clear(txt);
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }
        }

        struct json_field_offset_item* fi =
            json_field_offset_item_find_ph(st_hash_, param->struct_name,
                                           key_ptr, key_len);
        /* Reject internal metadata entries (field_index < 0, e.g. "" and "_len") */
        if (fi == NULL || fi->field_index < 0) {
            if (json_unmarshal_ignore_value(content, pos, txt) != 0) {
                return JSON_ERROR;
            }
            expect_comma = 1;
            continue;
        }
        if (!json_field_is_selected(param, fi)) {
            if (json_unmarshal_ignore_value(content, pos, txt) != 0) {
                return JSON_ERROR;
            }
            expect_comma = 1;
            continue;
        }

        /* For _deep selective parse on a nested struct with a sub-mask, do NOT
           wipe unselected sub-fields before descending. */
        const struct json_nested_mask* matched_nm =
            (fi->field_type == FIELD_TYPE_STRUCT && !fi->is_array)
                ? json_find_nested_mask(param, fi->field_index)
                : NULL;
        if (param->field_mask != NULL && matched_nm == NULL) {
            json_clear_field_value(param->instance_ptr, fi);
        }

        /* Handle nullable fields: accept JSON null and clear any existing value */
        if (fi->is_nullable) {
            struct json_pos peek = *pos;
            if (json_skip_space_comments(content, &peek) == 0 &&
                peek.offset + 4 <= (long)sstr_length(content) &&
                memcmp(SSTR_CSTR_(content) + peek.offset, "null", 4) == 0 &&
                (peek.offset + 4 >= (long)sstr_length(content) ||
                 !isalpha((unsigned char)SSTR_CSTR_(content)[peek.offset + 4]))) {
                peek.offset += 4;
                peek.col += 4;
                *pos = peek;
                json_clear_field_value(param->instance_ptr, fi);
                expect_comma = 1;
                continue;
            }
        }

        if (fi->field_type == FIELD_TYPE_MAP) {
            if (param->field_mask == NULL) {
                /* Clear prior map value on duplicate key */
                json_clear_field_value(param->instance_ptr, fi);
            }
            if (fi->is_array) {
                struct json_field_offset_item* len_fi = json_array_length_field(fi);
                if (len_fi == NULL) {
                    return JSON_ERROR;
                }

                int tk2 = json_next_token(content, pos, txt);
                if (tk2 == JSON_TOKEN_NULL) {
                    expect_comma = 1;
                    continue;
                }
                if (tk2 != JSON_TOKEN_LEFT_BRACKET) {
                    sstr_t e = PERROR(pos, "expected '[' for map array but got '%s'",
                                      ptoken(tk2, txt));
                    sstr_clear(txt);
                    sstr_append(txt, e);
                    sstr_free(e);
                    return JSON_ERROR;
                }

                int empty = json_try_consume_rbracket(content, pos);
                if (empty < 0) return JSON_ERROR;
                if (empty == 1) {
                    *(int*)((char*)param->instance_ptr + len_fi->offset) = 0;
                    if (fi->has_field_offset >= 0) {
                        *(bool*)((char*)param->instance_ptr + fi->has_field_offset) = true;
                    }
                    expect_comma = 1;
                    continue;
                }

                char** arr_pp = (char**)((char*)param->instance_ptr + fi->offset);
                char* arr = *arr_pp;
                int arr_len = 0;
                int arr_cap = 0;

                while (1) {
                    if (arr_len >= arr_cap) {
                        arr_cap = arr_cap == 0 ? 4 : arr_cap * 2;
                        char* new_arr = (char*)JGENC_REALLOC(
                            arr, (size_t)arr_cap * (size_t)fi->type_size);
                        if (!new_arr) {
                            *(int*)((char*)param->instance_ptr + len_fi->offset) = arr_len;
                            return JSON_GEN_ERROR_MEMORY;
                        }
                        arr = new_arr;
                        *arr_pp = arr;
                    }

                    char* map_ptr = arr + (size_t)arr_len * (size_t)fi->type_size;
                    *(void**)map_ptr = NULL;
                    *(int*)(map_ptr + sizeof(void*)) = 0;

                    int r = json_unmarshal_map_object(
                        content, pos, map_ptr, fi, param->depth + 1, txt);
                    if (r != 0) {
                        *(int*)((char*)param->instance_ptr + len_fi->offset) = arr_len + 1;
                        return r < 0 ? r : JSON_ERROR;
                    }
                    arr_len++;

                    tk2 = json_next_token(content, pos, txt);
                    if (tk2 == JSON_TOKEN_RIGHT_BRACKET) {
                        break;
                    }
                    if (tk2 == JSON_TOKEN_COMMA) {
                        continue;
                    }
                    *(int*)((char*)param->instance_ptr + len_fi->offset) = arr_len;
                    return JSON_ERROR;
                }

                if (arr_len > 0 && arr_len < arr_cap) {
                    char* shrunk = (char*)JGENC_REALLOC(
                        arr, (size_t)arr_len * (size_t)fi->type_size);
                    if (shrunk) *arr_pp = shrunk;
                }
                *(int*)((char*)param->instance_ptr + len_fi->offset) = arr_len;
            } else {
                void* map_ptr = (char*)param->instance_ptr + fi->offset;
                int r = json_unmarshal_map_object(
                    content, pos, map_ptr, fi, param->depth + 1, txt);
                if (r != 0) return r < 0 ? r : JSON_ERROR;
            }
            if (fi->has_field_offset >= 0) {
                *(bool*)((char*)param->instance_ptr + fi->has_field_offset) = true;
            }
            expect_comma = 1;
            continue;
        }

        if (fi->is_array && fi->array_size > 0) {
            if (param->field_mask == NULL) {
                json_clear_field_value(param->instance_ptr, fi);
            }
            int count = 0;
            int max_size = fi->array_size;
            char* base = (char*)param->instance_ptr + fi->offset;

            int tk2 = json_next_token(content, pos, txt);
            if (tk2 != JSON_TOKEN_LEFT_BRACKET) {
                sstr_t e = PERROR(pos, "expected '[' but got '%s'",
                                  ptoken(tk2, txt));
                sstr_clear(txt);
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }

            int empty = json_try_consume_rbracket(content, pos);
            if (empty < 0) return JSON_ERROR;
            if (empty == 1) {
                if (fi->has_field_offset >= 0) {
                    *(bool*)((char*)param->instance_ptr + fi->has_field_offset) = true;
                }
                expect_comma = 1;
                continue;
            }

            while (1) {
                if (count >= max_size) {
                    sstr_t e = PERROR(pos, "fixed-size array overflow: "
                                      "max %d elements for field '%s'",
                                      max_size, fi->field_name);
                    sstr_clear(txt);
                    sstr_append(txt, e);
                    sstr_free(e);
                    return JSON_ERROR;
                }
                int r;
                switch (fi->field_type) {
                    case FIELD_TYPE_INT:
                    case FIELD_TYPE_BOOL:
                        r = json_unmarshal_scalar_int(content, pos,
                            &((int*)base)[count], txt);
                        break;
                    case FIELD_TYPE_LONG:
                        r = json_unmarshal_scalar_long(content, pos,
                            &((long*)base)[count], txt);
                        break;
                    case FIELD_TYPE_INT8:
                        r = json_unmarshal_scalar_int8_t(content, pos,
                            &((int8_t*)base)[count], txt);
                        break;
                    case FIELD_TYPE_INT16:
                        r = json_unmarshal_scalar_int16_t(content, pos,
                            &((int16_t*)base)[count], txt);
                        break;
                    case FIELD_TYPE_INT32:
                        r = json_unmarshal_scalar_int32_t(content, pos,
                            &((int32_t*)base)[count], txt);
                        break;
                    case FIELD_TYPE_INT64:
                        r = json_unmarshal_scalar_int64_t(content, pos,
                            &((int64_t*)base)[count], txt);
                        break;
                    case FIELD_TYPE_UINT8:
                        r = json_unmarshal_scalar_uint8_t(content, pos,
                            &((uint8_t*)base)[count], txt);
                        break;
                    case FIELD_TYPE_UINT16:
                        r = json_unmarshal_scalar_uint16_t(content, pos,
                            &((uint16_t*)base)[count], txt);
                        break;
                    case FIELD_TYPE_UINT32:
                        r = json_unmarshal_scalar_uint32_t(content, pos,
                            &((uint32_t*)base)[count], txt);
                        break;
                    case FIELD_TYPE_UINT64:
                        r = json_unmarshal_scalar_uint64_t(content, pos,
                            &((uint64_t*)base)[count], txt);
                        break;
                    case FIELD_TYPE_FLOAT:
                        r = json_unmarshal_scalar_float(content, pos,
                            &((float*)base)[count], txt);
                        break;
                    case FIELD_TYPE_DOUBLE:
                        r = json_unmarshal_scalar_double(content, pos,
                            &((double*)base)[count], txt);
                        break;
                    case FIELD_TYPE_SSTR: {
                        sstr_t* slot = &((sstr_t*)base)[count];
                        r = json_unmarshal_scalar_sstr_t(content, pos, slot, txt);
                        break;
                    }
                    case FIELD_TYPE_ENUM:
                        r = json_unmarshal_scalar_enum(content, pos,
                            &((int*)base)[count],
                            fi->enum_strings, fi->enum_count, txt);
                        break;
                    case FIELD_TYPE_STRUCT: {
                        char* elem = base + (size_t)count * (size_t)fi->type_size;
                        struct json_field_offset_item* smeta =
                            json_field_offset_item_find(fi->field_type_name, "");
                        if (smeta != NULL && smeta->init_fn != NULL) {
                            smeta->init_fn(elem);
                        }
                        struct json_parse_param sub;
                        sub.instance_ptr = elem;
                        sub.in_array = 0;
                        sub.in_struct = 1;
                        sub.depth = param->depth + 1;
                        sub.struct_name = fi->field_type_name;
                        sub.field_name = fi->field_name;
                        sub.field_mask = NULL;
                        sub.field_mask_word_count = 0;
                        sub.nested_masks = NULL;
                        sub.nested_mask_count = 0;
                        r = json_unmarshal_struct_internal(content, pos,
                                                           &sub, txt);
                        break;
                    }
                    case FIELD_TYPE_ONEOF:
                        r = json_unmarshal_oneof_internal(
                            content, pos,
                            base + (size_t)count * (size_t)fi->type_size,
                            fi->oneof_tag_field,
                            fi->enum_strings,
                            fi->oneof_variant_structs,
                            fi->enum_count,
                            fi->oneof_tag_offset,
                            fi->oneof_value_offset,
                            param->depth + 1, txt);
                        break;
                    default:
                        r = JSON_ERROR;
                        break;
                }
                if (r != 0) {
                    return r < 0 ? r : JSON_ERROR;
                }
                count++;

                tk2 = json_next_token(content, pos, txt);
                if (tk2 == JSON_TOKEN_RIGHT_BRACKET) {
                    break;
                }
                if (tk2 == JSON_TOKEN_COMMA) {
                    continue;
                }
                sstr_t e = PERROR(pos, "expected ',' or ']' in fixed array");
                sstr_clear(txt);
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }
            if (fi->has_field_offset >= 0) {
                *(bool*)((char*)param->instance_ptr + fi->has_field_offset) = true;
            }
            expect_comma = 1;
            continue;
        }

        if (fi->is_array) {
            if (param->field_mask == NULL) {
                json_clear_field_value(param->instance_ptr, fi);
            }
            struct json_field_offset_item* len_fi = json_array_length_field(fi);
            if (len_fi == NULL) {
                sstr_t e = PERROR(pos, "field %s_len not found", fi->field_name);
                sstr_clear(txt);
                sstr_append(txt, e);
                sstr_free(e);
                return JSON_ERROR;
            }
            int len = 0;
            int r_arr = 0;
            char* field_addr = (char*)param->instance_ptr + fi->offset;

            switch (fi->field_type) {
                case FIELD_TYPE_STRUCT: {
                    struct json_parse_param ar_param;
                    ar_param.instance_ptr = field_addr;
                    ar_param.in_array = 1;
                    ar_param.in_struct = 0;
                    ar_param.depth = param->depth;
                    ar_param.struct_name = fi->field_type_name;
                    ar_param.field_name = fi->field_name;
                    ar_param.field_mask = NULL;
                    ar_param.field_mask_word_count = 0;
                    ar_param.nested_masks = NULL;
                    ar_param.nested_mask_count = 0;
                    r_arr = json_unmarshal_array_internal(content, pos,
                                                          &ar_param, &len, txt);
                    break;
                }
                case FIELD_TYPE_INT:
                case FIELD_TYPE_BOOL:
                    r_arr = json_unmarshal_array_internal_int(
                        content, pos, (int**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_LONG:
                    r_arr = json_unmarshal_array_internal_long(
                        content, pos, (long**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_INT8:
                    r_arr = json_unmarshal_array_internal_int8_t(
                        content, pos, (int8_t**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_INT16:
                    r_arr = json_unmarshal_array_internal_int16_t(
                        content, pos, (int16_t**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_INT32:
                    r_arr = json_unmarshal_array_internal_int32_t(
                        content, pos, (int32_t**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_INT64:
                    r_arr = json_unmarshal_array_internal_int64_t(
                        content, pos, (int64_t**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_UINT8:
                    r_arr = json_unmarshal_array_internal_uint8_t(
                        content, pos, (uint8_t**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_UINT16:
                    r_arr = json_unmarshal_array_internal_uint16_t(
                        content, pos, (uint16_t**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_UINT32:
                    r_arr = json_unmarshal_array_internal_uint32_t(
                        content, pos, (uint32_t**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_UINT64:
                    r_arr = json_unmarshal_array_internal_uint64_t(
                        content, pos, (uint64_t**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_FLOAT:
                    r_arr = json_unmarshal_array_internal_float(
                        content, pos, (float**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_DOUBLE:
                    r_arr = json_unmarshal_array_internal_double(
                        content, pos, (double**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_SSTR:
                    r_arr = json_unmarshal_array_internal_sstr_t(
                        content, pos, (sstr_t**)field_addr, &len, txt);
                    break;
                case FIELD_TYPE_ENUM:
                    r_arr = json_unmarshal_array_internal_enum(
                        content, pos, (int**)field_addr, &len,
                        fi->enum_strings, fi->enum_count, txt);
                    break;
                case FIELD_TYPE_ONEOF:
                    r_arr = json_unmarshal_array_internal_oneof(
                        content, pos, (void**)field_addr, &len,
                        fi->type_size,
                        fi->oneof_tag_field,
                        fi->enum_strings,
                        fi->oneof_variant_structs,
                        fi->enum_count,
                        fi->oneof_tag_offset,
                        fi->oneof_value_offset,
                        param->depth + 1, txt);
                    break;
                default: {
                    sstr_t e = PERROR(pos, "unsupported field type %d",
                                      fi->field_type);
                    sstr_clear(txt);
                    sstr_append(txt, e);
                    sstr_free(e);
                    return JSON_ERROR;
                }
            }
            /* Always record len so struct_clear frees any partial elements on error */
            *(int*)((char*)param->instance_ptr + len_fi->offset) = len;
            if (r_arr != 0) {
                return r_arr < 0 ? r_arr : JSON_ERROR;
            }

            if (fi->has_field_offset >= 0) {
                *(bool*)((char*)param->instance_ptr + fi->has_field_offset) = true;
            }
            expect_comma = 1;
            continue;
        }

        int r;
        // field value
        switch (fi->field_type) {
            case FIELD_TYPE_INT:
            case FIELD_TYPE_BOOL:
                r = json_unmarshal_scalar_int(
                    content, pos,
                    (int*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_LONG:
                r = json_unmarshal_scalar_long(
                    content, pos,
                    (long*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_INT8:
                r = json_unmarshal_scalar_int8_t(
                    content, pos,
                    (int8_t*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_INT16:
                r = json_unmarshal_scalar_int16_t(
                    content, pos,
                    (int16_t*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_INT32:
                r = json_unmarshal_scalar_int32_t(
                    content, pos,
                    (int32_t*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_INT64:
                r = json_unmarshal_scalar_int64_t(
                    content, pos,
                    (int64_t*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_UINT8:
                r = json_unmarshal_scalar_uint8_t(
                    content, pos,
                    (uint8_t*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_UINT16:
                r = json_unmarshal_scalar_uint16_t(
                    content, pos,
                    (uint16_t*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_UINT32:
                r = json_unmarshal_scalar_uint32_t(
                    content, pos,
                    (uint32_t*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_UINT64:
                r = json_unmarshal_scalar_uint64_t(
                    content, pos,
                    (uint64_t*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_FLOAT:
                r = json_unmarshal_scalar_float(
                    content, pos,
                    (float*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_DOUBLE:
                r = json_unmarshal_scalar_double(
                    content, pos,
                    (double*)((char*)param->instance_ptr + fi->offset), txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_SSTR: {
                sstr_t* slot = (sstr_t*)((char*)param->instance_ptr + fi->offset);
                r = json_unmarshal_scalar_sstr_t(content, pos, slot, txt);
                if (r != 0) return r;
                break;
            }
            case FIELD_TYPE_STRUCT: {
                struct json_parse_param sub_param;
                sub_param.instance_ptr = (char*)param->instance_ptr + fi->offset;
                sub_param.in_array = 0;
                sub_param.in_struct = 1;
                sub_param.depth = param->depth + 1;
                sub_param.struct_name = fi->field_type_name;
                sub_param.field_name = fi->field_name;
                if (matched_nm) {
                    sub_param.field_mask = matched_nm->mask;
                    sub_param.field_mask_word_count = matched_nm->mask_word_count;
                    sub_param.nested_masks = matched_nm->sub_masks;
                    sub_param.nested_mask_count = matched_nm->sub_mask_count;
                } else {
                    sub_param.field_mask = NULL;
                    sub_param.field_mask_word_count = 0;
                    sub_param.nested_masks = NULL;
                    sub_param.nested_mask_count = 0;
                }
                r = json_unmarshal_struct_internal(content, pos, &sub_param, txt);
                if (r != 0) return r < 0 ? r : JSON_ERROR;
                break;
            }
            case FIELD_TYPE_ENUM:
                r = json_unmarshal_scalar_enum(
                    content, pos,
                    (int*)((char*)param->instance_ptr + fi->offset),
                    fi->enum_strings, fi->enum_count, txt);
                if (r != 0) return r;
                break;
            case FIELD_TYPE_ONEOF:
                if (param->field_mask == NULL) {
                    json_clear_field_value(param->instance_ptr, fi);
                }
                r = json_unmarshal_oneof_internal(
                    content, pos,
                    (char*)param->instance_ptr + fi->offset,
                    fi->oneof_tag_field,
                    fi->enum_strings,
                    fi->oneof_variant_structs,
                    fi->enum_count,
                    fi->oneof_tag_offset,
                    fi->oneof_value_offset,
                    param->depth + 1, txt);
                if (r != 0) return r < 0 ? r : JSON_ERROR;
                break;
        }
        if (fi->has_field_offset >= 0) {
            *(bool*)((char*)param->instance_ptr + fi->has_field_offset) = true;
        }
        expect_comma = 1;
    }
    return 0;
}
