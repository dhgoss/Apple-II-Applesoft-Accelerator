#include "applesoft/runtime.h"
#include "applesoft/program.h"
#include "applesoft/tokenizer.h"
#include "applesoft/tokens.h"
#include "display/text_console.h"
#include "display/hgr.h"
#include "display/lores.h"
#include "apple_bus/mailbox.h"
#include "apple_bus/board.h"
#include "applesoft/prodos.h"
#include "applesoft/persistence.h"
#include "applesoft/shapes.h"
#include "applesoft/native_transfer.h"
#include "applesoft/native_commands.h"
#include "applesoft/io.h"
#include "applesoft/fac.h"
#include "protocol/opcodes.h"
#include "pico/stdlib.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VAR_MAX 128
#define ARR_MAX 32
#define GS_MAX 64
#define FOR_MAX 64
#define TEMP_STRS 12
#define FN_MAX 16
#define FN_EXPR_MAX 128
#define STR_MAX 255

typedef struct { uint8_t len; char bytes[STR_MAX+1]; } BasicString;
typedef struct { bool used, is_string, is_integer; char name[3]; double n; int16_t i; BasicString s; } Var;
typedef struct { bool used, is_string, is_integer; char name[3]; uint8_t ndims; uint16_t dims[3]; uint32_t total; double *n; int16_t *i; BasicString *s; } Arr;
typedef struct { bool is_string; double n; const char *s; uint8_t len; } Val;
typedef struct { const uint8_t *p,*end; } Cur;
typedef struct { int line; uint16_t pos; } Pc;
typedef struct { Pc ret; } GsFrame;
typedef struct { char name[3]; bool is_string; double limit,step; Pc resume; } ForFrame;
typedef struct { bool is_array,is_string,is_integer; Var *v; Arr *a; int index; } Ref;
typedef struct { bool used; char name[3],arg[3]; uint16_t len; uint8_t code[FN_EXPR_MAX]; } DefFn;

static Var vars[VAR_MAX];
static Arr arrays[ARR_MAX];
static GsFrame gs[GS_MAX]; static int gs_top;
static ForFrame fs[FOR_MAX]; static int fs_top;
static char temp_str[TEMP_STRS][STR_MAX+1]; static uint8_t temp_i;
static uint32_t rng=0x12345678u; static double last_rnd;
static DefFn fns[FN_MAX];
static uint16_t data_line,data_pos;
static AsError expr_err;
static Pc pc; static bool run_active, pc_changed;
static bool cont_valid; static Pc cont_pc;
static bool native_exit_pending;
/* R24.43.8: deferred ProDOS commands printed by BASIC programs.  Keep
   capture separate from ordinary console output and execute only at a safe
   statement boundary, since RUN/LOAD replace the active program storage. */
static char dos_print_command[256];
static uint16_t dos_print_len;
static bool dos_print_capture, dos_print_ready, dos_print_overflow;
static bool dos_print_first;
static void dos_print_reset(void){dos_print_len=0;dos_print_capture=dos_print_ready=dos_print_overflow=false;}
static uint16_t onerr_line; static bool onerr_enabled,in_error,resume_valid; static Pc resume_pc;
static int hplot_last_x,hplot_last_y; static bool hplot_have_last;
static bool trace_on;
static uint8_t shape_scale=1,shape_rotation=0;

/* R24 logical Applesoft memory limits.  The accelerated runtime does not keep
   variables in Apple RAM, but HIMEM:/LOMEM:/FRE() still need coherent
   Applesoft semantics for existing programs. */
static uint16_t virtual_himem=0xC000u;
/* R24.43: preserve the real Applesoft TXTTAB. Programs loaded above HGR1
   (notably $4001) must use that base for FRE/LOMEM/native export rather than
   the historical hard-coded $0801 assumption. */
static uint16_t virtual_txttab=0x0801u;
static uint16_t virtual_lomem=0;
static bool virtual_lomem_explicit;
static bool virtual_limits_adopted;

#define SHAPE_DEF_MAX 4096u
#define SHAPE_CACHE_SLOTS 12u
typedef struct {
    bool valid;
    uint16_t table;
    uint8_t number;
    uint16_t len;
    uint32_t age;
    uint8_t data[SHAPE_DEF_MAX];
} ShapeCacheEntry;
static ShapeCacheEntry shape_cache[SHAPE_CACHE_SLOTS];
static uint32_t shape_cache_age;
static bool shape_table_meta_valid;
static uint16_t shape_table_addr;
static uint8_t shape_table_count;

static Val expr(Cur*c);
static bool take(Cur*c,uint8_t b);
static double val_num(Val v);

/*
 * R9 video policy: BASIC execution updates RP2350 shadow video memory first.
 * The Apple II is refreshed at a bounded frame rate instead of after every
 * BASIC statement.  This is the actual batching layer: repeated PRINT/PLOT
 * operations coalesce in the shadow buffers before crossing the 1 MHz bus.
 */
/* R22: keep execution decoupled from video, but allow smooth shape/HGR animation.
   Dirty-span batching means small animations are cheap; large updates naturally
   back-pressure on the mailbox rather than forcing a per-statement sync. */
#define VIDEO_FLUSH_INTERVAL_US 16667u  /* up to ~60 Hz while RUN is active */
static uint64_t last_video_flush_us;
static bool display_frame_hold;

/* R24.15: the Apple-side mailbox stub owns ZP $06-$09 while acceleration is
   active.  Some classic Applesoft programs legitimately use those locations
   as parameters for machine-language CALLs (Brick Out uses $06/$07 for its
   sound routine).  Keep a virtual user copy and, only when such a program has
   touched these bytes, invoke native code through a temporary $0200 trampoline
   that restores the user's values for the duration of the CALL. */
static uint8_t compat_zp_06_09[4];
static bool compat_zp_active;
/* R24.27: CALL -1 uses a safe RP2350-driven Apple speaker path. */
static uint8_t accel_sound_param[3];

/* R24.28: Smooth sound without changing the proven Apple slot ROM.
 *
 * Each speaker toggle is queued as a normal one-byte write to $C030 (which
 * toggles the Apple speaker on any access).  Timing gaps are runs of OP_NOP
 * bytes already understood by the existing dispatcher as harmless unknown
 * opcodes.  The Apple 6502 therefore consumes the complete waveform locally
 * from the outbound stream with no RP<->Apple round trip per half-cycle.
 * One final harmless read of $0000 is a completion barrier. */
static const uint8_t accel_sound_nops[64] = {0};

static void accel_sound_delay_slots(uint16_t slots) {
    while (slots) {
        uint16_t n = slots > sizeof(accel_sound_nops) ? sizeof(accel_sound_nops) : slots;
        mb_out_emit_packet(accel_sound_nops, n);
        slots = (uint16_t)(slots - n);
    }
}

static void accel_sound_toggle(void) {
    const uint8_t p[5] = { OP_MEM_WRITE, 0x30u, 0xC0u, 1u, 0u };
    mb_out_emit_packet(p, sizeof p);
}

static uint8_t accel_sound_wave_delay(uint8_t base, uint16_t left, uint8_t mode) {
    uint16_t d = base ? base : 1u;
    if (mode == 1u) {
        /* Rising sweep: shorten the half-cycle every two toggles. */
        uint16_t step = (uint16_t)((accel_sound_param[1] - (uint8_t)left) >> 1);
        d = d > step ? d - step : 4u;
        if (d < 4u) d = 4u;
    } else if (mode == 2u) {
        /* Pseudo-noise: deterministic irregular delay around the base. */
        uint8_t x = (uint8_t)(left ^ (left >> 3) ^ (left << 2) ^ base);
        d += (uint16_t)(x & 0x3Fu);
    } else if (mode == 3u) {
        /* Smooth triangle warble over a 32-half-cycle period. */
        uint8_t ph = (uint8_t)(left & 31u);
        if (ph > 15u) ph = (uint8_t)(31u - ph);
        d += (uint16_t)ph * 3u;
    } else if (mode == 4u) {
        /* Cannon laser: strong downward pitch sweep. */
        uint16_t step = (uint16_t)((accel_sound_param[1] - (uint8_t)left) >> 1);
        d += step * 3u;
        if (d > 240u) d = 240u;
    }
    return (uint8_t)d;
}

static void accel_sound_play(uint8_t delay, uint8_t duration, uint8_t mode) {
    uint16_t count = duration ? duration : 1u;
    while (count) {
        uint8_t d = accel_sound_wave_delay(delay, count, mode);
        accel_sound_toggle();
        /* Rough tuning: one NOP dispatch is tens of Apple CPU cycles.
           Dividing the legacy 0..255 delay by four gives useful ranges from
           laser chirps through the low four-note invader cadence. */
        uint16_t slots = (uint16_t)(d >> 2);
        if (slots < 1u) slots = 1u;
        accel_sound_delay_slots(slots);
        count--;
    }
    /* Completion barrier: all queued toggles/delays must execute first. */
    (void)mb_out_mem_read(0x0000u);
}

#define COMPAT_TRAMP_ADDR 0x0200u
#define COMPAT_RESULT_ADDR 0x06F8u
#define COMPAT_TRAMP_LEN 40u

static bool compat_zp_addr(uint16_t addr, uint8_t *index) {
    if (addr < 0x0006u || addr > 0x0009u) return false;
    if (index) *index = (uint8_t)(addr - 0x0006u);
    return true;
}

static void compat_native_call(uint16_t target) {
    if (!compat_zp_active || target == COMPAT_TRAMP_ADDR) {
        mb_out_call(target);
        return;
    }

    uint8_t saved[COMPAT_TRAMP_LEN];
    uint8_t tramp[COMPAT_TRAMP_LEN];
    uint8_t *q = tramp;
    if (!mb_out_mem_read_block(COMPAT_TRAMP_ADDR, saved, COMPAT_TRAMP_LEN)) {
        mb_out_call(target);
        return;
    }

    /* LDA #v / STA $06..$09 */
    for (uint8_t i = 0; i < 4u; ++i) {
        *q++ = 0xA9u; *q++ = compat_zp_06_09[i];
        *q++ = 0x85u; *q++ = (uint8_t)(0x06u + i);
    }
    /* JSR target */
    *q++ = 0x20u; *q++ = (uint8_t)target; *q++ = (uint8_t)(target >> 8);
    /* Preserve any values the native routine leaves in $06-$09. */
    for (uint8_t i = 0; i < 4u; ++i) {
        *q++ = 0xA5u; *q++ = (uint8_t)(0x06u + i);
        *q++ = 0x8Du; *q++ = (uint8_t)(COMPAT_RESULT_ADDR + i);
        *q++ = (uint8_t)(COMPAT_RESULT_ADDR >> 8);
    }
    *q++ = 0x60u; /* RTS */
    while ((size_t)(q - tramp) < COMPAT_TRAMP_LEN) *q++ = 0xEAu;

    mb_out_emit_mem_write(COMPAT_TRAMP_ADDR, tramp, COMPAT_TRAMP_LEN);
    mb_out_call(COMPAT_TRAMP_ADDR);
    (void)mb_out_mem_read_block(COMPAT_RESULT_ADDR, compat_zp_06_09, 4u);
    mb_out_emit_mem_write(COMPAT_TRAMP_ADDR, saved, COMPAT_TRAMP_LEN);
}

