#ifndef HASHTABLE_H
#define HASHTABLE_H

#include "../include/types.h"

/* Intrusive separate-chaining hash table (no internal heap allocations). */
typedef struct ht_node {
    uint64_t        key;
    struct ht_node *next;
} ht_node_t;

typedef struct hashtable {
    ht_node_t **buckets;
    uint32_t    num_buckets;
    uint32_t    count;
} hashtable_t;

#define ht_entry(ptr, type, member) \
    ((type *)((char *)(ptr) - (size_t)(&((type *)0)->member)))

void       ht_init(hashtable_t *ht, ht_node_t **buckets, uint32_t num_buckets);
int        ht_insert(hashtable_t *ht, ht_node_t *node, uint64_t key);
ht_node_t *ht_lookup(const hashtable_t *ht, uint64_t key);
int        ht_remove(hashtable_t *ht, uint64_t key, ht_node_t **removed_out);
uint32_t   ht_count(const hashtable_t *ht);

uint64_t   ht_hash_u64(uint64_t x);
uint64_t   ht_hash_str(const char *s);

#endif
