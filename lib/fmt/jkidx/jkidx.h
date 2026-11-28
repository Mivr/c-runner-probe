/* lib/fmt/jkidx/jkidx.h: split from lib/fmt/jdom (L074): the duplicate-key index of one JSON object.
 * Level L3. Deps: //lib/base/core:core (core_str_t). Reuse: jdom (rejects a repeated object key).
 *
 * A top-down red-black tree ordered by (length, bytes) of the key. It lives in the nodes themselves, which the
 * caller embeds in whatever it allocates: no allocation, no stack, no recursion, O(log n) compares per insert.
 * Two pointers and a flag of memory per node.
 */
#ifndef LIB_FMT_JKIDX_JKIDX_H
#define LIB_FMT_JKIDX_JKIDX_H

#include <stdbool.h>

#include "lib/base/core/str.h"

/* One member of the index. The caller sets `key` and zeroes the rest before jkidx_insert; the key bytes must
 * stay valid while the node is in the index. `kid[0]` is the subtree of smaller keys, `kid[1]` of larger ones;
 * `red` is the node colour. These are readable (the tests check the tree invariants) but only jkidx_insert
 * writes them. */
typedef struct jkidx_node {
    core_str_t key;
    struct jkidx_node *kid[2];
    bool red;
} jkidx_node_t;

/* Adds `nn` to the index whose root is `*root` (NULL: empty; `*root` is updated). Returns true when added.
 * Returns false when an equal key (same length, same bytes) is already in the index: then `nn` is not linked
 * and the index still holds every earlier key (it may have been rebalanced on the way down). Both pointers are
 * non-NULL. The tree stays a valid red-black tree: black root, no red node with a red child, every path to a
 * missing child crosses the same number of black nodes. */
bool jkidx_insert(jkidx_node_t **root, jkidx_node_t *nn);

#endif
