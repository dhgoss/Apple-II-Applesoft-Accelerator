.feature c_comments

/*
 * Apple II slot stub for A2Pico AppleSoft Accelerator.
 * ca65/cl65 Apple II target.
 *
 * Entry:
 *   Cn00G or PR#n enters the per-slot stub.
 *   Stub then runs common code in the Pico-emulated C800 expansion ROM.
 *
 * C0nX base correction:
 *   slot 1 = $C090, slot 2 = $C0A0, ..., slot 7 = $C0F0
 *   base = $C080 + slot * 16
 */

/* Zero-page scratch. Safe while accelerator stub owns control. */
IOPTRL  = $06
IOPTRH  = $07
PTRL    = $08
PTRH    = $09
/* R24.3: $06-$09 are the only accelerator zero-page scratch bytes.
   $0A-$0C is Applesoft's live USR JMP vector and must remain untouched. */
USRVEC  = $0A

FAC     = $9D
VALTYP  = $11
TXTPTRL = $B8
TXTPTRH = $B9
CURLINL = $75
CURLINH = $76
AMPERV  = $03F5
PREAD   = $FB1E

/* R24.37 hybrid run copier.  Long runs use the slot-local 16-byte
   unrolled streamer.  Short runs use an R24.34-style direct absolute,Y
   copier rebuilt safely in accelerator-owned RAM once per packet. */
FASTCOPY = $0260
SLOTVEC  = $026C
SLOT_COPY16_LO   = $50
SLOT_INITSHORT_LO = $B4

KBD     = $C000
KBDSTRB = $C010
CLRROM  = $CFFF

/* Apple II soft switches */
SET_GRAPHICS = $C050
SET_TEXT     = $C051
SET_FULL     = $C052
SET_MIXED    = $C053
SET_PAGE1    = $C054
SET_PAGE2    = $C055
SET_LORES    = $C056
SET_HIRES    = $C057

COUT         = $FDED
COUT1        = $FDF0      /* normal 40-column screen output */
KEYIN        = $FD1B      /* normal keyboard input */
OUTPORT      = $FE95      /* A=slot: install CSW */
INPORT       = $FE8B      /* A=slot: install KSW */
CSWL         = $36
CSWH         = $37
KSWL         = $38
KSWH         = $39
CH           = $24       /* native 40-column horizontal cursor */
BELL         = $FF3A
MONZ         = $FF69      /* CALL -151 */
APPLESOFT    = $E003      /* AppleSoft warm restart */

OP_NOP          = $00
OP_MEM_WRITE    = $01
OP_MEM_FILL     = $02
OP_MEM_READ     = $03
OP_CALL         = $04
OP_MEM_READ_BLOCK = $05
OP_MLI          = $06
OP_IO_SELECT    = $07
OP_IO_WRITE     = $08
OP_IO_READ      = $09
OP_PDL          = $0A
OP_USR          = $0B
OP_AMP          = $0C
OP_MEM_WRITE_RUNS = $0D
OP_MEM_FILL_PAGES = $0E
OP_SET_TEXT     = $10
OP_SET_HGR      = $11
OP_SET_GR       = $12
OP_HOME         = $13
OP_SET_HGR2     = $14
OP_BELL         = $20
OP_PERSIST_QUIESCE = $60
OP_PERSIST_RESUME  = $61
AMP_REPLY_TAG      = $F5
USR_REPLY_TAG      = $F6
PDL_REPLY_TAG      = $F8
IO_READ_TAG        = $F9
IO_SELECT_TAG      = $FA
MLI_REPLY_TAG      = $FB
PERSIST_ACK        = $FC
MEM_READ_BLOCK_TAG = $FD
OP_EXIT_NATIVE  = $70
OP_EXIT_MONITOR = $71
OP_RESET_STREAM = $7F

ST_OUT_AVAIL = $40
ST_IN_SPACE  = $80
ST_APP_READY = $20
SESSION_ACK  = $A5

/* One tiny per-slot entry at $Cn00. */
.repeat 7, count
.scope
slot = count + 1
base = $C080 + (slot << 4)
/* Hidden text-page screen holes.  These bytes are not displayed and are
   traditionally available to slot firmware.  R24.5 keeps the PR# caller stack
   completely untouched for the entire accelerated session. */
save_mode   = $0478 + slot
save_ioptrl = $04F8 + slot
save_ioptrh = $0578 + slot
save_ptrl   = $05F8 + slot
save_ptrh   = $0678 + slot
.segment .sprintf("io_sel%d", slot)
entry:
    /* R24.10 cold-entry fix: another slot may still own the shared C800
       expansion-ROM window after boot.  Reading CFFF releases that owner.
       The very next opcode fetch remains in this Cnxx page, which re-selects
       this slot before we jump to common_start at C800. */
    bit CLRROM


    /* Detect PR#n vs monitor Cn00G before restoring CSW. */
    lda CSWL
    cmp #<entry
    bne @not_pr
    lda CSWH
    cmp #>entry
    bne @not_pr
    lda #$01
    bne @save_mode
@not_pr:
    lda #$00
