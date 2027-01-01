#include "hashtable.h"

uint64_t ht_hash_u64(uint64_t x) {
    /* SplitMix64 finalizer */
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

uint64_t ht_hash_str(const char *s) {
    uint64_t h = 14695981039346656037ULL; /* FNV-1a 64-bit offset */
    if (!s) {
        return h;
    }
    while (*s) {
        h ^= (uint8_t)*s++;
        h *= 1099511628211ULL;
    }
    return h;
}

static uint32_t bucket_index(const hashtable_t *ht, uint64_t key) {
    return (uint32_t)(ht_hash_u64(key) % ht->num_buckets);
}

void ht_init(hashtable_t *ht, ht_node_t **buckets, uint32_t num_buckets) {
    if (!ht || !buckets || num_buckets == 0) {
        return;
    }
    ht->buckets = buckets;
    ht->num_buckets = num_buckets;
    ht->count = 0;
    for (uint32_t i = 0; i < num_buckets; i++) {
        ht->buckets[i] = NULL;
    }
}

int ht_insert(hashtable_t *ht, ht_node_t *node, uint64_t key) {
    if (!ht || !node || ht->num_buckets == 0) {
        return -1;
    }
    uint32_t idx = bucket_index(ht, key);
    ht_node_t *cur = ht->buckets[idx];
    while (cur) {
        if (cur->key == key) {
            return -1; /* Duplicate key */
        }
        cur = cur->next;
    }
    node->key = key;
    node->next = ht->buckets[idx];
    ht->buckets[idx] = node;
    ht->count++;
    return 0;
}

ht_node_t *ht_lookup(const hashtable_t *ht, uint64_t key) {
    if (!ht || ht->num_buckets == 0) {
        return NULL;
    }
    uint32_t idx = bucket_index(ht, key);
    ht_node_t *cur = ht->buckets[idx];
    while (cur) {
        if (cur->key == key) {
            return cur;
        }
        cur = cur->next;
    }
    return NULL;
}

int ht_remove(hashtable_t *ht, uint64_t key, ht_node_t **removed_out) {
    if (!ht || ht->num_buckets == 0) {
        return -1;
    }
    uint32_t idx = bucket_index(ht, key);
    ht_node_t **pp = &ht->buckets[idx];
    while (*pp) {
        if ((*pp)->key == key) {
            ht_node_t *victim = *pp;
            *pp = victim->next;
            victim->next = NULL;
            ht->count--;
            if (removed_out) {
                *removed_out = victim;
            }
            return 0;
        }
        pp = &(*pp)->next;
    }
    return -1;
}

uint32_t ht_count(const hashtable_t *ht) {
    return ht ? ht->count : 0;
}
