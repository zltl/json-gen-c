/**
 * @file sstr.c
 * @brief Implementation of the sstr.h header file.
 */

#include "sstr.h"

#include <assert.h>
#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Allocator indirection — users may override before including generated code */
#ifndef JGENC_MALLOC
#define JGENC_MALLOC(sz) malloc(sz)
#endif
#ifndef JGENC_REALLOC
#define JGENC_REALLOC(p, sz) realloc((p), (sz))
#endif
#ifndef JGENC_FREE
#define JGENC_FREE(p) free(p)
#endif

#define STR struct sstr_s
#define SSTR(s) ((STR*)(s))

#define STR_PTR(s)                                                        \
    ((SSTR(s))->type == SSTR_TYPE_SHORT                                   \
         ? (SSTR(s))->un.short_str                                        \
         : (SSTR(s)->type == SSTR_TYPE_LONG ? (SSTR(s)->un.long_str.data) \
                                            : (SSTR(s)->un.ref_str.data)))

static void char_to_hex(unsigned char c, unsigned char* buf, bool cap) {
    static const unsigned char hex[] = "0123456789abcdef";
    static const unsigned char HEX[] = "0123456789ABCDEF";

    if (cap) {
        buf[0] = HEX[((c >> 4) & 0x0f)];
        buf[1] = HEX[(c & 0x0f)];
    } else {
        buf[0] = hex[((c >> 4) & 0x0f)];
        buf[1] = hex[(c & 0x0f)];
    }
}

static size_t sstr_grow_capacity(size_t current_cap, size_t needed) {
    size_t cap = current_cap > 0 ? current_cap : CAP_ADD_DELTA;
    while (cap < needed) {
        if (cap > (SIZE_MAX / 2)) {
            return needed;
        }
        cap *= 2;
    }
    return cap;
}

sstr_t sstr_new(void) {
    STR* s = (STR*)JGENC_MALLOC(sizeof(STR));
    if (s == NULL) {
        return NULL;
    }
    memset(s, 0, sizeof(STR));
    return s;
}

void sstr_free(sstr_t s) {
    if (s == NULL) {
        return;
    }
    STR* ss = (STR*)s;
    if (ss->type == SSTR_TYPE_LONG) {
        JGENC_FREE(ss->un.long_str.data);
    }
    JGENC_FREE(s);
}

sstr_t sstr_of(const void* data, size_t length) {
    if (length == SIZE_MAX) {
        return NULL;
    }
    STR* s = (STR*)sstr_new();
    if (s == NULL) {
        return NULL;
    }
    if (length <= SHORT_STR_CAPACITY) {
        if (length > 0 && data != NULL) {
            memcpy(s->un.short_str, data, length);
        }
        s->un.short_str[length] = '\0';
        s->type = SSTR_TYPE_SHORT;
    } else {
        s->un.long_str.data = (char*)JGENC_MALLOC(length + 1);
        if (s->un.long_str.data == NULL) {
            JGENC_FREE(s);
            return NULL;
        }
        if (data != NULL) {
            memcpy(s->un.long_str.data, data, length);
        }
        s->un.long_str.capacity = length;
        s->un.long_str.data[length] = '\0';
        s->type = SSTR_TYPE_LONG;
    }
    s->length = length;
    return s;
}

sstr_t sstr_ref(const void* data, size_t length) {
    STR* s = (STR*)sstr_new();
    if (s == NULL) {
        return NULL;
    }
    s->un.ref_str.data = (char*)data;
    s->length = length;
    s->type = SSTR_TYPE_REF;
    return s;
}

sstr_t sstr(const char* cstr) {
    if (cstr == NULL) {
        return sstr_new();
    }
    return sstr_of(cstr, strlen(cstr));
}

char* sstr_cstr(sstr_t s) {
    if (s == NULL) {
        return NULL;
    }
    return STR_PTR(s);
}

int sstr_compare(sstr_t a, sstr_t b) {
    if (a == NULL && b == NULL) {
        return 0;
    }
    if (a == NULL) {
        return -1;
    }
    if (b == NULL) {
        return 1;
    }
    size_t alen = sstr_length(a), blen = sstr_length(b);
    size_t minlen = alen < blen ? alen : blen;

    if (minlen > 0) {
        int c = memcmp(STR_PTR(a), STR_PTR(b), minlen);
        if (c != 0) {
            return c;
        }
    }
    if (alen == blen) return 0;
    return alen > blen ? 1 : -1;
}

