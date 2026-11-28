/* lib/fmt/jdom/src/internal.h: helpers shared by the json implementation files. Not part of the public API. */
#ifndef LIB_FMT_JDOM_SRC_INTERNAL_H
#define LIB_FMT_JDOM_SRC_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lib/fmt/jdom/jdom.h"
#include "lib/fmt/jkidx/jkidx.h"

/* DOM node. Every node keeps its `next` sibling and its `parent` after the parse, so the serialiser can walk
 * the tree without a stack. `items` (containers) is the random-access view used by the accessors. */
struct json_value {
    json_type_t type;
    bool b;
    struct json_value *next;
    struct json_value *parent;
    core_str_t key; /* set for object members */
    union {
        core_str_t s; /* string value / number text */
        struct {
            union {
                struct json_value *const *items;
                jkidx_node_t *tree; /* open object: root of its key index; replaced by items at close */
            };
            size_t n;
            struct json_value *first;
            struct json_value *last;
        } c;
    } u;
};

/* An object member: the node plus its entry in the duplicate-key index (jkidx) used to reject repeated keys in
 * O(log n) per member. idx.key is the same slice as v.key. */
struct json_member {
    struct json_value v;
    jkidx_node_t idx;
};

/* Parser state of parse.c. */
typedef struct {
    const unsigned char *s;
    size_t n;
    size_t i;
    core_arena_t *a;
    json_limits_t lim;
    size_t depth;
    size_t elems;
    struct json_value *cur;  /* innermost open container */
    struct json_value *root;
    bool just_opened;
    size_t err;              /* error offset */
} json_parser_t;

#endif