@save_mode:
    sta save_mode

    /* Save only the four proven R23 scratch bytes, but save them in screen
       holes instead of on page-1 stack.  This leaves the original PR# call
       frame and stack pointer exactly as AppleSoft/BASIC.SYSTEM supplied them. */
    lda IOPTRL
    sta save_ioptrl
    lda IOPTRH
    sta save_ioptrh
    lda PTRL
    sta save_ptrl
    lda PTRH
    sta save_ptrh

    /* PR#n redirects monitor character output to Cn00.  Restore normal console
       vectors immediately; accelerated I/O itself uses the mailbox. */
    lda #<COUT1
    sta CSWL
    lda #>COUT1
    sta CSWH
    lda #<KEYIN
    sta KSWL
    lda #>KEYIN
    sta KSWH

    cld
    lda #<base
    sta IOPTRL
    lda #>base
    sta IOPTRH

    /* The Cn00 access selected this card's C800 ROM.  Do not touch CFFF until
       a RAM-resident exit trampoline. */
    jmp common_start

    /* R24.37: Cn50-CnB3 is the R24.35 16-byte unrolled long-run
       streamer.  CnB4-CnE1 initializes the 11-byte R24.34-style direct
       short copier in safe page-2 scratch at $0260, with this slot's C0n0 address hard-coded. */
copy16:
    .repeat 16
        lda base
        sta (PTRL),y
        iny
    .endrep
    dex
    bne copy16
    rts

init_short:
    lda #$AD                    /* LDA abs */
    sta FASTCOPY+0
    lda #<base
    sta FASTCOPY+1
    lda #>base
    sta FASTCOPY+2
    lda #$99                    /* STA abs,Y */
    sta FASTCOPY+3
    lda #$C8                    /* INY */
    sta FASTCOPY+6
    lda #$CA                    /* DEX */
    sta FASTCOPY+7
    lda #$D0                    /* BNE */
    sta FASTCOPY+8
    lda #$F6                    /* branch back 10 bytes */
    sta FASTCOPY+9
    lda #$60                    /* RTS */
    sta FASTCOPY+10
    rts

/* R24.40 CnE2-CnFE native CATALOG bridge feeder.  KSW points here only while
   BASIC.SYSTEM consumes a bridged CATALOG/CAT command.  $0280 holds the
   command followed by CR and a zero sentinel; $02DF is the index.  Normal
   characters tail-jump through $02E0, whose six RAM bytes ORA #$80 /
   BIT $CFFF / RTS so C800 is released before native ProDOS executes.
   On the zero sentinel A is already zero: set CSW to this Cn00 entry, JSR it
   as a genuine PR-style session, and when a later NATIVE returns, emit a CR
   through the same RAM release tail back to the suspended native prompt. */
catalog_feed:
    ldx $02DF
    lda $0280,x
    beq @catalog_reenter
    inx
    stx $02DF
    jmp $02E0
@catalog_reenter:
    sta CSWL                    /* A=0 sentinel => low byte of Cn00 */
    lda #>entry
    sta CSWH
    jsr entry
    lda #$0D
    jmp $02E0
.endscope
.endrep

.segment "io_strb"

common_start:
    jsr force_text_page1

    /* R24.7: core 1 is deliberately started before the BASIC engine has
       finished cold initialization.  Slot/C800 ROM service is therefore safe
       immediately, but do not hand the session to core 0 until the application
       state and persistent program are ready.  This turns the old first-PR#n
       race into a deterministic short wait inside the card. */
@app_wait:
    jsr read_status
    and #ST_APP_READY
    beq @app_wait

    /* R24.8: request a complete accelerator-session reset through the
       dedicated C0n3 register.  This path is outside both mailbox rings, so
       the acknowledgement cannot be destroyed by the reset it confirms.
       Core 0 returns $A5 only after clearing stale input/output ring state and
       its per-session routing/parser state. */
    ldy #$03
    lda #$01
    sta (IOPTRL),y@session_wait:
    lda (IOPTRL),y
    cmp #SESSION_ACK
    bne @session_wait
    /* $00 cannot come from the normal 7-bit keyboard path; use it as a
       session-enter marker so core 0 redraws its prompt after every PR#n. */
    lda #$00
    jsr write_data_wait
main_loop:
    jsr poll_keyboard
    jsr drain_pico_output
    jmp main_loop

/* ---------------- low-level mailbox ---------------- */
read_status:
    ldy #$01
    lda (IOPTRL),y
    rts

read_data_wait:
@wait:
    jsr read_status
    and #ST_OUT_AVAIL
    beq @wait
    ldy #$00
    lda (IOPTRL),y
    rts

/* Once an opcode has been observed, the RP2350 has atomically committed the
   entire packet to its output ring.  Payload bytes therefore need no status
   poll; reading C0n0 directly saves a large amount of 1 MHz 6502 overhead. */
read_data_fast:
    ldy #$00
    lda (IOPTRL),y
    rts

write_data_wait:
    pha
@wait:
    jsr read_status
    and #ST_IN_SPACE
    beq @wait
    pla
    ldy #$00
    sta (IOPTRL),y
    rts

