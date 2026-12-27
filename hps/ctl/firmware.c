// SPDX-License-Identifier: GPL-3.0-or-later AND MPL-2.0
// The firmware as the phone sees it, from Nokia's service package for RH-12.
//
// A package file is a container: A2, the header's length (32 bits, big endian), the header, then records of
//   14 | address (32, big endian) | data sum | length (24, big endian) | header sum | data
// The program is enciphered from the address at 174 on; the phone's flash controller deciphers it as it is read. The
// language and content packs are plain. The cipher's structure and tables were published by the ngfxe project (MPL-2.0,
// https://github.com/defteame/ngfxe, tiku.rs); the code here is our own.
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "firmware.h"
#include "../common/n6230_files.h"
#include "../common/n6230_platform.h"

#define PACKAGE_MAX 0x1000000
#define PACKAGE_MARK 0xA2                // a package file's first byte
#define PACK_AT     0x940000u           // where a language or a content pack goes in the flash
#define CONTENT_AT  0x2Cu               // the content pack's one chunk
#define VERSION_AT  0x7527D4u

static const uint16_t ENCODE[16] = {
    0x5401, 0x0012, 0x2216, 0x80A8, 0x0010, 0x00A0, 0xF7FF, 0x0080,
    0xD5A9, 0x0212, 0x5400, 0xFFFF, 0x1000, 0x2212, 0x5000, 0x80A0
};
static const uint16_t LINEAR[23] = {
    0xE16C, 0x270B, 0xA21E, 0x0212, 0x3216, 0x775F, 0xAB4F, 0xBB5E, 0xA3BF, 0xA2A6, 0xFF6F, 0xD5ED,
    0xA3BF, 0xFFEF, 0x1212, 0x0080, 0x5401, 0x77F7, 0xFDED, 0xA2B6, 0xD509, 0x2200, 0x5481
};
static const struct { uint32_t mask; uint16_t v; } QUADRATIC[] = {
    { 0x24, 0x0080 }, { 0x48, 0x1000 }, { 0x108, 0x00A0 }, { 0x410, 0x5401 }, { 0x440, 0x80A0 }, { 0x600, 0x2216 },
    { 0x820, 0x5400 }, { 0x840, 0x2212 }, { 0x880, 0x0010 }, { 0x1040, 0xF7FF }, { 0x1800, 0x80A8 }, { 0x2008, 0x0012 },
    { 0x2020, 0x2216 }, { 0x2080, 0x5400 }, { 0x2200, 0xD5A9 }, { 0x4020, 0x80A8 }, { 0x4400, 0x0010 },
    { 0x8010, 0xA5ED }, { 0x8100, 0x1000 }, { 0x10040, 0x5000 }, { 0x10080, 0xD5A9 }, { 0x10100, 0x0212 },
    { 0x10800, 0x0080 }, { 0x20100, 0x5401 },
    { 0x20200, 0x0012 }, { 0x21000, 0x80A0 }, { 0x40080, 0x00A0 }
};

static uint32_t be(const uint8_t *p, int n)
{
    uint32_t v = 0;

    while (n--)
        v = v << 8 | *p++;
    return v;
}

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// ---- files

static uint8_t *load(const char *dir, const char *name, size_t *n)
{
    char path[512];
    uint8_t *d = NULL;

    *n = 0;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    if (fgetc(f) != PACKAGE_MARK) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    if (size > 5 && size <= PACKAGE_MAX && (d = malloc((size_t)size)) && fread(d, 1, (size_t)size, f) == (size_t)size) {
        *n = (size_t)size;
    } else {
        free(d);
        d = NULL;
    }
    fclose(f);
    return d;
}

