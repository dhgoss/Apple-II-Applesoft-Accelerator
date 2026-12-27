#include "applesoft/basic.h"
#include "applesoft/tokenizer.h"
#include "applesoft/program.h"
#include "applesoft/runtime.h"
#include "applesoft/persistence.h"
#include "applesoft/prodos.h"
#include "applesoft/native_transfer.h"
#include "display/text_console.h"
#include "applesoft/io.h"
#include "applesoft/benchmark.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void report(AsError e){
    if(e==AS_OK)return;
    as_io_putc(7); /* Native BEL, only for errors that escape ONERR. */
    as_io_putc('?');
    as_io_puts(as_error_text(e));
    if(e==AS_ERR_IO){
        char b[48];
        uint8_t pe=as_prodos_last_error();
        snprintf(b,sizeof b," $%02X %s",pe,as_prodos_error_text(pe));
        as_io_puts(b);
    }
    as_io_puts(" ERROR\r");
    as_io_flush();
}

void applesoft_init(void){as_program_new();as_runtime_init();(void)as_persist_load();}

static const char *skipsp(const char *p){while(*p==' ')p++;return p;}
static bool ciword(const char *s,const char *w,const char **rest){
    const char *p=s,*q=w;while(*q&&*p&&toupper((unsigned char)*p)==*q){p++;q++;}
    if(*q)return false;
    if(*p && !isspace((unsigned char)*p))return false;
    if(rest)*rest=skipsp(p);return true;
}

static bool split_two_args(const char *src, char *a, size_t acap, char *b, size_t bcap) {
    while (*src && isspace((unsigned char)*src)) ++src;
    if (!*src) return false;
    const char *sep = strchr(src, ',');
    if (!sep) {
        sep = src;
        while (*sep && !isspace((unsigned char)*sep)) ++sep;
        while (*sep && isspace((unsigned char)*sep)) ++sep;
        if (!*sep) return false;
        const char *first_end = sep;
        while (first_end > src && isspace((unsigned char)first_end[-1])) --first_end;
        size_t an = (size_t)(first_end - src);
        size_t bn = strlen(sep);
        while (bn && isspace((unsigned char)sep[bn-1])) --bn;
        if (!an || !bn || an >= acap || bn >= bcap) return false;
        memcpy(a, src, an); a[an]=0; memcpy(b, sep, bn); b[bn]=0; return true;
    }
    const char *ae = sep;
    while (ae > src && isspace((unsigned char)ae[-1])) --ae;
    const char *bs = sep + 1; while (*bs && isspace((unsigned char)*bs)) ++bs;
    size_t an=(size_t)(ae-src), bn=strlen(bs); while (bn && isspace((unsigned char)bs[bn-1])) --bn;
    if(!an||!bn||an>=acap||bn>=bcap)return false;
    memcpy(a,src,an);a[an]=0;memcpy(b,bs,bn);b[bn]=0;return true;
}