static void display_flush_all(void) {
    text_console_flush();
    hgr_flush();
    lores_flush();
    last_video_flush_us = time_us_64();
}

static void display_flush_if_due(void) {
    if (display_frame_hold) return;
    /* R24.31: never turn a cosmetic timed refresh into a producer stall.
       If the Apple is still draining a previous burst, keep coalescing dirty
       shadow state and publish the newest frame after the queue catches up. */
    if (mb_out_count() > 2048u) return;
    uint64_t now = time_us_64();
    if ((uint64_t)(now - last_video_flush_us) >= VIDEO_FLUSH_INTERVAL_US) {
        display_flush_all();
    }
}

static bool read_apple_block(uint16_t addr,uint8_t *dst,uint16_t len){
    while(len){
        uint8_t n=(uint8_t)(len>240u?240u:len);
        if(!mb_out_mem_read_block(addr,dst,n))return false;
        addr=(uint16_t)(addr+n);dst+=n;len=(uint16_t)(len-n);
    }
    return true;
}

/* R22 shape cache.  R21 re-read the Apple II shape table before every DRAW,
   which serialized animation on the 1 MHz bus.  The table lives in Apple RAM,
   so cache decoded shape byte streams on the RP2350 and invalidate whenever an
   accelerated POKE/SHLOAD/runtime reset could have changed that RAM. */
static void shape_cache_invalidate(void){
    memset(shape_cache,0,sizeof shape_cache);
    shape_cache_age=0;
    shape_table_meta_valid=false;
    shape_table_addr=0;
    shape_table_count=0;
}

/* R24.25: ordinary POKEs (sound parameters, game state, etc.) must not
   evict cached shape definitions.  Invalidate only if the shape-table
   pointer itself or RAM plausibly belonging to the active table changes. */
static void shape_cache_poke_maybe(uint16_t addr){
    if(addr==0x00E8u || addr==0x00E9u){ shape_cache_invalidate(); return; }
    if(shape_table_meta_valid && shape_table_addr){
        uint32_t a=addr, t=shape_table_addr;
        if(a>=t && a<t+8192u) shape_cache_invalidate();
    }
}

static bool shape_table_meta(void){
    if(shape_table_meta_valid)return shape_table_addr!=0;
    uint8_t b[2];
    if(!read_apple_block(0x00E8u,b,2))return false;
    shape_table_addr=(uint16_t)(b[0]|((uint16_t)b[1]<<8));
    if(!shape_table_addr)return false;
    shape_table_count=mb_out_mem_read(shape_table_addr);
    shape_table_meta_valid=true;
    return true;
}

static bool load_shape_definition(uint8_t number,const uint8_t **out_data,uint16_t *out_len){
    if(!shape_table_meta())return false;
    if(number==0||number>shape_table_count)return false;

    for(unsigned i=0;i<SHAPE_CACHE_SLOTS;i++){
        ShapeCacheEntry *e=&shape_cache[i];
        if(e->valid&&e->table==shape_table_addr&&e->number==number){
            e->age=++shape_cache_age;
            if(out_data)*out_data=e->data;
            if(out_len)*out_len=e->len;
            return true;
        }
    }

    unsigned victim=0;
    for(unsigned i=0;i<SHAPE_CACHE_SLOTS;i++){
        if(!shape_cache[i].valid){victim=i;break;}
        if(shape_cache[i].age<shape_cache[victim].age)victim=i;
    }
    ShapeCacheEntry *e=&shape_cache[victim];
    uint8_t b[2];
    uint16_t ent=(uint16_t)(shape_table_addr+(uint16_t)number*2u);
    if(!read_apple_block(ent,b,2))return false;
    uint16_t addr=(uint16_t)(shape_table_addr+(uint16_t)b[0]+((uint16_t)b[1]<<8));
    uint16_t used=0;
    while(used<SHAPE_DEF_MAX){
        uint8_t chunk[64];
        uint16_t remain=(uint16_t)(SHAPE_DEF_MAX-used);
        uint8_t n=(uint8_t)(remain>sizeof chunk?sizeof chunk:remain);
        if(!read_apple_block(addr,chunk,n))return false;
        for(uint8_t i=0;i<n;i++){
            e->data[used++]=chunk[i];
            if(chunk[i]==0){
                e->valid=true;e->table=shape_table_addr;e->number=number;e->len=used;e->age=++shape_cache_age;
                if(out_data)*out_data=e->data;
                if(out_len)*out_len=used;
                return true;
            }
        }
        addr=(uint16_t)(addr+n);
    }
    return false;
}

static void shape_plot_cb(int x,int y,bool xdraw,void *ctx){
    (void)ctx;if(xdraw)hgr_xplot(x,y);else hgr_plot(x,y);
}

static void draw_shape_stmt(Cur*c,bool xdraw){
    int shape=(int)val_num(expr(c));if(expr_err)return;
    if(shape<0||shape>255){expr_err=AS_ERR_RANGE;return;}
    int x=hplot_have_last?hplot_last_x:0,y=hplot_have_last?hplot_last_y:0;
    if(take(c,TOK_AT)){
        x=(int)val_num(expr(c));if(!take(c,',')){expr_err=AS_ERR_SYNTAX;return;}
        y=(int)val_num(expr(c));if(expr_err)return;
        if(x<0||x>=280||y<0||y>=192){expr_err=AS_ERR_RANGE;return;}
    }
    const uint8_t *def=NULL;uint16_t len=0;if(!load_shape_definition((uint8_t)shape,&def,&len)){expr_err=AS_ERR_RANGE;return;}
    if(!as_shape_render(def,len,shape_scale,shape_rotation,xdraw,&x,&y,shape_plot_cb,NULL)){expr_err=AS_ERR_RANGE;return;}
    hplot_last_x=x;hplot_last_y=y;hplot_have_last=true;
}

/* AppleSoft-style presentation: exact integer-valued floats print as integers. */
static void format_i32(int32_t v, char *out, size_t cap) {
    if (!cap) return;
    char rev[16]; unsigned n=0; uint32_t mag;
    if (v < 0) mag = (uint32_t)(-(int64_t)v); else mag = (uint32_t)v;
    do { rev[n++] = (char)('0' + (mag % 10u)); mag /= 10u; } while (mag && n < sizeof rev);
    size_t w=0;
    if (v < 0 && w+1<cap) out[w++]='-';
    while (n && w+1<cap) out[w++]=rev[--n];
    out[w]=0;
}
static uint64_t pow10_u64(unsigned n) {
    uint64_t v=1u; while(n--) v*=10u; return v;
}
static void append_u64(char **pp, char *end, uint64_t v) {
    char rev[24]; unsigned n=0;
    do { rev[n++]=(char)('0'+(v%10u)); v/=10u; } while(v && n<sizeof rev);
    while(n && *pp<end) *(*pp)++=rev[--n];
}
/* Deterministic Applesoft-like 9-significant-digit formatter.  Avoid libc
   floating printf on the Pico: its %g behavior varies with the selected
   printf implementation and R24.15 could expose binary tails such as
   0.250000000.  Classic Applesoft is a 5-byte floating implementation with
   roughly nine decimal significant digits, so round at that boundary and
   trim insignificant zeroes. */
static void format_number(double x, char *out, size_t cap) {
    if (!cap) return;
    char *p=out, *end=out+cap-1;
    if (!isfinite(x)) { const char *q="0"; while(*q && p<end)*p++=*q++; *p=0; return; }
    if (x==0.0) { if(p<end)*p++='0'; *p=0; return; }
    if (x<0.0) { if(p<end)*p++='-'; x=-x; }

    int e=(int)floor(log10(x));
    if (e>=-2 && e<=8) {
        int dec=8-e;                 /* nine significant decimal digits */
        uint64_t scale=pow10_u64((unsigned)dec);
        uint64_t r=(uint64_t)floor(x*(double)scale+0.5);
        /* Rounding can promote 9.999999999 -> 10. */
        uint64_t ip=r/scale, fp=r%scale;
        append_u64(&p,end,ip);
        if (fp) {
            char frac[20];
            for(int i=dec-1;i>=0;i--){ frac[i]=(char)('0'+(fp%10u)); fp/=10u; }
            int n=dec; while(n>0 && frac[n-1]=='0')n--;
            if(n>0 && p<end)*p++='.';
            for(int i=0;i<n && p<end;i++)*p++=frac[i];
        }
    } else {
        double scale10=pow(10.0,(double)e);
        double m=x/scale10;
        const uint64_t scale=100000000u;
        uint64_t r=(uint64_t)floor(m*(double)scale+0.5);
        if(r>=10u*scale){ r/=10u; e++; }
        uint64_t ip=r/scale, fp=r%scale;
        append_u64(&p,end,ip);
        if(fp){
            char frac[8]; for(int i=7;i>=0;i--){frac[i]=(char)('0'+(fp%10u));fp/=10u;}
            int n=8;while(n>0&&frac[n-1]=='0')n--;
            if(n>0&&p<end)*p++='.';
            for(int i=0;i<n&&p<end;i++)*p++=frac[i];
        }
        if(p<end)*p++='E';
        if(e<0){if(p<end)*p++='-';e=-e;}else if(p<end)*p++='+';
        if(e<10){if(p<end)*p++='0';}
        append_u64(&p,end,(uint64_t)e);
    }
    *p=0;
}


static char *tmp(void){ char *s=temp_str[temp_i++%TEMP_STRS]; s[0]=0; return s; }
static Val num(double n){Val v={false,n,NULL,0};return v;}
static Val strn(const char*s,size_t len){Val v={true,0,s?s:"",(uint8_t)len};return v;}
static Val strv(const char*s){size_t n=s?strlen(s):0;return strn(s,n>STR_MAX?STR_MAX:n);}
static void spaces(Cur*c){while(c->p<c->end&&*c->p==' ')c->p++;}
static bool take(Cur*c,uint8_t b){spaces(c);if(c->p<c->end&&*c->p==b){c->p++;return true;}return false;}
/* R24.43.1: ROM Applesoft relational/logical TRUE is +1 (not -1). */
static double truth(bool x){return x?1.0:0.0;}

