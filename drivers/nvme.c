#include "nvme.h"
#include "../lib/string.h"
#ifndef MYOS_HOST_TEST
#include "pci.h"
#include "driver.h"
#include "../kernel/paging.h"
#include "../kernel/pmm.h"
#include "../include/blkdev.h"
#include "../lib/printf.h"
#endif
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"

#ifndef MYOS_HOST_TEST
static bool nvme_ready = false;
static volatile uint8_t *nvme_mmio = NULL;
static uint32_t nvme_dstrd = 4;
static uint32_t nvme_lba_size = 512;
static nvme_queue_t admin_q;
static nvme_queue_t io_q;
#endif
static uint64_t nvme_ns_sectors = 0;

int nvme_build_rw_cmd(nvme_sqe_t *cmd, uint8_t opcode, uint32_t nsid,
                      uint64_t lba, uint16_t nlb, uint64_t prp1, uint64_t prp2,
                      uint16_t cid) {
    if (!cmd || nlb == 0) return -1;
    memset(cmd, 0, sizeof(*cmd));
    cmd->cdw0 = (uint32_t)opcode | ((uint32_t)cid << 16);
    cmd->nsid = nsid;
    cmd->prp1 = prp1;
    cmd->prp2 = prp2;
    cmd->cdw10 = (uint32_t)(lba & 0xFFFFFFFFULL);
    cmd->cdw11 = (uint32_t)(lba >> 32);
    cmd->cdw12 = (uint32_t)(nlb - 1U);
    return 0;
}

int nvme_cqe_status_ok(const nvme_cqe_t *cqe, uint8_t expected_phase) {
    if (!cqe) return 0;
    uint8_t phase = (uint8_t)(cqe->status & 1U);
    uint16_t sc = (uint16_t)((cqe->status >> 1) & 0x7FFU);
    return (phase == (expected_phase & 1U)) && (sc == 0);
}

#ifndef MYOS_HOST_TEST
static inline uint32_t nvme_read32(uint32_t off) {
    return *(volatile uint32_t *)(nvme_mmio + off);
}

static inline void nvme_write32(uint32_t off, uint32_t val) {
    *(volatile uint32_t *)(nvme_mmio + off) = val;
}

static inline uint64_t nvme_read64(uint32_t off) {
    uint32_t lo = nvme_read32(off);
    uint32_t hi = nvme_read32(off + 4U);
    return ((uint64_t)hi << 32) | lo;
}

static inline void nvme_write64(uint32_t off, uint64_t val) {
    nvme_write32(off, (uint32_t)(val & 0xFFFFFFFFULL));
    nvme_write32(off + 4U, (uint32_t)(val >> 32));
}

static int nvme_ring_sq_db(nvme_queue_t *q) {
    uint32_t off = 0x1000U + (uint32_t)(2U * q->qid) * nvme_dstrd;
    if (off + 4U > 16384U) return -1;
    nvme_write32(off, q->sq_tail);
    return 0;
}

static int nvme_ring_cq_db(nvme_queue_t *q) {
    uint32_t off = 0x1000U + (uint32_t)(2U * q->qid + 1U) * nvme_dstrd;
    if (off + 4U > 16384U) return -1;
    nvme_write32(off, q->cq_head);
    return 0;
}

static int nvme_submit_and_poll(nvme_queue_t *q, const nvme_sqe_t *cmd, nvme_cqe_t *out_cqe) {
    if (!nvme_mmio || !q || !q->sq || !q->cq || !cmd || q->depth == 0) return -1;
    uint16_t tail = q->sq_tail;
    q->sq[tail] = *cmd;
    q->sq_tail = (uint16_t)((tail + 1U) % q->depth);
    barrier();
    if (nvme_ring_sq_db(q) != 0) return -1;
    barrier();

    for (volatile int spin = 0; spin < 2000000; spin++) {
        volatile nvme_cqe_t *cqe = &q->cq[q->cq_head];
        uint16_t st = cqe->status;
        if ((st & 1U) == q->cq_phase) {
            barrier();
            if (out_cqe) {
                out_cqe->result = cqe->result;
                out_cqe->rsvd = cqe->rsvd;
                out_cqe->sq_head = cqe->sq_head;
                out_cqe->sq_id = cqe->sq_id;
                out_cqe->cid = cqe->cid;
                out_cqe->status = st;
            }
            q->cq_head++;
            if (q->cq_head >= q->depth) {
                q->cq_head = 0;
                q->cq_phase ^= 1U;
            }
            barrier();
            (void)nvme_ring_cq_db(q);
            return ((st >> 1) & 0x7FFU) == 0 ? 0 : -1;
        }
    }
    return -1;
}