static bool direct_disk_command(const char *line){
    const char *arg;
    if(ciword(line,"PREFIX",&arg)){
        bool ok;
        if(!*arg){
            char prefix[66];
            ok=as_prodos_prefix_get(prefix,sizeof prefix);
            if(ok){as_io_puts(prefix[0]?prefix:"(NO PREFIX)");as_io_putc('\r');as_io_flush();}
        }else ok=as_prodos_prefix_set(arg);
        if(!ok)report(AS_ERR_IO);
        return true;
    }
    if(ciword(line,"DELETE",&arg)){
        if(!*arg){report(AS_ERR_SYNTAX);return true;}
        if(!as_prodos_delete(arg))report(AS_ERR_IO);
        return true;
    }
    if(ciword(line,"RENAME",&arg)){
        char oldp[96],newp[96];
        if(!split_two_args(arg,oldp,sizeof oldp,newp,sizeof newp)){report(AS_ERR_SYNTAX);return true;}
        if(!as_prodos_rename(oldp,newp))report(AS_ERR_IO);
        return true;
    }
    if(ciword(line,"LOCK",&arg)){
        if(!*arg){report(AS_ERR_SYNTAX);return true;}
        if(!as_prodos_lock(arg,true))report(AS_ERR_IO);
        return true;
    }
    if(ciword(line,"UNLOCK",&arg)){
        if(!*arg){report(AS_ERR_SYNTAX);return true;}
        if(!as_prodos_lock(arg,false))report(AS_ERR_IO);
        return true;
    }
    if(ciword(line,"CREATE",&arg)){
        if(!*arg){report(AS_ERR_SYNTAX);return true;}
        char path[96],type[16]={0};
        const char *comma=strchr(arg,',');
        if(comma){
            size_t n=(size_t)(comma-arg);while(n&&isspace((unsigned char)arg[n-1]))--n;
            if(!n||n>=sizeof path){report(AS_ERR_SYNTAX);return true;}
            memcpy(path,arg,n);path[n]=0;
            const char *t=comma+1;while(*t&&isspace((unsigned char)*t))++t;
            strncpy(type,t,sizeof type-1);type[sizeof type-1]=0;
        }else{
            strncpy(path,arg,sizeof path-1);path[sizeof path-1]=0;
        }
        if(!as_prodos_create(path,type))report(AS_ERR_IO);
        return true;
    }
    if(ciword(line,"LOAD",&arg)){
        if(!*arg){report(AS_ERR_SYNTAX);return true;}
        bool ok=as_prodos_load(arg);(void)as_native_export_program();
        if(!ok){report(AS_ERR_IO);return true;}
        as_runtime_clear();return true;
    }
    if(ciword(line,"SAVE",&arg)){
        if(!*arg){report(AS_ERR_SYNTAX);return true;}
        bool ok=as_prodos_save(arg);(void)as_native_export_program();
        if(!ok)report(AS_ERR_IO);
        return true;
    }
    if(ciword(line,"RUN",&arg) && *arg && !isdigit((unsigned char)*arg)){
        bool ok=as_prodos_load(arg);(void)as_native_export_program();
        if(!ok){report(AS_ERR_IO);return true;}
        as_runtime_clear();
        /* RUN file may never return; persist the freshly loaded program first. */
        if(!as_persist_save()){as_io_putc(7);as_io_puts("?AUTOSAVE ERROR\r");as_io_flush();}
        report(as_runtime_run(0));return true;
    }
    return false;
}

/* All help pages fit a 40-column, 24-row Apple II screen.  No prompt
   waits or program edits; HELP is an immediate-mode command only. */