int sstr_compare_c(sstr_t a, const char* b) {
    if (a == NULL && b == NULL) {
        return 0;
    }
    if (a == NULL) {
        return -1;
    }
    if (b == NULL) {
        return 1;
    }
    size_t alen = sstr_length(a), blen = strlen(b);
    size_t minlen = alen < blen ? alen : blen;

    if (minlen > 0) {
        int c = memcmp(STR_PTR(a), b, minlen);
        if (c != 0) {
            return c;
        }
    }
    if (alen == blen) return 0;
    return alen > blen ? 1 : -1;
}

void sstr_append_zero(sstr_t s, size_t length) {
    if (s == NULL || length == 0) {
        return;
    }
    STR* ss = (STR*)s;

    assert(ss->type != SSTR_TYPE_REF);
    if (length > SIZE_MAX - ss->length - 1) {
        return;
    }
    size_t newlen = ss->length + length;

    if (ss->type == SSTR_TYPE_SHORT) {
        if (newlen <= SHORT_STR_CAPACITY) {
            memset(ss->un.short_str + ss->length, 0, length + 1);
            ss->length = newlen;
            return;
        } else {
            size_t newcap = sstr_grow_capacity(0, newlen);
            if (newcap == SIZE_MAX) {
                return;
            }
            char* ldata = (char*)JGENC_MALLOC(newcap + 1);
            if (ldata == NULL) {
                return;
            }
            memcpy(ldata, ss->un.short_str, ss->length);
            memset(ldata + ss->length, 0, length + 1);
            ss->un.long_str.data = ldata;
            ss->un.long_str.capacity = newcap;
            ss->length = newlen;
            ss->type = SSTR_TYPE_LONG;
            return;
        }
    } else {
        if (ss->un.long_str.capacity >= newlen) {
            memset(ss->un.long_str.data + ss->length, 0, length + 1);
            ss->length = newlen;
            return;
        } else {
            size_t newcap = sstr_grow_capacity(ss->un.long_str.capacity, newlen);
            if (newcap == SIZE_MAX) {
                return;
            }
            char* ldata = (char*)JGENC_REALLOC(ss->un.long_str.data, newcap + 1);
            if (ldata == NULL) {
                return;
            }
            ss->un.long_str.data = ldata;
            ss->un.long_str.capacity = newcap;
            memset(ss->un.long_str.data + ss->length, 0, length + 1);
            ss->length = newlen;
            return;
        }
    }
}

void sstr_append_of(sstr_t s, const void* data, size_t length) {
    if (s == NULL || data == NULL || length == 0) {
        return;
    }
    STR* ss = (STR*)s;
    size_t oldlen = ss->length;
    if (length > SIZE_MAX - oldlen - 1) {
        return;
    }
    size_t newlen = oldlen + length;

    assert(ss->type != SSTR_TYPE_REF);

    if (ss->type == SSTR_TYPE_SHORT) {
        if (newlen <= SHORT_STR_CAPACITY) {
            memmove(ss->un.short_str + oldlen, data, length);
            ss->length = newlen;
            ss->un.short_str[newlen] = '\0';
            return;
        }
        /* Promote SHORT → LONG */
        size_t newcap = sstr_grow_capacity(0, newlen);
        if (newcap == SIZE_MAX) {
            return;
        }
        char* ldata = (char*)JGENC_MALLOC(newcap + 1);
        if (ldata == NULL) {
            return;
        }
        memcpy(ldata, ss->un.short_str, oldlen);
        memcpy(ldata + oldlen, data, length);
        ldata[newlen] = '\0';
        ss->un.long_str.data = ldata;
        ss->un.long_str.capacity = newcap;
        ss->length = newlen;
        ss->type = SSTR_TYPE_LONG;
        return;
    }
    /* LONG type */
    const char* src = (const char*)data;
    const char* cur = ss->un.long_str.data;
    int aliases_self = (cur != NULL && src >= cur &&
                        src <= cur + ss->un.long_str.capacity);
    ptrdiff_t alias_offset = aliases_self ? (src - cur) : 0;

    if (ss->un.long_str.capacity >= newlen) {
        memmove(ss->un.long_str.data + oldlen, data, length);
        ss->length = newlen;
        ss->un.long_str.data[newlen] = '\0';
        return;
    }
    size_t newcap = sstr_grow_capacity(ss->un.long_str.capacity, newlen);
    if (newcap == SIZE_MAX) {
        return;
    }
    char* ldata = (char*)JGENC_REALLOC(ss->un.long_str.data, newcap + 1);
    if (ldata == NULL) {
        return;
    }
    ss->un.long_str.data = ldata;
    ss->un.long_str.capacity = newcap;
    if (aliases_self) {
        memmove(ldata + oldlen, ldata + alias_offset, length);
    } else {
        memcpy(ldata + oldlen, data, length);
    }
    ss->length = newlen;
    ss->un.long_str.data[newlen] = '\0';
}

