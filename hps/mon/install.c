// SPDX-License-Identifier: GPL-3.0-or-later
// "Install Java app", and the gallery of a new phone: the phone's own installer for content packs (0x5C600, which the
// service tool calls through the phone's file server) takes a pack that n6230ctl left in memory. Once the phone has
// started, a task that is about to open a file runs the installer first.
#include "mon.h"

// after its start's own files; the next is the home screen's wallpaper, or a new phone's at 9 s
#define INSTALL_AT      (HZ * 3ull)
#define INSTALL_MAX     (HZ * 20ull)            // it waits for memory without end when a program is too large
#define GALLERY_MAX     (HZ * 60ull)
#define OPEN            0x29B9CCu               // open(name, flags, mode)
#define INSTALLER       0x5C600u
#define FIND            0x5C636u                // in it: bl find(&after, &chunk, 'NAMF', last), the pack's next record
#define STORED          0x5C7C4u                // in it: a file is in its folder, new or in place of an older one
#define BACK            (PL_ROMMB_GPA + 0x100u) // where the installer returns to: an undefined instruction (guest_boot)
#define RECORDS         20u                     // the first record in a pack
#define UDF             0xDE30u

static const struct { uint32_t at; uint16_t op; } SITE[] = { { OPEN, 0xB5F8 }, { FIND, 0xF19C }, { STORED, 0x1C20 } };
enum { NONE, WAITING, RUNNING };

static int g_state;
static uint32_t g_files, g_kept[6];
static uint64_t g_since;

static void site(unsigned i, int on)
{
    uint16_t *p = (uint16_t *)(g_nor + SITE[i].at);

    *p = on ? UDF : SITE[i].op;
    icache_sync();
}

static void finish(uint32_t result)
{
    ST->install = 0;
    ST->installed = result;
    mlog("install: result %u, %u files stored", result, g_files);
}

int install_running(void) { return g_state == RUNNING; }

// once a millisecond
void install_tick(void)
{
    if (g_state == RUNNING && ST->install &&
        g_now - g_since > (ST->install == N6230PACK_CONTENT ? GALLERY_MAX : INSTALL_MAX))
        finish(N6230INST_NO_ROOM);          // still running: n6230ctl restarts the phone
    if (g_state != NONE || !ST->install || g_now < INSTALL_AT)
        return;
    g_files = 0;
    guest_map_pack();
    g_state = WAITING;
    site(0, 1);
}

// An undefined Thumb instruction at pc: 1 if it was one of these, and *pc is where the phone goes on
int install_trap(uint32_t *pc, uint32_t (*get)(unsigned), void (*set)(unsigned, uint32_t))
{
    static const uint8_t lost[6] = { 0, 1, 2, 3, 12, 14 };     // what a call may change

    if (g_state == WAITING && *pc == OPEN) {
        site(0, 0);
        site(1, 1);
        site(2, 1);
        for (unsigned i = 0; i < 6; i++)
            g_kept[i] = get(lost[i]);
        set(14, BACK | 1u);
        g_state = RUNNING;
        g_since = g_now;
        *pc = INSTALLER;
        return 1;
    }
    if (g_state != RUNNING)
        return 0;
    if (*pc == FIND) {
        uint32_t last = get(5), *chunk = (uint32_t *)(get(13) + 0x5Cu);

        *chunk = PL_PACK_GPA;
        set(0, last ? last + *(uint32_t *)(last + 4u) : PL_PACK_GPA + RECORDS);
        *pc = FIND + 4u;
        return 1;
    }
    if (*pc == STORED) {
        g_files++;
        set(0, get(4));
        *pc = STORED + 2u;
        return 1;
    }
    if (*pc == BACK) {
        site(1, 0);
        site(2, 0);
        g_state = NONE;
        finish(g_files == 2u || ST->install == N6230PACK_CONTENT ? N6230INST_DONE : N6230INST_NO_ROOM);
        for (unsigned i = 0; i < 6; i++)
            set(lost[i], g_kept[i]);
        *pc = OPEN;
        return 1;
    }
    return 0;
}
