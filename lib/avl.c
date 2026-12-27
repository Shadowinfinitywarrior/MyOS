#include "avl.h"

static int32_t node_height(const avl_node_t *n) {
    return n ? n->height : 0;
}

static int32_t max_i32(int32_t a, int32_t b) {
    return a > b ? a : b;
}

static void update_height(avl_node_t *n) {
    if (n) {
        n->height = 1 + max_i32(node_height(n->left), node_height(n->right));
    }
}

static int32_t balance_factor(const avl_node_t *n) {
    return n ? (node_height(n->left) - node_height(n->right)) : 0;
}

static void replace_child(avl_tree_t *tree, avl_node_t *parent,
                          avl_node_t *old_child, avl_node_t *new_child) {
    if (!parent) {
        tree->root = new_child;
    } else if (parent->left == old_child) {
        parent->left = new_child;
    } else {
        parent->right = new_child;
    }
    if (new_child) {
        new_child->parent = parent;
    }
}

static avl_node_t *rotate_right(avl_tree_t *tree, avl_node_t *y) {
    avl_node_t *x = y->left;
    avl_node_t *t2 = x->right;
    avl_node_t *p = y->parent;

    x->right = y;
    y->parent = x;
    y->left = t2;
    if (t2) {
        t2->parent = y;
    }
    replace_child(tree, p, y, x);

    update_height(y);
    update_height(x);
    return x;
}

static avl_node_t *rotate_left(avl_tree_t *tree, avl_node_t *x) {
    avl_node_t *y = x->right;
    avl_node_t *t2 = y->left;
    avl_node_t *p = x->parent;

    y->left = x;
    x->parent = y;
    x->right = t2;
    if (t2) {
        t2->parent = x;
    }
    replace_child(tree, p, x, y);

    update_height(x);
    update_height(y);
    return y;
}

static void rebalance_up(avl_tree_t *tree, avl_node_t *start) {
    avl_node_t *cur = start;
    while (cur) {
        update_height(cur);
        int32_t bf = balance_factor(cur);

        if (bf > 1) {
            if (balance_factor(cur->left) < 0) {
                rotate_left(tree, cur->left);
            }
            cur = rotate_right(tree, cur);
        } else if (bf < -1) {
            if (balance_factor(cur->right) > 0) {
                rotate_right(tree, cur->right);
            }
            cur = rotate_left(tree, cur);
        }
        cur = cur->parent;
    }
}

void avl_init(avl_tree_t *tree) {
    if (!tree) {
        return;
    }
    tree->root = NULL;
    tree->count = 0;
}

int avl_insert(avl_tree_t *tree, avl_node_t *node, uint64_t key) {
    if (!tree || !node) {
        return -1;
    }

    avl_node_t *parent = NULL;
    avl_node_t **link = &tree->root;
    while (*link) {
        parent = *link;
        if (key < parent->key) {
            link = &parent->left;
        } else if (key > parent->key) {
            link = &parent->right;
        } else {
            return -1; /* Duplicate key */
        }
    }

    node->key = key;
    node->height = 1;
    node->left = NULL;
    node->right = NULL;
    node->parent = parent;
    *link = node;
    tree->count++;

    rebalance_up(tree, parent);
    return 0;
}

avl_node_t *avl_lookup(const avl_tree_t *tree, uint64_t key) {
    if (!tree) {
        return NULL;
    }
    avl_node_t *cur = tree->root;
    while (cur) {
        if (key < cur->key) {
            cur = cur->left;
        } else if (key > cur->key) {
            cur = cur->right;
        } else {
            return cur;
        }
    }
    return NULL;
}

int avl_remove(avl_tree_t *tree, uint64_t key, avl_node_t **removed_out) {
    if (!tree) {
        return -1;
    }
    avl_node_t *victim = avl_lookup(tree, key);
    if (!victim) {
        return -1;
    }

    avl_node_t *rebalance_start = NULL;

    if (!victim->left || !victim->right) {
        avl_node_t *child = victim->left ? victim->left : victim->right;
        rebalance_start = victim->parent;
        replace_child(tree, victim->parent, victim, child);
    } else {
        /* In-order successor (minimum of right subtree). */
        avl_node_t *succ = victim->right;
        while (succ->left) {
            succ = succ->left;
        }

        if (succ->parent != victim) {
            rebalance_start = succ->parent;
            replace_child(tree, succ->parent, succ, succ->right);
            succ->right = victim->right;
            succ->right->parent = succ;
        } else {
            rebalance_start = succ;
        }

        succ->left = victim->left;
        succ->left->parent = succ;
        replace_child(tree, victim->parent, victim, succ);
        update_height(succ);
    }

    victim->left = NULL;
    victim->right = NULL;
    victim->parent = NULL;
    victim->height = 0;
    tree->count--;

    if (rebalance_start) {
        rebalance_up(tree, rebalance_start);
    }
    if (removed_out) {
        *removed_out = victim;
    }
    return 0;
}

avl_node_t *avl_first(const avl_tree_t *tree) {
    if (!tree || !tree->root) {
        return NULL;
    }
    avl_node_t *cur = tree->root;
    while (cur->left) {
        cur = cur->left;
    }
    return cur;
}

avl_node_t *avl_next(const avl_node_t *node) {
    if (!node) {
        return NULL;
    }
    if (node->right) {
        avl_node_t *cur = node->right;
        while (cur->left) {
            cur = cur->left;
        }
        return cur;
    }
    const avl_node_t *cur = node;
    avl_node_t *p = cur->parent;
    while (p && cur == p->right) {
        cur = p;
        p = p->parent;
    }
    return p;
}

int32_t avl_height(const avl_tree_t *tree) {
    return tree ? node_height(tree->root) : 0;
}

uint32_t avl_count(const avl_tree_t *tree) {
    return tree ? tree->count : 0;
}