ack_irq:
    ldy #$01
    lda #$00
    sta (IOPTRL),y
    rts

/* ---------------- keyboard input ---------------- */
poll_keyboard:
    lda KBD
    bpl @none
    bit KBDSTRB
    and #$7F
    jsr write_data_wait
@none:
    rts

/* ---------------- Pico output dispatcher ---------------- */
drain_pico_output:
    jsr read_status
    and #ST_OUT_AVAIL
    bne @have_output
    rts
@have_output:
    jsr read_data_fast
dispatch_opcode:
    cmp #OP_MEM_WRITE
    bne @c1
    jmp do_mem_write
@c1:
    cmp #OP_MEM_FILL
    bne @c2
    jmp do_mem_fill
@c2:
    cmp #OP_MEM_READ
    bne @c3
    jmp do_mem_read
@c3:
    cmp #OP_CALL
    bne @c4
    jmp do_call
@c4:
    cmp #OP_MEM_READ_BLOCK
    bne @c5
    jmp do_mem_read_block
@c5:
    cmp #OP_MLI
    bne @c6
    jmp do_mli
@c6:
    cmp #OP_IO_SELECT
    bne @c6a
    jmp do_io_select
@c6a:
    cmp #OP_IO_WRITE
    bne @c6b
    jmp do_io_write
@c6b:
    cmp #OP_IO_READ
    bne @c6c
    jmp do_io_read
@c6c:
    cmp #OP_PDL
    bne @c6d
    jmp do_pdl
@c6d:
    cmp #OP_USR
    bne @c6e
    jmp do_usr
@c6e:
    cmp #OP_AMP
    bne @c6f
    jmp do_amp
@c6f:
    cmp #OP_MEM_WRITE_RUNS
    bne @c6g
    jmp do_mem_write_runs
@c6g:
    cmp #OP_MEM_FILL_PAGES
    bne @c6h
    jmp do_mem_fill_pages
@c6h:
    cmp #OP_SET_TEXT
    bne @c7
    jmp do_set_text
@c7:
    cmp #OP_SET_HGR
    bne @c8
    jmp do_set_hgr
@c8:
    cmp #OP_SET_GR
    bne @c9
    jmp do_set_gr
@c9:
    cmp #OP_SET_HGR2
    bne @c10
    jmp do_set_hgr2
@c10:
    cmp #OP_HOME
    bne @c11
    jmp do_home
@c11:
    cmp #OP_BELL
    bne @c12
    jmp do_bell
@c12:
    cmp #OP_PERSIST_QUIESCE
    bne @c13
    jmp do_persist_quiesce
@c13:
    cmp #OP_EXIT_NATIVE
    bne @c14
    jmp exit_native
@c14:
    cmp #OP_EXIT_MONITOR
    bne @none
    jmp exit_monitor
@none:
    rts

/* OP_MEM_WRITE lo hi count data[count] */
do_mem_write:
    jsr read_data_fast
    sta PTRL
    jsr read_data_fast
    sta PTRH
    jsr read_data_fast
    tax

    /* X holds the count; read_data_fast only changes A/Y. */
@loop:
    jsr read_data_fast
    ldy #$00
    sta (PTRL),y
    inc PTRL
    bne @no_carry
    inc PTRH
@no_carry:
    dex
    bne @loop
    rts

/* OP_MEM_WRITE_RUNS run_count,[lo,hi,count,data...]...
 * R24.32: jump to the fixed-address fast run engine at $CF80.  Keep this
 * dispatch body exactly 44 bytes so every later R24.31 slot-ROM address stays
 * unchanged.  This makes the ROM patch narrow and preserves all native-exit,
 * ProDOS, keyboard, and peripheral helpers byte-for-byte. */
do_mem_write_runs:
    jmp fast_mem_write_runs
    .repeat 41
        nop
    .endrep

/* OP_MEM_FILL_PAGES lo hi page_count value.
 * After the 5-byte command has been consumed, temporarily repurpose IOPTR as
 * value/page-count storage; restore the mailbox pointer before returning. */
do_mem_fill_pages:
    lda IOPTRL
    pha
    lda IOPTRH
    pha
    jsr read_data_fast
    sta PTRL
    jsr read_data_fast
    sta PTRH
    jsr read_data_fast
    pha                         /* page count */
    jsr read_data_fast
    pha                         /* fill value */
    pla
    sta IOPTRL                  /* temporary fill value */
    pla
    sta IOPTRH                  /* temporary page count */
@page:
    lda IOPTRL
    ldy #$00
@byte:
    sta (PTRL),y
    iny
    bne @byte
    inc PTRH
    dec IOPTRH
    bne @page
    pla
    sta IOPTRH
    pla
    sta IOPTRL
    rts

/* OP_MEM_FILL lo hi count value */
do_mem_fill:
    jsr read_data_fast
    sta PTRL
    jsr read_data_fast
    sta PTRH
    jsr read_data_fast
    tax
    jsr read_data_fast
    pha                         /* keep fill byte on stack */
    ldy #$00