static int nvme_setup_queues(void) {
    uint64_t cap = nvme_read64(NVME_REG_CAP);
    if (cap == 0 || cap == 0xFFFFFFFFFFFFFFFFULL) return -1;
    uint32_t dstrd_shift = (uint32_t)((cap >> 32) & 0x0FU);
    if (dstrd_shift > 8U) return -1; /* keep doorbell offsets inside 16 KiB mapping */
    nvme_dstrd = 4U << dstrd_shift;

    uint32_t mqes = (uint32_t)(cap & 0xFFFFU) + 1U;
    uint16_t qdepth = NVME_QUEUE_DEPTH;
    if (mqes < 2U) return -1;
    if (mqes < (uint32_t)qdepth) qdepth = (uint16_t)mqes;

    /* Disable controller before configuring AQA/ASQ/ACQ */
    uint32_t cc = nvme_read32(NVME_REG_CC);
    if (cc & NVME_CC_EN) {
        nvme_write32(NVME_REG_CC, cc & ~NVME_CC_EN);
        barrier();
        for (volatile int i = 0; i < 1000000; i++) {
            uint32_t csts = nvme_read32(NVME_REG_CSTS);
            if (!(csts & NVME_CSTS_RDY) || (csts & (1U << 1))) break;
        }
        barrier();
        if (nvme_read32(NVME_REG_CSTS) & NVME_CSTS_RDY) return -1;
    }

    memset(&admin_q, 0, sizeof(admin_q));
    admin_q.qid = 0;
    admin_q.depth = qdepth;
    admin_q.cq_phase = 1;
    admin_q.sq_phys = pmm_alloc_page();
    admin_q.cq_phys = pmm_alloc_page();
    if (!admin_q.sq_phys || !admin_q.cq_phys) {
        if (admin_q.sq_phys) pmm_free_page(admin_q.sq_phys);
        if (admin_q.cq_phys) pmm_free_page(admin_q.cq_phys);
        admin_q.sq_phys = admin_q.cq_phys = 0;
        return -1;
    }
    admin_q.sq = (nvme_sqe_t *)(uintptr_t)admin_q.sq_phys;
    admin_q.cq = (nvme_cqe_t *)(uintptr_t)admin_q.cq_phys;
    memset(admin_q.sq, 0, 4096);
    memset(admin_q.cq, 0, 4096);
    barrier();

    uint32_t aqa = ((uint32_t)(qdepth - 1U) << 16) | (uint32_t)(qdepth - 1U);
    nvme_write32(NVME_REG_AQA, aqa);
    nvme_write64(NVME_REG_ASQ, admin_q.sq_phys);
    nvme_write64(NVME_REG_ACQ, admin_q.cq_phys);
    barrier();

    cc = NVME_CC_EN | NVME_CC_CSS_NVM | NVME_CC_MPS_4K | NVME_CC_IOSQES | NVME_CC_IOCQES;
    nvme_write32(NVME_REG_CC, cc);
    barrier();
    for (volatile int i = 0; i < 1000000; i++) {
        uint32_t csts = nvme_read32(NVME_REG_CSTS);
        if ((csts & NVME_CSTS_RDY) || (csts & (1U << 1))) break;
    }
    barrier();
    if (!(nvme_read32(NVME_REG_CSTS) & NVME_CSTS_RDY)) {
        pmm_free_page(admin_q.sq_phys);
        pmm_free_page(admin_q.cq_phys);
        admin_q.sq_phys = admin_q.cq_phys = 0;
        admin_q.sq = NULL;
        admin_q.cq = NULL;
        return -1;
    }

    /* Identify Namespace 1 */
    uint64_t id_phys = pmm_alloc_page();
    if (id_phys) {
        uint8_t *id_buf = (uint8_t *)(uintptr_t)id_phys;
        memset(id_buf, 0, 4096);
        nvme_sqe_t cmd;
        memset(&cmd, 0, sizeof(cmd));
        cmd.cdw0 = NVME_ADMIN_IDENTIFY | ((uint32_t)(++admin_q.next_cid) << 16);
        cmd.nsid = 1;
        cmd.prp1 = id_phys;
        cmd.cdw10 = 0; /* CNS=0: Identify Namespace */
        if (nvme_submit_and_poll(&admin_q, &cmd, NULL) == 0) {
            barrier();
            uint64_t nsze = *(uint64_t *)(id_buf + 0);
            uint8_t flbas = id_buf[26] & 0x0FU;
            uint32_t lbaf = *(uint32_t *)(id_buf + 128 + (uint32_t)flbas * 4U);
            uint8_t lbads = (uint8_t)((lbaf >> 16) & 0xFFU);
            if (lbads >= 9 && lbads <= 12) nvme_lba_size = 1U << lbads;
            nvme_ns_sectors = nsze;
        }
        pmm_free_page(id_phys);
    }

    /* Create I/O CQ (qid=1) and I/O SQ (qid=1) */
    memset(&io_q, 0, sizeof(io_q));
    io_q.qid = 1;
    io_q.depth = qdepth;
    io_q.cq_phase = 1;
    io_q.sq_phys = pmm_alloc_page();
    io_q.cq_phys = pmm_alloc_page();
    if (!io_q.sq_phys || !io_q.cq_phys) {
        if (io_q.sq_phys) pmm_free_page(io_q.sq_phys);
        if (io_q.cq_phys) pmm_free_page(io_q.cq_phys);
        io_q.sq_phys = io_q.cq_phys = 0;
        pmm_free_page(admin_q.sq_phys);
        pmm_free_page(admin_q.cq_phys);
        admin_q.sq_phys = admin_q.cq_phys = 0;
        admin_q.sq = NULL;
        admin_q.cq = NULL;
        return -1;
    }
    io_q.sq = (nvme_sqe_t *)(uintptr_t)io_q.sq_phys;
    io_q.cq = (nvme_cqe_t *)(uintptr_t)io_q.cq_phys;
    memset(io_q.sq, 0, 4096);
    memset(io_q.cq, 0, 4096);
    barrier();

    nvme_sqe_t cq_cmd;
    memset(&cq_cmd, 0, sizeof(cq_cmd));
    cq_cmd.cdw0 = NVME_ADMIN_CREATE_IOCQ | ((uint32_t)(++admin_q.next_cid) << 16);
    cq_cmd.prp1 = io_q.cq_phys;
    cq_cmd.cdw10 = ((uint32_t)(io_q.depth - 1U) << 16) | io_q.qid;
    cq_cmd.cdw11 = 1U; /* PC=1 (Physically Contiguous) */
    if (nvme_submit_and_poll(&admin_q, &cq_cmd, NULL) != 0) goto fail_queues;

    nvme_sqe_t sq_cmd;
    memset(&sq_cmd, 0, sizeof(sq_cmd));
    sq_cmd.cdw0 = NVME_ADMIN_CREATE_IOSQ | ((uint32_t)(++admin_q.next_cid) << 16);
    sq_cmd.prp1 = io_q.sq_phys;
    sq_cmd.cdw10 = ((uint32_t)(io_q.depth - 1U) << 16) | io_q.qid;
    sq_cmd.cdw11 = ((uint32_t)io_q.qid << 16) | 1U; /* CQID=1 | PC=1 */
    if (nvme_submit_and_poll(&admin_q, &sq_cmd, NULL) != 0) goto fail_queues;

    return 0;

fail_queues:
    pmm_free_page(io_q.sq_phys);
    pmm_free_page(io_q.cq_phys);
    pmm_free_page(admin_q.sq_phys);
    pmm_free_page(admin_q.cq_phys);
    memset(&io_q, 0, sizeof(io_q));
    memset(&admin_q, 0, sizeof(admin_q));
    return -1;
}