void sstr_append(sstr_t dst, sstr_t src) {
    if (dst == NULL || src == NULL) {
        return;
    }
    sstr_append_of(dst, STR_PTR(src), sstr_length(src));
}

void sstr_append_cstr(sstr_t dst, const char* src) {
    if (dst == NULL || src == NULL) {
        return;
    }
    sstr_append_of(dst, src, strlen(src));
}

sstr_t sstr_dup(sstr_t s) {
    if (s == NULL) {
        return NULL;
    }
    return sstr_of(STR_PTR(s), sstr_length(s));
}

sstr_t sstr_substr(sstr_t s, size_t index, size_t len) {
    if (s == NULL) {
        return sstr_new();
    }
    size_t minlen = len;
    size_t str_len = sstr_length(s);
    if (index > str_len) {
        return sstr_new();
    }
    if (minlen > str_len - index) {
        minlen = str_len - index;
    }
    return sstr_of(STR_PTR(s) + index, minlen);
}

void sstr_clear(sstr_t s) {
    if (s == NULL) {
        return;
    }
    STR* ss = (STR*)s;

    switch (ss->type) {
        case SSTR_TYPE_REF:
            ss->length = 0;
            ss->type = SSTR_TYPE_SHORT;
            ss->un.short_str[0] = '\0';
            break;
        case SSTR_TYPE_SHORT:
            ss->length = 0;
            ss->un.short_str[0] = '\0';
            break;
        case SSTR_TYPE_LONG:
            JGENC_FREE(ss->un.long_str.data);
            ss->length = 0;
            ss->type = SSTR_TYPE_SHORT;
            ss->un.short_str[0] = '\0';
            break;
    }
}

static unsigned char* sstr_sprintf_num(unsigned char* buf, unsigned char* last,
                                       uint64_t ui64, unsigned char zero,
                                       unsigned int hexadecimal,
                                       unsigned width);

sstr_t sstr_printf(const char* fmt, ...) {
    va_list args;
    sstr_t res;

    va_start(args, fmt);
    res = sstr_vslprintf(fmt, args);
    va_end(args);
    return res;
}

sstr_t sstr_printf_append(sstr_t buf, const char* fmt, ...) {
    va_list args;
    sstr_t res;

    va_start(args, fmt);
    res = sstr_vslprintf_append(buf, fmt, args);
    va_end(args);
    return res;
}

sstr_t sstr_vslprintf(const char* fmt, va_list args) {
    sstr_t res = sstr_new();
    sstr_vslprintf_append(res, fmt, args);
    return res;
}

