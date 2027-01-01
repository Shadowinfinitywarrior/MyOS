#ifndef NVME_H
#define NVME_H

#include "../include/types.h"

#define NVME_REG_CAP    0x00
#define NVME_REG_VS     0x08
#define NVME_REG_CC     0x14
#define NVME_REG_CSTS   0x1C
#define NVME_REG_AQA    0x24
#define NVME_REG_ASQ    0x28
#define NVME_REG_ACQ    0x30

#define NVME_CC_EN      (1U << 0)
#define NVME_CC_CSS_NVM (0U << 4)
#define NVME_CC_MPS_4K  (0U << 7)
#define NVME_CC_IOSQES  (6U << 16) /* 64 bytes */
#define NVME_CC_IOCQES  (4U << 20) /* 16 bytes */
#define NVME_CSTS_RDY   (1U << 0)

#define NVME_ADMIN_CREATE_IOSQ 0x01
#define NVME_ADMIN_CREATE_IOCQ 0x05
#define NVME_ADMIN_IDENTIFY    0x06

#define NVME_CMD_FLUSH 0x00
#define NVME_CMD_WRITE 0x01
#define NVME_CMD_READ  0x02

#define NVME_QUEUE_DEPTH 32

typedef struct nvme_sqe {
    uint32_t cdw0;
    uint32_t nsid;
    uint64_t rsvd;
    uint64_t mptr;
    uint64_t prp1;
    uint64_t prp2;
    uint32_t cdw10;
    uint32_t cdw11;
    uint32_t cdw12;
    uint32_t cdw13;
    uint32_t cdw14;
    uint32_t cdw15;
} PACKED nvme_sqe_t;

typedef struct nvme_cqe {
    uint32_t result;
    uint32_t rsvd;
    uint16_t sq_head;
    uint16_t sq_id;
    uint16_t cid;
    uint16_t status;
} PACKED nvme_cqe_t;

typedef struct nvme_queue {
    nvme_sqe_t *sq;
    nvme_cqe_t *cq;
    uint64_t sq_phys;
    uint64_t cq_phys;
    uint16_t qid;
    uint16_t depth;
    uint16_t sq_tail;
    uint16_t cq_head;
    uint8_t  cq_phase;
    uint16_t next_cid;
} nvme_queue_t;

void nvme_init(uint32_t bar);
int  nvme_probe(void);
int  nvme_read(uint64_t lba, uint32_t cnt, void *buf);
int  nvme_write(uint64_t lba, uint32_t cnt, const void *buf);
uint64_t nvme_get_capacity(void);
int  nvme_build_rw_cmd(nvme_sqe_t *cmd, uint8_t opcode, uint32_t nsid,
                       uint64_t lba, uint16_t nlb, uint64_t prp1, uint64_t prp2,
                       uint16_t cid);
int  nvme_cqe_status_ok(const nvme_cqe_t *cqe, uint8_t expected_phase);

#endif
