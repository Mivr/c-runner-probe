#include "lib/fmt/jdom/src/internal.h"
#include "lib/fmt/jnum/jnum.h"

static bool is_container(const json_value_t *v) {
    return v != NULL && (v->type == JSON_ARRAY || v->type == JSON_OBJECT);
}

/* A typed read: v is a value of type ty and the caller gave an out-parameter. */
static bool readable(const json_value_t *v, json_type_t ty, const void *out) {
    return v != NULL && v->type == ty && out != NULL;
}

json_type_t json_type(const json_value_t *v) { return v == NULL ? JSON_NONE : v->type; }

size_t json_len(const json_value_t *v) { return is_container(v) ? v->u.c.n : 0; }

const json_value_t *json_at(const json_value_t *v, size_t i) {
    if (!is_container(v) || i >= v->u.c.n) {
        return NULL;
    }
    return v->u.c.items[i];
}

core_str_t json_key_at(const json_value_t *v, size_t i) {
    core_str_t k = {NULL, 0};
    if (v != NULL && v->type == JSON_OBJECT && i < v->u.c.n) {
        k = v->u.c.items[i]->key;
    }
    return k;
}

const json_value_t *json_obj_get(const json_value_t *v, core_str_t key) {
    size_t i;
    if (v == NULL || v->type != JSON_OBJECT) {
        return NULL;
    }
    for (i = 0; i < v->u.c.n; i++) {
        if (core_str_eq(v->u.c.items[i]->key, key)) {
            return v->u.c.items[i];
        }
    }
    return NULL;
}

bool json_get_bool(const json_value_t *v, bool *out) {
    if (!readable(v, JSON_BOOL, out)) {
        return false;
    }
    *out = v->b;
    return true;
}

bool json_get_str(const json_value_t *v, core_str_t *out) {
    if (!readable(v, JSON_STRING, out)) {
        return false;
    }
    *out = v->u.s;
    return true;
}

bool json_number_text(const json_value_t *v, core_str_t *out) {
    if (!readable(v, JSON_NUMBER, out)) {
        return false;
    }
    *out = v->u.s;
    return true;
}

bool json_get_u64(const json_value_t *v, uint64_t *out) {
    if (!readable(v, JSON_NUMBER, out)) {
        return false;
    }
    return jnum_to_u64(v->u.s, out);
}

bool json_get_i64(const json_value_t *v, int64_t *out) {
    if (!readable(v, JSON_NUMBER, out)) {
        return false;
    }
    return jnum_to_i64(v->u.s, out);
}