sstr_t sstr_vslprintf_append(sstr_t buf, const char* fmt, va_list args) {
    unsigned char *p, zero;
    double f;
    size_t slen;
    size_t i;
    int64_t i64;
    uint64_t ui64, frac, scale;
    unsigned int width, sign, hex, frac_width, frac_width_set, n;
    STR* S;
    /* a default d after %..x/u  */
    int df_d;
    unsigned char tmp[100];
    unsigned char* ptmp;

    while (*fmt) {
        if (*fmt == '%') {
            i64 = 0;
            ui64 = 0;

            zero = (unsigned char)((*++fmt == '0') ? '0' : ' ');
            width = 0;
            sign = 1;
            hex = 0;
            frac_width = 6;
            frac_width_set = 0;
            slen = (size_t)-1;

            while (*fmt >= '0' && *fmt <= '9') {
                width = width * 10 + (*fmt++ - '0');
            }

            df_d = 0;
            for (;;) {
                switch (*fmt) {
                    case 'u':
                        sign = 0;
                        fmt++;
                        df_d = 1;
                        continue;

                    case 'X':
                        hex = 2;
                        sign = 0;
                        fmt++;
                        df_d = 1;
                        continue;

                    case 'x':
                        hex = 1;
                        sign = 0;
                        fmt++;
                        df_d = 1;
                        continue;

                    case '.':
                        fmt++;
                        frac_width = 0;
                        while (*fmt >= '0' && *fmt <= '9') {
                            frac_width = frac_width * 10 + (*fmt++ - '0');
                            frac_width_set = 1;
                        }

                        break;

                    case '*': {
                        int star_len = va_arg(args, int);
                        slen = star_len > 0 ? (size_t)star_len : 0;
                        fmt++;
                        continue;
                    }

                    default:
                        break;
                }

                break;
            }

            /* If %u/%x/%X wasn't followed by an integer length/type specifier
             * (e.g. "%x%d" or "%u "), print the unsigned int first without
             * consuming the next format specifier or character. */
            if (df_d && *fmt != 'd' && *fmt != 'l' && *fmt != 'z' &&
                *fmt != 'D' && *fmt != 'L' && *fmt != 'S') {
                ui64 = (uint64_t)va_arg(args, unsigned int);
                ptmp = sstr_sprintf_num(tmp, tmp + sizeof(tmp), ui64, zero,
                                        hex, width);
                sstr_append_of(buf, tmp, ptmp - tmp);
                continue;
            }

            switch (*fmt) {
                case 'S':
                    S = va_arg(args, STR*);
                    if (S == NULL) {
                        p = (unsigned char*)"NULL";
                        sstr_append_of(buf, p, 4);
                    } else if (hex == 0) {
                        sstr_append(buf, S);
                    } else {
                        p = (unsigned char*)STR_PTR(S);
                        slen = sstr_length(S);
                        for (i = 0; i < slen; ++i) {
                            char_to_hex(p[i], tmp, hex == 2);
                            sstr_append_of(buf, tmp, 2);
                        }
                    }

                    fmt++;

                    continue;

                case 's':
                    p = va_arg(args, unsigned char*);

                    if (p == NULL) {
                        p = (unsigned char*)"NULL";
                    }

                    if (slen == (size_t)-1) {
                        sstr_append_of(buf, p, strlen((char*)p));
                    } else {
                        sstr_append_of(buf, p, slen);
                    }

                    fmt++;

                    continue;

                case 'T':
                    i64 = (int64_t)va_arg(args, time_t);
                    sign = 1;
                    df_d = 0;
                    break;

                case 'z':
                    if (sign) {
                        i64 = (int64_t)va_arg(args, ptrdiff_t);
                    } else {
                        ui64 = (uint64_t)va_arg(args, size_t);
                    }
                    df_d = 0;
                    break;

                case 'd':
                    if (sign) {
                        i64 = (int64_t)va_arg(args, int);
                    } else {
                        ui64 = (uint64_t)va_arg(args, unsigned int);
                    }
                    df_d = 0;
                    break;

                case 'l':
                    if (sign) {
                        i64 = (int64_t)va_arg(args, long);
                    } else {
                        ui64 = (uint64_t)va_arg(args, unsigned long);
                    }
                    df_d = 0;
                    break;

                case 'D':
                    if (sign) {
                        i64 = (int64_t)va_arg(args, int32_t);
                    } else {
                        ui64 = (uint64_t)va_arg(args, uint32_t);
                    }
                    df_d = 0;
                    break;

                case 'L':
                    if (sign) {
                        i64 = va_arg(args, int64_t);
                    } else {
                        ui64 = va_arg(args, uint64_t);
                    }
                    df_d = 0;
                    break;

                case 'f': {
                    f = va_arg(args, double);
                    uint64_t fbits = 0;
                    memcpy(&fbits, &f, sizeof(fbits));
                    if ((fbits & 0x7ff0000000000000ULL) == 0x7ff0000000000000ULL) {
                        if ((fbits & 0x000fffffffffffffULL) != 0) {
                            sstr_append_of(buf, "nan", 3);
                        } else if (fbits & 0x8000000000000000ULL) {
                            sstr_append_of(buf, "-inf", 4);
                        } else {
                            sstr_append_of(buf, "inf", 3);
                        }
                        fmt++;
                        continue;
                    }

                    if (f < 0) {
                        sstr_append_of(buf, "-", 1);
                        f = -f;
                    }

                    if (f >= 9223372036854774784.0) {
                        char fbuf[64];
                        int flen = snprintf(fbuf, sizeof(fbuf), "%.17g", f);
                        if (flen > 0 && flen < (int)sizeof(fbuf)) {
                            sstr_append_of(buf, fbuf, (size_t)flen);
                        }
                        fmt++;
                        continue;
                    }

                    if (frac_width > 18) {
                        frac_width = 18;
                    }

                    if (frac_width == 0) {
                        ui64 = (uint64_t)(f + 0.5);
                        frac = 0;
                    } else {
                        ui64 = (uint64_t)f;
                        scale = 1;
                        for (n = frac_width; n; n--) {
                            scale *= 10;
                        }

                        frac = (uint64_t)((f - (double)ui64) * (double)scale + 0.5);

                        if (frac >= scale) {
                            ui64++;
                            frac = 0;
                        }
                    }

                    ptmp = sstr_sprintf_num(tmp, tmp + sizeof(tmp), ui64, zero,
                                            0, width);
                    sstr_append_of(buf, tmp, ptmp - tmp);

                    if (frac_width) {
                        ptmp = sstr_sprintf_num(tmp, tmp + sizeof(tmp), frac,
                                                '0', 0, frac_width);
                        if (frac_width_set == 0) {
                            while (ptmp > tmp && *(ptmp - 1) == '0') {
                                ptmp--;
                            }
                        }
                        if (ptmp > tmp) {
                            sstr_append_of(buf, ".", 1);
                            sstr_append_of(buf, tmp, ptmp - tmp);
                        }
                    }

                    fmt++;

                    continue;
                }

                case 'p':
                    ui64 = (uintptr_t)va_arg(args, void*);
                    hex = 2;
                    sign = 0;
                    zero = '0';
                    width = 2 * sizeof(void*);
                    break;

                case 'c': {
                    unsigned char ch = (unsigned char)va_arg(args, int);
                    sstr_append_of(buf, &ch, 1);
                    fmt++;

                    continue;
                }

                case 'Z':
                    sstr_append_of(buf, (unsigned char*)"\0", 1);
                    fmt++;

                    continue;

                case 'N':
                    sstr_append_of(buf, (unsigned char*)"\n", 1);
                    fmt++;

                    continue;

                case '%':
                    sstr_append_of(buf, (unsigned char*)"%", 1);
                    fmt++;

                    continue;

                default:
                    if (df_d) {
                        if (sign) {
                            i64 = (int64_t)va_arg(args, int);
                        } else {
                            ui64 = (uint64_t)va_arg(args, unsigned int);
                        }
                        break;
                    }
                    if (*fmt) sstr_append_of(buf, fmt++, 1);

                    continue;
            }

            int neg = 0;
            if (sign) {
                if (i64 < 0) {
                    neg = 1;
                    ui64 = 0ull - (uint64_t)i64;
                } else {
                    ui64 = (uint64_t)i64;
                }
            }

            if (neg && zero == ' ') {
                unsigned int num_width = (width > 0) ? width - 1 : 0;
                ptmp = sstr_sprintf_num(tmp, tmp + sizeof(tmp), ui64, ' ', hex,
                                        num_width);
                unsigned char* digits = tmp;
                while (digits < ptmp && *digits == ' ') {
                    digits++;
                }
                if (digits > tmp) {
                    sstr_append_of(buf, tmp, (size_t)(digits - tmp));
                }
                sstr_append_of(buf, "-", 1);
                sstr_append_of(buf, digits, (size_t)(ptmp - digits));
            } else {
                if (neg) {
                    sstr_append_of(buf, "-", 1);
                    if (width > 0) width--;
                }
                ptmp = sstr_sprintf_num(tmp, tmp + sizeof(tmp), ui64, zero, hex,
                                        width);
                sstr_append_of(buf, tmp, ptmp - tmp);
            }

            if (df_d && *fmt) {  // %xabc not %xd, move a to buf
                sstr_append_of(buf, fmt++, 1);
            } else if (*fmt) {
                fmt++;
            }

        } else {
            ptmp = (unsigned char*)fmt;
            while (*fmt && (*fmt) != '%') {
                fmt++;
            }
            sstr_append_of(buf, ptmp, (unsigned char*)fmt - ptmp);
        }
    }

    return buf;
}