static int nvme_blk_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    (void)dev;
    return nvme_read(lba, count, buf);
}

static int nvme_blk_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buf) {
    (void)dev;
    return nvme_write(lba, count, buf);
}

static void nvme_init_bar64(uint64_t bar) {
    nvme_ready = false;
    nvme_mmio = NULL;
    nvme_ns_sectors = 0;
    if (!bar) {
        driver_register("nvme", "storage", "none", "NVMe BAR0 unassigned");
        return;
    }
    void *mapped = paging_map_mmio(bar, 16384);
    if (!mapped) {
        driver_register("nvme", "storage", "error", "NVMe MMIO mapping failed");
        return;
    }
    nvme_mmio = (volatile uint8_t *)mapped;
    uint32_t vs = nvme_read32(NVME_REG_VS);
    if (vs == 0 || vs == 0xFFFFFFFFU) {
        nvme_mmio = NULL;
        driver_register("nvme", "storage", "error", "NVMe controller unresponsive");
        return;
    }
    if (nvme_setup_queues() == 0) {
        nvme_ready = true;
        if (nvme_ns_sectors > 0) {
            blkdev_register("nvme0n1", nvme_ns_sectors, NULL,
                            nvme_blk_read, nvme_blk_write, NULL);
        }
        kprintf("[NVMe] init at phys=0x%llx (VS=%u.%u sectors=%llu)\n",
                (unsigned long long)bar,
                (vs >> 16) & 0xFFFF, (vs >> 8) & 0xFF,
                (unsigned long long)nvme_ns_sectors);
        driver_register("nvme", "storage", "ready", "NVMe PCIe Solid State Storage Controller");
    } else {
        nvme_mmio = NULL;
        driver_register("nvme", "storage", "error", "NVMe queue setup failed");
    }
}

