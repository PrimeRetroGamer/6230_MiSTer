// SPDX-License-Identifier: GPL-3.0-or-later
// Nokia 6230 on MiSTer: the DDR layout, shared by the monitor (core 1), n6230ctl (Linux) and the core (fpga/).
// Every DDR address of the project lives here; fpga/6230.sv, rtl/n6230_ddr.sv and rtl/n6230_audio.sv
// repeat the ones they use.
//
// Linux keeps mem=511M and the scaler uses 0x20000000-0x23FFFFFF. The phone uses 0x30000000-0x334FFFFF, only while the
// 6230 core is loaded: the menu core clears that range, so everything is set up after the load.
#ifndef N6230_PLATFORM_H
#define N6230_PLATFORM_H

// ---- the phone's memory. Its page table maps every address to itself, so these are its virtual addresses too.
#define PL_NOR_BASE         0x30000000u     // guest 0: 16 MB of NOR flash
#define PL_NOR_SIZE         0x01000000u
#define PL_NOR_DATA         0x00B00000u     // from here up the phone may write (its page table's own split)
#define PL_NOR_DATA_SIZE    (PL_NOR_SIZE - PL_NOR_DATA)
#define PL_SDRAM_BASE       0x31000000u     // guest 0x0A000000: 8 MB
#define PL_SDRAM_GPA        0x0A000000u
#define PL_SDRAM_SIZE       0x00800000u
#define PL_IRAM_BASE        0x31800000u     // guest 0x0C100000: 1 MB on the chip
#define PL_IRAM_GPA         0x0C100000u
#define PL_IRAM_SIZE        0x00100000u
#define PL_ROMMB_BASE       0x31900000u     // guest 0x0C000000: the boot ROM's page and the DSPs' windows (guest.c)
#define PL_ROMMB_GPA        0x0C000000u
#define PL_API_BASE         0x31A00000u     // guest 0x0C200000 and 0x0C210000: a page shared with each DSP
#define PL_API_GPA          0x0C200000u
#define PL_API_SIZE         0x00100000u

// The NAND: 1024 blocks of 16 pages of 528 bytes, data and spare together, as in saves/6230/nand.raw
#define PL_NAND_BASE        0x32000000u
#define PL_NAND_BLOCKS      1024u
#define PL_NAND_PAGES       16u
#define PL_NAND_CELL        528u
#define PL_NAND_SIZE        (PL_NAND_BLOCKS * PL_NAND_PAGES * PL_NAND_CELL)     // 0x840000

// A Java program to install (hps/ctl/java.c, hps/mon/install.c), where the phone itself has nothing
#define PL_PACK_BASE        0x32A00000u
#define PL_PACK_GPA         0x0D000000u
#define PL_PACK_SIZE        0x00400000u

// ---- the monitor
#define PL_SIM_BASE         0x32900000u     // the test SIM's files (hps/mon/sim.c)
#define PL_SIM_SIZE         0x00001000u
#define PL_MON_BASE         0x33000000u     // its image and stacks
#define PL_MON_SIZE         0x00100000u
#define PL_TT_BASE          0x33100000u     // its page tables
#define PL_REGS_BASE        0x33400000u     // what the phone last wrote to its registers, 0x0C300000-0x0C3FFFFF (dev.c)
#define PL_REGS_SIZE        0x00100000u

// ---- shared with Linux and the core, never cached by the monitor
#define PL_SHARED_BASE      0x33200000u
#define PL_STATUS_BASE      0x33200000u     // struct n6230st (n6230_status.h)
#define PL_CORE_BASE        0x33201000u     // the core's mailbox, below
#define PL_LOG_BASE         0x33210000u     // the monitor's text log
#define PL_LOG_SIZE         0x000F0000u
#define PL_PRESENT_BASE     0x33300000u     // the pictures the core shows: 128 x 128, RGB565
#define PL_FB_W             128u
#define PL_FB_H             128u
#define PL_PRESENT_STRIDE   0x00008000u
#define PL_PRESENT_SLOTS    4u
// The sound (fpga/rtl/n6230_audio.sv has these addresses too): a ring of 16-bit stereo frames, 48 kHz, left first. WR
// counts the frames the monitor has written since the phone started
#define PL_AUD_WR           0x33380000u
#define PL_AUD_RING         0x33381000u
#define PL_AUD_FRAMES       16384u
// Compressed sound, between the monitor and n6230dec (n6230_dec.h)
#define PL_DEC_BASE         0x333A0000u
#define PL_DEC_IN           0x333B0000u     // the stream's bytes
#define PL_DEC_IN_SIZE      0x00010000u
#define PL_DEC_PCM          0x333C0000u     // frames
#define PL_DEC_PCM_FRAMES   16384u
#define PL_DEC_VIN          0x333D0000u     // a clip's blocks
#define PL_DEC_VIN_SLOT     1024u
#define PL_DEC_VIN_SLOTS    16u
#define PL_DEC_VOUT         0x333D4000u     // its pictures: RGB565, no gaps between lines
#define PL_DEC_VOUT_SLOT    0x00008000u
#define PL_DEC_VOUT_SLOTS   2u
#define PL_DEC_SIZE         0x00044000u     // all five
// The phone's packet data, between the monitor and n6230net (n6230_net.h)
#define PL_NET_BASE         0x333E8000u
#define PL_NET_UP           0x333E9000u     // packets from the phone
#define PL_NET_DOWN         0x333EF000u     // packets to it
#define PL_NET_SLOTS        16u
#define PL_NET_SLOT         0x00000600u
#define PL_NET_SIZE         0x0000D000u     // all of it
// The memory card's requests to n6230ctl (n6230_card.h)
#define PL_CARD_IO          0x33392000u
#define PL_CARD_BUF         0x33398000u     // 32 KB
#define PL_WIN_END          (PL_REGS_BASE + PL_REGS_SIZE)

