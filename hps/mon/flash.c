// SPDX-License-Identifier: GPL-3.0-or-later
// The phone's two flash chips.
#include "regs.h"
#include "../common/n6230_platform.h"

uint32_t g_nor_gen, g_nand_gen;

// ---------------------------------------------------------------- the NAND behind its adapter
// Eight page buffers of 512 bytes, their spares at +0x1000, a register file at +0x1400.

#define NB_SPARE    0x1000u
#define NB_ID       0x1400u
#define NB_BLOCK    0x1402u
#define NB_PAGE     0x1404u             // in the high byte, as the buffer in the next
#define NB_BUFFER   0x1406u
#define NB_COMMAND  0x1420u
#define NB_STATUS   0x1440u
#define NB_DONE     0x1442u             // bit 15; only a written 0 clears it
enum { NAND_READ = 0x00, NAND_READ_AGAIN = 0x03, NAND_READ_ID = 0x0C, NAND_PROGRAM = 0x85, NAND_PROGRAM_SPARE = 0x8A,
       NAND_ERASE = 0x94, NAND_RESET = 0xF0, NAND_RESET_ALL = 0xF3 };

static uint8_t g_nb[NAND_WINDOW] __attribute__((aligned(4)));

static void copy(uint8_t *d, const uint8_t *s, uint32_t n)
{
    for (; n; n -= 4, d += 4, s += 4)
        *(uint32_t *)d = *(const uint32_t *)s;
}

static void nand_command(uint32_t op)
{
    uint32_t buf = *(uint16_t *)(g_nb + NB_BUFFER) >> 8 & 7u, block = *(uint16_t *)(g_nb + NB_BLOCK);
    uint32_t page = *(uint16_t *)(g_nb + NB_PAGE) >> 8;
    int block_ok = block < PL_NAND_BLOCKS, ok = block_ok && page < PL_NAND_PAGES;
    uint8_t *d = g_nb + buf * 512u, *s = g_nb + NB_SPARE + buf * 16u;
    uint8_t *a = g_nand + (block * PL_NAND_PAGES + page) * PL_NAND_CELL;

    if ((op == NAND_READ || op == NAND_READ_AGAIN) && ok) {
        copy(d, a, 512);
        copy(s, a + 512, 16);
    } else if ((op == NAND_PROGRAM || op == NAND_PROGRAM_SPARE) && ok) {     // the page too, or the spare alone
        if (op == NAND_PROGRAM)
            for (uint32_t i = 0; i < 512; i += 4)
                *(uint32_t *)(a + i) &= *(uint32_t *)(d + i);
        for (uint32_t i = 0; i < 16; i += 4)
            *(uint32_t *)(a + 512 + i) &= *(uint32_t *)(s + i);
        plat_flash_changed(a, PL_NAND_CELL);
        g_nand_gen++;
    } else if (op == NAND_ERASE && block_ok) {
        a = g_nand + block * PL_NAND_PAGES * PL_NAND_CELL;
        for (uint32_t i = 0; i < PL_NAND_PAGES * PL_NAND_CELL; i += 4)
            *(uint32_t *)(a + i) = 0xFFFFFFFFu;
        plat_flash_changed(a, PL_NAND_PAGES * PL_NAND_CELL);
        g_nand_gen++;
        ok = 1;
    } else if (op == NAND_READ_ID) {
        d[0] = 0xEC;                    // Samsung, 64 Mbit x8 1.8 V
        d[1] = 0x39;
        ok = 1;
    } else if (op == NAND_RESET || op == NAND_RESET_ALL) {
        ok = 1;
    } else if (ok) {
        mlog("NAND: unknown command %x", op);
        return;
    }
    *(uint16_t *)(g_nb + NB_STATUS) = ok ? 0 : 0x80;
    *(uint16_t *)(g_nb + NB_DONE) |= 0x8000u;
}

uint32_t nand_read(uint32_t off, unsigned size) { return rd(g_nb + off, size); }

