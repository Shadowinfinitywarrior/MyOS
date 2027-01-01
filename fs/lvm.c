#include "lvm.h"
#include "../include/errno.h"
#include "../lib/string.h"

static lvm_pv_t g_pvs[LVM_MAX_PVS];
static lvm_vg_t g_vgs[LVM_MAX_VGS];
static lvm_lv_t g_lvs[LVM_MAX_LVS];

void lvm_init(void) {
    memset(g_pvs, 0, sizeof(g_pvs));
    memset(g_vgs, 0, sizeof(g_vgs));
    memset(g_lvs, 0, sizeof(g_lvs));
}

int lvm_pv_create(const char *name, block_device_t *dev, uint32_t pe_sectors) {
    if (!name || !dev || pe_sectors == 0) return -EINVAL;
    for (int i = 0; i < LVM_MAX_PVS; i++) {
        if (!g_pvs[i].used) {
            g_pvs[i].used = 1;
            strncpy(g_pvs[i].name, name, 15);
            g_pvs[i].dev = dev;
            g_pvs[i].pe_count = (uint32_t)(dev->total_sectors / pe_sectors);
            g_pvs[i].pe_free = g_pvs[i].pe_count;
            g_pvs[i].vg_id = 0xFFFFFFFFU;
            return i;
        }
    }
    return -ENOSPC;
}

int lvm_vg_create(const char *name, uint32_t pe_sectors, int pv_id) {
    if (!name || pe_sectors == 0 || pv_id < 0 || pv_id >= LVM_MAX_PVS || !g_pvs[pv_id].used) {
        return -EINVAL;
    }
    for (int i = 0; i < LVM_MAX_VGS; i++) {
        if (!g_vgs[i].used) {
            g_vgs[i].used = 1;
            strncpy(g_vgs[i].name, name, 15);
            g_vgs[i].pe_sectors = pe_sectors;
            g_pvs[pv_id].vg_id = (uint32_t)i;
            return i;
        }
    }
    return -ENOSPC;
}

static int vg_alloc_pes(int vg_id, lvm_lv_t *lv, uint32_t pes_needed) {
    for (int p = 0; p < LVM_MAX_PVS && pes_needed > 0; p++) {
        if (!g_pvs[p].used || g_pvs[p].vg_id != (uint32_t)vg_id || g_pvs[p].pe_free == 0) continue;
        if (lv->ext_count >= LVM_MAX_EXTENTS) return -ENOSPC;
        uint32_t take = pes_needed < g_pvs[p].pe_free ? pes_needed : g_pvs[p].pe_free;
        uint32_t start_pe = g_pvs[p].pe_count - g_pvs[p].pe_free;
        lv->extents[lv->ext_count].pv_id = (uint32_t)p;
        lv->extents[lv->ext_count].pv_pe_start = start_pe;
        lv->extents[lv->ext_count].pe_count = take;
        lv->ext_count++;
        lv->total_pes += take;
        g_pvs[p].pe_free -= take;
        pes_needed -= take;
    }
    return pes_needed == 0 ? 0 : -ENOSPC;
}

int lvm_lv_create(int vg_id, const char *name, uint32_t pe_count) {
    if (vg_id < 0 || vg_id >= LVM_MAX_VGS || !g_vgs[vg_id].used || !name || pe_count == 0) {
        return -EINVAL;
    }
    for (int i = 0; i < LVM_MAX_LVS; i++) {
        if (!g_lvs[i].used) {
            memset(&g_lvs[i], 0, sizeof(lvm_lv_t));
            g_lvs[i].used = 1;
            strncpy(g_lvs[i].name, name, 15);
            g_lvs[i].vg_id = (uint32_t)vg_id;
            if (vg_alloc_pes(vg_id, &g_lvs[i], pe_count) != 0) {
                memset(&g_lvs[i], 0, sizeof(lvm_lv_t));
                return -ENOSPC;
            }
            return i;
        }
    }
    return -ENOSPC;
}

int lvm_lv_resize(int lv_id, uint32_t new_pe_count) {
    if (lv_id < 0 || lv_id >= LVM_MAX_LVS || !g_lvs[lv_id].used || new_pe_count == 0) {
        return -EINVAL;
    }
    lvm_lv_t *lv = &g_lvs[lv_id];
    if (new_pe_count > lv->total_pes) {
        return vg_alloc_pes((int)lv->vg_id, lv, new_pe_count - lv->total_pes);
    } else if (new_pe_count < lv->total_pes) {
        uint32_t to_free = lv->total_pes - new_pe_count;
        while (to_free > 0 && lv->ext_count > 0) {
            lvm_lv_extent_t *ext = &lv->extents[lv->ext_count - 1];
            uint32_t drop = to_free < ext->pe_count ? to_free : ext->pe_count;
            ext->pe_count -= drop;
            g_pvs[ext->pv_id].pe_free += drop;
            lv->total_pes -= drop;
            to_free -= drop;
            if (ext->pe_count == 0) lv->ext_count--;
        }
    }
    return 0;
}

static int lv_map_lba(const lvm_lv_t *lv, uint64_t lba, block_device_t **dev_out, uint64_t *phys_lba_out) {
    uint32_t pe_secs = g_vgs[lv->vg_id].pe_sectors;
    uint32_t pe_idx = (uint32_t)(lba / pe_secs);
    uint32_t pe_off = (uint32_t)(lba % pe_secs);
    uint32_t acc = 0;
    for (uint32_t i = 0; i < lv->ext_count; i++) {
        if (pe_idx < acc + lv->extents[i].pe_count) {
            uint32_t rel_pe = pe_idx - acc;
            uint32_t pv_pe = lv->extents[i].pv_pe_start + rel_pe;
            *dev_out = g_pvs[lv->extents[i].pv_id].dev;
            *phys_lba_out = (uint64_t)pv_pe * pe_secs + pe_off;
            return 0;
        }
        acc += lv->extents[i].pe_count;
    }
    return -ERANGE;
}

int lvm_lv_read(int lv_id, uint64_t lba, uint32_t count, void *buf) {
    if (lv_id < 0 || lv_id >= LVM_MAX_LVS || !g_lvs[lv_id].used || !buf) return -EINVAL;
    uint8_t *dst = (uint8_t *)buf;
    for (uint32_t i = 0; i < count; i++) {
        block_device_t *dev = NULL;
        uint64_t plba = 0;
        if (lv_map_lba(&g_lvs[lv_id], lba + i, &dev, &plba) != 0 || !dev || !dev->read) return -EIO;
        if (dev->read(dev, plba, 1, dst + (size_t)i * 512U) != 0) return -EIO;
    }
    return 0;
}

int lvm_lv_write(int lv_id, uint64_t lba, uint32_t count, const void *buf) {
    if (lv_id < 0 || lv_id >= LVM_MAX_LVS || !g_lvs[lv_id].used || !buf) return -EINVAL;
    const uint8_t *src = (const uint8_t *)buf;
    for (uint32_t i = 0; i < count; i++) {
        block_device_t *dev = NULL;
        uint64_t plba = 0;
        if (lv_map_lba(&g_lvs[lv_id], lba + i, &dev, &plba) != 0 || !dev || !dev->write) return -EIO;
        if (dev->write(dev, plba, 1, src + (size_t)i * 512U) != 0) return -EIO;
    }
    return 0;
}

const lvm_lv_t *lvm_get_lv(int lv_id) {
    if (lv_id < 0 || lv_id >= LVM_MAX_LVS || !g_lvs[lv_id].used) return NULL;
    return &g_lvs[lv_id];
}
