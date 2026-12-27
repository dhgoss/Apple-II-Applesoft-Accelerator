#include "display/hgr.h"
#include "apple_bus/mailbox.h"
#include "protocol/opcodes.h"
#include <string.h>

#define HGR_SIZE 8192u
#define DIRTY_BYTES (HGR_SIZE/8u)
#define RUN_PACKET_MAX 2048u
static uint8_t page[HGR_SIZE];
static uint8_t sent_page[HGR_SIZE];
static uint8_t dirty_bits[DIRTY_BYTES];
static uint8_t color=3;
static const uint8_t color_table[8]={0x00,0x2A,0x55,0x7F,0x80,0xAA,0xD5,0xFF};
static uint16_t base_addr=0x2000u;
static bool clear_pending;
static bool shadow_valid;

static inline uint16_t off_xy(int x,int y){
    /* Apple II HGR address fields are summed, not ORed.  The (y>>6)*40
       term overlaps low address bits, so bitwise OR aliases visible bytes. */
    return (uint16_t)(((y & 7) << 10) + (((y >> 3) & 7) << 7) + ((y >> 6) * 40) + (x / 7));
}
static inline void dirty_set(uint16_t o){dirty_bits[o>>3]|=(uint8_t)(1u<<(o&7));}
static inline bool dirty_get(uint16_t o){return (dirty_bits[o>>3]&(uint8_t)(1u<<(o&7)))!=0;}
static inline void dirty_clear(uint16_t o){dirty_bits[o>>3]&=(uint8_t)~(1u<<(o&7));}
static bool dirty_any(void){for(unsigned i=0;i<DIRTY_BYTES;i++)if(dirty_bits[i])return true;return false;}
static bool ensure_shadow_valid(void){
    if(shadow_valid)return true;
    uint16_t off=0;
    while(off<HGR_SIZE){uint8_t n=(uint8_t)((HGR_SIZE-off)>240u?240u:(HGR_SIZE-off));if(!mb_out_mem_read_block((uint16_t)(base_addr+off),&page[off],n))return false;off=(uint16_t)(off+n);}
    memcpy(sent_page,page,sizeof sent_page);memset(dirty_bits,0,sizeof dirty_bits);clear_pending=false;shadow_valid=true;return true;
}
void hgr_invalidate(void){shadow_valid=false;memset(dirty_bits,0,sizeof dirty_bits);clear_pending=false;}
void hgr_init(void){memset(page,0,sizeof page);memset(sent_page,0,sizeof sent_page);memset(dirty_bits,0,sizeof dirty_bits);color=3;base_addr=0x2000u;clear_pending=false;shadow_valid=true;}
void hgr_clear(void){
    if(base_addr!=0x2000u && (clear_pending || dirty_any())) hgr_flush();
    base_addr=0x2000u;memset(page,0,sizeof page);memset(sent_page,0,sizeof sent_page);memset(dirty_bits,0,sizeof dirty_bits);clear_pending=true;shadow_valid=true;mb_out_emit_byte(OP_SET_HGR);
}
void hgr_clear2(void){
    if(base_addr!=0x4000u && (clear_pending || dirty_any())) hgr_flush();
    base_addr=0x4000u;memset(page,0,sizeof page);memset(sent_page,0,sizeof sent_page);memset(dirty_bits,0,sizeof dirty_bits);clear_pending=true;shadow_valid=true;mb_out_emit_byte(OP_SET_HGR2);
}
void hgr_set_color(uint8_t c){color=c&7u;}
uint8_t hgr_color(void){return color;}
void hgr_plot(int x,int y){
    if(x<0||x>=280||y<0||y>=192)return;
    if(!ensure_shadow_valid())return;
    uint16_t o=off_xy(x,y);
    uint8_t bit=(uint8_t)(1u<<(x%7));
    uint8_t replace=(uint8_t)(bit|0x80u);
    uint8_t pattern=color_table[color&7u];
    /* The ROM flips the alternating color pattern on odd 7-pixel bytes. */
    if(((x/7)&1)!=0){
        if((color&3u)==1u || (color&3u)==2u) pattern^=0x7Fu;
    }
    uint8_t v=(uint8_t)((page[o]&~replace)|(pattern&replace));
    if(v!=page[o]){page[o]=v;dirty_set(o);}
}
void hgr_xplot(int x,int y){
    if(x<0||x>=280||y<0||y>=192)return;
    if(!ensure_shadow_valid())return;
    uint16_t o=off_xy(x,y);uint8_t bit=(uint8_t)(1u<<(x%7));
    page[o]^=bit;dirty_set(o);
}
void hgr_line(int x0,int y0,int x1,int y1){
    int dx=x1>x0?x1-x0:x0-x1,sx=x0<x1?1:-1;
    int dy=-(y1>y0?y1-y0:y0-y1),sy=y0<y1?1:-1,err=dx+dy;
    for(;;){hgr_plot(x0,y0);if(x0==x1&&y0==y1)break;int e2=2*err;if(e2>=dy){err+=dy;x0+=sx;}if(e2<=dx){err+=dx;y0+=sy;}}
}
static void clear_packet_bits(const uint8_t *packet,uint16_t len){
    uint16_t p=2;
    while(p+3u<=len){
        uint16_t addr=(uint16_t)packet[p]|((uint16_t)packet[p+1]<<8);
        uint8_t n=packet[p+2];p=(uint16_t)(p+3u);
        if(addr>=base_addr){
            uint16_t off=(uint16_t)(addr-base_addr);
            for(uint16_t i=0;i<n && off+i<HGR_SIZE;i++){
                uint16_t o=(uint16_t)(off+i);
                sent_page[o]=page[o];
                dirty_clear(o);
            }
        }
        p=(uint16_t)(p+n);
    }
}

