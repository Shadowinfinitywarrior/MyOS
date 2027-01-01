#ifndef MYOS_AVL_H
#define MYOS_AVL_H

#include "../include/types.h"

/* Intrusive balanced AVL tree keyed by uint64_t. */
typedef struct avl_node {
    uint64_t         key;
    int32_t          height;
    struct avl_node *left;
    struct avl_node *right;
    struct avl_node *parent;
} avl_node_t;

typedef struct avl_tree {
    avl_node_t *root;
    uint32_t    count;
} avl_tree_t;

#define avl_entry(ptr, type, member) \
    ((type *)((char *)(ptr) - (size_t)(&((type *)0)->member)))

void        avl_init(avl_tree_t *tree);
int         avl_insert(avl_tree_t *tree, avl_node_t *node, uint64_t key);
avl_node_t *avl_lookup(const avl_tree_t *tree, uint64_t key);
int         avl_remove(avl_tree_t *tree, uint64_t key, avl_node_t **removed_out);
avl_node_t *avl_first(const avl_tree_t *tree);
avl_node_t *avl_next(const avl_node_t *node);
int32_t     avl_height(const avl_tree_t *tree);
uint32_t    avl_count(const avl_tree_t *tree);

#endif
