#include "applesoft/tokenizer.h"
#include "applesoft/tokens.h"
#include <ctype.h>
#include <string.h>

/* Ordered longest/specific first where prefixes overlap. */
typedef struct { const char *name; uint8_t tok; } Kw;
static const Kw kw[] = {
    {"HCOLOR=",TOK_HCOLOR},{"SCALE=",TOK_SCALE},{"SPEED=",TOK_SPEED},
    {"NOTRACE",TOK_NOTRACE},{"RESTORE",TOK_RESTORE},{"RETURN",TOK_RETURN},
    {"INVERSE",TOK_INVERSE},{"NORMAL",TOK_NORMAL},{"RECALL",TOK_RECALL},
    {"SHLOAD",TOK_SHLOAD},{"HPLOT",TOK_HPLOT},{"HLIN",TOK_HLIN},{"VLIN",TOK_VLIN},
    {"HGR2",TOK_HGR2},{"HCOLOR",TOK_HCOLOR},{"HIMEM:",TOK_HIMEM},{"LOMEM:",TOK_LOMEM},
    {"ONERR",TOK_ONERR},{"RESUME",TOK_RESUME},{"STORE",TOK_STORE},{"ROT=",TOK_ROT},
    {"RIGHT$",TOK_RIGHT},{"LEFT$",TOK_LEFT},{"MID$",TOK_MID},{"CHR$",TOK_CHR},{"STR$",TOK_STR},
    {"GOSUB",TOK_GOSUB},{"GOTO",TOK_GOTO},{"INPUT",TOK_INPUT},{"PRINT",TOK_PRINT},
    {"CLEAR",TOK_CLEAR},{"FLASH",TOK_FLASH},{"NOTRACE",TOK_NOTRACE},{"TRACE",TOK_TRACE},
    {"DRAW",TOK_DRAW},{"XDRAW",TOK_XDRAW},{"HTAB",TOK_HTAB},{"VTAB",TOK_VTAB},
    {"HOME",TOK_HOME},{"COLOR=",TOK_COLOR},{"SCRN(",TOK_SCRN},{"PEEK",TOK_PEEK},
    {"THEN",TOK_THEN},{"STEP",TOK_STEP},{"TAB(",TOK_TAB},{"SPC(",TOK_SPC},
    {"DATA",TOK_DATA},{"READ",TOK_READ},{"DEL",TOK_DEL},{"DIM",TOK_DIM},{"NEXT",TOK_NEXT},
    {"FOR",TOK_FOR},{"TEXT",TOK_TEXT},{"HGR",TOK_HGR},{"GR",TOK_GR},
    {"POKE",TOK_POKE},{"CALL",TOK_CALL},{"PLOT",TOK_PLOT},{"WAIT",TOK_WAIT},
    {"RUN",TOK_RUN},{"LIST",TOK_LIST},{"CONT",TOK_CONT},{"NEW",TOK_NEW},
    {"LOAD",TOK_LOAD},{"SAVE",TOK_SAVE},{"STOP",TOK_STOP},{"END",TOK_END},
    {"ON",TOK_ON},{"POP",TOK_POP},{"GET",TOK_GET},{"LET",TOK_LET},{"IF",TOK_IF},
    {"REM",TOK_REM},{"DEF",TOK_DEF},{"FN",TOK_FN},{"PR#",TOK_PRNUM},{"IN#",TOK_INNUM},
    {"FRE",TOK_FRE},{"PDL",TOK_PDL},{"POS",TOK_POS},{"SQR",TOK_SQR},{"RND",TOK_RND},
    {"LOG",TOK_LOG},{"EXP",TOK_EXP},{"COS",TOK_COS},{"SIN",TOK_SIN},{"TAN",TOK_TAN},
    {"ATN",TOK_ATN},{"LEN",TOK_LEN},{"VAL",TOK_VAL},{"ASC",TOK_ASC},
    {"SGN",TOK_SGN},{"INT",TOK_INT},{"ABS",TOK_ABS},{"USR",TOK_USR},
    {"AND",TOK_AND},{"NOT",TOK_NOT},{"OR",TOK_OR},{"TO",TOK_TO},{"AT",TOK_AT},
    {NULL,0}
};

