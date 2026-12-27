// SPDX-License-Identifier: GPL-3.0-or-later
// What the 6230's sound DSP plays, as 48 kHz stereo, 5 ms at a time: its synthesiser (the start-up tune, ringtones),
// mixed here with the tones (tone.c) and the music (music.c). dsp.c hands it the requests, plat_audio() takes the
// frames.
//
// Tunes: standard MIDI files in the DSP's memory, played with the instrument bank in the language pack (PPM chunk
// "MIDI"), a Beatnik resource file ("IREZ"): INST instruments with key ranges and units (an envelope, a low-pass
// filter, vibrato and other modulation), and 'snd ' samples, 16-bit mono. The DSP runs Beatnik's engine; what the units
// do follows its published source, miniBAE (see NOTICE.md).
// The MCU names memory to the DSP as (address - 0x0A400000) / 2, and keeps each 16-bit word's first byte in its high
// half. The song's descriptor (E9/04): byte 0x22 the volume (0-127), 0x2C the MIDI file, 0x30 its length.
// Not played: reverb.
#include "dev.h"
#include "../common/n6230_platform.h"

#define RATE        48000u
#define STEP        (HZ / 200u)         // 5 ms
#define FRAMES      240u                // in a step
#define MS_FRAMES   48u                 // in a millisecond, the synthesiser's own step
#define DSP_MEM     0x0A400000u
#define PPM         0x940000u           // the language pack, in the NOR
#define VOICES      24u
#define TRACKS      32u
#define STAGES      8u
#define LFOS        4u                  // the bank's instruments have three at most; one more for the modulation wheel
#define DELAY       128u                // samples a resonant filter looks back at most
#define EVENTS      64u                 // MIDI events in one ms; the rest follow in the next
#define TAIL        2000u               // ms the last notes may ring after the tune's end
#define SHORTEST    100u                // ms: an empty tune played in a loop would keep the phone from its other work

static const uint32_t SEMI[13] = { 65536, 69433, 73562, 77936, 82570, 87480, 92682,
                                   98193, 104032, 110218, 116772, 123715, 131072 };     // 2^(n/12), 16.16

static int32_t g_mix[FRAMES][2];
static uint64_t g_at;                   // when the next step is due
static int g_busy;

static int differ(const uint8_t *p, const char *s, uint32_t n)
{
    while (n && *p == (uint8_t)*s)
        p++, s++, n--;
    return n != 0;
}

void snd_wake(void)
{
    if (!g_busy)
        g_at = g_now;
    g_busy = 1;
}

// ---------------------------------------------------------------- the instrument bank

static const uint8_t *g_bank, *g_bank_end;

// the PPM's chunk "MIDI" (its tags are stored as little-endian words) and the resource file in it. Where the chunks
// begin depends on the word at 0x34: 0 or ~0 is the longer head's
static void bank_find(void)
{
    const uint8_t *b = g_nor + PPM, *e = g_nor + PL_NOR_DATA, *c;

    g_bank = 0;
    if (differ(b, "\0MPP", 4))
        return;
    for (c = b + (le32(b + 0x34) + 1u > 1u ? 0x2C : 0x44); c + 0x24 < e; ) {
        uint32_t n = le32(c + 4);

        if (n < 0x24u || n > (uint32_t)(e - c))
            return;
        if (!differ(c + 8, "IDIM", 4)) {
            if (!differ(c + 0x24, "IREZ", 4)) {
                g_bank = c + 0x24;
                g_bank_end = c + n;
            }
            return;
        }
        c += (n + 3u) & ~3u;
    }
}

// a resource and its length, or 0. An entry: offset of the next, type, id, a name with its length before it, length,
// data
static const uint8_t *res(const char *type, uint32_t id, uint32_t *len)
{
    const uint8_t *p = g_bank + 12, *d;

    if (!g_bank)
        return 0;
    for (uint32_t n = be32(g_bank + 8); n && p + 17 <= g_bank_end; n--) {
        if (be32(p + 8) == id && !differ(p + 4, type, 4)) {
            d = p + 17 + p[12];
            *len = be32(d - 4);
            return d <= g_bank_end && *len <= (uint32_t)(g_bank_end - d) ? d : 0;
        }
        if (be32(p) <= (uint32_t)(p - g_bank) || be32(p) >= (uint32_t)(g_bank_end - g_bank))
            return 0;
        p = g_bank + be32(p);
    }
    return 0;
}

