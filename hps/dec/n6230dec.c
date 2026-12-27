// SPDX-License-Identifier: GPL-3.0-or-later
// n6230dec: decodes what the phone gives its sound DSP. The monitor passes the stream on through shared memory and
// plays the frames that come back (../common/n6230_dec.h). n6230ctl starts it with the phone and it ends with n6230ctl.
// The decoders are FFmpeg's (LGPL-2.1-or-later); build.sh takes in only those a 6230 needs.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
#include "../common/n6230_dec.h"
#include "../common/n6230_platform.h"

#define RATE    48000
#define IDLE_US 4000
#define PICTURE (64 * 1024)             // bytes of one compressed picture

static volatile uint8_t *g_mem;                 // PL_DEC_BASE, never cached
#define DEC     ((volatile struct n6230dec *)g_mem)

static struct {
    uint32_t gen;
    AVCodecContext *codec;
    AVCodecParserContext *parser;
    AVFrame *frame;
    AVPacket *packet;
    SwrContext *swr;
    int rate, channels, format;                 // what swr takes
    uint8_t in[4096 + AV_INPUT_BUFFER_PADDING_SIZE];
    uint32_t n, at;                             // bytes in `in`, and how many of them the parser has had
    uint32_t used, made, errors;
    int flushed;                                // the end has been given to the decoder
    int done;
} g;

static void barrier(void) { __sync_synchronize(); }

static void stream_close(void)
{
    if (g.parser)
        av_parser_close(g.parser);
    g.parser = NULL;
    avcodec_free_context(&g.codec);
    swr_free(&g.swr);
    g.rate = 0;
}

static void stream_open(uint32_t gen)
{
    uint32_t codec = DEC->codec;
    enum AVCodecID id = codec == N6230DEC_MP3 ? AV_CODEC_ID_MP3 : codec == N6230DEC_AAC ? AV_CODEC_ID_AAC :
                        codec == N6230DEC_AMR ? AV_CODEC_ID_AMR_NB : AV_CODEC_ID_NONE;
    const AVCodec *c = avcodec_find_decoder(id);

    stream_close();
    g.gen = gen;
    g.n = g.at = g.used = g.made = g.errors = 0;
    g.flushed = g.done = 0;
    if (c && (g.codec = avcodec_alloc_context3(c))) {
        g.codec->thread_count = 1;
        if (id == AV_CODEC_ID_AMR_NB)
            g.codec->sample_rate = 8000;
        else
            g.parser = av_parser_init(id);
        if ((!g.parser && id != AV_CODEC_ID_AMR_NB) || avcodec_open2(g.codec, c, NULL) < 0)
            stream_close();
    }
    if (c && !g.codec)
        printf("n6230dec: codec %u cannot be opened\n", codec);
    DEC->in_rd = DEC->used = DEC->pcm_wr = DEC->done = 0;
    barrier();
    DEC->ack = gen;
}

static uint32_t room(void) { return PL_DEC_PCM_FRAMES - (g.made - DEC->pcm_rd); }

static void frames_out(const int16_t *s, uint32_t n)
{
    volatile uint32_t *ring = (volatile uint32_t *)(g_mem + (PL_DEC_PCM - PL_DEC_BASE));

    for (uint32_t i = 0; i < n; i++, s += 2)
        ring[g.made++ % PL_DEC_PCM_FRAMES] = (uint16_t)s[0] | (uint32_t)(uint16_t)s[1] << 16;
    barrier();
    DEC->used = g.used;
    DEC->pcm_wr = g.made;
}

static int swr_for(const AVFrame *f)            // follows the stream's own rate and channels
{
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;

    if (g.swr && g.rate == f->sample_rate && g.channels == f->ch_layout.nb_channels && g.format == f->format)
        return 1;
    swr_free(&g.swr);
    if (swr_alloc_set_opts2(&g.swr, &stereo, AV_SAMPLE_FMT_S16, RATE, &f->ch_layout, f->format, f->sample_rate, 0,
                            NULL) < 0 ||
        swr_init(g.swr) < 0) {
        swr_free(&g.swr);
        return 0;
    }
    g.rate = f->sample_rate;
    g.channels = f->ch_layout.nb_channels;
    g.format = f->format;
    printf("n6230dec: %s, %d Hz, %d channels\n", g.codec->codec->name, g.rate, g.channels);
    return 1;
}

