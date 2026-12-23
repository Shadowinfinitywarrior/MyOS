#ifndef KERNEL_H
#define KERNEL_H

#include "../include/types.h"
#include "../include/boot_info.h"

#define KERNEL_VERSION "0.1.0"
#define KERNEL_NAME "MyOS"

void kernel_main_64(boot_info_t *boot_info);
char *cmdline_get(void);
bool cmdline_has_option(const char *opt);
const char *cmdline_get_option(const char *opt);

#endif