static void show_help(const char *topic){
    char key[16];
    size_t n=strlen(topic);
    while(n && isspace((unsigned char)topic[n-1])) --n;
    if(n>=sizeof key) n=sizeof key-1;
    memcpy(key,topic,n);key[n]=0;
    if(!*key){
        as_io_puts("\rAPPLESOFT ACCELERATOR R24.43.8\r"
                   "---------------------------------------\r"
                   "TYPE A COMMAND AND PRESS RETURN.\r"
                   "\rQUICK START\r"
                   "  10 PRINT \"HELLO\"  - ADD A LINE\r"
                   "  RUN              - RUN PROGRAM\r"
                   "  LIST             - SHOW PROGRAM\r"
                   "  CTRL-C           - STOP RUN/LIST\r"
                   "\rHELP TOPICS\r"
                   "  HELP BASIC       - EDIT AND RUN\r"
                   "  HELP DISK        - FILE COMMANDS\r"
                   "  HELP MODE        - ACCEL/NATIVE\r"
                   "\r  BENCH            - SPEED TEST\r"
                   "  VERSION          - FIRMWARE VERSION\r"
                   "\rINVERSE > CURSOR = ACCELERATOR MODE\r");
    }else if(!strcasecmp(key,"BASIC")){
        as_io_puts("\rHELP: BASIC PROGRAMS\r"
                   "---------------------------------------\r"
                   "10 PRINT \"HELLO\"  ADD/REPLACE LINE 10\r"
                   "10               DELETE LINE 10\r"
                   "LIST             SHOW ALL LINES\r"
                   "LIST 10-50       SHOW LINE RANGE\r"
                   "DEL 10-50        DELETE LINE RANGE\r"
                   "RUN              START PROGRAM\r"
                   "RUN 100          START AT LINE 100\r"
                   "CONT             CONTINUE AFTER STOP\r"
                   "CTRL-C           BREAK EXECUTION\r"
                   "CTRL-S           PAUSE LISTING\r"
                   "CTRL-Q           RESUME LISTING\r"
                   "CLEAR            CLEAR VARIABLES\r"
                   "NEW              ERASE PROGRAM\r"
                   "\rPROGRAM EDITS AUTOSAVE TO PICO FLASH.\r"
                   "SAVE NAME FOR A SEPARATE DISK COPY.\r"
                   "TYPE HELP FOR OTHER TOPICS.\r");
    }else if(!strcasecmp(key,"DISK")){
        as_io_puts("\rHELP: DISK FILES (PRODOS)\r"
                   "---------------------------------------\r"
                   "CATALOG          LIST DISK FILES\r"
                   "PREFIX           SHOW CURRENT PATH\r"
                   "PREFIX /DISK     SET CURRENT PATH\r"
                   "LOAD GAME        LOAD BASIC PROGRAM\r"
                   "SAVE GAME        SAVE BASIC PROGRAM\r"
                   "RUN GAME         LOAD AND RUN GAME\r"
                   "DELETE GAME      DELETE FILE\r"
                   "RENAME OLD,NEW   RENAME FILE\r"
                   "LOCK GAME        WRITE PROTECT\r"
                   "UNLOCK GAME      REMOVE PROTECTION\r"
                   "CREATE NAME,BAS  CREATE BASIC FILE\r"
                   "\rBLOAD, BRUN, BSAVE, EXEC AND SOME\r"
                   "OTHER DOS COMMANDS SWITCH TO NATIVE.\r"
                   "PR#6             BOOT SLOT 6 DISK\r"
                   "TYPE HELP MODE FOR MORE INFORMATION.\r");
    }else if(!strcasecmp(key,"MODE")){
        as_io_puts("\rHELP: ACCELERATOR AND NATIVE MODE\r"
                   "---------------------------------------\r"
                   "INVERSE > CURSOR = ACCELERATOR MODE\r"
                   "NATIVE           RETURN TO ROM BASIC\r"
                   "IMPORT           COPY NATIVE TO ACCEL\r"
                   "EXPORT           COPY ACCEL TO NATIVE\r"
                   "MONITOR          ENTER 6502 MONITOR\r"
                   "PR#6             BOOT SLOT 6 DISK\r"
                   "PR#7             ENTER ACCEL (SLOT 7)\r"
                   "                 USE YOUR CARD'S SLOT\r"
                   "BENCH            RUN SPEED BENCHMARK\r"
                   "VERSION          SHOW FIRMWARE VERSION\r"
                   "\rIMPORT/EXPORT REPLACE THE DESTINATION.\r"
                   "SAVE IMPORTANT PROGRAMS BEFORE SYNC.\r"
                   "TYPE HELP FOR OTHER TOPICS.\r");
    }else{
        as_io_puts("HELP TOPICS: BASIC, DISK, MODE\r"
                   "EXAMPLE: HELP DISK\r");
    }
    as_io_flush();
}

void applesoft_submit_ascii(const char *line){
    while(*line==' ')line++;
    if(!*line)return;
    const char *topic;
    if(ciword(line,"HELP",&topic)){
        show_help(topic);
        return;
    }
    if(!strcasecmp(line,"VERSION") || !strcasecmp(line,"VER")){
        as_io_puts("APPLESOFT ACCELERATOR R24.43.8\r");
        as_io_flush();
        return;
    }
    if(!strcasecmp(line,"BENCH")){as_benchmark_run();return;}
    if(direct_disk_command(line))return;
    const char *p=line;
    if(isdigit((unsigned char)*p)){
        char *e;long n=strtol(p,&e,10);if(n<0||n>63999){report(AS_ERR_SYNTAX);return;}while(*e==' ')e++;
        uint8_t tok[AS_MAX_LINE_BYTES];uint16_t len=0;
        if(*e&&!as_tokenize(e,tok,sizeof tok,&len)){report(AS_ERR_NOMEM);return;}
        if(!as_program_store((uint16_t)n,tok,*e?len:0)){report(AS_ERR_NOMEM);return;}
        /* Native Applesoft clears variables when a stored program line changes. */
        as_runtime_clear();
        return;
    }
    uint8_t tok[AS_MAX_LINE_BYTES];uint16_t len=0;
    if(!as_tokenize(line,tok,sizeof tok,&len)){report(AS_ERR_NOMEM);return;}
    report(as_runtime_immediate(tok,len));
}
