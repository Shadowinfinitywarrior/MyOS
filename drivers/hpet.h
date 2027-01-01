#pragma once
#include <stdint.h>

// HPET - High Precision Event Timer
// PCI class 0x01 0x80
typedef struct {
    uint64_t base_addr;
    uint32_t timer_count;
    uint64_t frequency_hz;
} hpet_t;

int hpet_init(void);
uint64_t hpet_get_time_ns(void);
void hpet_delay_us(uint32_t us);
int hpet_is_available(void);
uint64_t hpet_get_frequency(void);