#define SSTR_INT32_LEN (sizeof("-2147483648") - 1)
#define SSTR_INT64_LEN (sizeof("-9223372036854775808") - 1)

#define SSTR_MAX_UINT32_VALUE (uint32_t)0xffffffff
#define SSTR_MAX_INT32_VALUE (uint32_t)0x7fffffff

static unsigned char* sstr_sprintf_num(unsigned char* buf, unsigned char* last,
                                       uint64_t ui64, unsigned char zero,
                                       unsigned int hexadecimal,
                                       unsigned width) {
    unsigned char *p, temp[SSTR_INT64_LEN + 1];
    size_t len;
    static const unsigned char hex[] = "0123456789abcdef";
    static const unsigned char HEX[] = "0123456789ABCDEF";

    p = temp + SSTR_INT64_LEN;

    if (hexadecimal == 0) {
        if (ui64 <= (uint64_t)SSTR_MAX_UINT32_VALUE) {
            uint32_t ui32;

            ui32 = (uint32_t)ui64;

            do {
                *--p = (unsigned char)(ui32 % 10 + '0');
            } while (ui32 /= 10);

        } else {
            do {
                *--p = (unsigned char)(ui64 % 10 + '0');
            } while (ui64 /= 10);
        }

    } else if (hexadecimal == 1) {
        do {
            *--p = hex[(uint32_t)(ui64 & 0xf)];
        } while (ui64 >>= 4);

    } else { /* hexadecimal == 2 */

        do {
            *--p = HEX[(uint32_t)(ui64 & 0xf)];
        } while (ui64 >>= 4);
    }

    /* zero or space padding */

    len = (temp + SSTR_INT64_LEN) - p;

    while (len++ < width && buf < last) {
        *buf++ = zero;
    }

    /* number safe copy */

    len = (temp + SSTR_INT64_LEN) - p;

    if (buf + len > last) {
        len = last - buf;
    }

    memcpy(buf, p, len);
    buf += len;
    return buf;
}