// ---------------------------------------------------------------- voices

#define ONE         (1u << 30)
enum { LINE, SUST, LAST };
enum { PITCH, VOLUME, AMOUNT, RESONANCE };

// A modulation: an envelope times a wave, plus the envelope times dc
struct lfo {
    uint32_t to, wave;                  // what it moves; the wave's four letters
    uint32_t phase, inc;                // a period is 2^32; inc 0: no wave
    int32_t depth, dc;
    int wheel;                          // its depth follows the modulation wheel
    const uint8_t *st;                  // the envelope's stages in the bank, 65536 = 1
    uint32_t stages, stage, t, ms;      // the stage now, the ms spent in it and its length
    int32_t from, level, to_level, slope;   // slope in 1/256 a ms
    uint32_t decay;                     // what a falling sustain has left, ONE = 1
    int released;
};

// The low-pass filter: y = x (1 - amount) + amount y[-1], and with resonance also - resonance (1 - amount) y[-delay].
// amount and resonance 256 = 1
struct filter {
    int on;
    int32_t freq, res, amount;          // the instrument's; freq: 256 times the delay, or 0 and below: from the key
    int32_t y, last;                    // the last output; the same less a trace, against a constant offset
    int32_t delay;                      // the one in use, which follows slowly
    uint32_t n;
    int16_t z[DELAY];                   // earlier outputs / 4: a resonance rises above the sample's own range
};

static struct voice {
    int on, held, pedal;                // sounding; its key is down; only the pedal holds it
    uint32_t ch, key, age;
    const uint8_t *pcm;
    uint32_t frames, loop, end;         // end 0: no loop
    uint32_t pos, frac, rate;           // frac 16 bits; rate as sampled, 16.16 Hz
    uint32_t lfos;
    struct lfo lfo[LFOS];
    struct filter f;
    int32_t semis;                      // from the sample's own pitch, in 1/256
    uint32_t vol;                       // velocity and the key range's volume, 4096 = 1
    int32_t gl, gr;                     // the gains the last millisecond ended with
    struct { int32_t level; uint32_t ms; uint32_t type; } st[STAGES];
    uint32_t stages, stage, t;          // the stage now, and the ms spent in it
    int32_t env, level, from;           // 4096 = 1; env = level * decay
    uint32_t decay;                     // what a falling sustain has left, ONE = 1
    int sustains;                       // known at its release: the envelope has a stage to hold
} g_v[VOICES];
static struct chan {
    uint32_t prog, bank, vol, expr, pan, pedal, mod;
    int32_t bend;                       // 8192 = the whole range
    int32_t range;                      // semitones each way
    uint32_t param;                     // the registered parameter that controller 6 sets
} g_ch[16];
#define NO_PARAM    0x3FFFu
#define BEND_RANGE  0u
static uint32_t g_age;

static uint32_t pitch(uint32_t rate, int32_t semis)     // rate * 2^(semis / 3072), as a step of 16.16 samples a frame
{
    int32_t oct = semis >= 0 ? semis / 3072 : -((3071 - semis) / 3072), r = semis - oct * 3072;
    uint32_t i = (uint32_t)r >> 8, m = SEMI[i] + ((SEMI[i + 1] - SEMI[i]) * ((uint32_t)r & 255u) >> 8);
    uint64_t s = (uint64_t)rate * m / RATE >> 16;

    s = oct >= 0 ? s << (oct > 8 ? 8 : oct) : s >> (oct < -16 ? 16 : -oct);
    return s > 0xFFFFFFu << 4 ? 0xFFFFFFu << 4 : (uint32_t)s;
}