// The core's mailbox (fpga/rtl/n6230_ddr.sv).
// PUB, written by the monitor, read by the core at each vertical blank: bits 1:0 the slot to show, bit 31 set when
// there is one (else the screen is black), bits 15:8 how strongly the phone vibrates.
// The core writes the rest every millisecond, as two 64-bit words:
#define PL_CORE_PUB         (PL_CORE_BASE + 0x00u)
#define PL_PUB_VALID        0x80000000u
#define PL_PUB_VIBRA        8u
#define PL_CORE_MAGIC       (PL_CORE_BASE + 0x40u)  // N6230_CORE_MAGIC
#define PL_CORE_KEYS        (PL_CORE_BASE + 0x44u)  // the phone's keys held now (N6230K_*), and:
#define PL_KEYS_SPEED       24u                     // bits 26:24 the OSD's "CPU speed"
#define PL_CORE_BEAT        (PL_CORE_BASE + 0x48u)  // counts up: the core runs
#define PL_CORE_OSD         (PL_CORE_BASE + 0x4Cu)  // how often chosen in the OSD: bits 3:0 "Restart phone", bits
                                                    // 7:4 "Shutdown and exit". Bits 31:8 the pictures read from DDR
#define N6230_CORE_MAGIC    0x30333236u     // "6230"

// ---- the monitor's address space: a fixed window over the DDR above, outside everything the phone maps (it ends at
// 0x10000000), and the A9's private registers
#define MON_WIN_VA          0x80000000u
#define MON_WIN_PA          0x30000000u
#define MON_VA_OF(pa)       ((pa) - MON_WIN_PA + MON_WIN_VA)
#define MON_PERIPH_VA       0x90000000u     // HPS 0xFFF00000-0xFFFFFFFF

// Outer (L2) write-back: memory that only core 1 uses while the phone runs. The flash the saver reads stays out of it.
#define PL_OWB_NOR_HI       (PL_NOR_BASE + PL_NOR_DATA)

#define PL_GICC_BASE        0xFFFEC100u
#define PL_PTIMER_BASE      0xFFFEC600u
#define PL_GICD_BASE        0xFFFED000u
#define PL_L2C_PA           0xFFFEF000u     // PL310, the L2 cache
#define PL_GTIMER_PA        0xFFFEC200u     // the A9's global timer
#define PL_GTIMER_HZ        200000000u

// core 1's handover (hps/ctl/cpu1.c)
#define PL_RSTMGR_MPUMODRST     0xFFD05010u
#define PL_MPUMODRST_CPU1       0x2u
#define PL_SYSMGR_CPU1STARTADDR 0xFFD080C4u
#define PL_SCU_PWRST            0xFFFEC008u
#define PL_SCU_PWRST_CPU1       0x00000300u

// ---- the phone's keys: bit numbers in PL_CORE_KEYS (fpga/rtl/n6230_input.sv)
#define N6230K_UP           0u
#define N6230K_DOWN         1u
#define N6230K_LEFT         2u
#define N6230K_RIGHT        3u
#define N6230K_SELECT       4u
#define N6230K_LSOFT        5u
#define N6230K_RSOFT        6u
#define N6230K_CALL         7u
#define N6230K_END          8u
#define N6230K_STAR         9u
#define N6230K_HASH         10u
#define N6230K_DIGIT(d)     (11u + (d))     // 0-9: bits 11-20
#define N6230K_VOLUP        21u
#define N6230K_VOLDOWN      22u
#define N6230K_POWER        23u             // from n6230ctl only: the core has no such key
#define N6230K_COUNT        24u

#define CLOCK_PERIOD            (256u * 86400u)         // the phone's clock counts seconds of 256 days
#define CLOCK_REGS_LOST         0x00C01F00u  // its registers after a flat cell: the phone then asks for the time

#endif