static void var_name(Cur*c,char name[3],bool*isstr,bool*isint){
    spaces(c); name[0]=name[1]=0; *isstr=false; *isint=false;
    if(c->p>=c->end||!isalpha(*c->p)){expr_err=AS_ERR_SYNTAX;return;}
    name[0]=(char)toupper(*c->p++);
    while(c->p<c->end&&isalnum(*c->p)){
        if(!name[1]&&isalnum(*c->p))name[1]=(char)toupper(*c->p);
        c->p++;
    }
    if(c->p<c->end&&*c->p=='$'){*isstr=true;c->p++;}
    else if(c->p<c->end&&*c->p=='%'){*isint=true;c->p++;}
}
static bool same_name(const char a[3],const char b[3]){return a[0]==b[0]&&a[1]==b[1];}
static bool integer_value(double x,int16_t*out){
    if(!isfinite(x)){expr_err=AS_ERR_RANGE;return false;}
    double q=floor(x);
    if(q < -32767.0 || q > 32767.0){expr_err=AS_ERR_RANGE;return false;}
    *out=(int16_t)q;return true;
}
static Var* get_var(const char n[3],bool s,bool in,bool create){
    for(int k=0;k<VAR_MAX;k++)if(vars[k].used&&vars[k].is_string==s&&vars[k].is_integer==in&&same_name(vars[k].name,n))return &vars[k];
    if(!create)return NULL;
    for(int k=0;k<VAR_MAX;k++)if(!vars[k].used){vars[k].used=true;vars[k].is_string=s;vars[k].is_integer=in;memcpy(vars[k].name,n,3);vars[k].n=0;vars[k].i=0;vars[k].s.len=0;vars[k].s.bytes[0]=0;return &vars[k];}
    expr_err=AS_ERR_NOMEM;return NULL;
}
static Arr* get_arr(const char n[3],bool s,bool in,bool create,uint8_t ndims,const uint16_t dims[3]){
    for(int k=0;k<ARR_MAX;k++)if(arrays[k].used&&arrays[k].is_string==s&&arrays[k].is_integer==in&&same_name(arrays[k].name,n))return &arrays[k];
    if(!create)return NULL;
    for(int k=0;k<ARR_MAX;k++)if(!arrays[k].used){
        Arr*a=&arrays[k];memset(a,0,sizeof *a);a->used=true;a->is_string=s;a->is_integer=in;memcpy(a->name,n,3);a->ndims=ndims?ndims:1;
        uint32_t total=1;for(uint8_t d=0;d<a->ndims;d++){a->dims[d]=dims?dims[d]:11;if(!a->dims[d])a->dims[d]=1;total*=a->dims[d];}
        if(total>(s?1024u:16384u)){a->used=false;expr_err=AS_ERR_NOMEM;return NULL;}a->total=total;
        if(s)a->s=calloc(total,sizeof(*a->s));else if(in)a->i=calloc(total,sizeof(int16_t));else a->n=calloc(total,sizeof(double));
        if((s&&!a->s)||(in&&!a->i)||(!s&&!in&&!a->n)){a->used=false;expr_err=AS_ERR_NOMEM;return NULL;}return a;
    }expr_err=AS_ERR_NOMEM;return NULL;
}
static void free_arrays(void){for(int k=0;k<ARR_MAX;k++)if(arrays[k].used){void*p=arrays[k].is_string?(void*)arrays[k].s:(arrays[k].is_integer?(void*)arrays[k].i:(void*)arrays[k].n);free(p);memset(&arrays[k],0,sizeof arrays[k]);}}

static Val expr(Cur*c);
static Ref ref_parse(Cur*c,bool create){
    Ref r={0};char n[3];bool s,in;var_name(c,n,&s,&in);r.is_string=s;r.is_integer=in;if(expr_err)return r;spaces(c);
    if(take(c,'(')){
        int idxv[3]={0};uint8_t nd=0;
        for(;;){if(nd>=3){expr_err=AS_ERR_RANGE;return r;}Val iv=expr(c);if(iv.is_string){expr_err=AS_ERR_TYPE;return r;}idxv[nd++]=(int)floor(iv.n+0.0000001);if(idxv[nd-1]<0){expr_err=AS_ERR_RANGE;return r;}if(take(c,','))continue;if(!take(c,')'))expr_err=AS_ERR_SYNTAX;break;}
        uint16_t auto_dims[3]={11,11,11};Arr*a=get_arr(n,s,in,false,0,NULL);if(!a&&create)a=get_arr(n,s,in,true,nd,auto_dims);if(!a){expr_err=AS_ERR_UNDEF;return r;}if(a->ndims!=nd){expr_err=AS_ERR_RANGE;return r;}
        uint32_t flat=0;for(uint8_t d=0;d<nd;d++){if(idxv[d]>=a->dims[d]){expr_err=AS_ERR_RANGE;return r;}flat=flat*a->dims[d]+(uint32_t)idxv[d];}
        r.is_array=true;r.a=a;r.index=(int)flat;return r;
    }
    r.v=get_var(n,s,in,create);if(!r.v&&!expr_err)expr_err=AS_ERR_UNDEF;return r;
}
static Val ref_get(Ref*r){
    if(r->is_array){if(r->is_string)return strn(r->a->s[r->index].bytes,r->a->s[r->index].len);if(r->is_integer)return num((double)r->a->i[r->index]);return num(r->a->n[r->index]);}
    if(r->is_string)return strn(r->v->s.bytes,r->v->s.len);if(r->is_integer)return num((double)r->v->i);return num(r->v->n);
}
static void ref_set(Ref*r,Val v){
    if(r->is_string!=v.is_string){expr_err=AS_ERR_TYPE;return;}
    if(r->is_string){BasicString *dst=r->is_array?&r->a->s[r->index]:&r->v->s;memmove(dst->bytes,v.s,v.len);dst->bytes[v.len]=0;dst->len=v.len;return;}
    if(r->is_integer){int16_t q;if(!integer_value(v.n,&q))return;if(r->is_array)r->a->i[r->index]=q;else r->v->i=q;return;}
    if(r->is_array)r->a->n[r->index]=v.n;else r->v->n=v.n;
}

static double val_num(Val v){if(v.is_string){expr_err=AS_ERR_TYPE;return 0;}return v.n;}
static bool line_literal(Cur*c,uint16_t*out){
    spaces(c);if(c->p>=c->end||!isdigit(*c->p))return false;uint32_t n=0;while(c->p<c->end&&isdigit(*c->p)){n=n*10u+(uint32_t)(*c->p++-'0');if(n>65535u)n=65535u;}*out=(uint16_t)n;return true;
}
static DefFn *find_fn(const char n[3],bool create){
    for(int i=0;i<FN_MAX;i++)if(fns[i].used&&same_name(fns[i].name,n))return &fns[i];
    if(create)for(int i=0;i<FN_MAX;i++)if(!fns[i].used){fns[i].used=true;memcpy(fns[i].name,n,3);return &fns[i];}
    return NULL;
}

static uint32_t program_image_bytes(void){
    uint32_t n=2u;
    for(uint16_t i=0;i<as_program_count();++i){const AsProgramLine*l=as_program_line(i);if(l)n+=5u+l->len;}
    return n;
}
static void adopt_native_limits_once(void){
    if(virtual_limits_adopted)return;
    virtual_limits_adopted=true;
    uint8_t b[2];
    uint32_t pe=(uint32_t)virtual_txttab+program_image_bytes();
    if(mb_out_mem_read_block(0x0073u,b,2)){
        uint16_t h=(uint16_t)(b[0]|((uint16_t)b[1]<<8));
        if(h>pe&&h<=0xC000u)virtual_himem=h;
    }
    if(mb_out_mem_read_block(0x0069u,b,2)){
        uint16_t l=(uint16_t)(b[0]|((uint16_t)b[1]<<8));
        if(l>=pe&&l<virtual_himem){virtual_lomem=l;virtual_lomem_explicit=l>pe;}
    }
}

