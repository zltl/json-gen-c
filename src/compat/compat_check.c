/**
 * @file compat/compat_check.c
 * @brief Schema compatibility checker implementation.
 */

#include "compat/compat_check.h"

#include <stdio.h>
#include <string.h>

#include "struct/struct_parse.h"
#include "utils/sstr.h"

/* ---- helpers ---- */

static const char *field_type_str(int type) {
    switch (type) {
    case FIELD_TYPE_INT:    return "int";
    case FIELD_TYPE_LONG:   return "long";
    case FIELD_TYPE_FLOAT:  return "float";
    case FIELD_TYPE_DOUBLE: return "double";
    case FIELD_TYPE_SSTR:   return "sstr_t";
    case FIELD_TYPE_ENUM:   return "enum";
    case FIELD_TYPE_STRUCT: return "struct";
    case FIELD_TYPE_BOOL:   return "bool";
    case FIELD_TYPE_MAP:    return "map";
    case FIELD_TYPE_INT8:   return "int8_t";
    case FIELD_TYPE_INT16:  return "int16_t";
    case FIELD_TYPE_INT32:  return "int32_t";
    case FIELD_TYPE_INT64:  return "int64_t";
    case FIELD_TYPE_UINT8:  return "uint8_t";
    case FIELD_TYPE_UINT16: return "uint16_t";
    case FIELD_TYPE_UINT32: return "uint32_t";
    case FIELD_TYPE_UINT64: return "uint64_t";
    case FIELD_TYPE_ONEOF:  return "oneof";
    default:                return "?";
    }
}

static void format_field_type(const struct struct_field *f, char *buf,
                              size_t bufsz) {
    char base[128];
    if (f->type == FIELD_TYPE_MAP) {
        const char *vname =
            (f->map_value_type == FIELD_TYPE_STRUCT ||
             f->map_value_type == FIELD_TYPE_ENUM ||
             f->map_value_type == FIELD_TYPE_ONEOF) &&
                    f->map_value_type_name
                ? sstr_cstr(f->map_value_type_name)
                : field_type_str(f->map_value_type);
        snprintf(base, sizeof(base), "map<sstr_t, %s>", vname);
    } else if ((f->type == FIELD_TYPE_STRUCT || f->type == FIELD_TYPE_ENUM ||
                f->type == FIELD_TYPE_ONEOF) &&
               f->type_name) {
        snprintf(base, sizeof(base), "%s", sstr_cstr(f->type_name));
    } else {
        snprintf(base, sizeof(base), "%s", field_type_str(f->type));
    }

    if (f->is_array && f->array_size > 0) {
        snprintf(buf, bufsz, "%s[%d]", base, f->array_size);
    } else if (f->is_array) {
        snprintf(buf, bufsz, "%s[]", base);
    } else {
        snprintf(buf, bufsz, "%s", base);
    }
}

static int field_types_equal(const struct struct_field *of,
                             const struct struct_field *nf) {
    if (of->type != nf->type || of->is_array != nf->is_array ||
        of->array_size != nf->array_size) {
        return 0;
    }
    if (of->type == FIELD_TYPE_STRUCT || of->type == FIELD_TYPE_ENUM ||
        of->type == FIELD_TYPE_ONEOF) {
        if (sstr_compare(of->type_name, nf->type_name) != 0) {
            return 0;
        }
    }
    if (of->type == FIELD_TYPE_MAP) {
        if (of->map_value_type != nf->map_value_type) {
            return 0;
        }
        if (of->map_value_type == FIELD_TYPE_STRUCT ||
            of->map_value_type == FIELD_TYPE_ENUM ||
            of->map_value_type == FIELD_TYPE_ONEOF) {
            if (sstr_compare(of->map_value_type_name,
                             nf->map_value_type_name) != 0) {
                return 0;
            }
        }
    }
    return 1;
}

/* ---- per-struct comparison ---- */

struct compat_ctx {
    int breaking;
    int safe;
};