static int store(const char *dir, const char *name, const uint8_t *d, size_t n)
{
    char path[512], part[520];

    snprintf(path, sizeof path, "%s/%s", dir, name);
    snprintf(part, sizeof part, "%s.part", path);
    FILE *f = fopen(part, "wb");
    if (!f)
        return -1;
    int bad = fwrite(d, 1, n, f) != n || fflush(f) || fsync(fileno(f));
    bad |= fclose(f);
    if (!bad)
        unlink(path);                       // replace.c says why. Without it, it is made again
    if (bad || rename(part, path)) {
        unlink(part);
        return -1;
    }
    sync();                                 // exFAT keeps the name and the size in memory at fsync
    return 0;
}

// The records of a package file, into `nor` unless that is NULL, and in `set` which bytes they are, unless that is. The
// first one's address; ~0: not a sound package file
static uint32_t unpack(const uint8_t *d, size_t n, uint8_t *nor, uint8_t *set)
{
    size_t at = 5;
    uint32_t first = ~0u;

    if (n < 5 || d[0] != PACKAGE_MARK || be(d + 1, 4) > n - 5)
        return ~0u;
    for (at += be(d + 1, 4); at < n;) {
        uint8_t head = 0, data = 0;

        if (n - at < 10 || d[at] != 0x14)
            return ~0u;
        uint32_t to = be(d + at + 1, 4), size = be(d + at + 6, 3);
        if (size > n - at - 10 || to > PL_NOR_SIZE || size > PL_NOR_SIZE - to)
            return ~0u;
        for (int i = 1; i < 9; i++)
            head += d[at + i];
        for (uint32_t i = 0; i < size; i++)
            data += d[at + 10 + i];
        if ((uint8_t)~head != d[at + 9] || (uint8_t)-data != d[at + 5])
            return ~0u;
        if (nor)
            memcpy(nor + to, d + at + 10, size);
        if (set)
            memset(set + to, 1, size);
        if (first == ~0u)
            first = to;
        at += 10 + size;
    }
    return first;
}

// ---- the program's cipher

static uint16_t pad(uint32_t at)        // what the address adds
{
    uint16_t v = 0;

    for (unsigned i = 0; i < 23; i++)
        if (at >> (i + 1) & 1u)
            v ^= LINEAR[i];
    for (unsigned i = 0; i < sizeof QUADRATIC / sizeof QUADRATIC[0]; i++)
        if ((at & QUADRATIC[i].mask) == QUADRATIC[i].mask)
            v ^= QUADRATIC[i].v;
    return v;
}

// The 16-bit key is the one that fits the stored sum and makes "bx lr" and zero common. Flash
// that the package leaves erased (not in `set`) is not enciphered
static int decipher(uint8_t *nor, const uint8_t *set)
{
    static uint16_t decode[65536];
    static uint32_t count[65536], summed[65536];
    uint32_t from = le32(nor + 0x174), end = le32(nor + 0x178), sum = le32(nor + 0x170) & 0xFFFFu,
             last = le32(nor + 0x1FC);
    uint16_t *w = (uint16_t *)nor;
    uint32_t best = 0, key = 0;

    if (from >= end || end > PACK_AT || (from & 1u))
        return -1;
    end = (end + 3u) & ~3u;
    if (last == ~0u || last >= end)
        last = end - 1u;
    memset(count, 0, sizeof count);
    memset(summed, 0, sizeof summed);
    for (uint32_t i = 0; i < 65536; i++) {
        uint16_t v = 0;

        for (int b = 0; b < 16; b++)
            if (i >> b & 1u)
                v ^= ENCODE[b];
        decode[v] = (uint16_t)i;
    }
    for (uint32_t at = from; at < end; at += 2) {
        uint16_t v = decode[w[at / 2] ^ pad(at)];

        if (!set[at])
            continue;
        w[at / 2] = v;
        count[v]++;
        if (at < last)
            summed[v]++;
    }
    for (uint32_t k = 0; k < 65536; k++) {
        uint32_t score = count[0x4770 ^ k] + count[k] + 1u, s = 0;

        if (score <= best)
            continue;
        for (uint32_t v = 0; v < 65536; v++)
            s += summed[v] * (v ^ k);
        if ((s & 0xFFFFu) == sum) {
            best = score;
            key = k;
        }
    }
    if (!best)
        return -1;
    for (uint32_t at = from; at < end; at += 2)
        if (set[at])
            w[at / 2] ^= (uint16_t)key;
    return 0;
}

