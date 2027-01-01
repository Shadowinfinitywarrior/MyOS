#include "audit.h"
#include "../include/spinlock.h"
#include "../lib/string.h"
#include "../lib/printf.h"

extern uint32_t timer_get_ms(void);

static spinlock_t audit_lock = SPINLOCK_INIT;
static audit_event_t audit_ring[AUDIT_RING_SIZE];
static uint32_t audit_head = 0;
static uint32_t audit_total = 0;

void audit_init(void) {
    uint64_t flags = spin_lock_irqsave(&audit_lock);
    memset(audit_ring, 0, sizeof(audit_ring));
    audit_head = 0;
    audit_total = 0;
    spin_unlock_irqrestore(&audit_lock, flags);
}

void audit_log(uint32_t uid, uint32_t pid, uint16_t type, int16_t result, const char *detail) {
    uint64_t flags = spin_lock_irqsave(&audit_lock);
    audit_event_t *ev = &audit_ring[audit_head];
    ev->seq = ++audit_total;
    ev->timestamp_ms = timer_get_ms();
    ev->uid = uid;
    ev->pid = pid;
    ev->type = type;
    ev->result = result;
    if (detail) {
        strncpy(ev->detail, detail, sizeof(ev->detail) - 1);
        ev->detail[sizeof(ev->detail) - 1] = '\0';
    } else {
        ev->detail[0] = '\0';
    }
    audit_head = (audit_head + 1U) % AUDIT_RING_SIZE;
    spin_unlock_irqrestore(&audit_lock, flags);
}

uint32_t audit_count(void) {
    uint64_t flags = spin_lock_irqsave(&audit_lock);
    uint32_t c = (audit_total < AUDIT_RING_SIZE) ? audit_total : AUDIT_RING_SIZE;
    spin_unlock_irqrestore(&audit_lock, flags);
    return c;
}

uint32_t audit_read_recent(audit_event_t *out, uint32_t max_events) {
    if (!out || max_events == 0) return 0;
    uint64_t flags = spin_lock_irqsave(&audit_lock);
    uint32_t avail = (audit_total < AUDIT_RING_SIZE) ? audit_total : AUDIT_RING_SIZE;
    uint32_t n = (avail < max_events) ? avail : max_events;
    uint32_t start = (audit_head + AUDIT_RING_SIZE - n) % AUDIT_RING_SIZE;
    for (uint32_t i = 0; i < n; i++) {
        out[i] = audit_ring[(start + i) % AUDIT_RING_SIZE];
    }
    spin_unlock_irqrestore(&audit_lock, flags);
    return n;
}

size_t audit_format(char *buf, size_t buf_size) {
    if (!buf || buf_size == 0) return 0;
    audit_event_t snap[16];
    uint32_t n = audit_read_recent(snap, 16);
    size_t pos = 0;
    for (uint32_t i = 0; i < n && pos < buf_size; i++) {
        int w = ksprintf(buf + pos, buf_size - pos,
                         "#%u t=%u uid=%u pid=%u type=%u rc=%d %s\n",
                         snap[i].seq, snap[i].timestamp_ms, snap[i].uid,
                         snap[i].pid, snap[i].type, (int)snap[i].result,
                         snap[i].detail);
        if (w > 0) pos += (size_t)w;
    }
    return pos;
}
