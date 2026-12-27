#include "display/lores.h"
#include "display/text_console.h"
#include "apple_bus/mailbox.h"
#include "protocol/opcodes.h"
#include <stdint.h>

#define COLS 40
#define ROWS 24
static uint8_t color;
static const uint16_t row_addr[ROWS]={0x0400,0x0480,0x0500,0x0580,0x0600,0x0680,0x0700,0x0780,0x0428,0x04A8,0x0528,0x05A8,0x0628,0x06A8,0x0728,0x07A8,0x0450,0x04D0,0x0550,0x05D0,0x0650,0x06D0,0x0750,0x07D0};

/* R24.14: lo-res and text are two interpretations of the SAME Apple II
   page-1 bytes.  Do not keep a second lo-res framebuffer: PRINT while GR is
   active intentionally writes color nibbles through the text page, and a
   separate shadow would later overwrite those bytes. */
void lores_init(void){ color=0; }
void lores_clear(void){
    for(int r=0;r<20;r++) for(int x=0;x<COLS;x++) (void)text_console_poke((uint16_t)(row_addr[r]+x),0);
    color=0;
    mb_out_emit_byte(OP_SET_GR);
}
void lores_set_color(uint8_t c){
    color=c&15u;
    /* Native Applesoft stores the active lo-res color duplicated in both
       nibbles at zero-page $30.  Machine-code helpers (including the original
       Lemonade Stand animator) read this byte directly, so keep it coherent
       with accelerated COLOR=. */
    uint8_t native=(uint8_t)(color | (uint8_t)(color<<4));
    mb_out_emit_mem_write(0x0030u,&native,1u);
}

bool lores_poke(uint16_t addr,uint8_t value){
    if(addr!=0x0030u)return false;
    color=(uint8_t)(value&15u);
    mb_out_emit_mem_write(addr,&value,1u);
    return true;
}

bool lores_peek(uint16_t addr,uint8_t *value){
    if(addr!=0x0030u)return false;
    *value=(uint8_t)(color | (uint8_t)(color<<4));
    return true;
}

void lores_prepare_native_call(void){
    uint8_t native=(uint8_t)(color | (uint8_t)(color<<4));
    mb_out_emit_mem_write(0x0030u,&native,1u);
}

void lores_finish_native_call(void){
    uint8_t native=mb_out_mem_read(0x0030u);
    color=(uint8_t)(native&15u);
}

void lores_plot(int x,int y){
    if(x<0||x>=40||y<0||y>=48)return;
    int r=y>>1; uint16_t a=(uint16_t)(row_addr[r]+x); uint8_t v=0;
    (void)text_console_peek(a,&v);
    if(y&1)v=(uint8_t)((v&0x0F)|(color<<4));else v=(uint8_t)((v&0xF0)|color);
    (void)text_console_poke(a,v);
}
void lores_hline(int x1,int x2,int y){if(x1>x2){int t=x1;x1=x2;x2=t;}for(int x=x1;x<=x2;x++)lores_plot(x,y);}
void lores_vline(int y1,int y2,int x){if(y1>y2){int t=y1;y1=y2;y2=t;}for(int y=y1;y<=y2;y++)lores_plot(x,y);}
uint8_t lores_scrn(int x,int y){
    if(x<0||x>=40||y<0||y>=48)return 0;
    uint8_t v=0;(void)text_console_peek((uint16_t)(row_addr[y>>1]+x),&v);return (y&1)?(v>>4):(v&15);
}
void lores_flush(void){ /* shared page-1 shadow is flushed by text_console_flush() */ }