// ---- the package

#define UNUSABLE        "Can't use this firmware.\nCheck that all files are\nRH-12 V 05.50."
#define NOT_PREPARED    "Firmware not prepared.\nRestart phone to retry.\nLog: " F_LOG

static const char *failed(const char *text, const char *name, const char *why)     // why goes to the log
{
    printf("firmware: %s: %s\n", name, why);
    return text;
}

const char *firmware_make(const char *dir)
{
    enum { PROGRAM, LANGUAGE, CONTENT, KINDS };
    uint8_t *file[KINDS] = { NULL }, *nor = NULL, *set = NULL;
    size_t size[KINDS] = { 0 };
    const char *why = NULL;
    struct dirent **list = NULL;
    int files = scandir(dir, &list, NULL, alphasort);

    for (int i = 0; i < files; i++) {       // of several language packs, the first by name
        const char *name = list[i]->d_name;
        size_t n;
        uint8_t *p = why ? NULL : load(dir, name, &n);
        uint32_t at = p ? unpack(p, n, NULL, NULL) : ~0u;
        int kind = at == PACK_AT ? strstr(name, "ucp") || strstr(name, "UCP") ? CONTENT : LANGUAGE : PROGRAM;

        if (at != PACK_AT && at) {
            if (p)
                why = failed(UNUSABLE, name, "damaged");
            free(p);
        } else if (file[kind]) {
            free(p);
        } else {
            file[kind] = p;
            size[kind] = n;
        }
        free(list[i]);
    }
    free(list);
    if (!why && !file[PROGRAM] && !file[LANGUAGE] && !file[CONTENT])
        why = "Firmware files missing.\nCopy the 05.50 files to\ngames/6230/firmware";
    else if (!why && (!file[PROGRAM] || !file[LANGUAGE]))
        why = failed(UNUSABLE, file[PROGRAM] ? "the language pack" : "the .500 file", "missing");
    if (!why && (!(nor = malloc(PL_NOR_SIZE)) || !(set = calloc(1, PL_NOR_SIZE))))
        why = failed(NOT_PREPARED, "nor.bin", "out of memory");
    if (!why) {
        memset(nor, 0xFF, PL_NOR_SIZE);
        unpack(file[PROGRAM], size[PROGRAM], nor, set);
        if (decipher(nor, set) || memcmp(nor + VERSION_AT, "V 05.50", 7))
            why = failed(UNUSABLE, "the .500 file", "not RH-12 V 05.50");
    }
    if (!why && file[CONTENT]) {        // first: with nor.bin the work is done
        uint32_t n;

        unpack(file[CONTENT], size[CONTENT], nor, NULL);
        n = le32(nor + PACK_AT + CONTENT_AT + 4u);
        if (memcmp(nor + PACK_AT + CONTENT_AT + 8u, "NAMF", 4) || n > PL_PACK_SIZE ||
            n > PL_NOR_SIZE - PACK_AT - CONTENT_AT)
            why = failed(UNUSABLE, "the content pack", "damaged");
        else if (store(dir, "content.bin", nor + PACK_AT + CONTENT_AT, n))
            why = failed(NOT_PREPARED, "content.bin", "not saved");
        memset(nor + PACK_AT, 0xFF, PL_NOR_SIZE - PACK_AT);
    }
    if (!why) {
        unpack(file[LANGUAGE], size[LANGUAGE], nor, NULL);
        if (store(dir, "nor.bin", nor, PL_NOR_SIZE))
            why = failed(NOT_PREPARED, "nor.bin", "not saved");
    }
    if (!why)
        puts("firmware: nor.bin and content.bin made");
    for (int i = 0; i < KINDS; i++)
        free(file[i]);
    free(nor);
    free(set);
    return why;
}
