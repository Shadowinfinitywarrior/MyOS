/* Test program to verify C↔Rust FFI bridge.
   Uses user libc putchar so it compiles with -nostdinc in the freestanding build.
 */
#include "rust_gui.h"

/* User-libc putchar (declared in libc.h) */
extern void putchar(char c);

int main(void) {
    /* Test initialization */
    int result = rust_gui_init(1024, 768);
    putchar('I'); putchar('n'); putchar('t'); putchar(' ');
    putchar('r'); putchar('u'); putchar('s'); putchar('t'); putchar(' ');
    putchar('g'); putchar('u'); putchar('i'); putchar(' ');
    putchar('i'); putchar('n'); putchar('i'); putchar('t'); putchar(' ');
    putchar('r'); putchar('e'); putchar('s'); putchar('u'); putchar('l'); putchar('t'); putchar('l'); putchar('y');
    putchar('\n');

    /* Test window creation */
    window_id_t wid = rust_gui_create_window("Test Window", 100, 100, 400, 300);
    putchar('C'); putchar('r'); putchar('e'); putchar('a'); putchar('t');
    putchar('e'); putchar(' '); putchar('w'); putchar('i'); putchar('n');
    putchar('d'); putchar('o'); putchar('w'); putchar(' ');
    putchar('I'); putchar('D'); putchar(':'); putchar(' ');
    putchar('0' + (wid / 1000000000) % 10); putchar('0' + (wid / 100000000) % 10);
    putchar('0' + (wid / 10000000) % 10); putchar('0' + (wid / 1000000) % 10);
    putchar('0' + (wid / 100000) % 10); putchar('0' + (wid / 10000) % 10);
    putchar('0' + (wid / 1000) % 10); putchar('0' + (wid / 100) % 10);
    putchar('0' + (wid / 10) % 10); putchar('0' + wid % 10); putchar('\n');

    /* Test window count */
    int count = rust_gui_window_count();
    putchar('W'); putchar('i'); putchar('n'); putchar('d'); putchar('o');
    putchar('w'); putchar(' '); putchar('c'); putchar('o'); putchar('u');
    putchar('n'); putchar('t'); putchar(':'); putchar(' ');
    putchar('0' + (count / 10) % 10); putchar('0' + count % 10); putchar('\n');

    /* Test get window */
    window_t *win = rust_gui_get_window(0);
    (void)win;
    putchar('G'); putchar('o'); putchar('t'); putchar(' '); putchar('w');
    putchar('i'); putchar('n'); putchar('d'); putchar('o'); putchar('w');
    putchar('\n');

    /* Test render */
    result = rust_gui_render_frame();
    putchar('R'); putchar('e'); putchar('n'); putchar('d'); putchar('e');
    putchar('r'); putchar(' '); putchar('f'); putchar('r'); putchar('a');
    putchar('m'); putchar('e'); putchar(':'); putchar(' ');
    putchar('0' + (result / 100) % 10); putchar('0' + (result / 10) % 10);
    putchar('0' + result % 10); putchar('\n');

    /* Test destroy */
    rust_gui_destroy_window(wid);
    putchar('D'); putchar('e'); putchar('s'); putchar('t'); putchar('r');
    putchar('o'); putchar('y'); putchar(' '); putchar('w');
    putchar('i'); putchar('n'); putchar('d'); putchar('e'); putchar('r'); putchar('e'); putchar('d');
    putchar('\n');

    putchar('\n');
    putchar('F'); putchar('F'); putchar('I'); putchar(' ');
    putchar('b'); putchar('r'); putchar('i'); putchar('d'); putchar('g');
    putchar('e'); putchar(' '); putchar('t'); putchar('e'); putchar('s');
    putchar('t'); putchar(' '); putchar('c'); putchar('o'); putchar('m');
    putchar('p'); putchar('l'); putchar('e'); putchar('t'); putchar('e');
    putchar(' '); putchar('t'); putchar('e'); putchar('s'); putchar('t');
    putchar('\n');

    return 0;
}