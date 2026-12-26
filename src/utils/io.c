#include "utils/io.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define IO_MKDIR(path) _mkdir(path)
#define IO_IS_DIR(mode) (((mode) & _S_IFDIR) != 0)
#else
#include <sys/types.h>
#define IO_MKDIR(path) mkdir((path), 0755)
#define IO_IS_DIR(mode) S_ISDIR(mode)
#endif

int read_file(const char* filename, sstr_t content) {
    if (filename == NULL || content == NULL) {
        return -1;
    }

    FILE* f = NULL;
    int close_f = 1;
    if (strcmp(filename, "-") == 0) {
        f = stdin;
        close_f = 0;
    } else {
        struct stat st;
        if (stat(filename, &st) == 0 && IO_IS_DIR(st.st_mode)) {
            return -1;
        }
        f = fopen(filename, "rb");
        if (f == NULL) {
            return -1;
        }
    }

    sstr_clear(content);
    char buf[8192];
    for (;;) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        if (n > 0) {
            sstr_append_of(content, buf, n);
        }
        if (n < sizeof(buf)) {
            if (ferror(f)) {
                if (close_f) fclose(f);
                return -1;
            }
            break;
        }
    }

    if (close_f && fclose(f) != 0) {
        return -1;
    }
    return 0;
}

int write_file(const char* filename, sstr_t content) {
    if (filename == NULL || content == NULL) {
        return -1;
    }
    FILE* f = fopen(filename, "wb");
    if (f == NULL) {
        return -1;
    }
    size_t len = sstr_length(content);
    size_t written = len > 0 ? fwrite(sstr_cstr(content), 1, len, f) : 0;
    if (fclose(f) != 0) {
        return -1;
    }
    if (written != len) {
        return -1;
    }
    return 0;
}

int ensure_dir(const char* dirpath) {
    if (dirpath == NULL || dirpath[0] == '\0') {
        return 0;
    }
    struct stat st;
    if (stat(dirpath, &st) == 0) {
        return IO_IS_DIR(st.st_mode) ? 0 : -1;
    }

    size_t len = strlen(dirpath);
    char* tmp = (char*)malloc(len + 1);
    if (tmp == NULL) {
        return -1;
    }
    memcpy(tmp, dirpath, len + 1);

    /* Strip trailing path separators (keep root "/") */
    while (len > 1 && (tmp[len - 1] == '/'
#ifdef _WIN32
                       || tmp[len - 1] == '\\'
#endif
                      )) {
        tmp[--len] = '\0';
    }

    for (size_t i = 1; i < len; ++i) {
        if (tmp[i] == '/'
#ifdef _WIN32
            || tmp[i] == '\\'
#endif
        ) {
#ifdef _WIN32
            /* Skip drive prefix like "C:\" */
            if (i == 2 && tmp[1] == ':') continue;
#endif
            char saved = tmp[i];
            tmp[i] = '\0';
            if (IO_MKDIR(tmp) != 0 && errno != EEXIST) {
                free(tmp);
                return -1;
            }
            tmp[i] = saved;
        }
    }
    if (IO_MKDIR(tmp) != 0 && errno != EEXIST) {
        free(tmp);
        return -1;
    }
    free(tmp);
    return 0;
}
