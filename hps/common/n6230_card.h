// SPDX-License-Identifier: GPL-3.0-or-later
// The phone's memory card: 1 GB, the most an MMC of its kind holds, as one FAT16 volume without a partition table.
// Shared by the monitor's card port (hps/mon) and n6230ctl's card worker (hps/ctl/card.c).
#ifndef N6230_CARD_H
#define N6230_CARD_H

#include <stdint.h>

#define N6230CARD_SECTOR    512u
#define N6230CARD_SECTORS   0x200000u
#define N6230CARD_BATCH     64u             // the most sectors in one request
#define N6230_FAT_LBA       1u
#define N6230_FAT_SECTORS   128u
#define N6230_ROOT_LBA      (N6230_FAT_LBA + 2u * N6230_FAT_SECTORS)
#define N6230_ROOT_SECTORS  32u
#define N6230_DATA_LBA      (N6230_ROOT_LBA + N6230_ROOT_SECTORS)
#define N6230_CLUSTER_SECTORS 64u
#define N6230_CLUSTERS      ((N6230CARD_SECTORS - N6230_DATA_LBA) / N6230_CLUSTER_SECTORS)

// The requests, at PL_CARD_IO, with the sectors in PL_CARD_BUF. Fields first, then a barrier, then the sequence number
// publishes a request or an answer. The buffer belongs to whoever published last.
#define N6230CARD_READ      1u
#define N6230CARD_WRITE     2u
struct n6230card_io {
    uint32_t request, op, lba, count;       // monitor
    uint32_t response, error;               // worker; an errno
    uint32_t sectors;                       // worker, before the phone starts: the card's size, 0 without one
    uint32_t ready;                         // worker: 1 once `sectors` is right
};

_Static_assert((N6230_CLUSTERS + 2u) * 2u <= N6230_FAT_SECTORS * N6230CARD_SECTOR, "the FAT holds every cluster");
_Static_assert(N6230_CLUSTERS >= 4085u && N6230_CLUSTERS < 65525u, "FAT16 by cluster count");

#endif
