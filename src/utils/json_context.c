/**
 * @file json_context.c
 * @brief Implementation of thread-safe JSON parsing context
 */

#include "json_context.h"
#include "error_codes.h"
#include <stdlib.h>
#include <string.h>

struct json_context* json_context_new(void) {
    struct json_context* ctx = (struct json_context*)malloc(sizeof(struct json_context));
    if (ctx == NULL) {
        return NULL;
    }

    memset(ctx, 0, sizeof(struct json_context));

    if (compat_mutex_init(&ctx->mutex) != 0) {
        free(ctx);
        return NULL;
    }

    return ctx;
}

void json_context_free(struct json_context* ctx) {
    if (ctx == NULL) {
        return;
    }

    compat_mutex_destroy(&ctx->mutex);
    free(ctx);
}

int json_context_init(struct json_context* ctx,
                     struct json_field_offset_item* field_items,
                     int item_count,
                     int* hash_table,
                     int hash_size) {
    if (ctx == NULL || field_items == NULL || hash_table == NULL ||
        item_count < 0 || hash_size <= 0) {
        return JSON_GEN_ERROR_INVALID_PARAM;
    }

    compat_mutex_lock(&ctx->mutex);

    ctx->field_offset_items = field_items;
    ctx->item_count = item_count;
    ctx->entry_hash = hash_table;
    ctx->entry_hash_size = hash_size;

    compat_mutex_unlock(&ctx->mutex);

    return JSON_GEN_SUCCESS;
}

/**
 * @brief Hash function for two strings
 */
static unsigned int hash_2s_c(const char* key1, const char* key2) {
    unsigned int res = 0xbc9f1d34;
    const unsigned int m = 0xc6a4a793;

    const char* p = key1;
    while (*p) {
        res = res * m + (unsigned char)*p;
        p++;
    }

    res = res * m + '#';

    p = key2;
    while (*p) {
        res = res * m + (unsigned char)*p;
        p++;
    }

    return res;
}

struct json_field_offset_item* json_context_find_field(
    struct json_context* ctx,
    const char* struct_name,
    const char* field_name) {

    if (ctx == NULL || struct_name == NULL || field_name == NULL) {
        return NULL;
    }

    compat_mutex_lock(&ctx->mutex);

    if (ctx->entry_hash_size <= 0 || ctx->entry_hash == NULL ||
        ctx->field_offset_items == NULL || ctx->item_count <= 0) {
        compat_mutex_unlock(&ctx->mutex);
        return NULL;
    }

    unsigned int h = hash_2s_c(struct_name, field_name) %
                     (unsigned int)ctx->entry_hash_size;

    for (int probes = 0; probes < ctx->entry_hash_size; ++probes) {
        int id = ctx->entry_hash[h];
        if (id < 0) {
            break;
        }
        if (id < ctx->item_count) {
            struct json_field_offset_item* item = &ctx->field_offset_items[id];
            if (strcmp(struct_name, item->struct_name) == 0 &&
                strcmp(field_name, item->field_name) == 0) {
                compat_mutex_unlock(&ctx->mutex);
                return item;
            }
        }
        h++;
        if ((int)h >= ctx->entry_hash_size) {
            h = 0;
        }
    }

    compat_mutex_unlock(&ctx->mutex);
    return NULL;
}