static uint32_t program_end_addr(void){
    uint32_t e=(uint32_t)virtual_txttab+program_image_bytes();
    return e>0xFFFFu?0xFFFFu:e;
}
static uint32_t variable_bytes(void){
    uint32_t n=0;
    for(int i=0;i<VAR_MAX;i++)if(vars[i].used){
        n+=7u;
        if(vars[i].is_string)n+=(uint32_t)vars[i].s.len;
    }
    for(int i=0;i<ARR_MAX;i++)if(arrays[i].used){
        const Arr*a=&arrays[i];
        n+=5u+2u*a->ndims;
        n+=a->total*(a->is_string?3u:(a->is_integer?2u:5u));
        if(a->is_string)for(uint32_t j=0;j<a->total;j++)n+=(uint32_t)a->s[j].len;
    }
    return n;
}
static uint32_t low_memory_used(void){
    uint32_t pe=program_end_addr();
    uint32_t base=(virtual_lomem_explicit&&virtual_lomem>pe)?virtual_lomem:pe;
    return base+variable_bytes();
}
static int16_t applesoft_free_value(void){
    uint32_t low=low_memory_used();
    uint32_t freeb=low<virtual_himem?(uint32_t)virtual_himem-low:0u;
    if(freeb>65535u)freeb=65535u;
    return (int16_t)(uint16_t)freeb;
}
static Val primary(Cur*c){
    spaces(c);if(c->p>=c->end){expr_err=AS_ERR_SYNTAX;return num(0);}uint8_t t=*c->p;
    if(t=='('){c->p++;Val v=expr(c);if(!take(c,')'))expr_err=AS_ERR_SYNTAX;return v;}
    if(t=='"'){
        c->p++;char*out=tmp();size_t n=0;while(c->p<c->end&&*c->p!='"'){if(n<STR_MAX)out[n++]=(char)*c->p;c->p++;}if(c->p<c->end&&*c->p=='"')c->p++;out[n]=0;return strn(out,n);
    }
    if(isdigit(t)||t=='.'){
        /* R24.43.1: the Applesoft tokenizer encodes + and - as tokens
           (TOK_PLUS/TOK_MINUS), including exponent signs. Convert only a
           sign immediately following E to ASCII for strtod(). Do not eat
           a following arithmetic operator: 1E+2+3 must evaluate to 103. */
        char b[48];size_t n=0;
        while(c->p<c->end&&n<sizeof b-1){
            uint8_t q=*c->p;
            char ch=(q==TOK_PLUS)?'+':(q==TOK_MINUS)?'-':(char)q;
            if(!(isdigit((unsigned char)ch)||ch=='.'||ch=='E'||ch=='e'||ch=='+'||ch=='-'))break;
            if((ch=='+'||ch=='-') && (n==0 || (b[n-1]!='E' && b[n-1]!='e')))break;
            b[n++]=ch;c->p++;
        }
        b[n]=0;
        char*e;double d=strtod(b,&e);
        if(e==b||*e!=0)expr_err=AS_ERR_SYNTAX;
        return num(d);
    }
    if(isalpha(t)){Ref r=ref_parse(c,true);if(expr_err)return num(0);return ref_get(&r);}
    c->p++;
    switch(t){
        case TOK_FN:{
            char fnn[3];bool fs,fi;var_name(c,fnn,&fs,&fi);if(fs||fi||expr_err){expr_err=AS_ERR_SYNTAX;return num(0);}
            DefFn*f=find_fn(fnn,false);if(!f){expr_err=AS_ERR_UNDEF;return num(0);}
            if(!take(c,'(')){expr_err=AS_ERR_SYNTAX;return num(0);}Val av=expr(c);if(!take(c,')'))expr_err=AS_ERR_SYNTAX;if(av.is_string){expr_err=AS_ERR_TYPE;return num(0);}
            Var*arg=get_var(f->arg,false,false,true);double old=arg->n;arg->n=av.n;Cur fc={f->code,f->code+f->len};Val r=expr(&fc);arg->n=old;return r;
        }
        case TOK_SGN:{Val a=primary(c);double x=val_num(a);return num((x>0)-(x<0));}
        case TOK_INT:{Val a=primary(c);return num(floor(val_num(a)));}
        case TOK_ABS:{Val a=primary(c);return num(fabs(val_num(a)));}
        case TOK_SQR:{Val a=primary(c);double x=val_num(a);if(x<0)expr_err=AS_ERR_RANGE;return num(sqrt(x));}
        case TOK_LOG:{Val a=primary(c);double x=val_num(a);if(x<=0)expr_err=AS_ERR_RANGE;return num(log(x));}
        case TOK_EXP:{Val a=primary(c);return num(exp(val_num(a)));}
        case TOK_COS:{Val a=primary(c);return num(cos(val_num(a)));}
        case TOK_SIN:{Val a=primary(c);return num(sin(val_num(a)));}
        case TOK_TAN:{Val a=primary(c);return num(tan(val_num(a)));}
        case TOK_ATN:{Val a=primary(c);return num(atan(val_num(a)));}
        case TOK_RND:{
            if(take(c,'(')){Val a=expr(c);double x=val_num(a);if(!take(c,')'))expr_err=AS_ERR_SYNTAX;if(x<0)rng=(uint32_t)(-(int32_t)x)^0xA5A55A5Au;if(x==0)return num(last_rnd);}rng=rng*1664525u+1013904223u;last_rnd=(double)((rng>>8)&0xFFFFFFu)/16777216.0;return num(last_rnd);
        }
        case TOK_LEN:{Val a=primary(c);if(!a.is_string)expr_err=AS_ERR_TYPE;return num((double)a.len);}
        case TOK_VAL:{Val a=primary(c);if(!a.is_string)expr_err=AS_ERR_TYPE;return num(strtod(a.s,NULL));}
        case TOK_ASC:{Val a=primary(c);if(!a.is_string)expr_err=AS_ERR_TYPE;if(!a.is_string)return num(0);if(!a.len){expr_err=AS_ERR_RANGE;return num(0);}return num((unsigned char)a.s[0]);}
        case TOK_CHR:{Val a=primary(c);double x=val_num(a);if(!isfinite(x)||x<0||x>=256){expr_err=AS_ERR_RANGE;return strv("");}char*out=tmp();out[0]=(char)(uint8_t)x;out[1]=0;return strn(out,1);}
        case TOK_STR:{Val a=primary(c);char*out=tmp();double x=val_num(a);char nb[80];format_number(x,nb,sizeof nb);if(x>=0)snprintf(out,STR_MAX+1," %s",nb);else snprintf(out,STR_MAX+1,"%s",nb);return strv(out);}
        case TOK_PEEK:{
            Val a=primary(c);uint16_t ad=(uint16_t)(int)val_num(a);uint8_t v;
            /* R24.21: the Apple-side stub continuously harvests physical KBD
               ($C000) into the mailbox and clears KBDSTRB ($C010).  Therefore
               direct BASIC PEEKs must use the virtual mailbox-backed latch. */
            if(as_cmd_active_marker_peek(ad,&v)) return num(v);
            if(ad==0xC000u) return num(as_io_kbd_peek());
            if(ad==0xC010u){
                /* R24.29: expose the physical Apple IIe/IIc/IIgs Any-Key-Down
                   flag in bit 7.  R24.21-R24.28 returned zero here because the
                   slot stub owns/clears KBDSTRB while harvesting key bytes.
                   A direct mailbox read of $C010 is safe: the stub polls the
                   keyboard before servicing the command, and AKD remains set
                   for as long as a key is physically held.  The synchronous
                   mailbox wait preserves any low-7-bit key bytes that arrive
                   while the read is in flight. */
                uint8_t akd = mb_out_mem_read(0xC010u);
                /* Match normal KBDSTRB semantics for the virtual keyboard
                   latch as well: a $C010 access consumes one pending key. */
                as_io_kbd_clear_strobe();
                return num(akd);
            }
            /* Pending batched screen writes must be immediately visible to BASIC. */
            uint8_t zi;
            if (compat_zp_addr(ad,&zi)) {
                compat_zp_active=true;
                return num(compat_zp_06_09[zi]);
            }
            if(text_console_peek(ad,&v)||lores_peek(ad,&v)||hgr_peek(ad,&v)) return num(v);
            return num(mb_out_mem_read(ad));
        }
        case TOK_SCRN:{
            int x=(int)val_num(expr(c));if(!take(c,',')){expr_err=AS_ERR_SYNTAX;return num(0);}
            int y=(int)val_num(expr(c));if(!take(c,')'))expr_err=AS_ERR_SYNTAX;return num(lores_scrn(x,y));
        }
        case TOK_POS:{ if(take(c,'(')){(void)expr(c);if(!take(c,')'))expr_err=AS_ERR_SYNTAX;} return num(as_io_column()); }
        case TOK_PDL:{
            Val a=primary(c);int n=(int)val_num(a);if(n<0||n>255){expr_err=AS_ERR_RANGE;return num(0);}
            /* R24.25: PREAD is input-only and does not depend on screen RAM.
               Do not force text/HGR/lores dirty data across the 1 MHz bus
               merely to sample a paddle. */
            return num(mb_out_pdl((uint8_t)n));
        }
        case TOK_USR:{
            Val a=primary(c);double x=val_num(a);if(expr_err)return num(0);uint8_t in[6],out[6];as_fac_from_double(x,in);display_flush_all();as_io_flush();
            if(!mb_out_usr(in,out)){expr_err=AS_ERR_RANGE;return num(0);}return num(as_fac_to_double(out));
        }
        case TOK_FRE:{
            /* Applesoft evaluates the argument (including temporary strings),
               then returns a signed 16-bit free-byte count.  Native memory
               limits are adopted lazily here, after PR# entry is stable. */
            Val a=primary(c);(void)a;if(expr_err)return num(0);adopt_native_limits_once();return num((double)applesoft_free_value());
        }
        case TOK_LEFT: case TOK_RIGHT: case TOK_MID:{
            if(!take(c,'(')){expr_err=AS_ERR_SYNTAX;return strv("");}Val sv=expr(c);if(!sv.is_string){expr_err=AS_ERR_TYPE;return strv("");}if(!take(c,',')){expr_err=AS_ERR_SYNTAX;return strv("");}char *saved=malloc((size_t)sv.len+1);if(!saved){expr_err=AS_ERR_NOMEM;return strv("");}memcpy(saved,sv.s,sv.len);saved[sv.len]=0;sv.s=saved;int a=(int)val_num(expr(c));int n=sv.len;int cnt=n;
            if(t==TOK_MID&&take(c,',')) cnt=(int)val_num(expr(c));
            if(!take(c,')')) expr_err=AS_ERR_SYNTAX;
            char*out=tmp();
            if(t==TOK_LEFT){if(a<0)a=0;if(a>n)a=n;memmove(out,sv.s,a);out[a]=0;}
            else if(t==TOK_RIGHT){if(a<0)a=0;if(a>n)a=n;memmove(out,sv.s+n-a,a);out[a]=0;}
            else {int st=a-1;if(st<0)st=0;if(st>n)st=n;if(cnt<0)cnt=0;if(st+cnt>n)cnt=n-st;memmove(out,sv.s+st,cnt);out[cnt]=0;}free(saved);return strn(out,t==TOK_MID?cnt:a);
        }
        default: expr_err=AS_ERR_SYNTAX;return num(0);
    }
}
static Val unary(Cur*c){spaces(c);if(take(c,TOK_PLUS))return unary(c);if(take(c,TOK_MINUS)){Val v=unary(c);return num(-val_num(v));}if(take(c,TOK_NOT)){Val v=unary(c);return num(truth(val_num(v)==0.0));}return primary(c);}
static Val power(Cur*c){Val a=unary(c);if(take(c,TOK_POW)){Val b=power(c);a=num(pow(val_num(a),val_num(b)));}return a;}
static Val mul(Cur*c){Val a=power(c);for(;;){if(take(c,TOK_MUL)){Val b=power(c);a=num(val_num(a)*val_num(b));}else if(take(c,TOK_DIV)){Val b=power(c);double d=val_num(b);if(d==0)expr_err=AS_ERR_RANGE;else a=num(val_num(a)/d);}else break;}return a;}
static Val add(Cur*c){Val a=mul(c);for(;;){if(take(c,TOK_PLUS)){char *saved=NULL;if(a.is_string){saved=malloc((size_t)a.len+1);if(!saved){expr_err=AS_ERR_NOMEM;return num(0);}memcpy(saved,a.s,a.len);saved[a.len]=0;a.s=saved;}Val b=mul(c);if(a.is_string||b.is_string){if(!a.is_string||!b.is_string){free(saved);expr_err=AS_ERR_TYPE;return num(0);}size_t n=(size_t)a.len+b.len;if(n>STR_MAX){free(saved);expr_err=AS_ERR_RANGE;return strv("");}/* tmp() clears its first byte, so copy RHS before claiming a slot. */char *out=temp_str[temp_i++%TEMP_STRS];memmove(out+a.len,b.s,b.len);memcpy(out,a.s,a.len);out[n]=0;free(saved);a=strn(out,n);}else a=num(a.n+b.n);}else if(take(c,TOK_MINUS)){Val b=mul(c);a=num(val_num(a)-val_num(b));}else break;}return a;}
static Val relational(Cur*c){
    Val a=add(c);spaces(c);if(c->p>=c->end)return a;uint8_t op=*c->p;if(op!=TOK_GT&&op!=TOK_EQ&&op!=TOK_LT)return a;c->p++;bool eq=false,other=false;if(c->p<c->end&&(*c->p==TOK_EQ||*c->p==TOK_GT||*c->p==TOK_LT)){uint8_t q=*c->p++;eq=(q==TOK_EQ);other=true;}
    char *saved=NULL;if(a.is_string){saved=malloc((size_t)a.len+1);if(!saved){expr_err=AS_ERR_NOMEM;return num(0);}memcpy(saved,a.s,a.len);saved[a.len]=0;a.s=saved;}Val b=add(c);int cmp;if(a.is_string||b.is_string){if(a.is_string!=b.is_string){free(saved);expr_err=AS_ERR_TYPE;return num(0);}cmp=memcmp(a.s,b.s,a.len<b.len?a.len:b.len);if(!cmp)cmp=(a.len>b.len)-(a.len<b.len);free(saved);}else cmp=(a.n>b.n)-(a.n<b.n);bool r=false;if(op==TOK_EQ)r=(cmp==0);else if(op==TOK_GT)r=eq?(cmp>=0):(other?(cmp!=0):(cmp>0));else r=eq?(cmp<=0):(other?(cmp!=0):(cmp<0));return num(truth(r));
}
static Val land(Cur*c){Val a=relational(c);while(take(c,TOK_AND)){Val b=relational(c);double lhs=val_num(a),rhs=val_num(b);a=num(truth(lhs!=0.0 && rhs!=0.0));}return a;}
static Val expr(Cur*c){Val a=land(c);while(take(c,TOK_OR)){Val b=land(c);double lhs=val_num(a),rhs=val_num(b);a=num(truth(lhs!=0.0 || rhs!=0.0));}return a;}