@loop:
    pla
    pha
    sta (PTRL),y
    iny
    dex
    bne @loop
    pla                         /* discard saved fill byte */
    rts

/* OP_MEM_READ lo hi: reply to Pico as $FF,value.  Keyboard bytes are 7-bit,
   so $FF is an unambiguous response marker on the Apple->Pico stream. */
do_mem_read:
    jsr read_data_fast
    sta PTRL
    jsr read_data_fast
    sta PTRH
    ldy #$00
    lda (PTRL),y
    pha
    lda #$FF
    jsr write_data_wait
    pla
    jsr write_data_wait
    rts

/* OP_MEM_READ_BLOCK lo hi count: reply as $FD followed by exactly count
   raw bytes.  This makes native Applesoft import much faster than one mailbox
   round trip per byte. */
do_mem_read_block:
    jsr read_data_fast
    sta PTRL
    jsr read_data_fast
    sta PTRH
    jsr read_data_fast
    tax
    lda #MEM_READ_BLOCK_TAG
    jsr write_data_wait
@loop:
    ldy #$00
    lda (PTRL),y
    jsr write_data_wait
    inc PTRL
    bne @no_carry
    inc PTRH
@no_carry:
    dex
    bne @loop
    rts



/* OP_IO_SELECT which,slot
 * which=0 installs the Apple monitor CSW (PR#), which=1 installs KSW (IN#).
 * Selecting this accelerator's own slot is mapped to device 0 so a program
 * cannot recursively enter the accelerator through Cn00.  Reply is $FA plus
 * the effective slot (0..7). */
do_io_select:
    jsr read_data_fast
    pha                         /* 0 = output, 1 = input */
    jsr read_data_fast
    and #$07
    tax                         /* requested slot */

    /* Derive our physical slot from C0nX base low byte ($90..$F0). */
    lda IOPTRL
    sec
    sbc #$80
    lsr a
    lsr a
    lsr a
    lsr a
    stx $0E7D
    cmp $0E7D
    bne @not_self
    lda #$00
    beq @effective
@not_self:
    txa
@effective:
    sta $0E7D
    pla
    tax
    lda $0E7D
    cpx #$00
    bne @set_input
    jsr OUTPORT
    jmp @reply
@set_input:
    jsr INPORT
@reply:
    lda #IO_SELECT_TAG
    jsr write_data_wait
    lda $0E7D
    jsr write_data_wait
    rts

/* OP_IO_WRITE slot,count,data[count]
 * Execute real Apple COUT calls from RAM.  Before every character we touch
 * the target slot's Cn00 page so a CSW that points into that card's C800 ROM
 * is valid even though our accelerator normally owns C800 between packets.
 * Payload bytes are read directly from our C0n0 register while in RAM. */
do_io_write:
    jsr read_data_fast
    and #$07
    sta $0E7C                 /* target slot */
    jsr read_data_fast
    sta $0E7F                 /* count */
    bne @have_count
    rts
@have_count:
    /* Preserve accelerator pointer ZP across arbitrary peripheral firmware. */
    lda IOPTRL
    pha
    lda IOPTRH
    pha
    lda PTRL
    pha
    lda PTRH
    pha

    /* Build RAM helper at $0E20:
       LDA Cn00(target) / LDA C0self0 / ORA #$80 / JSR COUT /
       DEC count / BNE / LDA Cself00 / RTS. */
    lda #$AD
    sta $0E20
    lda #$00
    sta $0E21
    lda $0E7C
    clc
    adc #$C0
    sta $0E22

    lda #$AD
    sta $0E23
    lda IOPTRL
    sta $0E24
    lda #$C0
    sta $0E25
    lda #$09
    sta $0E26
    lda #$80
    sta $0E27
    lda #$20
    sta $0E28
    lda #<COUT
    sta $0E29
    lda #>COUT
    sta $0E2A
    lda #$CE
    sta $0E2B
    lda #$7F
    sta $0E2C
    lda #$0E
    sta $0E2D
    lda #$D0
    sta $0E2E
    lda #$F0                   /* branch back from $0E30 to $0E20 */
    sta $0E2F
    lda #$AD
    sta $0E30
    lda #$00
    sta $0E31

    /* Convert our C0nX base to our Cn00 high byte. */
    lda IOPTRL
    sec
    sbc #$80
    lsr a
    lsr a
    lsr a
    lsr a
    clc
    adc #$C0
    sta $0E32
    lda #$60
    sta $0E33

    jsr $0E20

    pla
    sta PTRH
    pla
    sta PTRL
    pla
    sta IOPTRH
    pla
    sta IOPTRL
    rts

/* OP_IO_READ slot
 * Call the installed native KSW routine from RAM.  Touch the selected slot's
 * Cn00 page first so KSW may point into that card's C800 expansion ROM.  Then
 * re-select our own C800 ROM, return to the dispatcher, and send $F9,char. */