static int ci_prefix(const char *s, const char *k) {
    while (*k) {
        if (!*s || toupper((unsigned char)*s) != *k) return 0;
        ++s; ++k;
    }
    return 1;
}

const char *as_token_name(uint8_t t) {
    switch(t) {
#define T(x,s) case x: return s
        T(TOK_END,"END"); T(TOK_FOR,"FOR"); T(TOK_NEXT,"NEXT"); T(TOK_DATA,"DATA");
        T(TOK_INPUT,"INPUT"); T(TOK_DEL,"DEL"); T(TOK_DIM,"DIM"); T(TOK_READ,"READ");
        T(TOK_GR,"GR"); T(TOK_TEXT,"TEXT"); T(TOK_PRNUM,"PR#"); T(TOK_INNUM,"IN#");
        T(TOK_CALL,"CALL"); T(TOK_PLOT,"PLOT"); T(TOK_HLIN,"HLIN"); T(TOK_VLIN,"VLIN");
        T(TOK_HGR2,"HGR2"); T(TOK_HGR,"HGR"); T(TOK_HCOLOR,"HCOLOR="); T(TOK_HPLOT,"HPLOT");
        T(TOK_DRAW,"DRAW"); T(TOK_XDRAW,"XDRAW"); T(TOK_HTAB,"HTAB"); T(TOK_HOME,"HOME");
        T(TOK_ROT,"ROT="); T(TOK_SCALE,"SCALE="); T(TOK_SHLOAD,"SHLOAD"); T(TOK_TRACE,"TRACE");
        T(TOK_NOTRACE,"NOTRACE"); T(TOK_NORMAL,"NORMAL"); T(TOK_INVERSE,"INVERSE"); T(TOK_FLASH,"FLASH");
        T(TOK_COLOR,"COLOR="); T(TOK_POP,"POP"); T(TOK_VTAB,"VTAB"); T(TOK_HIMEM,"HIMEM:");
        T(TOK_LOMEM,"LOMEM:"); T(TOK_ONERR,"ONERR"); T(TOK_RESUME,"RESUME"); T(TOK_RECALL,"RECALL");
        T(TOK_STORE,"STORE"); T(TOK_SPEED,"SPEED="); T(TOK_LET,"LET"); T(TOK_GOTO,"GOTO");
        T(TOK_RUN,"RUN"); T(TOK_IF,"IF"); T(TOK_RESTORE,"RESTORE"); T(TOK_AMP,"&");
        T(TOK_GOSUB,"GOSUB"); T(TOK_RETURN,"RETURN"); T(TOK_REM,"REM"); T(TOK_STOP,"STOP");
        T(TOK_ON,"ON"); T(TOK_WAIT,"WAIT"); T(TOK_LOAD,"LOAD"); T(TOK_SAVE,"SAVE");
        T(TOK_DEF,"DEF"); T(TOK_POKE,"POKE"); T(TOK_PRINT,"PRINT"); T(TOK_CONT,"CONT");
        T(TOK_LIST,"LIST"); T(TOK_CLEAR,"CLEAR"); T(TOK_GET,"GET"); T(TOK_NEW,"NEW");
        T(TOK_TAB,"TAB("); T(TOK_TO,"TO"); T(TOK_FN,"FN"); T(TOK_SPC,"SPC(");
        T(TOK_THEN,"THEN"); T(TOK_AT,"AT"); T(TOK_NOT,"NOT"); T(TOK_STEP,"STEP");
        T(TOK_PLUS,"+"); T(TOK_MINUS,"-"); T(TOK_MUL,"*"); T(TOK_DIV,"/"); T(TOK_POW,"^");
        T(TOK_AND,"AND"); T(TOK_OR,"OR"); T(TOK_GT,">"); T(TOK_EQ,"="); T(TOK_LT,"<");
        T(TOK_SGN,"SGN"); T(TOK_INT,"INT"); T(TOK_ABS,"ABS"); T(TOK_USR,"USR");
        T(TOK_FRE,"FRE"); T(TOK_SCRN,"SCRN("); T(TOK_PDL,"PDL"); T(TOK_POS,"POS");
        T(TOK_SQR,"SQR"); T(TOK_RND,"RND"); T(TOK_LOG,"LOG"); T(TOK_EXP,"EXP");
        T(TOK_COS,"COS"); T(TOK_SIN,"SIN"); T(TOK_TAN,"TAN"); T(TOK_ATN,"ATN");
        T(TOK_PEEK,"PEEK"); T(TOK_LEN,"LEN"); T(TOK_STR,"STR$"); T(TOK_VAL,"VAL");
        T(TOK_ASC,"ASC"); T(TOK_CHR,"CHR$"); T(TOK_LEFT,"LEFT$"); T(TOK_RIGHT,"RIGHT$"); T(TOK_MID,"MID$");
#undef T
        default: return "?";
    }
}