static void check_struct_pair(struct struct_container *old_sc,
                              struct struct_container *new_sc,
                              struct compat_ctx *ctx) {
    /* Check removed fields and field modifications (in old). */
    for (struct struct_field *of = old_sc->fields; of; of = of->next) {
        int found = 0;
        for (struct struct_field *nf = new_sc->fields; nf; nf = nf->next) {
            if (sstr_compare(of->name, nf->name) == 0) {
                found = 1;
                /* Check type, referenced type name, map value type, and arrayness/size. */
                if (!field_types_equal(of, nf)) {
                    char old_t[160], new_t[160];
                    format_field_type(of, old_t, sizeof(old_t));
                    format_field_type(nf, new_t, sizeof(new_t));
                    printf("  BREAKING: field '%s' in struct '%s' changed type "
                           "(%s -> %s)\n",
                           sstr_cstr(of->name), sstr_cstr(old_sc->name),
                           old_t, new_t);
                    ctx->breaking++;
                }

                /* Check effective JSON wire key (@json alias changes). */
                sstr_t old_jkey = of->json_name ? of->json_name : of->name;
                sstr_t new_jkey = nf->json_name ? nf->json_name : nf->name;
                if (sstr_compare(old_jkey, new_jkey) != 0) {
                    printf("  BREAKING: field '%s' in struct '%s' changed JSON key "
                           "(\"%s\" -> \"%s\")\n",
                           sstr_cstr(of->name), sstr_cstr(old_sc->name),
                           sstr_cstr(old_jkey), sstr_cstr(new_jkey));
                    ctx->breaking++;
                }

                /* Check optional/nullable modifier transitions. */
                if (of->is_nullable != nf->is_nullable) {
                    printf("  BREAKING: field '%s' in struct '%s' %s nullable modifier\n",
                           sstr_cstr(of->name), sstr_cstr(old_sc->name),
                           nf->is_nullable ? "added" : "removed");
                    ctx->breaking++;
                }
                if (of->is_optional != nf->is_optional) {
                    printf("  BREAKING: field '%s' in struct '%s' %s optional modifier\n",
                           sstr_cstr(of->name), sstr_cstr(old_sc->name),
                           nf->is_optional ? "added" : "removed");
                    ctx->breaking++;
                }

                /* Check default value changes (safe / informational). */
                if (of->has_default != nf->has_default ||
                    (of->has_default && nf->has_default &&
                     sstr_compare(of->default_value, nf->default_value) != 0)) {
                    printf("  info: field '%s' in struct '%s' changed default value\n",
                           sstr_cstr(of->name), sstr_cstr(old_sc->name));
                    ctx->safe++;
                }

                /* Check newly deprecated. */
                if (!of->is_deprecated && nf->is_deprecated) {
                    printf("  info: field '%s' in struct '%s' is now "
                           "@deprecated\n",
                           sstr_cstr(of->name), sstr_cstr(old_sc->name));
                    ctx->safe++;
                }
                break;
            }
        }
        if (!found) {
            printf("  BREAKING: field '%s' removed from struct '%s'\n",
                   sstr_cstr(of->name), sstr_cstr(old_sc->name));
            ctx->breaking++;
        }
    }
    /* Check added fields (in new but not in old). */
    for (struct struct_field *nf = new_sc->fields; nf; nf = nf->next) {
        int found = 0;
        for (struct struct_field *of = old_sc->fields; of; of = of->next) {
            if (sstr_compare(nf->name, of->name) == 0) {
                found = 1;
                break;
            }
        }
        if (!found) {
            if (nf->is_optional) {
                printf("  safe: optional field '%s' added to struct '%s'\n",
                       sstr_cstr(nf->name), sstr_cstr(new_sc->name));
            } else {
                printf("  safe: field '%s' added to struct '%s'\n",
                       sstr_cstr(nf->name), sstr_cstr(new_sc->name));
            }
            ctx->safe++;
        }
    }
}

/* ---- per-enum comparison ---- */