void nand_write(uint32_t off, unsigned size, uint32_t v)
{
    if (off == NB_STATUS || off == NB_ID)
        return;
    if (off == NB_DONE && !(v & 0x8000u))
        v &= *(uint16_t *)(g_nb + NB_DONE);
    wr(g_nb + off, size, v);
    if (off == NB_COMMAND)
        nand_command(v & 0xFFu);
}

// ---------------------------------------------------------------- the NOR's command set (AMD's)
// Every operation is done at once. Reads never come here: the array is plain memory to the phone, so it is patched
// while an id is read out.

enum { NOR_UNLOCK_1 = 0xAA, NOR_UNLOCK_2 = 0x55, NOR_READ_ID = 0x90, NOR_PROGRAM = 0xA0, NOR_ERASE = 0x80,
       NOR_ERASE_BLOCK = 0x30, NOR_RESET = 0xF0, NOR_RESET_ALSO = 0xFF };

static struct {
    uint8_t n, program, erase, id;
    uint32_t id_at;
    uint16_t saved[4] __attribute__((aligned(4)));
} g_nc;

void nor_write(uint32_t pa, uint32_t v)
{
    static const uint16_t jedec[4] = { 0x00EC, 0x22F8, 0x0000, 0x001D };    // Samsung K5N28168TA
    uint16_t *w = (uint16_t *)(g_nor + (pa & ~1u));
    uint32_t cmd = v & 0xFFu;

    if (g_nc.program) {
        g_nc.program = 0;
        *w &= (uint16_t)v;
        plat_flash_changed(w, 2);
        g_nor_gen++;
        return;
    }
    if (cmd == NOR_RESET || (cmd == NOR_RESET_ALSO && !g_nc.n && !g_nc.erase)) {
        if (g_nc.id) {                  // DDR may have the id by now, and so may a save
            copy(g_nor + g_nc.id_at, (uint8_t *)g_nc.saved, sizeof g_nc.saved);
            plat_flash_changed(g_nor + g_nc.id_at, sizeof g_nc.saved);
            g_nor_gen++;
        }
        g_nc.id = g_nc.n = g_nc.erase = 0;
    } else if (g_nc.erase && (cmd == NOR_UNLOCK_1 || cmd == NOR_UNLOCK_2)) {
        ;
    } else if (g_nc.erase && cmd == NOR_ERASE_BLOCK) {
        uint32_t n = pa >= 0xFF0000u ? 0x2000u : 0x10000u;
        uint32_t *p = (uint32_t *)(g_nor + (pa & ~(n - 1u)));

        g_nc.erase = 0;
        for (uint32_t i = 0; i < n / 4u; i++)
            p[i] = 0xFFFFFFFFu;
        plat_flash_changed(p, n);
        g_nor_gen++;
    } else if ((!g_nc.erase && g_nc.n == 0 && cmd == NOR_UNLOCK_1) || (g_nc.n == 1 && cmd == NOR_UNLOCK_2)) {
        g_nc.n++;
    } else if (g_nc.n == 2 && cmd == NOR_READ_ID) {
        uint16_t *p;

        g_nc.n = 0;
        if (!g_nc.id) {
            g_nc.id = 1;
            g_nc.id_at = pa & ~0xFFFFu;
            p = (uint16_t *)(g_nor + g_nc.id_at);
            for (unsigned i = 0; i < 4; i++) {
                g_nc.saved[i] = p[i];
                p[i] = jedec[i];
            }
        }
    } else if (g_nc.n == 2 && cmd == NOR_PROGRAM) {
        g_nc.n = 0;
        g_nc.program = 1;
    } else if (g_nc.n == 2 && cmd == NOR_ERASE) {
        g_nc.n = 0;
        g_nc.erase = 1;
    } else {
        g_nc.n = g_nc.erase = 0;        // block locking and the like
    }
}

void flash_init(void)
{
    memset(g_nb, 0, sizeof g_nb);
    memset(&g_nc, 0, sizeof g_nc);
    g_nor_gen = g_nand_gen = 0;
}