static void next_pc(Pc cur,uint16_t stmt_end,uint16_t line_len,Pc*out){if(stmt_end<line_len&&as_program_line(cur.line)->data[stmt_end]==':'){out->line=cur.line;out->pos=stmt_end+1;}else{out->line=cur.line+1;out->pos=0;}}
static void jump_line(uint16_t n){int i=as_program_find(n);if(i<0){expr_err=AS_ERR_UNDEF;return;}pc.line=i;pc.pos=0;pc_changed=true;}
static uint16_t stmt_end(const uint8_t*d,uint16_t pos,uint16_t len){bool q=false;for(uint16_t i=pos;i<len;i++){if(d[i]=='"')q=!q;else if(!q&&d[i]==':')return i;else if(!q&&d[i]==TOK_REM)return len;}return len;}

static void print_byte(uint8_t ch){
    if(dos_print_ready)return;
    if(dos_print_capture){
        if(ch=='\r'||ch=='\n'){dos_print_capture=false;dos_print_ready=true;return;}
        if(ch<32||ch>126||dos_print_len>=sizeof dos_print_command-1){dos_print_overflow=true;return;}
        dos_print_command[dos_print_len++]=(char)ch;
        return;
    }
    /* ProDOS sees Ctrl-D at the beginning of PRINT, not arbitrary embedded
       control bytes. Also accept a leading CR for DOS-style D$ strings. */
    if(ch==4&&dos_print_first&&as_io_output_device()==0&&as_prodos_available()){
        dos_print_len=0;dos_print_overflow=false;dos_print_capture=true;dos_print_first=false;return;
    }
    as_io_putc(ch);
    if(ch!='\r'&&ch!='\n')dos_print_first=false;
}
static void print_val(Val v){
    char b[96];
    if(v.is_string){for(uint16_t i=0;i<v.len&&!dos_print_ready;i++)print_byte((uint8_t)v.s[i]);}
    else{format_number(v.n,b,sizeof b);for(const char*p=b;*p&&!dos_print_ready;p++)print_byte((uint8_t)*p);print_byte(' ');}
}
static void print_tab_to(int p){
    if(p<0||p>255){expr_err=AS_ERR_RANGE;return;}
    if(dos_print_capture){expr_err=AS_ERR_SYNTAX;return;}
    /* Applesoft TAB(0) means printing position 256. Positions are one-based,
       while POS() is zero-based. TAB never moves left. */
    int target=p?p:256;
    int current=(int)as_io_column()+1;
    if(target<=current)return;
    int n=target-current;
    while(n-->0)print_byte(' ');
}
static void print_spc(int n){
    if(n<0||n>255){expr_err=AS_ERR_RANGE;return;}
    while(n-->0)print_byte(' ');
}
static void print_stmt(Cur*c){
    bool newline=true;
    dos_print_first=true;
    while(c->p<c->end){spaces(c);if(c->p>=c->end)break;
        if(*c->p==TOK_TAB){
            c->p++;int col=(int)val_num(expr(c));if(!take(c,')')){expr_err=AS_ERR_SYNTAX;return;}print_tab_to(col);if(expr_err)return;
        }
        else if(*c->p==TOK_SPC){
            c->p++;int n=(int)val_num(expr(c));if(!take(c,')')){expr_err=AS_ERR_SYNTAX;return;}print_spc(n);if(expr_err)return;
        }
        else {Val v=expr(c);if(expr_err)return;print_val(v);}
        if(dos_print_ready)return;
        newline=true;
        spaces(c);if(c->p>=c->end)break;
        if(*c->p==';'){c->p++;newline=false;continue;}
        if(*c->p==','){
            c->p++;
            if(dos_print_capture){expr_err=AS_ERR_SYNTAX;return;}
            uint16_t x=as_io_column();uint16_t target=((x/16u)+1u)*16u;
            if(target>=40u)print_byte('\r');else while(as_io_column()<target)print_byte(' ');
            newline=false;continue;
        }
        break;
    }
    if(newline) print_byte('\r');
    /* Do not flush here. RUN coalesces output and refreshes at frame/yield points. */
}
static void input_line(char*out,size_t cap,bool echo){size_t n=0;display_flush_all();as_io_flush();if(echo)as_io_cursor_show();for(;;){uint8_t c=as_io_getc();if(echo)as_io_cursor_hide();if(c==3){expr_err=AS_ERR_BREAK;out[0]=0;return;}if(c==0x0D||c==0x0A){if(echo){as_io_putc('\r');as_io_flush();}out[n]=0;return;}if((c==8||c==0x7F)&&n){n--;if(echo){as_io_putc(8);as_io_flush();as_io_cursor_show();}continue;}if(c>=0x20&&c<=0x7E&&n+1<cap){out[n++]=(char)c;if(echo){as_io_putc(c);as_io_flush();as_io_cursor_show();}}else if(echo)as_io_cursor_show();}}
static void input_stmt(Cur*c){
    spaces(c);if(c->p<c->end&&*c->p=='"'){Val p=primary(c);as_io_puts(p.s);if(take(c,';')){}else as_io_puts("? ");}else as_io_puts("? ");display_flush_all();as_io_flush();
    char ib[256];input_line(ib,sizeof ib,true);if(expr_err)return;char *part=ib;
    for(;;){Ref r=ref_parse(c,true);if(expr_err)return;char *comma=strchr(part,',');if(comma)*comma=0;Val v;if(r.is_string)v=strv(part);else{char*e;double x=strtod(part,&e);if(e==part){expr_err=AS_ERR_TYPE;return;}v=num(x);}ref_set(&r,v);if(expr_err)return;if(!take(c,','))break;if(!comma){expr_err=AS_ERR_DATA;return;}part=comma+1;}
}
static bool data_next(Val *v){
    /* R24.19: DATA fields are comma-delimited and empty fields are real
       items.  The older iterator advanced past a comma before returning an
       empty field and then consumed the following comma as well, collapsing
       pairs of empty fields.  Programs such as Lemonade Stand deliberately
       use runs such as DATA ,,,,,,pattern to time graphics animation. */
    uint16_t lc=as_program_count();
    for(uint16_t li=data_line;li<lc;li++){
        const AsProgramLine*l=as_program_line(li);
        uint16_t p=(li==data_line)?data_pos:0;
        bool in_data=(li==data_line && data_pos!=0);
        while(p<l->len){
            if(!in_data){
                uint8_t b=l->data[p++];
                if(b==TOK_DATA){in_data=true;data_line=li;data_pos=p;}
                continue;
            }

            /* A colon terminates this DATA statement.  Resume scanning the
               rest of the BASIC line for another DATA token. */
            if(l->data[p]==':'){
                ++p; in_data=false; data_line=li; data_pos=p;
                continue;
            }

            /* Spaces surrounding an item are ignored, but do not step over a
               comma: each comma ends exactly one DATA item. */
            while(p<l->len && l->data[p]==' ') ++p;
            if(p>=l->len){ data_line=(uint16_t)(li+1u); data_pos=0; break; }

            char raw[256]; int n=0; bool quoted=false;
            if(l->data[p]==','){
                /* Empty DATA item.  Consume THIS delimiter only.  If another
                   comma follows it will produce another empty item next call. */
                ++p;
                raw[0]=0;
            }else if(l->data[p]=='"'){
                quoted=true; ++p;
                while(p<l->len && l->data[p]!='"' && n<255) raw[n++]=(char)l->data[p++];
                if(p<l->len && l->data[p]=='"') ++p;
                while(p<l->len && l->data[p]==' ') ++p;
                if(p<l->len && l->data[p]==',') ++p;
                raw[n]=0;
            }else{
                while(p<l->len && l->data[p]!=',' && l->data[p]!=':' && n<255)
                    raw[n++]=(char)l->data[p++];
                while(n && raw[n-1]==' ') --n;
                raw[n]=0;
                if(p<l->len && l->data[p]==',') ++p;
            }

            data_line=li; data_pos=p;
            if(quoted){char*out=tmp();strncpy(out,raw,255);out[255]=0;*v=strv(out);}
            else{char*e;double x=strtod(raw,&e);if(raw[0] && e!=raw && *e==0)*v=num(x);else{char*out=tmp();strncpy(out,raw,255);out[255]=0;*v=strv(out);}}
            return true;
        }
    }
    return false;
}

static void read_stmt(Cur*c){for(;;){Ref r=ref_parse(c,true);if(expr_err)return;Val v;if(!data_next(&v)){expr_err=AS_ERR_DATA;return;}if(r.is_string&&!v.is_string){char*out=tmp();snprintf(out,256,"%g",v.n);v=strv(out);}else if(!r.is_string&&v.is_string){char*e;double x=strtod(v.s,&e);if(e==v.s){expr_err=AS_ERR_TYPE;return;}v=num(x);}ref_set(&r,v);if(!take(c,','))break;}}

static bool filename_from_cur(Cur*c,char*out,size_t cap){
    spaces(c);if(c->p>=c->end||cap<2)return false;
    char raw[192];as_detokenize(c->p,(uint16_t)(c->end-c->p),raw,sizeof raw);
    char *a=raw;while(*a&&isspace((unsigned char)*a))a++;
    char *z=a+strlen(a);while(z>a&&isspace((unsigned char)z[-1]))*--z=0;
    if(*a=='"'&&z>a+1&&z[-1]=='"'){a++;z--;*z=0;}
    if(!*a)return false;
    strncpy(out,a,cap-1);out[cap-1]=0;return true;
}

static AsError exec_segment(const uint8_t*data,uint16_t start,uint16_t end,bool immediate);
static AsError run_loop(void);
/* A completed PRINT command is handled after exec_segment returns, so no
   token pointer into a replaced program can be used afterwards. */