static void check_enum_pair(struct enum_container *old_ec,
                            struct enum_container *new_ec,
                            struct compat_ctx *ctx) {
    /* Check removed values and index reordering. */
    for (struct enum_value *ov = old_ec->values; ov; ov = ov->next) {
        int found = 0;
        for (struct enum_value *nv = new_ec->values; nv; nv = nv->next) {
            if (sstr_compare(ov->name, nv->name) == 0) {
                found = 1;
                if (ov->index != nv->index) {
                    printf("  BREAKING: enum value '%s' in '%s' changed index "
                           "(%d -> %d)\n",
                           sstr_cstr(ov->name), sstr_cstr(old_ec->name),
                           ov->index, nv->index);
                    ctx->breaking++;
                }
                if (!ov->is_deprecated && nv->is_deprecated) {
                    printf("  info: enum value '%s' in '%s' is now "
                           "@deprecated\n",
                           sstr_cstr(ov->name), sstr_cstr(old_ec->name));
                    ctx->safe++;
                }
                break;
            }
        }
        if (!found) {
            printf("  BREAKING: enum value '%s' removed from '%s'\n",
                   sstr_cstr(ov->name), sstr_cstr(old_ec->name));
            ctx->breaking++;
        }
    }
    /* Check added values. */
    for (struct enum_value *nv = new_ec->values; nv; nv = nv->next) {
        int found = 0;
        for (struct enum_value *ov = old_ec->values; ov; ov = ov->next) {
            if (sstr_compare(nv->name, ov->name) == 0) {
                found = 1;
                break;
            }
        }
        if (!found) {
            printf("  safe: enum value '%s' added to '%s'\n",
                   sstr_cstr(nv->name), sstr_cstr(new_ec->name));
            ctx->safe++;
        }
    }
}

/* ---- per-oneof comparison ---- */

static void check_oneof_pair(struct oneof_container *old_oc,
                             struct oneof_container *new_oc,
                             struct compat_ctx *ctx) {
    /* Check @tag discriminator key change. */
    if (sstr_compare(old_oc->tag_field, new_oc->tag_field) != 0) {
        printf("  BREAKING: oneof '%s' changed @tag key (\"%s\" -> \"%s\")\n",
               sstr_cstr(old_oc->name),
               old_oc->tag_field ? sstr_cstr(old_oc->tag_field) : "type",
               new_oc->tag_field ? sstr_cstr(new_oc->tag_field) : "type");
        ctx->breaking++;
    }

    /* Check removed variants, type changes, and reordering. */
    for (struct oneof_variant *ov = old_oc->variants; ov; ov = ov->next) {
        int found = 0;
        for (struct oneof_variant *nv = new_oc->variants; nv; nv = nv->next) {
            if (sstr_compare(ov->name, nv->name) == 0) {
                found = 1;
                if (sstr_compare(ov->struct_type_name, nv->struct_type_name) != 0) {
                    printf("  BREAKING: oneof variant '%s' in '%s' changed type "
                           "(%s -> %s)\n",
                           sstr_cstr(ov->name), sstr_cstr(old_oc->name),
                           sstr_cstr(ov->struct_type_name),
                           sstr_cstr(nv->struct_type_name));
                    ctx->breaking++;
                }
                if (ov->index != nv->index) {
                    printf("  BREAKING: oneof variant '%s' in '%s' changed index "
                           "(%d -> %d)\n",
                           sstr_cstr(ov->name), sstr_cstr(old_oc->name),
                           ov->index, nv->index);
                    ctx->breaking++;
                }
                if (!ov->is_deprecated && nv->is_deprecated) {
                    printf("  info: oneof variant '%s' in '%s' is now "
                           "@deprecated\n",
                           sstr_cstr(ov->name), sstr_cstr(old_oc->name));
                    ctx->safe++;
                }
                break;
            }
        }
        if (!found) {
            printf("  BREAKING: oneof variant '%s' removed from '%s'\n",
                   sstr_cstr(ov->name), sstr_cstr(old_oc->name));
            ctx->breaking++;
        }
    }
    /* Check added variants. */
    for (struct oneof_variant *nv = new_oc->variants; nv; nv = nv->next) {
        int found = 0;
        for (struct oneof_variant *ov = old_oc->variants; ov; ov = ov->next) {
            if (sstr_compare(nv->name, ov->name) == 0) {
                found = 1;
                break;
            }
        }
        if (!found) {
            printf("  safe: oneof variant '%s' added to '%s'\n",
                   sstr_cstr(nv->name), sstr_cstr(new_oc->name));
            ctx->safe++;
        }
    }
}

/* ---- hash_map_for_each callbacks ---- */

struct check_pair_args {
    struct hash_map *new_map;
    struct compat_ctx *ctx;
};

/* Called for each struct in the OLD schema. */
static void check_struct_cb(void *key, void *value, void *arg) {
    (void)key;
    struct struct_container *old_sc = (struct struct_container *)value;
    struct check_pair_args *a = (struct check_pair_args *)arg;
    void *new_val = NULL;
    if (hash_map_find(a->new_map, old_sc->name, &new_val) == HASH_MAP_OK) {
        check_struct_pair(old_sc, (struct struct_container *)new_val,
                          a->ctx);
    } else {
        printf("  BREAKING: struct '%s' removed\n", sstr_cstr(old_sc->name));
        a->ctx->breaking++;
    }
}