const char* sstr_version(void) {
    static const char* const version = "1.2.0";
    return version;
}

void sstr_append_int_str(sstr_t s, int i) {
    unsigned char buf[SSTR_INT32_LEN + 1];
    unsigned char* p = buf + SSTR_INT32_LEN;
    uint32_t ui32;
    bool negative = false;

    if (i < 0) {
        negative = true;
        ui32 = 0u - (uint32_t)i;
    } else {
        ui32 = (uint32_t)i;
    }

    do {
        *--p = (unsigned char)(ui32 % 10 + '0');
    } while (ui32 /= 10);

    if (negative) {
        sstr_append_of(s, "-", 1);
    }
    sstr_append_of(s, p, buf + SSTR_INT32_LEN - p);
}

int sstr_parse_long(sstr_t s, long* v) {
    if (s == NULL || v == NULL) {
        return -1;
    }
    size_t len = sstr_length(s);
    size_t i = 0;
    bool negative = false;
    *v = 0;
    unsigned char* p = (unsigned char*)STR_PTR(s);
    if (p == NULL) {
        return -1;
    }
    while (i < len && isspace(p[i])) {
        ++i;
    }
    if (i < len && (p[i] == '-' || p[i] == '+')) {
        negative = (p[i] == '-');
        ++i;
    }
    size_t digit_start = i;
    uint64_t acc = 0;
    uint64_t limit = negative ? ((uint64_t)LONG_MAX + 1ULL) : (uint64_t)LONG_MAX;
    while (i < len && isdigit(p[i])) {
        uint64_t d = (uint64_t)(p[i] - '0');
        if (acc > (limit - d) / 10) {
            return -1;
        }
        acc = acc * 10 + d;
        ++i;
    }
    if (i == digit_start) {
        return -1;
    }
    if (negative) {
        *v = (acc == (uint64_t)LONG_MAX + 1ULL) ? LONG_MIN : -(long)acc;
    } else {
        *v = (long)acc;
    }
    return 0;
}