static bool emit(uint8_t **d, uint8_t *end, uint8_t b) {
    if (*d >= end) return false;
    *(*d)++ = b;
    return true;
}

bool as_tokenize(const char *src, uint8_t *dst, size_t cap, uint16_t *out_len) {
    uint8_t *d = dst, *end = dst + cap;
    bool in_string = false;
    bool raw_rem = false;
    bool raw_data = false;

    while (*src) {
        unsigned char c = (unsigned char)*src;
        if (raw_rem) {
            if (!emit(&d,end,c)) return false;
            ++src; continue;
        }
        if (in_string) {
            if (!emit(&d,end,c)) return false;
            ++src;
            if (c == '"') in_string = false;
            continue;
        }
        if (c == '"') {
            if (!emit(&d,end,c)) return false;
            ++src; in_string = true; continue;
        }
        if (raw_data) {
            if (c == ':') raw_data = false;
            if (!emit(&d,end,c)) return false;
            ++src; continue;
        }
        if (c == '?') {
            if (!emit(&d,end,TOK_PRINT)) return false;
            ++src; continue;
        }
        switch (c) {
            case '+': if (!emit(&d,end,TOK_PLUS)) return false; ++src; continue;
            case '-': if (!emit(&d,end,TOK_MINUS)) return false; ++src; continue;
            case '*': if (!emit(&d,end,TOK_MUL)) return false; ++src; continue;
            case '/': if (!emit(&d,end,TOK_DIV)) return false; ++src; continue;
            case '^': if (!emit(&d,end,TOK_POW)) return false; ++src; continue;
            case '>': if (!emit(&d,end,TOK_GT)) return false; ++src; continue;
            case '=': if (!emit(&d,end,TOK_EQ)) return false; ++src; continue;
            case '<': if (!emit(&d,end,TOK_LT)) return false; ++src; continue;
            case '&': if (!emit(&d,end,TOK_AMP)) return false; ++src; continue;
            default: break;
        }

        bool matched = false;
        if (isalpha(c)) {
            for (const Kw *k=kw; k->name; ++k) {
                if (ci_prefix(src,k->name)) {
                    if (!emit(&d,end,k->tok)) return false;
                    src += strlen(k->name);
                    if (k->tok == TOK_REM) raw_rem = true;
                    if (k->tok == TOK_DATA) raw_data = true;
                    matched = true;
                    break;
                }
            }
        }
        if (matched) continue;

        /* Applesoft is case-insensitive outside strings/comments/data. */
        if (isalpha(c)) c = (unsigned char)toupper(c);
        if (c != ' ' || (d != dst && d[-1] != ' ')) {
            if (!emit(&d,end,c)) return false;
        }
        ++src;
    }
    if (out_len) *out_len = (uint16_t)(d-dst);
    return true;
}

static void append_text(char **d, char *end, const char *s) {
    while (*s && *d < end-1) *(*d)++ = *s++;
}
void as_detokenize(const uint8_t *src, uint16_t len, char *dst, size_t cap) {
    if (!cap) return;
    char *d=dst, *end=dst+cap;
    for (uint16_t i=0;i<len && d<end-1;i++) {
        uint8_t c=src[i];
        if (c>=0x80) append_text(&d,end,as_token_name(c));
        else *d++=(char)c;
    }
    *d=0;
}