do_io_read:
    jsr read_data_fast
    and #$07
    sta $0E7C

    lda IOPTRL
    pha
    lda IOPTRH
    pha
    lda PTRL
    pha
    lda PTRH
    pha

    /* RAM helper at $0E40:
       LDA Cn00(target) / LDY CH / LDA #$A0 / JSR indirect-KSW /
       STA temp / LDA Cself00 / LDA temp / RTS
       with JMP (KSW) helper at $0E58. */
    lda #$AD
    sta $0E40
    lda #$00
    sta $0E41
    lda $0E7C
    clc
    adc #$C0
    sta $0E42
    lda #$A4                   /* LDY zp */
    sta $0E43
    lda #CH
    sta $0E44
    lda #$A9
    sta $0E45
    lda #$A0
    sta $0E46
    lda #$20
    sta $0E47
    lda #$58
    sta $0E48
    lda #$0E
    sta $0E49
    lda #$8D
    sta $0E4A
    lda #$7E
    sta $0E4B
    lda #$0E
    sta $0E4C
    lda #$AD
    sta $0E4D
    lda #$00
    sta $0E4E

    lda IOPTRL
    sec
    sbc #$80
    lsr a
    lsr a
    lsr a
    lsr a
    clc
    adc #$C0
    sta $0E4F
    lda #$AD
    sta $0E50
    lda #$7E
    sta $0E51
    lda #$0E
    sta $0E52
    lda #$60
    sta $0E53

    lda #$6C                   /* JMP (KSW) */
    sta $0E58
    lda #<KSWL
    sta $0E59
    lda #>KSWL
    sta $0E5A

    jsr $0E40
    sta $0E7E

    pla
    sta PTRH
    pla
    sta PTRL
    pla
    sta IOPTRH
    pla
    sta IOPTRL

    lda #IO_READ_TAG
    jsr write_data_wait
    lda $0E7E
    and #$7F
    jsr write_data_wait
    rts


/* OP_PDL paddle: native Applesoft calls monitor PREAD with the converted
   byte in X and returns Y.  It deliberately does not range-check X. */
do_pdl:
    jsr read_data_fast
    tax
    jsr PREAD
    sty $0E7A
    lda #PDL_REPLY_TAG
    jsr write_data_wait
    lda $0E7A
    jsr write_data_wait
    rts

/* OP_USR FAC[6]: run the real Applesoft zero-page USR vector. */
do_usr:
    ldx #$00
@fac_in:
    jsr read_data_fast
    sta FAC,x
    inx
    cpx #$06
    bne @fac_in
    lda #$00
    sta VALTYP

    /* USRVEC must be JMP target.  The cold-start default JMP $E199 is the
       Applesoft illegal-quantity handler and would not return to our stub. */
    lda USRVEC
    cmp #$4C
    bne @bad
    lda USRVEC+1
    cmp #$99
    bne @call
    lda $0C
    cmp #$E1
    beq @bad
@call:
    lda IOPTRL
    pha
    lda IOPTRH
    pha
    lda PTRL
    pha
    lda PTRH
    pha

    /* RAM helper $0E60: JSR $000A / LDA Cself00 / RTS.  Running the user
       routine from RAM allows it to select another C800 ROM and still return. */
    lda #$20
    sta $0E60
    lda #$0A
    sta $0E61
    lda #$00
    sta $0E62
    lda #$AD
    sta $0E63
    lda #$00
    sta $0E64
    lda IOPTRL
    sec
    sbc #$80
    lsr a
    lsr a
    lsr a
    lsr a
    clc
    adc #$C0
    sta $0E65
    lda #$60
    sta $0E66
    jsr $0E60

    pla
    sta PTRH
    pla
    sta PTRL
    pla
    sta IOPTRH
    pla
    sta IOPTRL

    lda #USR_REPLY_TAG
    jsr write_data_wait
    lda #$00
    jsr write_data_wait
    ldx #$00
@fac_out:
    lda FAC,x
    jsr write_data_wait
    inx
    cpx #$06
    bne @fac_out
    rts
@bad:
    lda #USR_REPLY_TAG
    jsr write_data_wait
    lda #$01
    jsr write_data_wait
    ldx #$00
@bad_out:
    lda FAC,x
    jsr write_data_wait
    inx
    cpx #$06
    bne @bad_out
    rts

/* OP_AMP line_lo,line_hi,count,tail[count]: stage the tokenized bytes after
   '&' in the normal Applesoft $0200 input buffer and execute $03F5. */
do_amp:
    lda TXTPTRL
    sta $0E80
    lda TXTPTRH
    sta $0E81
    lda CURLINL
    sta $0E82
    lda CURLINH
    sta $0E83

    jsr read_data_fast
    sta CURLINL
    jsr read_data_fast
    sta CURLINH
    jsr read_data_fast
    sta $0E7F
    ldx #$00
@copy:
    lda $0E7F
    beq @copied
    jsr read_data_fast
    sta $0200,x
    inx
    dec $0E7F
    bne @copy