static AsError dos_print_dispatch(bool *replaced, bool *start_run){
    *replaced=*start_run=false;
    if(!dos_print_ready)return AS_OK;
    bool overflow=dos_print_overflow;
    dos_print_command[dos_print_len]=0;
    dos_print_reset();
    if(overflow)return AS_ERR_SYNTAX;
    char *word=dos_print_command;
    while(*word==' ')word++;
    char *arg=word;
    while(*arg&&*arg!=' ') { *arg=(char)toupper((unsigned char)*arg);arg++; }
    if(*arg)*arg++=0;
    while(*arg==' ')arg++;
    char *end=arg+strlen(arg);
    while(end>arg&&end[-1]==' ')*--end=0;
    bool run=!strcmp(word,"RUN"), load=!strcmp(word,"LOAD"), save=!strcmp(word,"SAVE");
    if(!run&&!load&&!save)return AS_ERR_UNSUPPORTED;
    if(!*arg)return AS_ERR_SYNTAX;
    display_flush_all();as_io_flush();
    if(save){bool ok=as_prodos_save(arg);(void)as_native_export_program();return ok?AS_OK:AS_ERR_IO;}
    /* Do not clear the old runtime until the file has loaded successfully. */
    if(!as_prodos_load(arg))return AS_ERR_IO;
    (void)as_native_export_program();
    as_runtime_clear();
    *replaced=true;
    run_active=false;
    if(run&&!as_persist_save())return AS_ERR_IO;
    *start_run=run;
    return AS_OK;
}

static AsError runtime_continue(void);
static AsError assign_stmt(Cur*c){Ref r=ref_parse(c,true);if(expr_err)return expr_err;if(!take(c,TOK_EQ)){expr_err=AS_ERR_SYNTAX;return expr_err;}Val v=expr(c);if(!expr_err)ref_set(&r,v);return expr_err;}
static AsError dim_stmt(Cur*c){
    for(;;){
        char n[3];bool s,in;var_name(c,n,&s,&in);if(expr_err)return expr_err;if(!take(c,'(')){expr_err=AS_ERR_SYNTAX;return expr_err;}
        uint16_t dims[3]={0};uint8_t nd=0;
        for(;;){if(nd>=3){expr_err=AS_ERR_RANGE;return expr_err;}Val sz=expr(c);int top=(int)val_num(sz);if(top<0||top>4095){expr_err=AS_ERR_RANGE;return expr_err;}dims[nd++]=(uint16_t)(top+1);if(take(c,','))continue;if(!take(c,')')){expr_err=AS_ERR_SYNTAX;return expr_err;}break;}
        if(get_arr(n,s,in,false,0,NULL)){expr_err=AS_ERR_RANGE;return expr_err;}get_arr(n,s,in,true,nd,dims);if(expr_err)return expr_err;if(!take(c,','))break;
    }return AS_OK;
}
static AsError poke_stmt(Cur*c){Val av=expr(c);if(expr_err)return expr_err;if(!take(c,',')){expr_err=AS_ERR_SYNTAX;return expr_err;}Val vv=expr(c);uint16_t ad=(uint16_t)(int)val_num(av);uint8_t v=(uint8_t)(int)val_num(vv);uint8_t zi;if(ad==0xC010u){as_io_kbd_clear_strobe();}else if(compat_zp_addr(ad,&zi)){compat_zp_06_09[zi]=v;compat_zp_active=true;}else if(ad>=0x03F0u&&ad<=0x03F2u){accel_sound_param[ad-0x03F0u]=v;mb_out_emit_mem_write(ad,&v,1);}else if(!text_console_poke(ad,v)&&!lores_poke(ad,v)&&!hgr_poke(ad,v))mb_out_emit_mem_write(ad,&v,1);shape_cache_poke_maybe(ad);return expr_err;}

