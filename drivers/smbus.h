#ifndef MYOS_SMBUS_H
#define MYOS_SMBUS_H

#include "../include/types.h"

int smbus_init(void);
int smbus_is_present(void);
int smbus_read_byte_data(uint8_t dev_addr, uint8_t reg, uint8_t *out);
int smbus_write_byte_data(uint8_t dev_addr, uint8_t reg, uint8_t val);

#endif