int sstr_parse_int(sstr_t* s, int* v) {
    if (s == NULL || *s == NULL || v == NULL) {
        return -1;
    }
    long vr = 0;
    int r = sstr_parse_long(*s, &vr);
    if (r != 0 || vr < INT_MIN || vr > INT_MAX) {
        return -1;
    }
    *v = (int)vr;
    return 0;
}

void sstr_append_long_str(sstr_t s, long l) {
    unsigned char buf[SSTR_INT64_LEN + 1];
    unsigned char* p = buf + SSTR_INT64_LEN;
    uint64_t ui64;
    bool negative = false;
    if (l < 0) {
        negative = true;
        ui64 = 0ull - (uint64_t)l;
    } else {
        ui64 = (uint64_t)l;
    }

    do {
        *--p = (unsigned char)(ui64 % 10 + '0');
    } while (ui64 /= 10);
    if (negative) {
        sstr_append_of(s, "-", 1);
    }
    sstr_append_of(s, p, buf + SSTR_INT64_LEN - p);
}

void sstr_append_int64_str(sstr_t s, int64_t l) {
    unsigned char buf[SSTR_INT64_LEN + 1];
    unsigned char* p = buf + SSTR_INT64_LEN;
    uint64_t ui64;
    bool negative = false;
    if (l < 0) {
        negative = true;
        ui64 = 0ull - (uint64_t)l;
    } else {
        ui64 = (uint64_t)l;
    }

    do {
        *--p = (unsigned char)(ui64 % 10 + '0');
    } while (ui64 /= 10);
    if (negative) {
        sstr_append_of(s, "-", 1);
    }
    sstr_append_of(s, p, buf + SSTR_INT64_LEN - p);
}

void sstr_append_uint32_str(sstr_t s, uint32_t u) {
    unsigned char buf[SSTR_INT32_LEN + 1];
    unsigned char* p = buf + SSTR_INT32_LEN;
    do {
        *--p = (unsigned char)(u % 10 + '0');
    } while (u /= 10);
    sstr_append_of(s, p, buf + SSTR_INT32_LEN - p);
}

void sstr_append_uint64_str(sstr_t s, uint64_t u) {
    unsigned char buf[SSTR_INT64_LEN + 1];
    unsigned char* p = buf + SSTR_INT64_LEN;
    do {
        *--p = (unsigned char)(u % 10 + '0');
    } while (u /= 10);
    sstr_append_of(s, p, buf + SSTR_INT64_LEN - p);
}

void sstr_append_float_str(sstr_t s, float f, int precission) {
    (void)precission;
    uint32_t bits = 0;
    memcpy(&bits, &f, sizeof(bits));
    if ((bits & 0x7f800000U) == 0x7f800000U) {
        /* NaN or Infinity is not valid JSON per RFC 8259; emit null */
        sstr_append_of(s, "null", 4);
        return;
    }
    char buf[64];
    int len = snprintf(buf, sizeof(buf), "%.9g", (double)f);
    if (len > 0 && len < (int)sizeof(buf)) {
        for (int k = 0; k < len; ++k) {
            if (buf[k] == ',') buf[k] = '.';
        }
        sstr_append_of(s, buf, (size_t)len);
    } else {
        sstr_append_cstr(s, "0");
    }
}

void sstr_append_double_str(sstr_t s, double f, int precision) {
    (void)precision;
    uint64_t bits = 0;
    memcpy(&bits, &f, sizeof(bits));
    if ((bits & 0x7ff0000000000000ULL) == 0x7ff0000000000000ULL) {
        /* NaN or Infinity is not valid JSON per RFC 8259; emit null */
        sstr_append_of(s, "null", 4);
        return;
    }
    char buf[128];
    int len = snprintf(buf, sizeof(buf), "%.17g", f);
    if (len > 0 && len < (int)sizeof(buf)) {
        for (int k = 0; k < len; ++k) {
            if (buf[k] == ',') buf[k] = '.';
        }
        sstr_append_of(s, buf, (size_t)len);
    } else {
        sstr_append_cstr(s, "0");
    }
}

