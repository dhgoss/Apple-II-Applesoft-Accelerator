#ifndef ACCEL_OPCODES_H
#define ACCEL_OPCODES_H

#include <stdint.h>

/* Pico -> Apple II output stream */
#define OP_NOP           0x00
#define OP_MEM_WRITE     0x01  /* lo, hi, count, data[count] */
#define OP_MEM_FILL      0x02  /* lo, hi, count, value */
#define OP_MEM_READ      0x03  /* lo, hi -> Apple replies 0xFF,value */
#define OP_CALL          0x04  /* lo, hi -> Apple replies 0xFE on RTS */
#define OP_MEM_READ_BLOCK 0x05  /* lo, hi, count -> Apple replies tag + raw bytes */
#define OP_MLI            0x06  /* command, param lo, param hi -> Apple replies tag,status,A */
#define OP_IO_SELECT      0x07  /* which(0=PR#,1=IN#), slot -> tag,effective slot */
#define OP_IO_WRITE       0x08  /* slot,count,data[count] -> native COUT device */
#define OP_IO_READ        0x09  /* slot -> tag,character from native KSW device */
#define OP_PDL            0x0A  /* paddle -> tag,value from monitor PREAD */
#define OP_USR            0x0B  /* FAC[6] -> tag,status,FAC[6] through Applesoft USRVEC */
#define OP_AMP            0x0C  /* line lo,line hi,count,tail[count] -> ampersand hook */
#define OP_MEM_WRITE_RUNS 0x0D  /* run_count, then [lo,hi,count,data[count]]... */
#define OP_MEM_FILL_PAGES 0x0E  /* lo,hi,page_count,value; 256 bytes/page */
#define OP_SET_TEXT      0x10
#define OP_SET_HGR       0x11
#define OP_SET_GR        0x12
#define OP_HOME          0x13
#define OP_SET_HGR2      0x14
#define OP_BELL          0x20
#define OP_PERSIST_QUIESCE 0x60  /* move Apple stub to RAM, reply PERSIST_ACK */
#define OP_PERSIST_RESUME  0x61  /* consumed by RAM quiesce loop */
#define OP_EXIT_NATIVE   0x70
#define OP_EXIT_MONITOR  0x71
#define OP_RESET_STREAM  0x7F

/* C0n1 STATUS bits as seen by 6502 */
#define ST_OUT_AVAIL     0x40  /* Pico has byte(s) for Apple to read */
#define ST_IN_SPACE      0x80  /* Pico can accept keyboard byte from Apple */
#define PERSIST_ACK       0xFC  /* Apple->Pico quiesce acknowledgement */
#define AMP_REPLY_TAG       0xF5 /* Apple->Pico ampersand hook completion */
#define USR_REPLY_TAG       0xF6 /* Apple->Pico USR response prefix */
#define PDL_REPLY_TAG       0xF8 /* Apple->Pico PDL response prefix */
#define IO_READ_TAG         0xF9 /* Apple->Pico prefix before redirected input byte */
#define IO_SELECT_TAG       0xFA /* Apple->Pico prefix before effective slot */
#define MLI_REPLY_TAG       0xFB /* Apple->Pico prefix before MLI status + A */
#define MEM_READ_BLOCK_TAG 0xFD /* Apple->Pico prefix before block-read data */

#endif