static int32_t clip(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

static int32_t be32_clip(const uint8_t *p, int32_t most) { return clip((int32_t)be32(p), -most, most); }

static uint32_t stage_type(const uint8_t *p) { return p[0] == 'S' ? SUST : p[1] == 'A' ? LAST : LINE; }

// ms in which a sustain with this negative level halves the sound: microseconds, or 1-19 for one of the engine's own
// times
static uint32_t half_life(int32_t level)
{
    static const uint16_t TIMES[20] = { 15000, 10000, 5000, 4000, 3000, 2500, 2000, 1500, 1000, 700,
                                        500, 400, 250, 200, 150, 150, 100, 100, 100, 100 };
    uint32_t n = 0u - (uint32_t)level;

    return n < 20u ? TIMES[n] : n / 1000u + 1u;
}

// one millisecond of a fall with this half-life: a part of ln 2 / ms
static uint32_t fade(uint32_t decay, uint32_t ms) { return decay - decay / (ms * 65u) * 45u; }

static int32_t faded(int32_t level, uint32_t decay) { return (int32_t)((int64_t)level * decay >> 30); }

static void lfo_stage(struct lfo *l, uint32_t k)
{
    const uint8_t *p = l->st + 12u * k;

    l->stage = k;
    l->t = 0;
    l->from = l->level;
    if (k >= l->stages)
        return;                         // it stays where it is
    if (stage_type(p + 8) == SUST) {
        l->ms = (int32_t)be32(p) < 0 ? half_life((int32_t)be32(p)) : 0;     // 0: held
        return;
    }
    l->to_level = be32_clip(p, 0x7FFFF);
    l->ms = be32(p + 4) / 1000u;
    l->slope = l->ms ? (l->to_level - l->from) * 256 / (int32_t)l->ms : 0;
}

static struct lfo *lfo_add(struct voice *v, uint32_t to, uint32_t period, int32_t depth, int32_t dc)
{
    struct lfo *l = &v->lfo[v->lfos++];

    memset(l, 0, sizeof *l);
    l->to = to;
    l->inc = period >= 1000u ? (uint32_t)(4294967296000ull / period) : 0;
    l->depth = depth;
    l->dc = dc;
    l->level = 65536;
    l->decay = ONE;
    return l;
}

// one unit of an instrument from p on: where the next begins, or 0 when it is not understood
static const uint8_t *unit(struct voice *v, const uint8_t *p, const uint8_t *e)
{
    static const struct { char tag[5]; uint8_t to; } MOVES[] = {
        { "PITC", PITCH }, { "VOLU", VOLUME }, { "LPAM", AMOUNT }, { "LPRE", RESONANCE } };
    const uint8_t *tag = p;
    uint32_t n, i;

    if (e - p < 5)
        return 0;
    if (!differ(tag, "LPGF", 4)) {
        if (e - p < 16)
            return 0;
        v->f.freq = clip((int32_t)be32(p + 4), -127, 0x7FFF);
        v->f.res = be32_clip(p + 8, 0x7FFF);
        v->f.amount = be32_clip(p + 12, 0x7FFF);
        v->f.on |= v->f.res || v->f.amount;
        return p + 16;
    }
    n = p[4];
    p += 5;
    if (n > STAGES || (uint32_t)(e - p) < 12u * n)
        return 0;
    if (!differ(tag, "ADSR", 4)) {
        for (i = 0; i < n; i++, p += 12) {
            v->st[i].level = be32_clip(p, 0x3FFFFFFF);
            v->st[i].ms = be32(p + 4) / 1000u;
            v->st[i].type = stage_type(p + 8);
        }
        v->stages = n;
        return p;
    }
    for (i = 0; i < 4u; i++)
        if (!differ(tag, MOVES[i].tag, 4)) {
            const uint8_t *w = p + 12u * n;     // period in microseconds, wave, dc, depth
            struct lfo *l;

            if (e - w < 16)
                return 0;
            if (v->lfos < LFOS - 1u && (be32(w + 8) || be32(w + 12))) {
                l = lfo_add(v, MOVES[i].to, be32(w), be32_clip(w + 12, 0x7FFF), be32_clip(w + 8, 0x7FFF));
                l->wave = be32(w + 4);
                l->st = p;
                l->stages = n;
                l->level = 0;
                lfo_stage(l, 0);
                v->f.on |= MOVES[i].to >= AMOUNT;
            }
            return w + 16;
        }
    return 0;
}

static void units(struct voice *v, const uint8_t *p, const uint8_t *e)
{
    uint32_t n = 0;

    v->stages = v->lfos = 0;
    memset(&v->f, 0, sizeof v->f);
    if (e - p >= 19 && be16(p) == 0x8000u && !p[4] && !p[5]) {  // the end mark, two empty names, 12 zeros, a count
        n = p[18];
        p += 19;
    }
    for (; n && p; n--)
        p = unit(v, p, e);
    lfo_add(v, PITCH, 180000, 64, 0)->wheel = 1;
    if (!v->stages) {                   // none: on, then off in 20 ms
        v->stages = 2;
        v->st[0].level = 4096;
        v->st[0].type = SUST;
        v->st[1].level = 0;
        v->st[1].ms = 20;
        v->st[1].type = LAST;
    }
    v->stage = v->t = 0;
    v->from = v->level = 0;
    v->decay = ONE;
}

// one millisecond of the envelope. A sustain with a negative level lets the sound fade, and what follows stays as faint
static void env_ms(struct voice *v)
{
    while (v->stage < v->stages) {
        int32_t to = v->st[v->stage].level;
        uint32_t ms = v->st[v->stage].ms;

        if (v->st[v->stage].type == SUST) {
            if (!v->stage)
                v->level = to;
            if (to < 0)
                v->decay = fade(v->decay, half_life(to));
            v->env = faded(v->level, v->decay);
            if (to < 0 && v->env < 4)
                v->on = 0;
            return;
        }
        if (v->t < ms) {
            v->t++;
            v->level = v->from + (int32_t)((int64_t)(to - v->from) * v->t / (int32_t)ms);
            v->env = faded(v->level, v->decay);
            return;
        }
        v->level = v->from = to;
        v->t = 0;
        if (v->st[v->stage].type == LAST) {
            v->stage = v->stages;
            break;
        }
        v->stage++;
    }
    // past the last stage: silent, or let go at whatever level that was. A key still down holds it, and so does a
    // sample that has an end of its own
    v->env = faded(v->level, v->decay);
    if (v->env <= 0 || (!v->held && (v->end || v->sustains)))
        v->on = 0;
}

static void release(struct voice *v)
{
    uint32_t k;

    v->held = v->pedal = 0;
    for (k = 0; k < v->stages && v->st[k].type != SUST; k++)
        ;
    v->sustains = k < v->stages;
    if (!v->sustains || v->stage > k)
        return;                         // a sound that runs to its own end, or one already let go
    v->stage = k + 1;
    v->t = 0;
    v->from = v->level;
    if (v->stage >= v->stages)
        v->on = 0;
}

static void note_off(uint32_t ch, uint32_t key)
{
    for (uint32_t i = 0; i < VOICES; i++)
        if (g_v[i].on && g_v[i].held && !g_v[i].pedal && g_v[i].ch == ch && g_v[i].key == key) {
            if (g_ch[ch].pedal)
                g_v[i].pedal = 1;
            else
                release(&g_v[i]);
        }
}

static void note_on(uint32_t ch, uint32_t key, uint32_t vel)
{
    const struct chan *c = &g_ch[ch];
    const uint8_t *in, *s, *q, *end;
    uint32_t n, sn, snd, root, percent = 100, splits, i, best = 0, id;
    struct voice *v;

    note_off(ch, key);
    id = ch == 9 ? 128u + key : (c->bank == 1u ? 256u : 0u) + c->prog;
    in = res("INST", id, &n);
    if (!in && ch != 9)
        in = res("INST", c->prog, &n);
    if (!in || n < 16u)
        return;
    end = in + n;
    // 0 sample, 2 root key, 5 and 6 flags, 8 and 10 a root key and volume, 12 key ranges of 8 bytes, then words to skip
    snd = be16(in);
    root = be16(in + 2);
    splits = be16(in + 12);
    q = in + 14 + 8 * splits;
    if (q + 2 > end)
        return;
    if (splits) {
        for (i = 0, q = in + 14; i < splits && (key < q[0] || key > q[1]); i++)
            q += 8;
        if (i == splits)
            return;
        snd = be16(q + 2);
        if (in[6] & 8u)
            root = be16(q + 4);
        percent = be16(q + 6);
        q = in + 14 + 8 * splits;
    } else {
        if (in[6] & 8u && be16(in + 8))
            root = be16(in + 8);
        percent = be16(in + 10);
    }
    s = res("snd ", snd, &sn);
    // a sampled-sound resource: format 1, its header at 20 with the extended layout (0xFF at +20), 16-bit samples from
    // 84 on
    if (!s || sn < 84u || s[40] != 0xFFu || be16(s + 68) != 16u) {
        static uint32_t told;

        if (told++ < 4u)
            mlog("synth: sample %u of instrument %u is not understood", snd, id);
        return;
    }
    for (i = 0; i < VOICES && g_v[best].on; i++)        // a free voice, else one let go, else the oldest
        if (!g_v[i].on || g_v[i].held < g_v[best].held || (g_v[i].held == g_v[best].held && g_v[i].age < g_v[best].age))
            best = i;
    v = &g_v[best];
    v->frames = be32(s + 42);
    if (v->frames > (sn - 84u) / 2u)
        v->frames = (sn - 84u) / 2u;
    if (v->frames < 2u)
        return;
    v->pcm = s + 84;
    v->rate = be32(s + 28);
    v->loop = be32(s + 32);
    v->end = be32(s + 36);
    if (in[5] & 0x20u || v->end > v->frames || v->loop > v->end || v->end - v->loop < 8u)
        v->end = 0;
    v->semis = in[6] & 0x40u ? 0 : ((int32_t)key - (int32_t)(root ? root : s[41])) * 256;
    v->vol = vel * (percent ? percent : 100u) * 4096u / 12700u;
    v->ch = ch;
    v->key = key;
    v->age = ++g_age;
    v->pos = v->frac = 0;
    v->gl = v->gr = 0;
    q += 2 + 2 * be16(q);
    units(v, q, end);
    v->on = v->held = 1;
    v->pedal = 0;
}

static int32_t mul16(int32_t a, int32_t b) { return (int32_t)((int64_t)a * b >> 16); }

static int32_t wave(uint32_t kind, uint32_t phase)      // -65536 to 65536
{
    int32_t w = (int32_t)(phase >> 16);

    switch (kind >> 8) {
    case 0x535155: return ((kind & 0xFFu) == '2') == (w > 32768) ? -65536 : 65536;          // SQUA, SQU2
    case 0x534157: return (kind & 0xFFu) == '2' ? (w - 32768) * 2 : (32768 - w) * 2;        // SAWT, SAW2
    }
    return (w > 32768 ? 65536 - w : w) * 4 - 65536;     // the engine's sine is a triangle, too
}

// one millisecond of a modulation: what it adds now
static int32_t lfo_ms(struct lfo *l, int held, uint32_t wheel)
{
    int32_t env, depth = l->wheel ? l->depth * (int32_t)wheel / 127 : l->depth;
    uint32_t k;

    if (!held && !l->released) {        // let go: on to the stage after the sustain, or to the last
        l->released = 1;
        for (k = 0; k < l->stages && stage_type(l->st + 12u * k + 8) == LINE; k++)
            ;
        if (l->stage < l->stages && k < l->stages)
            lfo_stage(l, k + (stage_type(l->st + 12u * k + 8) == SUST));
    }
    while (l->stage < l->stages) {
        uint32_t type = stage_type(l->st + 12u * l->stage + 8);

        if (type == SUST) {
            if (l->ms)
                l->decay = fade(l->decay, l->ms);
            break;
        }
        if (l->t < l->ms) {
            l->level = l->from + (int32_t)((int64_t)l->slope * ++l->t >> 8);
            break;
        }
        l->level = l->to_level;
        lfo_stage(l, type == LAST ? l->stages : l->stage + 1u);
    }
    env = faded(l->level, l->decay);
    l->phase += l->inc;
    return (l->inc ? mul16(mul16(env, depth), wave(l->wave, l->phase)) : 0) + mul16(env, l->dc);
}

static int32_t at(const struct voice *v, uint32_t i) { return (int16_t)be16(v->pcm + 2 * i); }

// the sample at the voice's place, which moves on by step; 0 at its end
static int next(struct voice *v, uint32_t step, int32_t *x)
{
    int32_t a, b;

    if (v->end) {
        while (v->pos >= v->end)
            v->pos -= v->end - v->loop;
    } else if (v->pos >= v->frames) {
        v->on = 0;
        return 0;
    }
    a = at(v, v->pos);
    b = v->pos + 1u == v->end ? at(v, v->loop) : v->pos + 1u < v->frames ? at(v, v->pos + 1u) : 0;
    *x = a + ((b - a) * (int32_t)(v->frac >> 2) >> 14);
    v->frac += step;
    v->pos += v->frac >> 16;
    v->frac &= 0xFFFFu;
    return 1;
}

// a millisecond through the filter. It runs at 16 kHz, the DSP's rate: its sound depends on that
static uint32_t filtered(struct voice *v, uint32_t step, const int32_t *move, int32_t semis, int32_t *x)
{
    struct filter *f = &v->f;
    int32_t amount = clip(f->amount + move[AMOUNT], -255, 255) * 256, res = clip(f->res + move[RESONANCE], 0, 256);
    int32_t in = 65536 - (amount < 0 ? -amount : amount), back = amount < 0 ? 0 : -(in * res >> 8);
    int32_t delay = f->freq, s = 0;
    uint32_t i;

    if (delay <= 0) {               // a quarter of the note's period at 22,050 Hz, taken down to 63 or less by octaves
        for (delay = (int32_t)pitch(615744000u, (45 + f->freq) * 256 - semis); delay >= 64 * 256; delay /= 2)
            ;
        delay += 128;
    }
    delay = clip(delay, 0x200, (int32_t)(DELAY - 1u) * 256);
    if (!f->delay)
        f->delay = delay;
    for (i = 0; i < MS_FRAMES; i += 3) {
        int32_t y;

        if (!next(v, step * 3u, &s))
            break;
        if (!(i % 12u))
            f->delay += (delay - f->delay) >> 5;
        y = (int32_t)(((int64_t)s * in + (int64_t)f->last * amount
                       + (int64_t)f->z[(f->n - (uint32_t)(f->delay >> 8)) % DELAY] * 4 * back) >> 16);
        y = clip(y, -131071, 131071);   // times the largest gain that still fits 32 bits
        f->z[f->n++ % DELAY] = (int16_t)(y >> 2);
        f->last = y - (y >> 9);
        x[i] = f->y + mul16(y - f->y, 21845);           // and up to 48 kHz in straight lines
        x[i + 1u] = f->y + mul16(y - f->y, 43691);
        x[i + 2u] = f->y = y;
    }
    return i;
}

static void voice_ms(struct voice *v, int32_t (*out)[2], uint32_t volume)
{
    const struct chan *c = &g_ch[v->ch];
    int32_t move[4] = { 0, 0, 0, 0 }, bend, gl, gr, dl, dr, x[MS_FRAMES];
    uint32_t step, g, i, n;

    for (i = 0; i < v->lfos; i++)
        if (!v->lfo[i].wheel || c->mod)
            move[v->lfo[i].to] += lfo_ms(&v->lfo[i], v->held, c->mod);
    bend = (v->ch == 9 ? 0 : c->bend * c->range * 256 / 8192) + move[PITCH];
    step = pitch(v->rate, v->semis + bend);
    env_ms(v);
    // four factors: 12 bits each, channel volume and expression as 0-127
    g = (uint32_t)(v->on ? v->env : 0) * v->vol >> 12;
    if (move[VOLUME])
        g = (uint32_t)((uint64_t)g * (uint32_t)clip(4096 + move[VOLUME], 0, 0x7FFF) >> 12);
    g = g * (c->vol * c->expr) / 16129u;
    g = g * volume / 127u;
    if (g > 0x7FFFu)
        g = 0x7FFFu;
    gl = (int32_t)(g * (c->pan > 64u ? 127u - c->pan : 64u) / 64u);
    gr = (int32_t)(g * (c->pan < 64u ? c->pan : 64u) / 64u);
    dl = gl - v->gl;
    dr = gr - v->gr;
    if (v->f.on)
        n = filtered(v, step, move, (int32_t)v->key * 256 + bend, x);
    else
        for (n = 0; n < MS_FRAMES && next(v, step, &x[n]); n++)
            ;
    for (i = 0; i < n; i++) {
        out[i][0] += x[i] * ((v->gl + dl * (int32_t)(i + 1u) / (int32_t)MS_FRAMES) >> 1) >> 13;
        out[i][1] += x[i] * ((v->gr + dr * (int32_t)(i + 1u) / (int32_t)MS_FRAMES) >> 1) >> 13;
    }
    v->gl = gl;
    v->gr = gr;
}

// ---------------------------------------------------------------- the song

static struct {
    int on, over;                       // over: no track has anything left
    const uint8_t *m;                   // the MIDI file, its 16-bit words swapped
    uint32_t len, volume, tracks, div, tempo;
    uint32_t ms, tail;                  // ms since the start; since the last event
    uint64_t tick;                      // 16.16
    struct { uint32_t start, at, end, run; uint32_t next; int done; } t[TRACKS];
} g_song;

static uint32_t mb(uint32_t i) { return i < g_song.len ? g_song.m[i ^ 1u] : 0u; }

static uint32_t var(uint32_t k)
{
    uint32_t v = 0, b, n = 0;

    do {
        b = mb(g_song.t[k].at++);
        v = v << 7 | (b & 0x7Fu);
    } while (b & 0x80u && ++n < 4u);
    return v;
}

static void control(uint32_t ch, uint32_t c, uint32_t v)
{
    struct chan *h = &g_ch[ch];
    uint32_t i;

    switch (c) {
    case 0: h->bank = v; break;
    case 1: h->mod = v; break;
    case 6:
        if (h->param == BEND_RANGE)
            h->range = (int32_t)v;
        break;
    case 7: h->vol = v; break;
    case 10: h->pan = v; break;
    case 11: h->expr = v; break;
    case 64:
        h->pedal = v >= 64u;
        for (i = 0; !h->pedal && i < VOICES; i++)
            if (g_v[i].on && g_v[i].pedal && g_v[i].ch == ch)
                release(&g_v[i]);
        break;
    case 98: case 99: h->param = NO_PARAM; break;       // a maker's own parameter
    case 100: h->param = (h->param & 0x3F80u) | v; break;
    case 101: h->param = (h->param & 0x7Fu) | v << 7; break;
    case 121:
        h->expr = 127;
        h->bend = 0;
        h->mod = 0;
        h->pedal = 0;
        h->param = NO_PARAM;
        break;
    case 120: case 123:
        for (i = 0; i < VOICES; i++)
            if (g_v[i].on && g_v[i].ch == ch) {
                if (c == 120u)
                    g_v[i].on = 0;
                else if (g_v[i].held)
                    release(&g_v[i]);
            }
        break;
    }
}

// one event of track k
static void event(uint32_t k)
{
    uint32_t b = mb(g_song.t[k].at), n, ch, a, c;

    if (b & 0x80u)
        g_song.t[k].at++;
    else
        b = g_song.t[k].run;
    if (b < 0x80u) {
        g_song.t[k].done = 1;           // no status byte to go by: damaged
        return;
    }
    if (b >= 0xF0u) {
        c = b == 0xFFu ? mb(g_song.t[k].at++) : 0x100u;
        n = var(k);
        if (c == 0x51u && n == 3u) {
            a = mb(g_song.t[k].at) << 16 | mb(g_song.t[k].at + 1u) << 8 | mb(g_song.t[k].at + 2u);
            g_song.tempo = a ? a : 500000u;
        }
        g_song.t[k].at += n;
        if (c == 0x2Fu)
            g_song.t[k].done = 1;
        return;
    }
    g_song.t[k].run = b;
    ch = b & 15u;
    a = mb(g_song.t[k].at++) & 0x7Fu;
    c = (b & 0xE0u) == 0xC0u ? 0u : mb(g_song.t[k].at++) & 0x7Fu;
    switch (b >> 4) {
    case 8: note_off(ch, a); break;
    case 9:
        if (c)
            note_on(ch, a, c);
        else
            note_off(ch, a);
        break;
    case 11: control(ch, a, c); break;
    case 12: g_ch[ch].prog = a; break;
    case 14: g_ch[ch].bend = (int32_t)(c << 7 | a) - 8192; break;
    }
}

int snd_song(uint32_t desc)
{
    uint32_t pa = DSP_MEM + 2u * desc, at_, i, n;
    const uint8_t *d = plat_ram(pa, 0x40);

    snd_close();
    if (!d)
        return 0;
#define DW(o) ((uint32_t)d[(o) + 1] << 24 | (uint32_t)d[o] << 16 | (uint32_t)d[(o) + 3] << 8 | d[(o) + 2])
    pa = DSP_MEM + 2u * DW(0x2C);
    g_song.len = DW(0x30);
    g_song.volume = d[0x22] & 0x7Fu;
#undef DW
    if (g_song.len < 22u || g_song.len > 0x100000u || !(g_song.m = plat_ram(pa, (g_song.len + 1u) & ~1u)))
        return 0;
    if (mb(0) != 'M' || mb(1) != 'T' || mb(2) != 'h' || mb(3) != 'd') {
        mlog("synth: no MIDI file at %08x", pa);
        g_song.m = 0;
        return 0;
    }
    g_song.div = mb(12) << 8 | mb(13);
    if (!g_song.div || g_song.div & 0x8000u)
        g_song.div = 480;
    g_song.tracks = 0;
    n = mb(10) << 8 | mb(11);
    for (at_ = 8u + (mb(6) << 8 | mb(7)), i = 0; i < n && i < TRACKS && at_ + 8u <= g_song.len; i++) {
        uint32_t len = mb(at_ + 4) << 24 | mb(at_ + 5) << 16 | mb(at_ + 6) << 8 | mb(at_ + 7);

        at_ += 8;
        if (len > g_song.len - at_)
            len = g_song.len - at_;
        g_song.t[i].start = at_;
        g_song.t[i].end = at_ += len;
        g_song.tracks++;
    }
    if (!g_bank)
        bank_find();
    if (!g_bank)
        mlog("synth: no instrument bank in the language pack");
    mlog("synth: a tune of %u bytes, %u tracks, volume %u", g_song.len, g_song.tracks, g_song.volume);
    return g_song.tracks != 0;
}

int snd_play(void)
{
    uint32_t i;

    if (!g_song.m || g_song.on)
        return g_song.on;
    for (i = 0; i < 16; i++)
        g_ch[i] = (struct chan){ .vol = 100, .expr = 127, .pan = 64, .range = 2, .param = NO_PARAM };
    g_song.tempo = 500000;
    g_song.tick = 0;
    g_song.over = 0;
    g_song.tail = 0;
    g_song.ms = 0;
    for (i = 0; i < g_song.tracks; i++) {
        g_song.t[i].at = g_song.t[i].start;     // the phone plays a song again without naming it again
        g_song.t[i].run = 0;
        g_song.t[i].done = 0;
        g_song.t[i].next = var(i);
    }
    g_song.on = 1;
    snd_wake();
    return 1;
}

void snd_stop(void)
{
    g_song.on = 0;
    for (uint32_t i = 0; i < VOICES; i++)
        g_v[i].on = 0;
}

void snd_close(void)                    // the MCU may use the song's memory again
{
    snd_stop();
    g_song.m = 0;
}

static void song_ms(int32_t (*out)[2])
{
    uint32_t i, left = 0, room = EVENTS;

    for (i = 0; i < g_song.tracks; i++) {
        while (room && !g_song.t[i].done && g_song.t[i].next <= (uint32_t)(g_song.tick >> 16)) {
            event(i);
            room--;
            if (g_song.t[i].at >= g_song.t[i].end)
                g_song.t[i].done = 1;
            else
                g_song.t[i].next += var(i);
        }
        left += !g_song.t[i].done;
    }
    g_song.tail = left ? 0 : g_song.tail + 1u;
    g_song.tick += ((uint64_t)(1000u * g_song.div) << 16) / g_song.tempo;
    for (i = 0; i < VOICES; i++)
        if (g_v[i].on) {
            voice_ms(&g_v[i], out, g_song.volume);
            left++;
        }
    if (++g_song.ms >= SHORTEST && (!left || g_song.tail > TAIL))
        g_song.over = 1;
}

// ---------------------------------------------------------------- a step

int snd_run(void)
{
    int16_t out[FRAMES][2];
    int ended = 0, busy;

    if (!g_busy || g_now < g_at)
        return 0;
    if (g_now - g_at > HZ / 10u)
        g_at = g_now;                   // the monitor was held up: no use in catching up
    memset(g_mix, 0, sizeof g_mix);
    busy = tone_step(g_mix, FRAMES) | music_step(g_mix, FRAMES);
    if (g_song.on) {
        for (uint32_t i = 0; i < FRAMES && !g_song.over; i += MS_FRAMES)
            song_ms(g_mix + i);
        if (g_song.over) {
            snd_stop();
            ended = 1;
        }
        busy = 1;
    }
    for (uint32_t i = 0; i < FRAMES; i++)
        for (uint32_t k = 0; k < 2; k++) {
            int32_t v = g_mix[i][k];

            out[i][k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
    if (busy)
        plat_audio(&out[0][0], FRAMES);
    g_busy = busy;
    g_at += STEP;
    return ended;
}

uint64_t snd_next(void) { return g_busy ? g_at : NEVER; }

void snd_reset(void)
{
    snd_close();
    music_reset();
    tone_reset();
    g_busy = 0;
    g_bank = 0;
}