@copied:
    lda #$00
    sta $0200,x
    lda #<$0200
    sta TXTPTRL
    lda #>$0200
    sta TXTPTRH

    lda IOPTRL
    pha
    lda IOPTRH
    pha
    lda PTRL
    pha
    lda PTRH
    pha

    /* $0E84: JSR CHRGOT / JSR $03F5 / LDA Cself00 / RTS. */
    lda #$20
    sta $0E84
    lda #$B7
    sta $0E85
    lda #$00
    sta $0E86
    lda #$20
    sta $0E87
    lda #<AMPERV
    sta $0E88
    lda #>AMPERV
    sta $0E89
    lda #$AD
    sta $0E8A
    lda #$00
    sta $0E8B
    lda IOPTRL
    sec
    sbc #$80
    lsr a
    lsr a
    lsr a
    lsr a
    clc
    adc #$C0
    sta $0E8C
    lda #$60
    sta $0E8D
    jsr $0E84

    pla
    sta PTRH
    pla
    sta PTRL
    pla
    sta IOPTRH
    pla
    sta IOPTRL

    lda $0E80
    sta TXTPTRL
    lda $0E81
    sta TXTPTRH
    lda $0E82
    sta CURLINL
    lda $0E83
    sta CURLINH

    lda #AMP_REPLY_TAG
    jsr write_data_wait
    lda #$00
    jsr write_data_wait
    rts

/* OP_MLI command param_lo param_hi
 *
 * ProDOS' MLI at $BF00 is allowed to call slot drivers, which can change the
 * active $C800 expansion ROM.  Therefore the actual JSR $BF00 is executed by
 * a tiny trampoline copied to Apple RAM at $0E00.  Before that trampoline
 * returns to this C800 code it reads this card's own Cn00 byte, re-selecting
 * our expansion ROM.  A and P are preserved across that select read.
 *
 * Reply: $FB, failed(0/1), A(error code when failed).
 */
do_mli:
    jsr read_data_fast
    sta $0E12                  /* command */
    jsr read_data_fast
    sta PTRL                   /* parameter pointer */
    jsr read_data_fast
    sta PTRH

    /* Build: JSR $BF00 / cmd / param / PHP / PHA / LDA $Cn00 /
              PLA / PLP / RTS */
    lda #$20
    sta $0E00
    lda #$00
    sta $0E01
    lda #$BF
    sta $0E02
    lda $0E12
    sta $0E03
    lda PTRL
    sta $0E04
    lda PTRH
    sta $0E05
    lda #$08
    sta $0E06
    lda #$48
    sta $0E07
    lda #$AD
    sta $0E08
    lda #$00
    sta $0E09

    /* Convert C0nX base low byte ($90..$F0) to Cn page high ($C1..$C7). */
    lda IOPTRL
    sec
    sbc #$80
    lsr a
    lsr a
    lsr a
    lsr a
    clc
    adc #$C0
    sta $0E0A

    lda #$68
    sta $0E0B
    lda #$28
    sta $0E0C
    lda #$60
    sta $0E0D

    /* Preserve accelerator pointer ZP because ProDOS is free to use it. */
    lda IOPTRL
    pha
    lda IOPTRH
    pha
    lda PTRL
    pha
    lda PTRH
    pha

    jsr $0E00

    /* Save MLI result before stack restores modify A/P. */
    sta $0E11
    php
    pla
    sta $0E10

    pla
    sta PTRH
    pla
    sta PTRL
    pla
    sta IOPTRH
    pla
    sta IOPTRL

    lda #MLI_REPLY_TAG
    jsr write_data_wait
    lda $0E10
    and #$01                  /* carry set = MLI error */
    jsr write_data_wait
    lda $0E11
    jsr write_data_wait
    rts

/* OP_CALL lo hi: perform a dynamic JSR without a RAM trampoline.
   JSR call_indirect pushes our return; JMP (PTRL) transfers to the target, and
   the target's RTS returns directly to the instruction after that JSR. */
do_call:
    jsr read_data_fast
    sta PTRL
    jsr read_data_fast
    sta PTRH
    /* Preserve our mailbox pointer ZP against the called routine. */
    lda IOPTRL
    pha
    lda IOPTRH
    pha
    lda PTRL
    pha
    lda PTRH
    pha
    jsr call_indirect
    pla
    sta PTRH
    pla
    sta PTRL
    pla
    sta IOPTRH
    pla
    sta IOPTRL
    lda #$FE
    jsr write_data_wait
    rts

call_indirect:
    jmp (PTRL)

do_set_text:
    jsr force_text_page1
    rts

do_set_hgr:
    /* Native Applesoft HGR: page 1, hi-res, MIXED mode so the lower
       four text rows remain visible. */
    bit SET_PAGE1
    bit SET_MIXED
    bit SET_HIRES
    bit SET_GRAPHICS
    rts

do_set_hgr2:
    /* Native Applesoft HGR2: page 2, full-screen hi-res. */
    bit SET_PAGE2
    bit SET_FULL
    bit SET_HIRES
    bit SET_GRAPHICS
    rts

do_set_gr:
    /* Native Applesoft GR: page 1, lo-res, MIXED mode. */
    bit SET_PAGE1
    bit SET_MIXED
    bit SET_LORES
    bit SET_GRAPHICS

    /* Keep native monitor cursor/window state coherent for NATIVE and for
       code that inspects these zero-page locations.  GR uses rows 20-23 as
       the text window and places the cursor on the bottom row. */
    lda #$00
    sta $20                 /* WNDLFT */
    sta $24                 /* CH */
    lda #$28
    sta $21                 /* WNDWDTH */
    lda #$14
    sta $22                 /* WNDTOP = 20 */
    lda #$18
    sta $23                 /* WNDBTM = 24 */
    lda #$17
    sta $25                 /* CV = 23 */
    rts