/* Called for each struct in the NEW schema (to find additions). */
static void check_struct_added_cb(void *key, void *value, void *arg) {
    (void)key;
    struct struct_container *new_sc = (struct struct_container *)value;
    struct check_pair_args *a = (struct check_pair_args *)arg;
    void *old_val = NULL;
    if (hash_map_find(a->new_map, new_sc->name, &old_val) != HASH_MAP_OK) {
        printf("  safe: struct '%s' added\n", sstr_cstr(new_sc->name));
        a->ctx->safe++;
    }
}

static void check_enum_cb(void *key, void *value, void *arg) {
    (void)key;
    struct enum_container *old_ec = (struct enum_container *)value;
    struct check_pair_args *a = (struct check_pair_args *)arg;
    void *new_val = NULL;
    if (hash_map_find(a->new_map, old_ec->name, &new_val) == HASH_MAP_OK) {
        check_enum_pair(old_ec, (struct enum_container *)new_val, a->ctx);
    } else {
        printf("  BREAKING: enum '%s' removed\n", sstr_cstr(old_ec->name));
        a->ctx->breaking++;
    }
}

static void check_enum_added_cb(void *key, void *value, void *arg) {
    (void)key;
    struct enum_container *new_ec = (struct enum_container *)value;
    struct check_pair_args *a = (struct check_pair_args *)arg;
    void *old_val = NULL;
    if (hash_map_find(a->new_map, new_ec->name, &old_val) != HASH_MAP_OK) {
        printf("  safe: enum '%s' added\n", sstr_cstr(new_ec->name));
        a->ctx->safe++;
    }
}

static void check_oneof_cb(void *key, void *value, void *arg) {
    (void)key;
    struct oneof_container *old_oc = (struct oneof_container *)value;
    struct check_pair_args *a = (struct check_pair_args *)arg;
    void *new_val = NULL;
    if (hash_map_find(a->new_map, old_oc->name, &new_val) == HASH_MAP_OK) {
        check_oneof_pair(old_oc, (struct oneof_container *)new_val, a->ctx);
    } else {
        printf("  BREAKING: oneof '%s' removed\n", sstr_cstr(old_oc->name));
        a->ctx->breaking++;
    }
}

static void check_oneof_added_cb(void *key, void *value, void *arg) {
    (void)key;
    struct oneof_container *new_oc = (struct oneof_container *)value;
    struct check_pair_args *a = (struct check_pair_args *)arg;
    void *old_val = NULL;
    if (hash_map_find(a->new_map, new_oc->name, &old_val) != HASH_MAP_OK) {
        printf("  safe: oneof '%s' added\n", sstr_cstr(new_oc->name));
        a->ctx->safe++;
    }
}

/* ---- public API ---- */

int compat_check(struct hash_map *old_structs, struct hash_map *old_enums,
                 struct hash_map *old_oneofs, struct hash_map *new_structs,
                 struct hash_map *new_enums, struct hash_map *new_oneofs) {
    struct compat_ctx ctx = {0, 0};
    struct check_pair_args args;

    /* Structs: removals + field changes. */
    args.new_map = new_structs;
    args.ctx = &ctx;
    hash_map_for_each(old_structs, check_struct_cb, &args);

    /* Structs: additions. */
    args.new_map = old_structs;
    hash_map_for_each(new_structs, check_struct_added_cb, &args);

    /* Enums: removals + value changes. */
    args.new_map = new_enums;
    hash_map_for_each(old_enums, check_enum_cb, &args);

    /* Enums: additions. */
    args.new_map = old_enums;
    hash_map_for_each(new_enums, check_enum_added_cb, &args);

    /* Oneofs: removals + variant changes. */
    args.new_map = new_oneofs;
    hash_map_for_each(old_oneofs, check_oneof_cb, &args);

    /* Oneofs: additions. */
    args.new_map = old_oneofs;
    hash_map_for_each(new_oneofs, check_oneof_added_cb, &args);

    /* Summary. */
    if (ctx.breaking == 0 && ctx.safe == 0) {
        printf("Schemas are identical.\n");
        return 0;
    }
    printf("\nSummary: %d breaking change(s), %d safe change(s).\n",
           ctx.breaking, ctx.safe);
    return ctx.breaking > 0 ? 1 : 0;
}