static int frame_take(void)                     // 1: a frame came out
{
    static int16_t pcm[PL_DEC_PCM_FRAMES / 2u][2];
    uint8_t *out = (uint8_t *)pcm;
    int n;

    if (avcodec_receive_frame(g.codec, g.frame) < 0)
        return 0;
    if (swr_for(g.frame)) {
        n = swr_convert(g.swr, &out, PL_DEC_PCM_FRAMES / 2u, (const uint8_t **)g.frame->extended_data,
                        g.frame->nb_samples);
        if (n > 0)
            frames_out(pcm[0], (uint32_t)n);
    }
    av_frame_unref(g.frame);
    return 1;
}

static void input(void)                         // from the ring
{
    volatile uint32_t *ring = (volatile uint32_t *)(g_mem + (PL_DEC_IN - PL_DEC_BASE));
    uint32_t rd = DEC->in_rd, n = DEC->in_wr - rd;

    barrier();
    if (n > PL_DEC_IN_SIZE)                     // the monitor has just started another stream
        return;
    if (n > sizeof g.in - AV_INPUT_BUFFER_PADDING_SIZE)
        n = sizeof g.in - AV_INPUT_BUFFER_PADDING_SIZE;
    for (uint32_t i = 0; i < n; i++)
        g.in[i] = (uint8_t)(ring[(rd + i) % PL_DEC_IN_SIZE / 4u] >> 8 * ((rd + i) & 3u));
    memset(g.in + n, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    g.n = n;
    g.at = 0;
    DEC->in_rd = rd + n;
}

static int speech(void)                         // the next frame of a clip's sound, which must keep its time
{
    static const int16_t silence[N6230DEC_AMR_FRAMES][2];
    // by mode: the rest of the cell would be more frames
    static const uint8_t size[8] = { 13, 14, 16, 18, 20, 21, 27, 32 };
    uint32_t rd = DEC->in_rd, want = g.made + N6230DEC_AMR_FRAMES;

    if (DEC->in_wr - rd < N6230DEC_AMR_CELL || DEC->in_wr - rd > PL_DEC_IN_SIZE)
        return 0;
    barrier();
    for (uint32_t i = 0; i < N6230DEC_AMR_CELL / 4u; i++)
        ((uint32_t *)g.in)[i] =
            ((volatile uint32_t *)(g_mem + (PL_DEC_IN - PL_DEC_BASE)))[(rd + 4u * i) % PL_DEC_IN_SIZE / 4u];
    memset(g.in + N6230DEC_AMR_CELL, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    DEC->in_rd = rd + N6230DEC_AMR_CELL;
    g.packet->data = g.in;
    g.packet->size = (g.in[0] >> 3 & 15) < 8 ? size[g.in[0] >> 3 & 15] : N6230DEC_AMR_CELL;
    if (!avcodec_send_packet(g.codec, g.packet))
        while (frame_take())
            ;
    if ((int32_t)(want - g.made) > 0)           // the first also comes short: the resampler keeps a little back
        frames_out(silence[0], want - g.made);
    return 1;
}

static int work(void)                           // 0: nothing to do now
{
    uint8_t *data;
    int size, k;

    if (g.done || room() < PL_DEC_PCM_FRAMES / 2u)
        return 0;
    if (!g.codec) {                             // what cannot be decoded is passed over in silence
        DEC->in_rd = DEC->in_wr;
        if (!DEC->in_end)
            return 0;
        DEC->done = g.done = 1;
        return 1;
    }
    if (g.codec->codec_id == AV_CODEC_ID_AMR_NB)
        return speech();
    if (frame_take())
        return 1;
    if (g.flushed) {
        printf("n6230dec: the end: %u bytes, %u frames, %u errors\n", DEC->in_rd, g.made, g.errors);
        DEC->done = g.done = 1;
        return 1;
    }
    if (g.at == g.n) {
        int end = DEC->in_end;

        barrier();
        input();
        if (!g.n && !end)
            return 0;
    }
    k = av_parser_parse2(g.parser, g.codec, &data, &size, g.in + g.at, (int)(g.n - g.at), AV_NOPTS_VALUE,
                         AV_NOPTS_VALUE, 0);
    if (k < 0)
        k = (int)(g.n - g.at);
    g.at += (uint32_t)k;
    g.used += (uint32_t)k;
    if (size) {
        g.packet->data = data;
        g.packet->size = size;
        if (avcodec_send_packet(g.codec, g.packet) < 0)
            g.errors++;
    } else if (!g.n) {                          // the parser has given its last
        avcodec_send_packet(g.codec, NULL);
        g.flushed = 1;
    }
    return 1;
}

// ---- a clip's pictures

#define VID     ((volatile struct n6230vid *)(g_mem + N6230VID_AT))

static struct {
    uint32_t gen;
    AVCodecContext *codec;
    uint8_t block[N6230VID_BLOCK];
    uint32_t at, left;                          // the next packet in `block`, and how many are left
    uint8_t data[PICTURE + AV_INPUT_BUFFER_PADDING_SIZE];
    uint32_t n, number;                         // the picture being put together
    int whole, end;                             // it is complete; the clip's end has come
    uint32_t made;
} v;

static void video_open(uint32_t gen)
{
    uint32_t codec = VID->codec;
    enum AVCodecID id = codec == N6230VID_H263 ? AV_CODEC_ID_H263 :
                        codec == N6230VID_MPEG4 ? AV_CODEC_ID_MPEG4 : AV_CODEC_ID_NONE;
    const AVCodec *c = avcodec_find_decoder(id);

    avcodec_free_context(&v.codec);
    memset(&v, 0, sizeof v);
    v.gen = gen;
    if (c && (v.codec = avcodec_alloc_context3(c))) {
        v.codec->thread_count = 1;
        v.codec->flags |= AV_CODEC_FLAG_LOW_DELAY;
        if (avcodec_open2(v.codec, c, NULL) < 0)
            avcodec_free_context(&v.codec);
    }
    VID->in_rd = VID->out_wr = VID->done = 0;
    barrier();
    VID->ack = gen;
}

static int clip8(int x) { return x < 0 ? 0 : x > 255 ? 255 : x; }

// Where pixel i of `to` lies among `from` pixels, in 1/256: the middles match, and an enlarged picture's edge stays
// inside
static uint32_t scaled(uint32_t i, uint32_t from, uint32_t to)
{
    uint32_t at = (2u * i + 1u) * from * 128u / to;

    return at > 128u ? at - 128u : 0;
}

// To RGB565, always the full N6230VID_W x N6230VID_H: the phone resets when a clip with a narrower picture is left.
// Larger ones are made to fit, smaller ones are not enlarged, the rest is black. 176 x 144 and 352 x 288 fill it: their
// pixels are not square.
static void picture_out(const AVFrame *f)
{
    uint32_t w = (uint32_t)f->width, h = (uint32_t)f->height, ow = w, oh = h, left, top,
             slot = v.made % PL_DEC_VOUT_SLOTS;
    volatile uint32_t *to = (volatile uint32_t *)(g_mem + (PL_DEC_VOUT - PL_DEC_BASE) + slot * PL_DEC_VOUT_SLOT);
    int gain = 298 * (6 + (int)(VID->contrast > 8u ? 4u : VID->contrast)) / 10;         // a tenth a step: not measured
    uint16_t line[N6230VID_W];

    if (f->format != AV_PIX_FMT_YUV420P || w < 16 || h < 16)
        return;
    if (w * 9u == h * 11u) {
        ow = N6230VID_W;
        oh = N6230VID_H;
    } else if (w > N6230VID_W || h > N6230VID_H) {
        if (w * N6230VID_H > h * N6230VID_W) {
            ow = N6230VID_W;
            oh = h * N6230VID_W / w;
        } else {
            oh = N6230VID_H;
            ow = w * N6230VID_H / h;
        }
    }
    left = (N6230VID_W - ow) / 2u;
    top = (N6230VID_H - oh) / 2u;
    for (uint32_t row = 0; row < N6230VID_H; row++) {
        memset(line, 0, sizeof line);
        if (row >= top && row < top + oh) {
            uint32_t y = row - top;
            uint32_t sy = scaled(y, h, oh), y0 = sy >> 8, fy = sy & 255u, y1 = y0 + 1u < h ? y0 + 1u : y0;
            uint32_t cy = (2u * y + 1u) * h / (4u * oh);
            const uint8_t *a = f->data[0] + y0 * (uint32_t)f->linesize[0],
                          *b = f->data[0] + y1 * (uint32_t)f->linesize[0];
            const uint8_t *u = f->data[1] + cy * (uint32_t)f->linesize[1],
                          *t = f->data[2] + cy * (uint32_t)f->linesize[2];

            for (uint32_t x = 0; x < ow; x++) {
                uint32_t sx = scaled(x, w, ow), x0 = sx >> 8, fx = sx & 255u, x1 = x0 + 1u < w ? x0 + 1u : x0;
                uint32_t cx = (2u * x + 1u) * w / (4u * ow);
                int l = (int)(((a[x0] * (256u - fx) + a[x1] * fx) * (256u - fy) +
                               (b[x0] * (256u - fx) + b[x1] * fx) * fy) >> 16);
                int cb = u[cx] - 128, cr = t[cx] - 128, k = gain * (l - 126) + 298 * 110 + 128;
                int red = clip8((k + 409 * cr) >> 8), green = clip8((k - 100 * cb - 208 * cr) >> 8),
                    blue = clip8((k + 516 * cb) >> 8);

                line[left + x] = (uint16_t)(red >> 3 << 11 | green >> 2 << 5 | blue >> 3);
            }
        }
        for (uint32_t x = 0; x < N6230VID_W; x += 2u)
            *to++ = line[x] | (uint32_t)line[x + 1u] << 16;
    }
    VID->pic[slot].number = v.number;
    VID->pic[slot].w = N6230VID_W;
    VID->pic[slot].h = N6230VID_H;
    barrier();
    VID->out_wr = ++v.made;
}

static void picture_decode(void)
{
    memset(v.data + v.n, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    g.packet->data = v.data;
    g.packet->size = (int)v.n;
    if (v.codec && !avcodec_send_packet(v.codec, g.packet))
        while (!avcodec_receive_frame(v.codec, g.frame)) {
            if (!v.made)
                printf("n6230dec: %s, %d x %d\n", v.codec->codec->name, g.frame->width, g.frame->height);
            picture_out(g.frame);
            av_frame_unref(g.frame);
        }
    v.n = 0;
    v.whole = 0;
}

static uint32_t be(const uint8_t *p, int n)
{
    uint32_t x = 0;

    while (n--)
        x = x << 8 | *p++;
    return x;
}

static int video(void)                          // 0: nothing to do now
{
    const uint8_t *p = v.block + v.at;
    uint32_t n, number;

    if (VID->codec == N6230VID_NONE || VID->done || v.made - VID->out_rd >= PL_DEC_VOUT_SLOTS)
        return 0;
    if (v.whole) {
        picture_decode();
        return 1;
    }
    if (v.end) {
        VID->done = 1;
        return 1;
    }
    if (!v.left) {                              // the next block
        uint32_t rd = VID->in_rd;
        volatile uint32_t *from = (volatile uint32_t *)(g_mem + (PL_DEC_VIN - PL_DEC_BASE) +
                                                        rd % PL_DEC_VIN_SLOTS * PL_DEC_VIN_SLOT);

        if (VID->in_wr == rd)
            return 0;
        barrier();
        for (uint32_t i = 0; i < N6230VID_BLOCK / 4u; i++)
            ((uint32_t *)v.block)[i] = from[i];
        barrier();
        VID->in_rd = rd + 1u;
        v.at = 8;
        v.left = v.block[5];
        return 1;
    }
    n = v.at + 8u <= N6230VID_BLOCK ? be(p + 4, 2) : N6230VID_BLOCK;
    if (v.at + 8u + n > N6230VID_BLOCK) {       // damaged
        v.left = 0;
        return 1;
    }
    number = be(p, 4);
    if (v.n && number != v.number) {
        v.whole = 1;                            // and this packet once more, after it
        return 1;
    }
    v.left--;
    v.at += 8u + ((n + 3u) & ~3u);
    if ((n == 3 && be(p + 8, 3) == 0xFC) || (n == 4 && be(p + 8, 4) == 0x1B1)) {
        v.end = 1;
        v.left = 0;
        return 1;
    }
    v.number = number;
    if (v.n + n <= PICTURE) {
        memcpy(v.data + v.n, p + 8, n);
        v.n += n;
    }
    v.whole = v.n && !v.left && v.block[6] == 1;
    return 1;
}

int main(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    void *p;

    prctl(PR_SET_PDEATHSIG, SIGTERM);
    setpriority(PRIO_PROCESS, 0, -10);          // Linux has one core for everything while the phone runs
    setvbuf(stdout, NULL, _IOLBF, 0);
    av_log_set_level(AV_LOG_QUIET);
    p = fd < 0 ? MAP_FAILED : mmap(NULL, PL_DEC_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, PL_DEC_BASE);
    g.frame = av_frame_alloc();
    g.packet = av_packet_alloc();
    if (p == MAP_FAILED || !g.frame || !g.packet) {
        printf("n6230dec: %s\n", strerror(errno));
        return 1;
    }
    g_mem = p;
    g.gen = DEC->gen;
    DEC->ack = g.gen;
    v.gen = VID->gen;
    VID->ack = v.gen;
    for (;;) {
        uint32_t gen = DEC->gen, vgen = VID->gen;

        barrier();
        if (gen != g.gen)
            stream_open(gen);
        if (vgen != v.gen)
            video_open(vgen);
        if (!g.codec && DEC->codec == N6230DEC_NONE && VID->codec == N6230VID_NONE)
            usleep(5 * IDLE_US);
        else if (!work() && !video())       // the sound first
            usleep(IDLE_US);
    }
}