do_home:
    /* Prefer ROM HOME via AppleSoft? For now clear text page 1 quickly to spaces. */
    lda #<$0400
    sta PTRL
    lda #>$0400
    sta PTRH
    ldx #$04
@page:
    ldy #$00
@loop:
    lda #$A0
    sta (PTRL),y
    iny
    bne @loop
    inc PTRH
    dex
    bne @page
    rts

do_bell:
    jsr BELL
    rts

/* ---------------- Pico flash persistence barrier ----------------
 * The Pico 2 executes its firmware directly from external QSPI flash. During
 * an erase/program operation that XIP bus is temporarily unavailable. The
 * normal accelerator loop executes from this Pico-emulated C800 ROM, so before
 * core 0 writes flash we copy a tiny mailbox wait loop into Apple RAM at $0200.
 * It acknowledges entry with $FC, then waits entirely from Apple RAM/C0nX until
 * OP_PERSIST_RESUME arrives after XIP is live again. Relative branches in the
 * copied block remain valid; the final JMP intentionally targets C800. */
do_persist_quiesce:
    ldx #(persist_ram_end-persist_ram_code)-1
@copy:
    lda persist_ram_code,x
    sta $0200,x
    dex
    bpl @copy
    jmp $0200

persist_ram_code:
    /* Tell RP2350 core 0 that no more C800 instruction fetches will occur. */
    ldy #$01
@ack_wait:
    lda (IOPTRL),y
    and #ST_IN_SPACE
    beq @ack_wait
    lda #PERSIST_ACK
    ldy #$00
    sta (IOPTRL),y

    /* Stay in Apple RAM while Pico flash XIP is unavailable. */
@resume_wait:
    ldy #$01
    lda (IOPTRL),y
    and #ST_OUT_AVAIL
    beq @resume_wait
    ldy #$00
    lda (IOPTRL),y
    cmp #OP_PERSIST_RESUME
    bne @resume_wait
    jmp persist_resume_c800
persist_ram_end:

persist_resume_c800:
    rts

/* ---------------- disengage / cleanup ----------------
 *
 * Important Apple II detail: reading $CFFF releases the currently selected
 * C800 expansion ROM.  We cannot execute BIT $CFFF and then fetch another
 * opcode from C800 (or CnXX, which would select the card again).  Therefore
 * exit_via_ram builds a six-byte trampoline at $0100 and executes the final
 * BIT $CFFF / JMP target sequence from RAM.
 */
exit_native:
    /* We arrived here via JMP from drain_pico_output, which itself was JSR'd
       by main_loop. Discard that one outstanding return address. */
    pla
    pla
    jmp exit_native_common

exit_monitor:
    pla
    pla
    jmp exit_monitor_common

/* Restore card/Apple state while C800 and C0nX are still usable.
   Restore four scratch bytes from slot-specific screen holes.  For a PR#n
   session, the original caller stack has remained untouched from Cn00 onward,
   and return naturally to the PR# caller.  This mirrors upstream a2pico's demo
   behavior and avoids forcing AppleSoft's warm restart from an arbitrary
   interpreter state. */
exit_native_common:
    jsr ack_irq
    jsr force_text_page1

    lda #<COUT1
    sta CSWL
    lda #>COUT1
    sta CSWH
    /* R24.30: do not forcibly replace KSW here.  Keep eight bytes of NOPs
       in place of the former LDA/STA KSW sequence so the C800 ROM layout stays
       byte-for-byte stable.  as_cmd_native() has already reset KSW to KEYIN;
       automatic BASIC.SYSTEM fallback deliberately installs a one-line KSW
       feeder after exporting the program. */
    nop
    nop
    nop
    nop
    nop
    nop
    nop
    nop

    /* The accelerated console has its own shadow cursor.  Native AppleSoft's
       CH ($24) may still contain the column from before PR#n.  Normalize the
       native prompt to the left margin when handing control back. */
    lda #$00
    sta CH

    /* Recover slot number from the still-active C0nX base, then restore the
       four scratch bytes from this slot's hidden screen-hole save area.  Y
       carries the entry-mode byte while X indexes the slot-specific holes. */
    lda IOPTRL
    sec
    sbc #$80
    lsr a
    lsr a
    lsr a
    lsr a
    tax
    lda $0478,x
    tay
    lda $0678,x
    sta PTRH
    lda $05F8,x
    sta PTRL
    lda $0578,x
    sta IOPTRH
    lda $04F8,x
    sta IOPTRL

    tya
    beq @cold_basic

    /* PR#n path: execute BIT $CFFF / RTS from RAM.  BIT releases the active
       C800 expansion ROM; RTS then returns through Apple's original PR# call
       chain to native AppleSoft/DOS without fabricating interpreter state. */
    lda #$2C            /* BIT abs */
    sta $0100
    lda #<CLRROM
    sta $0101
    lda #>CLRROM
    sta $0102
    lda #$60            /* RTS */
    sta $0103
    jmp $0100

