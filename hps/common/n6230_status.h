// SPDX-License-Identifier: GPL-3.0-or-later
// The status page and log the monitor shares with n6230ctl and MiSTer_6230 (n6230_platform.h PL_STATUS_BASE,
// PL_LOG_BASE). 32-bit words only: Linux maps it strongly ordered.
#ifndef N6230_STATUS_H
#define N6230_STATUS_H

#include <stdint.h>

#define N6230ST_MAGIC           0x30335453u     // "ST30"
#define N6230_SPEED_FREE        0xFFFFFFFFu

enum { N6230ST_BOOT = 1, N6230ST_RUN = 2, N6230ST_PARKED = 3 };         // state
enum { N6230PARK_NONE = 0, N6230PARK_REQUEST = 1, N6230PARK_OFF = 2, N6230PARK_RESET = 3, N6230PARK_FATAL = 4 };
enum { N6230PACK_NONE, N6230PACK_PROGRAM, N6230PACK_CONTENT };             // install
enum { N6230INST_NONE, N6230INST_DONE, N6230INST_NO_ROOM };    // installed
enum { N6230SET_NONE = 0, N6230SET_SEND = 1, N6230SET_SENT = 2 };                       // settings
enum {
    N6230T_DEV, N6230T_NOR, N6230T_ALIGN, N6230T_CP15, N6230T_IRQ, N6230T_FIQ, N6230T_TICK, N6230T_SLEEP_MS, N6230T_N
};

struct n6230st {
    uint32_t magic;             // written last by the monitor at its start
    char     version[16];
    uint32_t state;
    uint32_t park_req;          // written by Linux: N6230PARK_REQUEST. Only Linux clears it, before a start
    uint32_t park_reason;
    uint32_t heartbeat;         // every 10 ms
    uint32_t guest;             // the phone was started
    uint32_t guest_pc, guest_cpsr;
    uint32_t phone_ms;          // phone time since power-on
    uint32_t keys;              // written by Linux: keys held besides the core's (n6230ctl press)
    uint32_t speed;             // written by Linux, for tests: 0 as the OSD says, instructions a ms, or SPEED_FREE
    uint32_t signal;            // written by Linux: the cell's level at the phone, -dBm. 0 as strong as it starts
    uint32_t install;           // N6230PACK_*, written by Linux before a start: what is at PL_PACK_BASE. 0 once done
    uint32_t installed;         // N6230INST_*
    uint32_t settings;          // N6230SET_*: Linux asks for the settings message, the monitor says when it is taken
    uint32_t clock;             // written by Linux: the phone's clock at the start, s within CLOCK_PERIOD
    uint32_t clock_regs;        // its registers 2 (low byte), 3 and 4
    uint32_t clock_now, clock_regs_now;     // the same as they run
    uint32_t nor_gen, nand_gen, sim_gen;    // count the phone's writes to each flash, for the saver
    uint32_t count[N6230T_N];
    uint32_t fault[8];          // N6230PARK_FATAL: kind, pc, cpsr, address, status, lr, two more
};

#define N6230LOG_MAGIC          0x30334C47u     // "GL30"
struct n6230log {
    uint32_t magic, size, head, pad;            // head counts every byte ever written; the ring holds the last `size`
    char     data[];
};

#endif
