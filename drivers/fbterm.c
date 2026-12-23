#include "fbterm.h"
#include "framebuffer.h"
#include "../lib/printf.h"
#include "../lib/string.h"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"
static char screen[FBTERM_MAX_ROWS][FBTERM_MAX_COLS];
static uint32_t cols,rows,cx,cy;
static bool active=false;
static int cell_w=8, cell_h=10;

void fbterm_init(uint32_t w,uint32_t h){
    cols=w/cell_w; rows=h/cell_h;
    if(cols>FBTERM_MAX_COLS) cols=FBTERM_MAX_COLS;
    if(rows>FBTERM_MAX_ROWS) rows=FBTERM_MAX_ROWS;
    active=true; fbterm_clear();
    kprintf("[FBTERM] %ux%u\n",cols,rows);
}
void fbterm_clear(void){ for(uint32_t y=0;y<rows;y++) for(uint32_t x=0;x<cols;x++) screen[y][x]=' '; cx=cy=0; }
void fbterm_putchar(char c){
    if(!active) return;
    if(c=='\n'){ cx=0; cy++; }
    else if(c=='\r'){ cx=0; }
    else if(c=='\b'){ if(cx>0) cx--; }
    else if(c>=' ') {
        if(cx>=cols){cx=0;cy++;}
        if(cy>=rows){ /* scroll up one line */
            for(uint32_t y=0;y+1<rows;y++) memcpy(screen[y],screen[y+1],cols);
            for(uint32_t x=0;x<cols;x++) screen[rows-1][x]=' ';
            cy=rows-1;
        }
        if(cy<rows&&cx<cols) screen[cy][cx++]=c;
    }
}
void fbterm_write(const char* s){ while(*s) fbterm_putchar(*s++); }
void fbterm_set_active(bool a){ active=a; }

/* Paint the character grid into the framebuffer backbuffer using the
 * built-in 8x8 font. Previously a no-op, so fbterm output never reached
 * the screen. */
void fbterm_draw(void){
    if(!active) return;
    uint32_t *bb = fb_get_backbuffer();
    if(!bb) return;
    int stride = fb_get_stride();
    /* The 8x8 glyph table lives in fbcon.c; share it instead of
     * duplicating the symbol. */
    extern char font8x8_basic[128][8];
    int scr_w=(int)cols*cell_w, scr_h=(int)rows*cell_h;
    fb_info_t *fi = fb_get_info();
    if (fi) { scr_w=(int)fi->width; scr_h=(int)fi->height; }
    for(uint32_t y=0;y<rows;y++){
        for(uint32_t x=0;x<cols;x++){
            char ch = screen[y][x];
            if(ch<' ') ch=' ';
            const char *glyph = font8x8_basic[ch & 0x7F];
            int px = (int)x*cell_w, py = (int)y*cell_h;
            for(int gy=0;gy<8;gy++){
                char bits = glyph[gy];
                for(int gx=0;gx<8;gx++){
                    int dx=px+gx, dy=py+gy;
                    if(dx>=scr_w||dy>=scr_h) continue;
                    if(bits & (0x80>>gx)) bb[(size_t)dy*stride + dx] = 0xFFFFFFFF;
                }
            }
        }
    }
}