static void send_run_packet(uint8_t *packet,uint16_t len,uint8_t runs){
    if(!runs)return;
    packet[0]=OP_MEM_WRITE_RUNS;
    packet[1]=runs;
    mb_out_emit_packet(packet,len);
    clear_packet_bits(packet,len);
}

void hgr_flush(void){
    /* R24.4: HGR/HGR2 clear no longer streams 8192 zero bytes through C0n0.
       The Apple helper clears 32 complete 256-byte pages locally, then only
       bytes actually changed after the clear are sent back. */
    if(clear_pending){
        mb_out_emit_mem_fill_pages(base_addr,32u,0u);
        clear_pending=false;
    }

    /* Pack many disjoint *contiguous dirty* runs into one atomic mailbox
       command.  No clean gap bytes are transmitted.  This is especially
       effective for the random-pixel benchmark where dirty bytes are sparse. */
    /* R24.13: use a static 2 KiB packet.  This stays below the 4 KiB ring
       while reducing 6502 opcode-dispatch overhead for dense/sparse HGR
       updates without consuming the RP2350 core-0 stack. */
    /* R24.31: a sprite may erase and redraw the same byte before a frame
       commit.  Do not waste 1 MHz bus bandwidth retransmitting bytes whose
       final value already matches the Apple-visible page. */
    for(uint16_t o=0;o<HGR_SIZE;o++) if(dirty_get(o) && page[o]==sent_page[o]) dirty_clear(o);

    static uint8_t packet[RUN_PACKET_MAX];
    uint16_t pos=2;
    uint8_t runs=0;
    uint16_t i=0;
    while(i<HGR_SIZE){
        while(i<HGR_SIZE && !dirty_get(i))i++;
        if(i>=HGR_SIZE)break;

        uint16_t start=i;

        /* R24.34 adaptive coalescing: starting a new Apple-side run costs
           about 55-60 6502 cycles, while retransmitting one already-correct
           byte costs about 16 cycles in the R24.32 stream copier.  Merge
           dirty spans separated by up to three clean bytes, but never allow
           one run to exceed the protocol's 255-byte length. */
        while(i<HGR_SIZE && (uint16_t)(i-start)<255u){
            while(i<HGR_SIZE && dirty_get(i) && (uint16_t)(i-start)<255u)i++;
            if(i>=HGR_SIZE || (uint16_t)(i-start)>=255u)break;

            uint16_t gap_start=i;
            uint8_t gap=0;
            while(i<HGR_SIZE && !dirty_get(i) && gap<4u && (uint16_t)(i-start)<255u){
                i++;gap++;
            }
            if(gap<=3u && i<HGR_SIZE && dirty_get(i) && (uint16_t)(i-start)<255u){
                /* Keep the clean gap inside this run and continue through
                   the following dirty span. */
                continue;
            }
            i=gap_start;
            break;
        }
        uint16_t n=(uint16_t)(i-start);

        if((uint16_t)(pos+3u+n)>RUN_PACKET_MAX || runs==255u){
            send_run_packet(packet,pos,runs);
            pos=2;runs=0;
        }
        packet[pos++]=(uint8_t)(base_addr+start);
        packet[pos++]=(uint8_t)((base_addr+start)>>8);
        packet[pos++]=(uint8_t)n;
        memcpy(&packet[pos],&page[start],n);
        pos=(uint16_t)(pos+n);
        runs++;
    }
    send_run_packet(packet,pos,runs);
}
bool hgr_poke(uint16_t addr,uint8_t value){if(addr<base_addr||addr>(uint16_t)(base_addr+0x1FFFu))return false;if(!ensure_shadow_valid())return false;uint16_t o=(uint16_t)(addr-base_addr);if(page[o]!=value){page[o]=value;dirty_set(o);}return true;}
bool hgr_peek(uint16_t addr,uint8_t *value){if(addr<base_addr||addr>(uint16_t)(base_addr+0x1FFFu))return false;if(!ensure_shadow_valid())return false;*value=page[(uint16_t)(addr-base_addr)];return true;}