static AsError exec_segment(const uint8_t*data,uint16_t start,uint16_t end,bool immediate){
    Cur c={data+start,data+end};spaces(&c);if(c.p>=c.end)return AS_OK;uint8_t tok=*c.p;
    if(isalpha(tok))return assign_stmt(&c);
    c.p++;
    switch(tok){
        case TOK_REM: return AS_OK;
        case TOK_DATA: return AS_OK;
        case TOK_PRINT: print_stmt(&c); break;
        case TOK_LET: return assign_stmt(&c);
        case TOK_HOME: text_console_clear();break;
        case TOK_NORMAL: text_console_set_mode(0);break;
        case TOK_INVERSE: text_console_set_mode(1);break;
        case TOK_FLASH: text_console_set_mode(2);break;
        case TOK_TEXT:
            text_console_cursor_hide();
            mb_out_emit_byte(OP_SET_TEXT);
            text_console_set_full_window(0);
            text_console_set_cursor(0,23);
            break;
        case TOK_GR:
            text_console_cursor_hide();
            lores_clear();
            text_console_set_full_window(20);
            text_console_set_cursor(0,23);
            break;
        case TOK_COLOR:{Val v=expr(&c);lores_set_color((uint8_t)(int)val_num(v));break;}
        case TOK_PLOT:{int x=(int)val_num(expr(&c));if(!take(&c,',')){expr_err=AS_ERR_SYNTAX;break;}int y=(int)val_num(expr(&c));lores_plot(x,y);break;}
        case TOK_HLIN:{int x1=(int)val_num(expr(&c));if(!take(&c,',')){expr_err=AS_ERR_SYNTAX;break;}int x2=(int)val_num(expr(&c));if(!take(&c,TOK_AT)){expr_err=AS_ERR_SYNTAX;break;}int y=(int)val_num(expr(&c));lores_hline(x1,x2,y);break;}
        case TOK_VLIN:{int y1=(int)val_num(expr(&c));if(!take(&c,',')){expr_err=AS_ERR_SYNTAX;break;}int y2=(int)val_num(expr(&c));if(!take(&c,TOK_AT)){expr_err=AS_ERR_SYNTAX;break;}int x=(int)val_num(expr(&c));lores_vline(y1,y2,x);break;}
        case TOK_HGR2:
            text_console_cursor_hide();
            hgr_clear2();hplot_have_last=false;
            /* HGR2 is full-screen; keep logical text state sane for a later TEXT. */
            text_console_set_full_window(0);
            break;
        case TOK_HGR:
            text_console_cursor_hide();
            hgr_clear();hplot_have_last=false;
            /* Native HGR is mixed mode: graphics rows 0-19, text rows 20-23.
               Keep the shadow console in that bottom window so the prompt is
               actually visible there rather than being written behind HGR. */
            text_console_set_full_window(20);
            text_console_set_cursor(0,23);
            break;
        case TOK_HCOLOR:{Val v=expr(&c);int n=(int)val_num(v);if(n<0||n>7){expr_err=AS_ERR_RANGE;break;}hgr_set_color((uint8_t)n);break;}
        case TOK_ROT:{int n=(int)val_num(expr(&c));if(n<0||n>255){expr_err=AS_ERR_RANGE;break;}shape_rotation=(uint8_t)n;break;}
        case TOK_SCALE:{int n=(int)val_num(expr(&c));if(n<0||n>255){expr_err=AS_ERR_RANGE;break;}shape_scale=(uint8_t)n;break;}
        case TOK_DRAW: draw_shape_stmt(&c,false);break;
        case TOK_XDRAW: draw_shape_stmt(&c,true);break;
        case TOK_SHLOAD:
            /* Preserve original Applesoft cassette SHLOAD semantics.  The Apple
               ROM updates HIMEM and the $E8/$E9 table pointer for us. */
            display_flush_all();mb_out_call(0xF775u);shape_cache_invalidate();break;
        case TOK_HPLOT:{
            int x=(int)val_num(expr(&c));if(!take(&c,',')){expr_err=AS_ERR_SYNTAX;break;}int y=(int)val_num(expr(&c));hgr_plot(x,y);hplot_last_x=x;hplot_last_y=y;hplot_have_last=true;
            while(take(&c,TOK_TO)){int x2=(int)val_num(expr(&c));if(!take(&c,',')){expr_err=AS_ERR_SYNTAX;break;}int y2=(int)val_num(expr(&c));if(hplot_have_last)hgr_line(hplot_last_x,hplot_last_y,x2,y2);else hgr_plot(x2,y2);hplot_last_x=x2;hplot_last_y=y2;hplot_have_last=true; }break;
        }
        case TOK_HTAB:{
            int x=(int)val_num(expr(&c));if(x<1||x>255){expr_err=AS_ERR_RANGE;break;}
            /* Native HTAB stores CH=x-1 as an 8-bit horizontal position.
               Do not fold values >40 into additional rows.  Old graphics
               programs deliberately combine WNDLFT>39 with HTAB>40 to stage
               one-column PRINT drawing off-screen before it enters view. */
            uint8_t col=(uint8_t)(x-1);
            text_console_set_cursor(col,text_console_y());as_io_set_column(col);break;
        }
        case TOK_VTAB:{int y=(int)val_num(expr(&c));if(y<1||y>24){expr_err=AS_ERR_RANGE;break;}text_console_set_cursor(text_console_x(),(uint8_t)(y-1));break;}
        case TOK_SPEED:{int v=(int)val_num(expr(&c));if(v<0||v>255)expr_err=AS_ERR_RANGE;break;}
        case TOK_HIMEM:{
            adopt_native_limits_once();int v=(int)val_num(expr(&c));if(expr_err)break;uint32_t low=low_memory_used();
            if(v<0||v>65535||((uint32_t)(uint16_t)v)<=low){expr_err=AS_ERR_NOMEM;break;}virtual_himem=(uint16_t)v;
            {uint8_t b[2]={(uint8_t)v,(uint8_t)((uint16_t)v>>8)};mb_out_emit_mem_write(0x0073u,b,2);mb_out_emit_mem_write(0x006Fu,b,2);}break;
        }
        case TOK_LOMEM:{
            adopt_native_limits_once();int v=(int)val_num(expr(&c));if(expr_err)break;uint32_t pe=program_end_addr();
            if(v<0||v>65535||(uint32_t)(uint16_t)v<pe||(uint16_t)v>=virtual_himem){expr_err=AS_ERR_NOMEM;break;}
            virtual_lomem=(uint16_t)v;virtual_lomem_explicit=true;as_runtime_clear();
            {uint8_t b[2]={(uint8_t)v,(uint8_t)((uint16_t)v>>8)};mb_out_emit_mem_write(0x0069u,b,2);}break;
        }
        case TOK_PRNUM:{
            int n=(int)val_num(expr(&c));if(expr_err)break;
            if(n<0||n>7){expr_err=AS_ERR_RANGE;break;}
            /* Slot 6 is the standard disk boot slot. Unlike a printer,
               its boot ROM does not return to the accelerator mailbox. */
            if(n==6 && board_current_slot()!=6){
                spaces(&c);if(c.p!=c.end){expr_err=AS_ERR_SYNTAX;break;}
                as_cmd_boot_slot6();native_exit_pending=true;run_active=false;cont_valid=false;
                return AS_OK;
            }
            if(!as_io_select_output((uint8_t)n))expr_err=AS_ERR_IO;break;
        }
        case TOK_INNUM:{int n=(int)val_num(expr(&c));if(n<0||n>7){expr_err=AS_ERR_RANGE;break;}if(!as_io_select_input((uint8_t)n))expr_err=AS_ERR_IO;break;}
        case TOK_INPUT: input_stmt(&c);break;
        case TOK_GET:{Ref r=ref_parse(&c,true);if(expr_err)break;display_flush_all();as_io_flush();uint8_t k=as_io_getc();char s[2]={(char)k,0};Val v=r.is_string?strn(s,1):num(isdigit(k)?k-'0':0);ref_set(&r,v);break;}
        case TOK_DIM: return dim_stmt(&c);
        case TOK_READ: read_stmt(&c);break;
        case TOK_RESTORE:{data_line=0;data_pos=0;spaces(&c);if(c.p<c.end){uint16_t n=(uint16_t)val_num(expr(&c));int i=as_program_find_ge(n);data_line=i<0?as_program_count():(uint16_t)i;}break;}
        case TOK_AMP:{
            uint16_t ln=0xFFFFu;if(!immediate&&pc.line>=0&&pc.line<(int)as_program_count()){const AsProgramLine*l=as_program_line((uint16_t)pc.line);if(l)ln=l->number;}
            uint16_t n=(uint16_t)(c.end-c.p);if(n>240u){expr_err=AS_ERR_RANGE;break;}display_flush_all();as_io_flush();
            if(!mb_out_amp(ln,c.p,(uint8_t)n))expr_err=AS_ERR_IO;shape_cache_invalidate();break;
        }
        case TOK_DEF:{
            if(!take(&c,TOK_FN)){expr_err=AS_ERR_SYNTAX;break;}char fnn[3],argn[3];bool ss,si;var_name(&c,fnn,&ss,&si);if(ss||si||expr_err){expr_err=AS_ERR_SYNTAX;break;}if(!take(&c,'(')){expr_err=AS_ERR_SYNTAX;break;}var_name(&c,argn,&ss,&si);if(ss||si||!take(&c,')')||!take(&c,TOK_EQ)){expr_err=AS_ERR_SYNTAX;break;}DefFn*f=find_fn(fnn,true);if(!f){expr_err=AS_ERR_NOMEM;break;}memcpy(f->arg,argn,3);uint16_t n=(uint16_t)(c.end-c.p);if(n>FN_EXPR_MAX){expr_err=AS_ERR_NOMEM;break;}memcpy(f->code,c.p,n);f->len=n;break;
        }
        case TOK_POKE: return poke_stmt(&c);
        case TOK_CALL:{
            uint16_t ad=(uint16_t)(int)val_num(expr(&c));
            if(ad==0xFF69u){if(expr_err)break;as_cmd_monitor();native_exit_pending=true;run_active=false;cont_valid=false;return AS_OK;}
            else if(ad==0xFFFFu){
                /* R24.28 accelerator extension: CALL -1 generates sound via
                   queued Apple-local $C030 waveform streams. R24.25 used a dynamic
                   native JSR to $0300; under sustained game traffic that could
                   corrupt the Apple return path and drop into Monitor. */
                as_io_flush();
                accel_sound_play(accel_sound_param[0],accel_sound_param[1],accel_sound_param[2]);
            }
            else if(ad==0xFFFEu){
                /* CALL -2: commit an explicit display transaction and release
                   any CALL -3 timed-flush hold. */
                display_frame_hold=false;
                display_flush_all();
                as_io_flush();
            }
            else if(ad==0xFFFDu){
                /* R24.31: CALL -3 begins an atomic display transaction.
                   Shadow drawing continues normally, but the periodic 60 Hz
                   flush cannot expose a half-erased/half-redrawn sprite. */
                display_frame_hold=true;
            }
            else if(ad==0xFFFCu){
                /* R24.31: CALL -4 ends the transaction without forcing a
                   synchronous frame commit.  The normal periodic flush will
                   publish the complete frame when due. */
                display_frame_hold=false;
            }
            else {
                /* Arbitrary native machine code can read/write Apple RAM and
                   depend on monitor cursor/window zero page.  Commit every
                   accelerated shadow first, export the current text state,
                   call it, then lazily re-import video RAM on next access. */
                display_flush_all();
                as_io_flush();
                text_console_prepare_native_call();
                lores_prepare_native_call();
                compat_native_call(ad);
                lores_finish_native_call();
                text_console_finish_native_call();
                hgr_invalidate();
                shape_cache_invalidate();
            }
            break;
        }
        case TOK_WAIT:{
            uint16_t ad=(uint16_t)(int)val_num(expr(&c));if(!take(&c,',')){expr_err=AS_ERR_SYNTAX;break;}uint8_t mask=(uint8_t)(int)val_num(expr(&c));uint8_t xo=0;if(take(&c,','))xo=(uint8_t)(int)val_num(expr(&c));
            display_flush_all();
            while ((((uint8_t)(mb_out_mem_read(ad)^xo))&mask)==0) { tight_loop_contents(); }
            break;
        }
        case TOK_TRACE: trace_on=true;break;
        case TOK_NOTRACE: trace_on=false;break;
        case TOK_ONERR:{if(!take(&c,TOK_GOTO)){expr_err=AS_ERR_SYNTAX;break;}onerr_line=(uint16_t)val_num(expr(&c));onerr_enabled=true;in_error=false;break;}
        case TOK_RESUME:{if(!resume_valid){expr_err=AS_ERR_UNDEF;break;}pc=resume_pc;pc_changed=true;in_error=false;break;}
        case TOK_LOAD:{
            char path[96];if(!filename_from_cur(&c,path,sizeof path)){expr_err=AS_ERR_SYNTAX;break;}
            display_flush_all();{bool ok=as_prodos_load(path);(void)as_native_export_program();if(!ok){expr_err=AS_ERR_IO;break;}}as_runtime_clear();if(!immediate)run_active=false;break;
        }
        case TOK_SAVE:{
            char path[96];if(!filename_from_cur(&c,path,sizeof path)){expr_err=AS_ERR_SYNTAX;break;}
            display_flush_all();{bool ok=as_prodos_save(path);(void)as_native_export_program();if(!ok)expr_err=AS_ERR_IO;}break;
        }
        case TOK_CLEAR: as_runtime_clear();break;
        case TOK_NEW: as_program_new();as_runtime_clear();break;
        case TOK_DEL:{uint16_t a,b;if(!line_literal(&c,&a)){expr_err=AS_ERR_SYNTAX;break;}b=a;if(take(&c,TOK_MINUS)){if(!line_literal(&c,&b))b=65535;}as_program_delete_range(a,b);break;}
        case TOK_LIST:{uint16_t a=0,b=65535;spaces(&c);if(c.p<c.end){if(!line_literal(&c,&a)){expr_err=AS_ERR_SYNTAX;break;}b=a;if(take(&c,TOK_MINUS)){if(!line_literal(&c,&b))b=65535;}}as_program_list(a,b);break;}
        case TOK_RUN:{
            spaces(&c);
            /* R24.37: Applesoft RUN is a fresh execution.  END leaves arrays
               and variables intact for immediate-mode inspection, but a later
               RUN must CLEAR them before line 1 executes.  Without this, a
               second RUN of a program containing DIM raises ILLEGAL QUANTITY. */
            if(c.p>=c.end){as_runtime_clear();return as_runtime_run(0);}
            if(isdigit(*c.p)||*c.p=='.'||*c.p==TOK_PLUS||*c.p==TOK_MINUS){
                uint16_t n=(uint16_t)val_num(expr(&c));
                if(expr_err)break;
                as_runtime_clear();
                return as_runtime_run(n);
            }
            char path[96];if(!filename_from_cur(&c,path,sizeof path)){expr_err=AS_ERR_SYNTAX;break;}
            display_flush_all();{bool ok=as_prodos_load(path);(void)as_native_export_program();if(!ok){expr_err=AS_ERR_IO;break;}}as_runtime_clear();
            if(!as_persist_save()){expr_err=AS_ERR_IO;break;}return as_runtime_run(0);
        }
        case TOK_END: cont_valid=false;run_active=false;break;
        case TOK_STOP:{
            if(!immediate){const AsProgramLine*l=as_program_line(pc.line);
                next_pc(pc,stmt_end(l->data,pc.pos,l->len),l->len,&cont_pc);cont_valid=true;}
            run_active=false;return AS_ERR_BREAK;
        }
        case TOK_CONT: if(immediate)return runtime_continue();else{expr_err=AS_ERR_UNSUPPORTED;break;}
        case TOK_GOTO:{uint16_t n=(uint16_t)val_num(expr(&c));if(immediate)return as_runtime_run(n);jump_line(n);break;}
        case TOK_GOSUB:{
            uint16_t n=(uint16_t)val_num(expr(&c));if(immediate){expr_err=AS_ERR_UNSUPPORTED;break;}if(gs_top>=GS_MAX){expr_err=AS_ERR_STACK;break;}const AsProgramLine*l=as_program_line(pc.line);uint16_t se=stmt_end(l->data,pc.pos,l->len);Pc nx;next_pc(pc,se,l->len,&nx);gs[gs_top++].ret=nx;jump_line(n);break;
        }
        case TOK_RETURN: if(gs_top<=0)expr_err=AS_ERR_RETURN;else{pc=gs[--gs_top].ret;pc_changed=true;}break;
        case TOK_POP: if(gs_top>0)--gs_top;else expr_err=AS_ERR_RETURN;break;
        case TOK_FOR:{
            if(immediate){expr_err=AS_ERR_UNSUPPORTED;break;}char n[3];bool s,in;var_name(&c,n,&s,&in);if(s||in){expr_err=AS_ERR_TYPE;break;}Var*v=get_var(n,false,false,true);if(!take(&c,TOK_EQ)){expr_err=AS_ERR_SYNTAX;break;}Val st=expr(&c);if(!take(&c,TOK_TO)){expr_err=AS_ERR_SYNTAX;break;}Val lim=expr(&c);double step=1;if(take(&c,TOK_STEP))step=val_num(expr(&c));if(expr_err)break;v->n=val_num(st);if(fs_top>=FOR_MAX){expr_err=AS_ERR_STACK;break;}const AsProgramLine*l=as_program_line(pc.line);uint16_t se=stmt_end(l->data,pc.pos,l->len);Pc nx;next_pc(pc,se,l->len,&nx);ForFrame*f=&fs[fs_top++];memcpy(f->name,n,3);f->is_string=false;f->limit=val_num(lim);f->step=step;f->resume=nx;break;
        }
        case TOK_NEXT:{
            if(immediate){expr_err=AS_ERR_UNSUPPORTED;break;}
            bool more=true;
            while(more){
                char n[3]={0};bool s=false,in=false;spaces(&c);if(c.p<c.end&&isalpha(*c.p))var_name(&c,n,&s,&in);if(in){expr_err=AS_ERR_NEXT;break;}
                int k=fs_top-1;if(n[0])while(k>=0&&!same_name(fs[k].name,n))k--;if(k<0){expr_err=AS_ERR_NEXT;break;}
                fs_top=k+1;Var*v=get_var(fs[k].name,false,false,true);v->n+=fs[k].step;bool go=fs[k].step>=0?v->n<=fs[k].limit:v->n>=fs[k].limit;
                if(go){pc=fs[k].resume;pc_changed=true;break;}
                fs_top=k;more=take(&c,',');
            }
            break;
        }
        case TOK_IF:{
            Val cond=expr(&c);if(expr_err)break;
            bool direct_goto=false;
            if(take(&c,TOK_THEN)) direct_goto=false;
            else if(take(&c,TOK_GOTO)) direct_goto=true;
            else {expr_err=AS_ERR_SYNTAX;break;}
            if(val_num(cond)==0){if(!immediate){pc.line++;pc.pos=0;pc_changed=true;}break;}
            spaces(&c);
            if(direct_goto){
                if(c.p>=c.end){expr_err=AS_ERR_SYNTAX;break;}
                uint16_t n=(uint16_t)val_num(expr(&c));if(expr_err)break;
                if(immediate)return as_runtime_run(n);jump_line(n);
            }else if(c.p<c.end&&isdigit(*c.p)){
                uint16_t n=(uint16_t)val_num(expr(&c));if(immediate)return as_runtime_run(n);jump_line(n);
            }else if(c.p<c.end){AsError e=exec_segment(c.p,0,(uint16_t)(c.end-c.p),immediate);if(e)return e;}
            break;
        }
        case TOK_ON:{
            int sel=(int)val_num(expr(&c));bool sub;if(take(&c,TOK_GOTO))sub=false;else if(take(&c,TOK_GOSUB))sub=true;else{expr_err=AS_ERR_SYNTAX;break;}int idx=1;uint16_t dest=0;while(c.p<c.end){uint16_t n=(uint16_t)val_num(expr(&c));if(idx++==sel){dest=n;break;}if(!take(&c,','))break;}if(dest){if(sub){if(immediate){expr_err=AS_ERR_UNSUPPORTED;break;}if(gs_top>=GS_MAX){expr_err=AS_ERR_STACK;break;}const AsProgramLine*l=as_program_line(pc.line);uint16_t se=stmt_end(l->data,pc.pos,l->len);Pc nx;next_pc(pc,se,l->len,&nx);gs[gs_top++].ret=nx;}if(immediate)return as_runtime_run(dest);jump_line(dest);}break;
        }
        default: expr_err=AS_ERR_UNSUPPORTED;break;
    }
    if(immediate&&!native_exit_pending){as_io_flush();display_flush_all();}
    return expr_err;
}