int sstr_parse_double(sstr_t s, double* v) {
    if (s == NULL || v == NULL) {
        return -1;
    }
    size_t len = sstr_length(s);
    size_t i = 0;
    bool negative = false;
    *v = 0.0;
    unsigned char* p = (unsigned char*)STR_PTR(s);
    if (p == NULL) {
        return -1;
    }
    while (i < len && isspace(p[i])) {
        ++i;
    }
    if (i < len && (p[i] == '-' || p[i] == '+')) {
        negative = (p[i] == '-');
        ++i;
    }
    size_t digit_count = 0;
    while (i < len && isdigit(p[i])) {
        *v = *v * 10.0 + (double)(p[i] - '0');
        ++digit_count;
        ++i;
    }
    if (i < len && p[i] == '.') {
        ++i;
        double v2 = 0.0, d2 = 10.0;
        while (i < len && isdigit(p[i])) {
            v2 += (double)(p[i] - '0') / d2;
            d2 *= 10.0;
            ++digit_count;
            ++i;
        }
        *v += v2;
    }
    if (digit_count == 0) {
        return -1;
    }
    if (negative) {
        *v = -*v;
    }
    return 0;
}

int sstr_json_escape_string_append(sstr_t out, sstr_t in) {
    if (in == NULL || out == NULL) {
        return 0;
    }
    sstr_t owned_copy = NULL;
    if (out == in) {
        owned_copy = sstr_dup(in);
        if (owned_copy == NULL) {
            return -1;
        }
        in = owned_copy;
    }
    unsigned char* data = (unsigned char*)sstr_cstr(in);
    size_t in_len = sstr_length(in);

    /* Fast path: scan for chars needing escape. If none, single bulk append. */
    size_t first_esc = in_len;
    for (size_t k = 0; k < in_len; ++k) {
        if (data[k] <= 31 || data[k] == '\"' || data[k] == '\\') {
            first_esc = k;
            break;
        }
    }
    if (first_esc == in_len) {
        /* No escaping needed — single append for the whole string */
        sstr_append_of(out, data, in_len);
        if (owned_copy) sstr_free(owned_copy);
        return 0;
    }

    /* Append the clean prefix before the first escape char */
    if (first_esc > 0) {
        sstr_append_of(out, data, first_esc);
    }

    for (size_t i = first_esc; i < in_len; ++i) {
        if (data[i] <= 31 || data[i] == '\"' || data[i] == '\\') {
            switch (data[i]) {
                case '\\':
                    sstr_append_of(out, "\\\\", 2);
                    break;
                case '\"':
                    sstr_append_of(out, "\\\"", 2);
                    break;
                case '\b':
                    sstr_append_of(out, "\\b", 2);
                    break;
                case '\f':
                    sstr_append_of(out, "\\f", 2);
                    break;
                case '\n':
                    sstr_append_of(out, "\\n", 2);
                    break;
                case '\r':
                    sstr_append_of(out, "\\r", 2);
                    break;
                case '\t':
                    sstr_append_of(out, "\\t", 2);
                    break;
                default: {
                    char tmp[7];
                    tmp[0] = '\\';
                    tmp[1] = 'u';
                    snprintf(tmp + 2, 5, "%04x", (unsigned)data[i]);
                    sstr_append_of(out, tmp, 6);
                }
            }
        } else {
            size_t j;
            for (j = i + 1; j < in_len; ++j) {
                if (data[j] <= 31 || data[j] == '\"' || data[j] == '\\') {
                    break;
                }
            }
            sstr_append_of(out, data + i, j - i);
            i += j - i - 1;
        }
    }
    if (owned_copy) sstr_free(owned_copy);
    return 0;
}

void sstr_append_of_if(sstr_t s, const void* data, size_t length, bool cond) {
    if (cond) {
        sstr_append_of(s, data, length);
    }
}

void sstr_append_indent(sstr_t s, size_t indent) {
    if (indent == 0) {
        return;
    }
    /* Reuse sstr_append_zero for capacity, then overwrite with spaces.
     * sstr_append_zero only zeroes — the memset to spaces is unavoidable. */
    size_t cur_len = sstr_length(s);
    sstr_append_zero(s, indent);
    memset(STR_PTR(s) + cur_len, ' ', indent);
}