void nvme_init(uint32_t bar) {
    nvme_init_bar64((uint64_t)bar);
}

int nvme_probe(void) {
    pci_device_t dev;
    if (pci_find_by_class(0x01, 0x08, &dev)) {
        pci_enable_bus_master(dev.loc.bus, dev.loc.slot, dev.loc.func);
        uint64_t bar0 = pci_get_bar64(dev.loc.bus, dev.loc.slot, dev.loc.func, 0);
        if (!dev.bar_is_io[0] && bar0) {
            nvme_init_bar64(bar0);
            return nvme_ready ? 0 : -1;
        }
        kprintf("[NVMe] BAR0 unassigned on %02x:%02x.%x\n",
                dev.loc.bus, dev.loc.slot, dev.loc.func);
        driver_register("nvme", "storage", "error", "NVMe BAR0 unassigned");
        return -1;
    }
    driver_register("nvme", "storage", "none", "NVMe controller not attached");
    return -1;
}

int nvme_read(uint64_t lba, uint32_t cnt, void *buf) {
    if (!nvme_ready || !buf || cnt == 0 || nvme_lba_size == 0) return -1;
    uint8_t *dst = (uint8_t *)buf;
    uint64_t bounce = pmm_alloc_page();
    if (!bounce) return -1;
    uint32_t max_per_page = 4096U / nvme_lba_size;
    uint32_t done = 0;
    while (done < cnt) {
        uint32_t chunk = cnt - done;
        if (chunk > max_per_page) chunk = max_per_page;
        nvme_sqe_t cmd;
        nvme_build_rw_cmd(&cmd, NVME_CMD_READ, 1, lba + done, (uint16_t)chunk,
                          bounce, 0, ++io_q.next_cid);
        if (nvme_submit_and_poll(&io_q, &cmd, NULL) != 0) {
            pmm_free_page(bounce);
            return -1;
        }
        barrier();
        memcpy(dst + (size_t)done * nvme_lba_size, (const void *)(uintptr_t)bounce,
               (size_t)chunk * nvme_lba_size);
        done += chunk;
    }
    pmm_free_page(bounce);
    return 0;
}

int nvme_write(uint64_t lba, uint32_t cnt, const void *buf) {
    if (!nvme_ready || !buf || cnt == 0 || nvme_lba_size == 0) return -1;
    const uint8_t *src = (const uint8_t *)buf;
    uint64_t bounce = pmm_alloc_page();
    if (!bounce) return -1;
    uint32_t max_per_page = 4096U / nvme_lba_size;
    uint32_t done = 0;
    while (done < cnt) {
        uint32_t chunk = cnt - done;
        if (chunk > max_per_page) chunk = max_per_page;
        memcpy((void *)(uintptr_t)bounce, src + (size_t)done * nvme_lba_size,
               (size_t)chunk * nvme_lba_size);
        nvme_sqe_t cmd;
        nvme_build_rw_cmd(&cmd, NVME_CMD_WRITE, 1, lba + done, (uint16_t)chunk,
                          bounce, 0, ++io_q.next_cid);
        if (nvme_submit_and_poll(&io_q, &cmd, NULL) != 0) {
            pmm_free_page(bounce);
            return -1;
        }
        done += chunk;
    }
    pmm_free_page(bounce);
    return 0;
}

uint64_t nvme_get_capacity(void) {
    return nvme_ns_sectors;
}
#else
int nvme_read(uint64_t l, uint32_t c, void *b) { (void)l; (void)c; (void)b; return -1; }
int nvme_write(uint64_t l, uint32_t c, const void *b) { (void)l; (void)c; (void)b; return -1; }
uint64_t nvme_get_capacity(void) { return nvme_ns_sectors; }
#endif