void as_runtime_clear(void){dos_print_reset();memset(vars,0,sizeof vars);memset(fns,0,sizeof fns);free_arrays();gs_top=fs_top=0;data_line=data_pos=0;hplot_have_last=false;onerr_enabled=in_error=resume_valid=false;onerr_line=0;cont_valid=false;shape_cache_invalidate();}
void as_runtime_init(void){native_exit_pending=false;memset(arrays,0,sizeof arrays);virtual_himem=0xC000u;virtual_txttab=0x0801u;virtual_lomem=0;virtual_lomem_explicit=false;virtual_limits_adopted=false;as_runtime_clear();hgr_init();lores_init();as_io_init();shape_scale=1;shape_rotation=0;trace_on=false;display_frame_hold=false;last_video_flush_us=time_us_64();}

AsError as_runtime_run(uint16_t start){
    /* RUN takes ownership of the screen from the immediate-mode prompt.
       Remove any physical flashing cursor before BASIC changes video/window
       state so it cannot survive as a ghost at an old prompt location. */
    text_console_cursor_hide();
    dos_print_reset();expr_err=AS_OK;gs_top=fs_top=0;data_line=data_pos=0;cont_valid=false;
    int first=start?as_program_find_ge(start):(as_program_count()?0:-1);if(first<0)return AS_OK;
    pc.line=first;pc.pos=0;run_active=true;last_video_flush_us=time_us_64();return run_loop();
}

static AsError runtime_continue(void){
    if(!cont_valid)return AS_ERR_UNDEF;
    expr_err=AS_OK;pc=cont_pc;cont_valid=false;run_active=true;return run_loop();
}

/* A BREAK is not an ONERR-trappable runtime error. The normal prompt
   follows the diagnostic; END and natural exhaustion remain silent. */
static void report_break(bool in_program,uint16_t line){
    char message[32];
    if(in_program)snprintf(message,sizeof message,"\rBREAK IN %u\r",(unsigned)line);
    else snprintf(message,sizeof message,"\rBREAK\r");
    as_io_puts(message);as_io_flush();display_flush_all();
}

static AsError run_loop(void){
    while(run_active&&pc.line>=0&&pc.line<(int)as_program_count()){
        uint8_t break_key;
        if (mb_key_peek(&break_key) && break_key == 0x03) {
            (void)mb_key_get(&break_key);cont_pc=pc;cont_valid=true;run_active=false;
            dos_print_reset();report_break(true,as_program_line((uint16_t)pc.line)->number);return AS_OK;
        }
        const AsProgramLine*l=as_program_line((uint16_t)pc.line);
        if(trace_on && pc.pos==0){char tb[16];snprintf(tb,sizeof tb,"#%u ",l->number);as_io_puts(tb);as_io_flush();display_flush_all();}
        while(pc.pos<l->len&&(l->data[pc.pos]==' '||l->data[pc.pos]==':')) pc.pos++;
        if(pc.pos>=l->len){pc.line++;pc.pos=0;continue;}
        uint16_t se=stmt_end(l->data,pc.pos,l->len);
        /* Applesoft RESUME retries the offending statement, not the next
           statement. Capture its exact position before execution can alter pc. */
        Pc failed_pc=pc;
        pc_changed=false;
        AsError e=exec_segment(l->data,pc.pos,se,false);
        if(native_exit_pending){dos_print_reset();return AS_OK;}
        if(!e&&dos_print_ready){
            bool replaced,start_run;
            e=dos_print_dispatch(&replaced,&start_run);
            if(replaced){
                if(e){as_io_flush();display_flush_all();return e;}
                if(!start_run)break;
                /* RUN from a menu replaces it, without nesting run_loop. */
                pc.line=0;pc.pos=0;expr_err=AS_OK;run_active=true;
                last_video_flush_us=time_us_64();continue;
            }
        }
        if(e)dos_print_reset();
        if(e==AS_ERR_BREAK){
            /* STOP has already recorded its continuation. An interrupted
               INPUT is not safe to continue with a partially read value. */
            if(run_active)cont_valid=false;
            run_active=false;report_break(true,l->number);return AS_OK;
        }
        if(e){
            if(onerr_enabled && !in_error){
                resume_pc=failed_pc;resume_valid=true;in_error=true;
                expr_err=AS_OK;jump_line(onerr_line);
                if(expr_err){run_active=false;as_io_flush();display_flush_all();return e;}
                continue;
            }
            run_active=false;as_io_flush();display_flush_all();return e;
        }
        if(!run_active)break;
        if(trace_on) display_flush_all(); else display_flush_if_due();
        if(!pc_changed){Pc nx;next_pc(pc,se,l->len,&nx);pc=nx;}
    }
    dos_print_reset();as_io_flush();display_flush_all();return AS_OK;
}

AsError as_runtime_immediate(const uint8_t*code,uint16_t len){
    dos_print_reset();expr_err=AS_OK;uint16_t p=0;
    while(p<len){
        while(p<len&&(code[p]==' '||code[p]==':'))p++;
        if(p>=len)break;
        uint16_t e=stmt_end(code,p,len);AsError x=exec_segment(code,p,e,true);
        if(native_exit_pending){dos_print_reset();return AS_OK;}
        if(!x&&dos_print_ready){
            bool replaced,start_run;
            x=dos_print_dispatch(&replaced,&start_run);
            if(replaced)return x?x:(start_run?as_runtime_run(0):AS_OK);
        }
        if(x==AS_ERR_BREAK){dos_print_reset();report_break(false,0);return AS_OK;}
        if(x){dos_print_reset();return x;}
        p=e<len?e+1:e;
    }
    dos_print_reset();return expr_err;
}

bool as_runtime_take_native_exit(void){bool pending=native_exit_pending;native_exit_pending=false;return pending;}

uint16_t as_runtime_himem(void){return virtual_himem;}
uint16_t as_runtime_lomem(void){uint32_t pe=program_end_addr();return (uint16_t)((virtual_lomem_explicit&&virtual_lomem>pe)?virtual_lomem:pe);}
int16_t as_runtime_fre(void){return applesoft_free_value();}

/* Adopt the real AppleSoft memory limits at session entry.  This keeps FRE(),
   HIMEM: and LOMEM: compatible with DOS/ProDOS reservations instead of
   using a fixed $0801 program base or assuming all RAM through $BFFF is free.  Values
   written by the accelerated HIMEM:/LOMEM: commands are mirrored into these
   native pointers, so a NATIVE -> PR#n round trip preserves them as well. */
void as_runtime_adopt_native_memory(void){
    /* This explicit adoption path is used only when sync has accepted the
       native program. Lazy FRE() adoption deliberately does not change
       TXTTAB, so an empty $0801 native image cannot erase a persisted $4001
       program-base choice. */
    uint8_t b[2];
    if(mb_out_mem_read_block(0x0067u,b,2)){
        uint16_t t=(uint16_t)(b[0]|((uint16_t)b[1]<<8));
        if(t>=0x0300u&&t<0xC000u)as_runtime_set_program_base(t);
    }
    virtual_limits_adopted=false;
    adopt_native_limits_once();
}

uint16_t as_runtime_program_base(void){return virtual_txttab;}

void as_runtime_set_program_base(uint16_t base){
    if(base<0x0300u||base>=0xC000u)return;
    virtual_txttab=base;
    virtual_limits_adopted=false;
    /* A LOMEM gap belongs to a particular program layout. If relocation puts
       the program past that gap, fall back to the new program end. */
    uint32_t pe=program_end_addr();
    if(virtual_lomem_explicit&&(uint32_t)virtual_lomem<pe){
        virtual_lomem=0;
        virtual_lomem_explicit=false;
    }
}

const char *as_error_text(AsError e){switch(e){case AS_OK:return "";case AS_ERR_SYNTAX:return "SYNTAX";case AS_ERR_TYPE:return "TYPE MISMATCH";case AS_ERR_RANGE:return "ILLEGAL QUANTITY";case AS_ERR_UNDEF:return "UNDEF'D STATEMENT";case AS_ERR_NOMEM:return "OUT OF MEMORY";case AS_ERR_STACK:return "OUT OF MEMORY";case AS_ERR_NEXT:return "NEXT WITHOUT FOR";case AS_ERR_RETURN:return "RETURN WITHOUT GOSUB";case AS_ERR_DATA:return "OUT OF DATA";case AS_ERR_BREAK:return "BREAK";case AS_ERR_IO:return "I/O";default:return "NOT IMPLEMENTED";}}