@cold_basic:
    /* Monitor Cn00G path: there is no reliable caller return address.
       Release C800 from RAM and enter AppleSoft's COLD start at $E000, which
       reinitializes the BASIC stack/vectors rather than depending on warm-state
       assumptions. */
    lda #$2C
    sta $0100
    lda #<CLRROM
    sta $0101
    lda #>CLRROM
    sta $0102
    lda #$4C            /* JMP abs */
    sta $0103
    lda #<$E000
    sta $0104
    lda #>$E000
    sta $0105
    jmp $0100

exit_monitor_common:
    jsr ack_irq
    jsr force_text_page1

    lda #<COUT1
    sta CSWL
    lda #>COUT1
    sta CSWH
    lda #<KEYIN
    sta KSWL
    lda #>KEYIN
    sta KSWH

    /* Restore the four scratch bytes from this slot's hidden screen holes.
       MONITOR abandons the original caller chain, so the saved mode byte does
       not need to be consumed from the 6502 stack (there is no saved stack
       frame in R24.5). */
    lda IOPTRL
    sec
    sbc #$80
    lsr a
    lsr a
    lsr a
    lsr a
    tax
    lda $0678,x
    sta PTRH
    lda $05F8,x
    sta PTRL
    lda $0578,x
    sta IOPTRH
    lda $04F8,x
    sta IOPTRL

    lda #$2C
    sta $0100
    lda #<CLRROM
    sta $0101
    lda #>CLRROM
    sta $0102
    /* R24.43.4: the mailbox stages the native target at $02E0.
       Keep the RAM release tail and every ROM address unchanged. */
    lda #$6C            /* JMP ($02E0) */
    sta $0103
    lda #<$02E0
    sta $0104
    lda #>$02E0
    sta $0105
    ldx #$FF
    txs
    jmp $0100

force_text_page1:
    bit SET_TEXT
    bit SET_PAGE1
    rts

banner:
    ldx #$00
@loop:
    lda banner_text,x
    beq @done
    ora #$80
    jsr COUT
    inx
    bne @loop
@done:
    rts

banner_text:
    .byte $0D,$0D
    .byte "APPLESOFT ACCELERATOR",$0D
    .byte "NATIVE RETURNS TO ROM APPLESOFT",$0D,$00

/* -------------------------------------------------------------------------
 * R24.38 hybrid short/long run engine + native-safe scratch.
 *
 * Internal threshold sweep (16/24/32/48/64) showed that the Cn50 unrolled
 * streamer already wins at 16 bytes.  More importantly, the random HGR 1K
 * workload produces almost entirely 1-13 byte coalesced runs, so simply
 * raising the threshold cannot improve that case.
 *
 * R24.38 retains the R24.37 short-run setup reduction.  Destination bytes are
 * patched directly into the R24.34-style FASTCOPY operand.  Only a 16+ byte
 * run copies that destination into PTRL/PTRH for the R24.35 unrolled engine.
 * This preserves the proven 16-byte crossover while making tiny runs much
 * closer to the R24.34 path that won the fragmented HGR benchmark.
 */
.segment "io_fast"
fast_mem_write_runs:
    /* Rebuild the direct short copier safely for this physical slot. */
    lda #SLOT_INITSHORT_LO
    sta SLOTVEC
    lda IOPTRL
    lsr a
    lsr a
    lsr a
    lsr a
    clc
    adc #$B8
    sta SLOTVEC+1
    jsr call_slotvec

    /* Long runs dispatch to the slot-local Cn50 streamer. */
    lda #SLOT_COPY16_LO
    sta SLOTVEC

    ldy #$00
    lda (IOPTRL),y              /* run count */
    tax
    beq @done

@run:
    txa
    pha                         /* preserve outer run count */
    ldy #$00

    /* Patch the direct destination straight from the packet.  Short runs do
       not need PTRL/PTRH at all. */
    lda (IOPTRL),y
    sta FASTCOPY+4              /* destination low */
    lda (IOPTRL),y
    sta FASTCOPY+5              /* destination high */
    lda (IOPTRL),y              /* payload byte count, 1..255 */
    cmp #16
    bcc @short_run

    /* Long path: copy destination into the indirect pointer only now. */
    pha                         /* preserve original count for quotient/rem */
    lda FASTCOPY+4
    sta PTRL
    lda FASTCOPY+5
    sta PTRH
    pla

    pha
    lsr a
    lsr a
    lsr a
    lsr a
    tax
    ldy #$00
    jsr call_slotvec
    pla
    and #$0F
    tax
    beq @run_done
    jsr FASTCOPY                /* tail continues from Y left by copy16 */
    jmp @run_done

@short_run:
    tax
    ldy #$00
    jsr FASTCOPY

@run_done:
    pla
    tax
    dex
    bne @run
@done:
    rts

call_slotvec:
    jmp (SLOTVEC)
