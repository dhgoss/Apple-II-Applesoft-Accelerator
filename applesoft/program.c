#include "applesoft/program.h"
#include "applesoft/tokenizer.h"
#include "applesoft/io.h"
#include <string.h>
#include <stdio.h>

static AsProgramLine lines[AS_MAX_LINES];
static uint16_t count;
static uint32_t generation;

void as_program_new(void) { count=0; generation++; }
uint32_t as_program_generation(void) { return generation; }

static uint32_t checksum_byte(uint32_t h, uint8_t b) {
    h ^= b;
    return h * 16777619u;
}

/* Stable checksum of the canonical tokenized program.  Line numbers and
   lengths are included so different line layouts cannot alias merely because
   their token bytes concatenate to the same stream. */
uint32_t as_program_checksum(void) {
    uint32_t h = 2166136261u;
    for (uint16_t i = 0; i < count; ++i) {
        const AsProgramLine *ln = &lines[i];
        h = checksum_byte(h, (uint8_t)ln->number);
        h = checksum_byte(h, (uint8_t)(ln->number >> 8));
        h = checksum_byte(h, (uint8_t)ln->len);
        h = checksum_byte(h, (uint8_t)(ln->len >> 8));
        for (uint16_t j = 0; j < ln->len; ++j) h = checksum_byte(h, ln->data[j]);
    }
    h = checksum_byte(h, (uint8_t)count);
    h = checksum_byte(h, (uint8_t)(count >> 8));
    return h;
}
uint16_t as_program_count(void) { return count; }
const AsProgramLine *as_program_line(uint16_t i) { return i<count ? &lines[i] : NULL; }

int as_program_find(uint16_t n) {
    int lo=0, hi=(int)count-1;
    while(lo<=hi){ int m=(lo+hi)>>1; if(lines[m].number==n)return m; if(lines[m].number<n)lo=m+1;else hi=m-1; }
    return -1;
}
int as_program_find_ge(uint16_t n) {
    int lo=0, hi=(int)count;
    while(lo<hi){ int m=(lo+hi)>>1; if(lines[m].number<n)lo=m+1;else hi=m; }
    return lo<(int)count?lo:-1;
}

bool as_program_store(uint16_t number,const uint8_t*data,uint16_t len){
    if(len>AS_MAX_LINE_BYTES)return false;
    int pos=as_program_find_ge(number);
    if(pos<0)pos=count;
    if(pos<(int)count && lines[pos].number==number){
        if(len==0){ memmove(&lines[pos],&lines[pos+1],(count-pos-1u)*sizeof(lines[0])); --count; generation++; return true; }
    } else {
        if(len==0)return true;
        if(count>=AS_MAX_LINES)return false;
        memmove(&lines[pos+1],&lines[pos],(count-pos)*sizeof(lines[0])); ++count;
    }
    lines[pos].number=number; lines[pos].len=len; memcpy(lines[pos].data,data,len); generation++; return true;
}

/* R24.37 LIST formatter.
 *
 * Native tokenized programs can contain very long DATA lines.  Dumping them
 * as a single character stream makes several physical 40-column rows look
 * like one mashed block.  Wrap screen LIST output at a useful delimiter and
 * indent continuation rows to the first statement column.  This is display
 * formatting only; the stored tokenized program is never changed. */
static bool list_emit_physical_row(const char *s, size_t n) {
    if (n) as_io_write((const uint8_t *)s, n);
    as_io_putc('\r');
    as_io_flush();
    return as_io_list_continue();
}

static bool list_emit_wrapped(uint16_t number, const char *text) {
    char prefix[16];
    int pn = snprintf(prefix, sizeof prefix, "%u ", number);
    if (pn < 0) pn = 0;
    size_t plen = (size_t)pn;

    /* Printers/redirected output keep the canonical one-program-line form. */
    if (as_io_output_device() != 0u) {
        as_io_puts(prefix);
        as_io_puts(text);
        as_io_putc('\r');
        as_io_flush();
        return as_io_list_continue();
    }

    const size_t width = 40u;
    const char *p = text;
    bool first = true;

    do {
        size_t indent = first ? plen : plen;
        if (first) as_io_puts(prefix);
        else for (size_t i=0;i<indent;i++) as_io_putc(' ');

        size_t avail = width > indent ? width - indent : 1u;
        size_t rem = strlen(p);
        if (rem <= avail) {
            if (!list_emit_physical_row(p, rem)) return false;
            break;
        }

        /* Prefer a delimiter at/before the edge.  Include comma/colon on the
           previous row; split at (and discard) plain spaces. */
        size_t cut = avail;
        size_t best = 0;
        for (size_t i=1;i<=avail;i++) {
            char c=p[i-1];
            if(c==',' || c==':' || c==' ') best=i;
        }
        if (best >= 4u) cut=best;

        size_t emit_n=cut;
        while(emit_n && p[emit_n-1]==' ') emit_n--;
        if(!list_emit_physical_row(p,emit_n)) return false;

        p += cut;
        while(*p==' ') ++p;
        first=false;
    } while (*p);

    return true;
}

void as_program_list(uint16_t first,uint16_t last){
    char buf[512];
    for(uint16_t i=0;i<count;i++){
        if(lines[i].number<first||lines[i].number>last)continue;
        if(!as_io_list_continue()) break;
        as_detokenize(lines[i].data,lines[i].len,buf,sizeof buf);
        if(!list_emit_wrapped(lines[i].number,buf)) break;
    }
}

void as_program_delete_range(uint16_t first,uint16_t last){
    uint16_t old=count,w=0;for(uint16_t i=0;i<count;i++){if(lines[i].number>=first&&lines[i].number<=last)continue;if(w!=i)lines[w]=lines[i];w++;}count=w;if(count!=old)generation++;
}
