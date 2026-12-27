#include "ps2.h"
#include <printf.h>
#include <stdint.h>
#include "../include/system.h"

static ps2_t ps2;

/* PS/2 controller command constants */
#define PS2_CMD_OUTPUT_PORT  0x20
#define PS2_CMD_INPUT_PORT   0x60
#define PS2_CMD_CONTROL_PORT 0x64

/* Wait for the input buffer to be empty (ready for command) */
static int ps2_wait_input_empty(void) {
    for (int i = 0; i < 100000; i++) {
        if (!(inb(PS2_CMD_CONTROL_PORT) & 0x02)) return 0;
    }
    return -1;
}

/* Wait for the output buffer to be full (data available) */
static int ps2_wait_output_full(void) {
    for (int i = 0; i < 100000; i++) {
        if (inb(PS2_CMD_CONTROL_PORT) & 0x01) return 0;
    }
    return -1;
}

int ps2_init(void) {
    ps2.data_port = PS2_CMD_INPUT_PORT;
    ps2.cmd_port = PS2_CMD_CONTROL_PORT;

    /* Disable both PS/2 ports */
    if (ps2_wait_input_empty() < 0) {
        kprintf("[PS/2] Input buffer timeout on disable\n");
        return -1;
    }
    outb(ps2.cmd_port, 0xAD);  /* Disable port 1 */
    if (ps2_wait_input_empty() < 0) {
        kprintf("[PS/2] Input buffer timeout on disable port 1\n");
        return -1;
    }
    outb(ps2.cmd_port, 0xA7);  /* Disable port 0 */

    /* Flush output buffer */
    for (int i = 0; i < 10; i++) {
        if (inb(ps2.cmd_port) & 0x01) {
            inb(ps2.data_port);
        }
    }

    /* Controller configuration byte */
    if (ps2_wait_input_empty() < 0) {
        kprintf("[PS/2] Input buffer timeout on config\n");
        return -1;
    }

    /* Read current configuration */
    outb(ps2.cmd_port, 0x20);  /* Read config byte */
    if (ps2_wait_output_full() < 0) {
        kprintf("[PS/2] Output buffer timeout on read config\n");
        return -1;
    }
    uint8_t config = inb(ps2.data_port);

    /* Set configuration: enable interrupts for both ports, enable translation for port 0 */
    config |= 0x01;  /* Enable keyboard interrupt */
    config |= 0x02;  /* Enable mouse interrupt */
    config |= 0x10;  /* Enable mouse */
    config |= 0x20;  /* Enable keyboard */
    config &= ~0x40; /* Disable keyboard translation */

    if (ps2_wait_input_empty() < 0) {
        kprintf("[PS/2] Input buffer timeout on write config\n");
        return -1;
    }
    outb(ps2.cmd_port, 0x90);  /* Write config byte */
    if (ps2_wait_input_empty() < 0) {
        kprintf("[PS/2] Input buffer timeout after write config\n");
        return -1;
    }
    outb(ps2.data_port, config);

    /* Perform self-test */
    if (ps2_wait_input_empty() < 0) {
        kprintf("[PS/2] Input buffer timeout on self-test command\n");
        return -1;
    }
    outb(ps2.cmd_port, 0xAA);  /* Controller self-test */
    if (ps2_wait_output_full() < 0) {
        kprintf("[PS/2] Output buffer timeout on self-test\n");
        return -1;
    }
    uint8_t result = inb(ps2.data_port);
    if (result != 0x55) {
        kprintf("[PS/2] Controller self-test failed: 0x%02x\n", result);
        return -1;
    }

    /* Enable ports */
    if (ps2_wait_input_empty() < 0) {
        kprintf("[PS/2] Input buffer timeout on enable port 0\n");
        return -1;
    }
    outb(ps2.cmd_port, 0xAE);  /* Enable port 0 (keyboard) */

    if (ps2_wait_input_empty() < 0) {
        kprintf("[PS/2] Input buffer timeout on enable port 1\n");
        return -1;
    }
    outb(ps2.cmd_port, 0xA8);  /* Enable port 1 (mouse) */

    ps2.initialized = 1;
    kprintf("[PS/2] Initialized successfully (config=0x%02x)\n", config);
    return 0;
}

int ps2_keyboard_read(uint8_t *scancode) {
    if (!ps2.initialized) return -1;
    if (ps2_wait_output_full() < 0) return -1;
    *scancode = inb(ps2.data_port);
    return 0;
}

int ps2_mouse_read(uint8_t *data) {
    if (!ps2.initialized) return -1;
    if (ps2_wait_output_full() < 0) return -1;
    *data = inb(ps2.data_port);
    return 0;
}