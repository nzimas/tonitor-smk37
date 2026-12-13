/* SPDX-License-Identifier: GPL-3.0-only
 * TONITOR host harness: the firmware's own DSP, sounds, layers and screen, compiled for the computer.
 *
 *   host render DIR [SEEDS]   every FM family and ANIMA kind, SEEDS sounds each (default 3): a note held
 *                             8 s and released, a WAV each, and a line of figures (levels, clipping, cost)
 *   host mix DIR              the six layers entering one after another through the real mixer (mix.wav)
 *   host screens DIR          the screen in several states, as PPM images (tools/ppm2png.py makes PNGs)
 *   host flows                the panel's flows: held notes through changes, two layers at once, no stuck note
 *   host check                every sound of 40 seeds per family / kind: none silent, none clipping hard,
 *                             none running away; exits 1 on a failure (tests/run_tests.sh)
 *
 * Build: tests/run_tests.sh (or see the clang line there). */
#define HOST 1
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "tonitor_tables.h"

#define NELEM(a) (sizeof(a) / sizeof((a)[0]))
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
static volatile uint32_t fm1_ms;
static uint32_t host_ticks;
static uint32_t fm1_ticks(void) { return host_ticks += 24000u; }
static void host_pump(void);

static int str_eq(const char *a, const char *b) { return strcmp(a, b) == 0; }
static unsigned str_len(const char *s) { return (unsigned)strlen(s); }
static void str_cpy(char *d, const char *s, unsigned max)
{
    unsigned i = 0;
    while (s[i] && i + 1 < max) {
        d[i] = s[i];
        i++;
    }
    d[i] = 0;
}

static void fmt_fix(char *b, int32_t v, int decimals)   /* (libc.c's) */
{
    char t[12];
    int n = 0, neg = v < 0, i;
    uint32_t u = (uint32_t)(neg ? -v : v);
    do {
        t[n++] = (char)('0' + u % 10u);
        u /= 10u;
        if (n == decimals)
            t[n++] = '.';
    } while (u || n <= decimals);
    if (neg)
        t[n++] = '-';
    for (i = 0; i < n; i++)
        b[i] = t[n - 1 - i];
    b[n] = 0;
}
static void fmt_int(char *b, int32_t v) { fmt_fix(b, v, 0); }

/* the screen: a framebuffer instead of the panel */
static uint16_t fb[240 * 240];
static void lcd_sync(void) {}
/* the pads' LEDs (gfx.c padled_flush): the last frame sent, its length */
static uint8_t host_padled[1024];
static uint32_t host_padled_n;
static void fm1_padled_send(const void *p, uint32_t n) { memcpy(host_padled, p, n); host_padled_n = n; }
static void fm1_lcd_wait(void) {}
static void fm1_padled_done(void) {}
static void lcd_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px)
{
    uint32_t i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++)
            if (x + i < 240u && y + j < 240u) {
                uint16_t c = px[j * w + i];
                fb[(y + j) * 240u + x + i] = (uint16_t)((c >> 8) | (c << 8));
            }
}
static void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c)
{
    uint32_t i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++)
            if (x + i < 240u && y + j < 240u)
                fb[(y + j) * 240u + x + i] = c;
}

#include "dsp.h"
#include "gfx.c"
#include "logo.c"
#include "fm.c"
#include "anima.c"
#include "cal.c"
#include "russolo.c"
#include "druid.c"
#include "bayarea.c"
#include "hive.c"
#include "obrador.c"
#include "reverb.c"
/* CPU1's mailbox (src/audio_worker.h), as one core sees it: a job posted runs at the join -- the units of work are
 * apart, so the sound is the same as with the two cores at once. host_cores 1: CPU1 off (the one-core path) */
static int audio_worker_online;            /* (0: one core, as the host times it -- the sum of both; cores sets it) */
static void (*host_job)(void *);
static int host_jobs_n;
static void *host_job_ctx;
static int audio_worker_submit(void (*fn)(void *), void *ctx)
{
    if (!audio_worker_online)
        return 0;
    host_job = fn;
    host_job_ctx = ctx;
    return 1;
}
static int audio_worker_join(void)
{
    if (host_job) {
        host_job(host_job_ctx);
        host_jobs_n++;
    }
    host_job = 0;
    return 1;
}
static void audio_worker_check(void) {}
/* usb.c's side, as the tests see it: no host attached; what would be sent out kept, for the MIDI tests */
static struct { uint8_t config, suspended; } usb;
static uint32_t host_mout[256], host_mout_n;
static void midi_out_event(uint32_t pkt)
{
    if (host_mout_n < 256u)
        host_mout[host_mout_n] = pkt;
    host_mout_n++;
}
#define MQ 64u
static uint32_t midi_in_q[MQ];
static volatile uint32_t mi_w, mi_r;
#include "layers.c"

/* the panel (the SMK-37's ids: smk_input.h; its 8 knobs, K1 MASTER) */
#define SMK_BTN_KNOB_BANK 0u      /* (smk_input.h: SHIFT) */
#define SMK_PADBTN0 24u           /* (the top row of pads: buttons from here) */
#define SMK_BTN_FADER_BANK 1u     /* (the ENVELOPE page) */
#define SMK_BTN_LEFT 2u           /* (< and >: what the PRESETS knob did) */
#define SMK_BTN_RIGHT 3u
#define HOST_FN 1                 /* (ui.c: the black-key functions from host_fn) */
static struct { uint32_t keyw[2], buttons; uint8_t key_vel[37]; } fm1_in;
static uint32_t host_press;
static uint32_t host_pads;                   /* (the bottom row's hits: smk_pad_take) */
static uint8_t smk_pad_on[16];               /* (each pad down: the SNAPSHOTS page's holds) */
static uint32_t smk_pad_take(void) { uint32_t h = host_pads; host_pads = 0; return h; }
static int32_t host_enc[9];                  /* (K1 .. K8, and 8: the FM-1's PRESETS) */
static uint32_t fm1_input_edges(uint32_t *rel)
{
    uint32_t p = host_press;
    host_press = 0;
    if (rel)
        *rel = 0;
    return p;
}
static int32_t fm1_enc_take(uint32_t e)
{
    int32_t s = host_enc[e];
    host_enc[e] = 0;
    return s;
}
static uint8_t host_led[64];
static uint8_t fm1_led_dim[32];               /* (ui.c: the right-hand buttons dim) */
static void smo_on(uint32_t on) { (void)on; }  /* (the TRS jack: smk_midi_out.h) */
static void fm1_led_key(uint32_t id, int on) { if (id < 64u) host_led[id] = (uint8_t)!!on; }
#include "ui.c"
#include "gest.c"
#include "snaps.c"
/* the FM-1's black-key functions and SHIFT, as the tests press them: KEY_SHIFT is KNOB BANK; KEY_x the function FN_x
 * (no control on the SMK-37 yet: ui.c fn_keys reads host_fn) */
#define KEY_FN0 100u
#define KEY_SHIFT 200u
#define KEY_BALLS 201u            /* (the 4th and 5th buttons of the top row: BALLSY, BRICKLAYER) */
#define KEY_BRICKS 202u
#define KEY_AMB (KEY_FN0 + FN_AMB)
#define KEY_EXP (KEY_FN0 + FN_EXP)
#define KEY_ENV (KEY_FN0 + FN_ENV)
#define KEY_EDIT (KEY_FN0 + FN_EDIT)
#define KEY_CHORD (KEY_FN0 + FN_CHORD)
#define KEY_REV (KEY_FN0 + FN_REV)
#define KEY_PEND (KEY_FN0 + FN_PEND)
#define KEY_RAND (KEY_FN0 + FN_RAND)
#define KEY_HALF (KEY_FN0 + FN_HALF)
#define KEY_DOUBLE (KEY_FN0 + FN_DOUBLE)
static int key_on(uint32_t k)            /* a key's (or function's) light as ui.c keeps it; SHIFT: held */
{
    return k == KEY_SHIFT ? shift_held() : k == KEY_BALLS ? host_led[BTN_BALLS] : k == KEY_BRICKS ? host_led[BTN_BRICKS]
           : k >= KEY_FN0 ? (int)((fn_lit >> (k - KEY_FN0)) & 1u) : kb(key_lit, k);
}
#include "sessions.c"
#include "setup.c"
#include "backup.c"

/* the flash, emulated: NOR (erased to 0xFF, programming only clears bits); erases counted */
static uint8_t host_flash[0x100000];
static uint32_t host_erases;
static int ses_flash_read(uint32_t off, void *p, uint32_t n)
{
    memcpy(p, host_flash + off, n);
    return 0;
}
static int ses_flash_erase(uint32_t off)
{
    if (off < SES_LO || off + 4096u > SES_HI || (off & 4095u))
        return -8;
    memset(host_flash + off, 0xFF, 4096u);
    host_erases++;
    return 0;
}
static int ses_flash_prog(uint32_t off, const void *p, uint32_t n)
{
    uint32_t i;
    if (off < SES_LO || off + n > SES_HI)
        return -8;
    for (i = 0; i < n; i++)
        host_flash[off + i] &= ((const uint8_t *)p)[i];
    return 0;
}

/* ------------------------------------------------------------- audio --- */
static int16_t *wav_buf;
static uint32_t wav_n, wav_cap, wav_ch;
static void wav_put(int32_t s)
{
    if (wav_n == wav_cap) {
        wav_cap = wav_cap ? wav_cap * 2 : 1 << 20;
        wav_buf = realloc(wav_buf, wav_cap * sizeof *wav_buf);
    }
    wav_buf[wav_n++] = (int16_t)clampi(s, -32768, 32767);
}
static void wav_write(const char *path)
{
    FILE *f = fopen(path, "wb");
    uint32_t bytes = wav_n * 2u, v;
    if (!f) {
        perror(path);
        exit(2);
    }
#define W32(x) (v = (x), fwrite(&v, 4, 1, f))
#define W16(x) do { uint16_t s_ = (uint16_t)(x); fwrite(&s_, 2, 1, f); } while (0)
    fwrite("RIFF", 1, 4, f);
    W32(36u + bytes);
    fwrite("WAVEfmt ", 1, 8, f);
    W32(16u);
    W16(1);
    W16(wav_ch);
    W32(44100u);
    W32(44100u * 2u * wav_ch);
    W16(2 * wav_ch);
    W16(16);
    fwrite("data", 1, 4, f);
    W32(bytes);
    fwrite(wav_buf, 2, wav_n, f);
    fclose(f);
    wav_n = 0;
}

typedef struct {
    double peak, rms_max, rms_all, sum2;
    uint32_t clip, n;
    double ns_block;
} stats_t;

static uint32_t host_path;       /* the path render_sound draws on */
/* one sound held for hold_s, then released for tail_s; out to the WAV buffer (mono, x LAYER_GAIN as a layer) */
static stats_t render_sound(int engine, int which, uint32_t seed, int note, double hold_s, double tail_s, int to_wav)
{
    static fm_patch_t pt;
    static an_design_t d;
    static an_voice_t av;
    fm_voice_t fv;
    stats_t st;
    int32_t out[CTL];
    uint32_t b, i, nb = (uint32_t)((hold_s + tail_s) * 44100.0 / CTL), off = (uint32_t)(hold_s * 44100.0 / CTL);
    double win = 0;
    uint32_t wn = 0;
    int32_t lim_env = 0, lim_g = Q15;
    clock_t t0;
    memset(&st, 0, sizeof st);
    memset(&fv, 0, sizeof fv);
    if (engine == ENG_FM) {
        fm_generate(&pt, which, seed, host_path, GEN_NOW);
        fm_measure(&pt);
        fm_note_on(&fv, &pt, note, 1);
    } else {
        an_design(&d, which, seed, host_path, GEN_NOW);
        an_measure(&d);
        an_init(&av, seed);
        an_note_on(&av, &d, pitch_inc(note * 16), 1);
    }
    t0 = clock();
    for (b = 0; b < nb; b++) {
        int alive;
        if (b == off) {
            if (engine == ENG_FM)
                fm_note_off(&fv, &pt);
            else
                an_note_off(&av);
        }
        alive = engine == ENG_FM ? fm_render(&fv, &pt, out, 0) : an_render(&av, &d, out, CTL);
        if (!alive)
            memset(out, 0, sizeof out);
        for (i = 0; i < CTL; i++)
            out[i] = mulq12(out[i], LAYER_GAIN);
        lim_block(&lim_env, &lim_g, out, CTL);        /* as a layer does */
        for (i = 0; i < CTL; i++) {
            int32_t x = out[i];
            double a = x < 0 ? -x : x;
            if (a > st.peak)
                st.peak = a;
            if (a >= 32767)
                st.clip++;
            st.sum2 += (double)x * x;
            win += (double)x * x;
            if (++wn == 2048) {
                double r = win / wn;
                if (r > st.rms_max)
                    st.rms_max = r;
                win = 0;
                wn = 0;
            }
            if (to_wav)
                wav_put(x);
        }
        st.n += CTL;
    }
    st.ns_block = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e9 / nb;
    st.rms_all = st.sum2 / st.n;
    return st;
}

static double db(double ms) { return ms > 0 ? 10.0 * __builtin_log10(ms / (32768.0 * 32768.0)) : -999; }
static double dbp(double p) { return p > 0 ? 20.0 * __builtin_log10(p / 32768.0) : -999; }

static void cmd_render(const char *dir, int seeds)
{
    int e, w, s;
    char path[512];
    wav_ch = 1;
    printf("%-8s %-9s %4s  %7s %7s %7s %6s %8s\n", "engine", "sound", "seed", "peak", "rmsmax", "rms", "clip", "us/block");
    for (e = 0; e < NENG; e++) {
        int nw = e == ENG_FM ? FF_N : AK_N;
        for (w = 0; w < nw; w++)
            for (s = 0; s < seeds; s++) {
                uint32_t seed = 1000u + (uint32_t)s * 7919u + (uint32_t)w * 31u;
                const char *nm = e == ENG_FM ? FF_NAME[w] : AK_NAME[w];
                stats_t st = render_sound(e, w, seed, s == 1 ? 43 : s == 2 ? 72 : 57, 8.0, 5.0, 1);
                snprintf(path, sizeof path, "%s/%s-%s-%d.wav", dir, ENG_NAME[e], nm, s + 1);
                wav_write(path);
                printf("%-8s %-9s %4d  %6.1f  %6.1f  %6.1f %6u %8.2f\n", ENG_NAME[e], nm, s + 1, dbp(st.peak),
                       db(st.rms_max), db(st.rms_all), st.clip, st.ns_block / 1000.0);
            }
    }
}

/* the ISR, on the computer: mix_block on demand (sound_slot_free waits on it) */
static int32_t mix_out[2 * CTL];
static uint32_t ms_frac;
static void host_pump(void)
{
    mix_block(mix_out);
    ms_frac += CTL * 1000u;
    fm1_ms += ms_frac / 44100u;
    ms_frac %= 44100u;
}
static void run_blocks(uint32_t nb, int to_wav)
{
    uint32_t i;
    while (nb--) {
        host_pump();
        if (to_wav)
            for (i = 0; i < 2 * CTL; i++)
                wav_put(mix_out[i]);
    }
}
/* a key by its place on the keyboard (0 = C3 .. 36 = C6); KEY_SHIFT: KNOB BANK; KEY_FN0 + f: function f */
static void press_phys(uint32_t k, int down)
{
    if (k == KEY_SHIFT || k == KEY_BALLS || k == KEY_BRICKS) {
        uint32_t id = k == KEY_SHIFT ? SMK_BTN_KNOB_BANK : k == KEY_BALLS ? BTN_BALLS : BTN_BRICKS;
        if (down && k == KEY_SHIFT)
            fm1_ms += 400u;                          /* (a hand's pace: two SHIFTs apart are not a double tap) */
        if (down) {
            fm1_in.buttons |= 1u << id;
            host_press |= 1u << id;
        } else
            fm1_in.buttons &= ~(1u << id);
    } else if (k >= KEY_FN0)
        host_fn = down ? host_fn | 1u << (k - KEY_FN0) : host_fn & ~(1u << (k - KEY_FN0));
    else
        kset(fm1_in.keyw, k, down);
    ui_input();
}
/* the key of scale step k (0 .. 15, wrapping): every key plays the next step, so key k */
static void press_key(uint32_t k, int down)
{
    press_phys(k % 16u, down);
}
static void press_btn(uint32_t label)
{
    host_press |= 1u << PANEL_BTN[label];
    ui_input();
}

static void cmd_mix(const char *dir)
{
    char path[512];
    static const uint8_t KEY[NLAYER] = {0, 7, 12, 4, 19, 26};
    uint32_t l;
    wav_ch = 2;
    layers_init();
    ui_init();
    sounds_init();
    master_q12 = 4096;
    for (l = 0; l < NLAYER; l++) {           /* every 5 s another layer comes in, its key held */
        press_btn(LAYER_BTN[l]);
        press_key(KEY[l], 1);
        run_blocks(44100u * 5u / CTL, 1);
    }
    run_blocks(44100u * 5u / CTL, 1);
    for (l = 0; l < NLAYER; l++) {           /* and they let go, one by one */
        press_key(KEY[l], 0);
        run_blocks(44100u * 2u / CTL, 1);
    }
    run_blocks(44100u * 6u / CTL, 1);
    snprintf(path, sizeof path, "%s/mix.wav", dir);
    wav_write(path);
    printf("mix: %s\n", path);
}

static void ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    uint32_t i;
    fprintf(f, "P6\n240 240\n255\n");
    for (i = 0; i < 240u * 240u; i++) {
        uint16_t c = fb[i];
        uint8_t rgb[3] = {(uint8_t)((c >> 11) << 3), (uint8_t)(((c >> 5) & 63u) << 2), (uint8_t)((c & 31u) << 3)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}
static void cmd_screens(const char *dir)
{
    char path[512];
    splash_draw("BUILD 34");                     /* the splash: the logo */
    snprintf(path, sizeof path, "%s/screen-00-splash.ppm", dir);
    ppm(path);
    layers_init();
    ui_init();
    sounds_init();
    lcd_fill(0, 0, 240, 240, 0);
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-1-layer1.ppm", dir);
    ppm(path);
    press_btn(B_ENV);                        /* layer 3, a key held: its meter rises */
    press_key(10, 1);
    run_blocks(400, 0);
    fm1_ms += 1000;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-2-layer3-playing.ppm", dir);
    ppm(path);
    press_btn(B_SEL);                        /* layer 2, turned to the other engine */
    host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[1] == ENG_FM ? 1 : -1;
    ui_input();
    run_blocks(40, 0);
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-3-layer2-engine.ppm", dir);
    ppm(path);
    press_btn(B_HOME);                       /* a new sound: the message */
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-4-new.ppm", dir);
    ppm(path);
    fm1_ms += 2000;
    press_btn(B_OCTUP);
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-5-octave.ppm", dir);
    ppm(path);
    fm1_ms += 2000;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-6-after.ppm", dir);
    ppm(path);
    press_btn(B_LFO);                        /* layer 4 recording, layer 2 looping */
    press_btn(B_REC);
    press_key(4, 1);
    run_blocks(300, 0);
    fm1_ms += 50;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-8-recording.ppm", dir);
    ppm(path);
    press_key(4, 0);
    press_btn(B_ENV);                        /* layer 3: the level down 4 steps, the pan right */
    host_enc[PANEL_ENC[EN_SELECT]] = -4;
    host_enc[PANEL_ENC[EN_ALGO]] = 17;
    ui_input();
    press_key(10, 1);
    run_blocks(300, 0);
    fm1_ms += 50;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-9-level-pan.ppm", dir);
    ppm(path);
    fm1_ms += 2000;
    run_blocks(100, 0);
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-10-meter.ppm", dir);
    ppm(path);
    host_enc[PANEL_ENC[EN_K4]] = 10;         /* the layer's send up to 60 */
    ui_input();
    fm1_ms += 2000;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-11-send.ppm", dir);
    ppm(path);
    press_btn(B_SEQ);                        /* the REVERB page (SEQ's second), DECAY turned */
    press_btn(B_SEQ);
    host_enc[PANEL_ENC[EN_K2]] = 3;
    ui_input();
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-12-reverb.ppm", dir);
    ppm(path);
    press_btn(B_SEQ);                        /* and back (by MOD) */
    press_btn(B_SEQ);
    fm1_ms += 2000;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-13-back.ppm", dir);
    ppm(path);
    printf("screens: %s\n", dir);
}

static int cmd_check(void)
{
    int e, w, s, fail = 0;
    double worst_us[NENG] = {0, 0};
    for (e = 0; e < NENG; e++) {
        int nw = e == ENG_FM ? FF_N : AK_N;
        for (w = 0; w < nw; w++)
            for (s = 0; s < 40; s++) {
                uint32_t seed = 77u + (uint32_t)s * 104729u + (uint32_t)w * 13u;
                const char *nm = e == ENG_FM ? FF_NAME[w] : AK_NAME[w];
                int note = 36 + (s * 7) % 48;
                stats_t st = render_sound(e, w, seed, note, 6.0, 4.0, 0);
                double rmax = db(st.rms_max);
                if (getenv("HOST_VERBOSE"))
                    printf("%s %s %.1f %.1f seed %u note %d\n", ENG_NAME[e], nm, rmax, dbp(st.peak), seed, note);
                if (st.ns_block > worst_us[e])
                    worst_us[e] = st.ns_block;
                if (rmax < -60.0 || st.clip > st.n / 200u || st.peak != st.peak) {
                    printf("FAIL %-6s %-9s seed %u note %d: rms max %.1f dB, peak %.1f dB, clipped %u of %u\n",
                           ENG_NAME[e], nm, seed, note, rmax, dbp(st.peak), st.clip, st.n);
                    fail++;
                }
            }
    }
    printf("check: %s (%d failures); worst host cost a block: FM %.1f us, ANIMA %.1f us\n", fail ? "FAILED" : "ok",
           fail, worst_us[0] / 1000.0, worst_us[1] / 1000.0);
    return fail ? 1 : 0;
}

static int lsound(uint32_t l) { return layer_sounding(l); }
static int lgate(uint32_t l)
{
    uint32_t k;
    for (k = 0; k < NVOICE; k++)
        if (vox[k].gate && vox_owner(&vox[k]) == l)
            return 1;
    return 0;
}
static uint32_t nsounding(uint32_t l)
{
    uint32_t k, n = 0;
    for (k = 0; k < NVOICE; k++)
        n += vox[k].sounding && vox[k].layer == l;
    return n;
}

/* the panel's flows: a held note through an engine change and a new sound; held notes on two layers at once;
 * a note's release not cut by the next; the looper; every layer silent once every key is up (no stuck note) */
static int cmd_flows(void)
{
    uint32_t l, fail = 0, i, n;
    layers_init();
    ui_init();
    sounds_init();
    master_q12 = 4096;
    press_btn(B_FX);                          /* layer 1, a key held */
    press_key(5, 1);
    run_blocks(1000, 0);
    if (!lsound(0) || !lgate(0)) {
        printf("FAIL flows: layer 1 does not sound with its key held\n");
        fail++;
    }
    host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[0] == ENG_FM ? 1 : -1;   /* the other engine, the key still held */
    ui_input();
    run_blocks(200, 0);
    if (lay[0].engine != ui.engine[0] || !lsound(0)) {
        printf("FAIL flows: the engine change did not carry the held note over\n");
        fail++;
    }
    press_btn(B_HOME);                        /* a new sound, the key still held */
    run_blocks(200, 0);
    if (!lsound(0) || (ui.engine[0] == ENG_FM ? fm_pub[0] != fm_use[0] : an_pub[0] != an_use[0])) {
        printf("FAIL flows: the new sound was not taken under the held note\n");
        fail++;
    }
    press_btn(B_ENV);                         /* layer 3 played while layer 1 is held */
    press_key(12, 1);
    run_blocks(500, 0);
    if (!lsound(0) || !lsound(2)) {
        printf("FAIL flows: layers 1 and 3 do not sound together\n");
        fail++;
    }
    press_key(5, 0);                          /* layer 1's key up while layer 3 is chosen: layer 1 lets go */
    run_blocks(10, 0);
    if (lgate(0)) {
        printf("FAIL flows: layer 1's note did not end when its key was lifted\n");
        fail++;
    }
    press_key(12, 0);
    run_blocks(44100u * 40u / CTL, 0);
    /* a release not cut: a DRONE (long release) on layer 4, a note, let go, the next note 100 ms later */
    fm_generate(&fm_buf[3][fm_use[3] ^ 1u], FF_DRONE, 4242u, PATH_OPEN, GEN_NOW);
    fm_measure(&fm_buf[3][fm_use[3] ^ 1u]);
    fm_pub[3] = fm_use[3] ^ 1u;
    press_btn(B_LFO);
    {
        uint32_t g = 0;
        while (ui.engine[3] != ENG_FM && g++ < NENG) {   /* (back to FM, from whichever it starts on) */
            host_enc[PANEL_ENC[EN_PRESET]] = -1;
            ui_input();
        }
    }
    run_blocks(100, 0);
    press_key(3, 1);
    run_blocks(1500, 0);
    press_key(3, 0);
    run_blocks(140, 0);
    press_key(8, 1);
    run_blocks(200, 0);
    if (nsounding(3) != 2u) {
        printf("FAIL flows: the second note cut the first one's release (%u voices sounding)\n", nsounding(3));
        fail++;
    }
    press_key(8, 0);
    run_blocks(44100u * 40u / CTL, 0);
    /* the looper: layer 5 armed, three notes at their own times, REC again, then it plays round */
    press_btn(B_EDIT);
    press_btn(B_REC);
    run_blocks(300, 0);                       /* armed: nothing yet */
    if (loop[4].rec != LR_ARMED) {
        printf("FAIL flows: REC did not arm the looper\n");
        fail++;
    }
    press_key(0, 1);                          /* the first note: it starts */
    run_blocks(400, 0);
    press_key(0, 0);
    run_blocks(300, 0);
    press_key(9, 1);
    run_blocks(100, 0);
    press_key(17, 1);
    run_blocks(200, 0);
    press_key(9, 0);                          /* key 17 still held when the loop ends */
    run_blocks(100, 0);
    press_btn(B_REC);
    run_blocks(2, 0);
    press_key(17, 0);
    host_press = 0;
    if (!loop[4].play || loop[4].ntrk != 1u || loop[4].trk[0].len < 1095u || loop[4].trk[0].len > 1105u ||
        loop[4].trk[0].n != 6u) {
        printf("FAIL flows: the loop is not as played (play %d, %u loops, len %u blocks, %u events)\n", loop[4].play,
               loop[4].ntrk, loop[4].trk[0].len, loop[4].trk[0].n);
        fail++;
    }
    for (i = n = 0; i < 3u * 1100u; i++) {     /* three times round: its notes come back */
        run_blocks(1, 0);
        n += lgate(4);
    }
    if (n < 3u * 600u || n > 3u * 1000u) {
        printf("FAIL flows: the loop does not play its notes (%u blocks of %u with a note)\n", n, 3u * 1100u);
        fail++;
    }
    /* an overdub: REC while it plays (armed, the loop goes on), a note 300 blocks on, REC 700 blocks later:
     * a second loop, 700 blocks long, both going round, each in its own length */
    press_btn(B_REC);
    run_blocks(300, 0);
    if (loop[4].rec != LR_ARMED || !loop[4].play || loop[4].trk[0].pos == 0)
        printf("FAIL flows: REC over a playing loop did not arm (or stopped it)\n"), fail++;
    press_key(12, 1);
    run_blocks(200, 0);
    press_key(12, 0);
    run_blocks(500, 0);
    {
        uint32_t p0 = loop[4].trk[0].pos;
        press_btn(B_REC);
        run_blocks(1, 0);
        if (loop[4].ntrk != 2u || loop[4].trk[1].len < 695u || loop[4].trk[1].len > 705u || loop[4].trk[1].n != 2u ||
            loop[4].trk[1].first != 6u || loop[4].rec != LR_IDLE)
            printf("FAIL flows: the overdub is not a second loop as played (%u loops, len %u, %u events)\n",
                   loop[4].ntrk, loop[4].trk[1].len, loop[4].trk[1].n), fail++;
        if (loop[4].trk[0].pos != (p0 + 1u) % loop[4].trk[0].len && loop[4].trk[0].pos != (p0 + 2u) % loop[4].trk[0].len)
            printf("FAIL flows: the first loop jumped when the overdub ended\n"), fail++;
    }
    for (i = 0; i < 8u; i++) {               /* up to eight loops (a pad each); the ninth is refused */
        press_btn(B_REC);
        press_key(i, 1);
        run_blocks(20, 0);
        press_key(i, 0);
        run_blocks(20, 0);
        press_btn(B_REC);
        run_blocks(5, 0);
    }
    press_btn(B_REC);
    run_blocks(2, 0);
    if (loop[4].ntrk != LOOP_USE || loop[4].rec != LR_IDLE || !str_eq(ui.msg, "8 LOOPS"))
        printf("FAIL flows: not eight loops and no more (%u, rec %d, %s)\n", loop[4].ntrk, loop[4].rec, ui.msg), fail++;
    run_blocks(3000, 0);
    press_btn(B_PLAY);                        /* stopped */
    run_blocks(10, 0);
    if (loop[4].play || lgate(4)) {
        printf("FAIL flows: PLAY did not stop the loop\n");
        fail++;
    }
    press_btn(B_PLAY);
    run_blocks(10, 0);
    if (!loop[4].play || loop[4].trk[0].pos > 20u || loop[4].trk[9].pos > 20u) {
        printf("FAIL flows: PLAY did not play the loops again from their starts\n");
        fail++;
    }
    fm1_in.buttons |= 1u << PANEL_BTN[B_REC];  /* REC held: emptied */
    press_btn(B_REC);
    fm1_ms += 1100;
    ui_input();
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_REC]);
    run_blocks(10, 0);
    if (loop[4].ntrk || loop[4].play || !ui.flash_on) {
        printf("FAIL flows: REC held did not empty the looper (%u loops)\n", loop[4].ntrk);
        fail++;
    }
    {
        char path[] = "build/screens/screen-7-cleared.ppm";
        ui_draw();
        ppm(path);
    }
    for (l = 0; l < NLAYER; l++) {            /* a key on every layer, then all up */
        press_btn(LAYER_BTN[l]);
        press_key(l * 3u, 1);
        press_key(l * 3u + 1u, 1);
        press_key(l * 3u, 0);
    }
    run_blocks(2000, 0);
    for (l = 0; l < NLAYER; l++)
        press_key(l * 3u + 1u, 0);
    run_blocks(44100u * 120u / CTL, 0);       /* 2 min: a DRONE's release is long */
    for (l = 0; l < NLAYER; l++)
        if (lsound(l) || lgate(l)) {
            printf("FAIL flows: layer %u still sounding after every key is up (gate %d, sounding %u, engine %d, meter %d)\n", l + 1, lgate(l), nsounding(l), lay[l].engine, lay[l].meter);
            fail++;
        }
    if (ev_w - ev_r) {
        printf("FAIL flows: events left in the ring\n");
        fail++;
    }
    /* the scales: ARP, the root A, the scale minor pentatonic; every key -- black ones too -- the next step of the
     * scale, from the root on the lowest key (C3), contiguous */
    {
        static const uint8_t STEP[5] = {0, 3, 5, 7, 10};
        uint32_t k, r, sc;
        int32_t o;
        press_btn(B_FX);
        while (ui.oct[0] != 0)
            press_btn(ui.oct[0] > 0 ? B_OCTDN : B_OCTUP);
        press_btn(B_ARP);
        host_enc[PANEL_ENC[EN_SELECT]] = 9;      /* C -> A */
        host_enc[PANEL_ENC[EN_ALGO]] = 5;        /* major -> minor pentatonic */
        ui_input();
        if (ui.root != 9u || ui.scale != 5u)
            printf("FAIL flows: the SCALE page set root %u scale %u\n", ui.root, ui.scale), fail++;
        for (k = 0; k < NKEY; k++) {             /* (two octaves down for a 5-step scale: A1 on C3) */
            uint32_t want = 48u - 24u + 9u + 12u * (k / 5u) + STEP[k % 5u], before = ev_w;
            if (key_note_of(k, 0) != want)
                printf("FAIL flows: key %u plays %u, not %u\n", k, key_note_of(k, 0), want), fail++;
            press_phys(k, 1);
            press_phys(k, 0);
            if (ev_w == before)
                printf("FAIL flows: key %u played no note\n", k), fail++;
            run_blocks(2, 0);                    /* (the events taken) */
        }
        for (sc = 0; sc < NSCALE; sc++)          /* every scale, every root: octave 0 in range, OCT stops at its ends */
            for (r = 0; r < 12u; r++) {
                uint8_t was_s = ui.scale, was_r = ui.root;
                ui.scale = (uint8_t)sc;
                ui.root = (uint8_t)r;
                if (!oct_ok(0))
                    printf("FAIL flows: scale %u root %u: octave 0 leaves MIDI's range\n", sc, r), fail++;
                for (o = -8; o <= 8; o++)
                    if (oct_ok(o) && (scale_raw(0, scale_oct0() + o) < 0 || scale_raw((int32_t)NKEY - 1, scale_oct0() + o) > 127))
                        printf("FAIL flows: scale %u root %u octave %d allowed out of range\n", sc, r, o), fail++;
                ui.scale = was_s;
                ui.root = was_r;
            }
        {   /* OCT+ until it stops: the top key still in range; then back */
            int32_t last = -99;
            while (ui.oct[0] != last) {
                last = ui.oct[0];
                press_btn(B_OCTUP);
            }
            if (scale_raw((int32_t)NKEY - 1, oct_eff(0)) > 127 || oct_ok(ui.oct[0] + 1))
                printf("FAIL flows: OCT+ stopped at %d, not at the keybed's top\n", ui.oct[0]), fail++;
            while (ui.oct[0] != 0)
                press_btn(B_OCTDN);
        }
        {   /* CHROMATIC: the keyboard as printed (root C, octave 0: C3 .. C6) */
            uint8_t was_s = ui.scale, was_r = ui.root;
            ui.scale = NSCALE - 1u;
            ui.root = 0;
            if (!str_eq(SCALE_L1[ui.scale], "CHROMA-") || key_note_of(0, 0) != 48u || key_note_of(1, 0) != 49u ||
                key_note_of(NKEY - 1u, 0) != 84u)
                printf("FAIL flows: CHROMATIC plays %u %u .. %u\n", key_note_of(0, 0), key_note_of(1, 0), key_note_of(NKEY - 1u, 0)), fail++;
            ui.scale = was_s;
            ui.root = was_r;
        }
        ui_draw();
        ppm("build/screens/screen-17-scale.ppm");
        for (k = 0; k < NSCALE; k++) {           /* every scale: its steps rising within the octave, its name fitting */
            uint32_t j, ok = SCALE_N[k] >= 5u && SCALE_N[k] <= SCALE_MAXN && SCALE_STEP[k][0] == 0;
            for (j = 1; j < SCALE_N[k]; j++)
                ok &= SCALE_STEP[k][j] > SCALE_STEP[k][j - 1] && SCALE_STEP[k][j] < 12u;
            if (!ok)
                printf("FAIL flows: scale %u (%s %s) is not a scale\n", k, SCALE_L1[k], SCALE_L2[k]), fail++;
            if (text_w(&FONT_M, SCALE_L1[k]) - 4 * ((int32_t)str_len(SCALE_L1[k]) - 1) > 236 ||   /* (squeezed at most */
                text_w(&FONT_M, SCALE_L2[k]) - 4 * ((int32_t)str_len(SCALE_L2[k]) - 1) > 236)     /* 4 px a letter) */
                printf("FAIL flows: scale %u's name (%s %s) is %d / %d px, too wide to read\n", k, SCALE_L1[k],
                       SCALE_L2[k], text_w(&FONT_M, SCALE_L1[k]), text_w(&FONT_M, SCALE_L2[k])), fail++;
        }
        {
            static const uint8_t SHOW[3] = {11, 15, 22};
            uint8_t was = ui.scale;
            for (k = 0; k < 3u; k++) {
                char nm[64];
                ui.scale = SHOW[k];
                ui.force = 1;
                draw_sc_page();
                snprintf(nm, sizeof nm, "build/screens/screen-17-scale-%u.ppm", SHOW[k]);
                ppm(nm);
            }
            ui.scale = was;
            ui.force = 1;
        }
        press_btn(B_ARP);
        run_blocks(44100u * 20u / CTL, 0);
    }
    printf("flows: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the reverb alone: its tail at the defaults (RT60), its level against the dry of one layer at the default
 * send, stability at its extremes, a WAV of a burst through it; exits 1 on a failure */
static double rv_run(uint32_t blocks, int noise, double *ms_l, double *peak)
{
    static rnd_t r;
    int32_t in[CTL], l[CTL], rr[CTL];
    uint32_t b, i;
    double sum = 0;
    *peak = 0;
    for (b = 0; b < blocks; b++) {
        for (i = 0; i < CTL; i++) {
            in[i] = noise ? rnd_bi(&r) >> 2 : 0;
            l[i] = rr[i] = 0;
        }
        rv_block(in, l, rr, CTL);
        for (i = 0; i < CTL; i++) {
            double a = abs(l[i]) > abs(rr[i]) ? abs(l[i]) : abs(rr[i]);
            sum += (double)l[i] * l[i];
            if (a > *peak)
                *peak = a;
            if (wav_ch == 2) {
                wav_put(l[i]);
                wav_put(rr[i]);
            }
        }
    }
    *ms_l = sum / (blocks * CTL);
    return *ms_l;
}
static int cmd_reverb(const char *dir)
{
    double ms, pk, ms_in = (32768.0 / 4) * (32768.0 / 4) / 3.0, base, t;
    uint32_t k, fail = 0;
    char path[512];
    rv_init();
    rv_param(70, 65, 40, 50);
    wav_ch = 2;
    rv_run(1378 * 2, 1, &ms, &pk);                    /* 2 s of noise, then the tail */
    base = ms;
    printf("reverb defaults: wet %.1f dB against the dry going in (noise), peak %.1f dBFS\n", 10 * __builtin_log10(ms / ms_in), dbp(pk));
    for (k = 0, t = 0; k < 200; k++) {               /* the tail, 50 ms at a time: where it is 60 dB down */
        rv_run(69, 0, &ms, &pk);
        if (10 * __builtin_log10(ms / base + 1e-30) < -60) {
            t = (k + 1) * 0.05;
            break;
        }
    }
    printf("reverb defaults: RT60 %.2f s\n", t);
    if (t < 1.2 || t > 8.0) {
        printf("FAIL reverb: the default tail is %.2f s\n", t);
        fail++;
    }
    snprintf(path, sizeof path, "%s/reverb-defaults.wav", dir);
    wav_write(path);
    wav_ch = 1;
    rv_init();
    rv_param(100, 100, 0, 100);                      /* the extremes: a minute of loud noise */
    rv_run(1378 * 60, 1, &ms, &pk);
    printf("reverb extremes: peak %.1f dBFS after a minute of noise\n", dbp(pk));
    rv_run(1378 * 20, 0, &ms, &pk);
    printf("reverb extremes: 20 s after, %.1f dB\n", 10 * __builtin_log10(ms / (32768.0 * 32768.0) + 1e-30));
    if (pk != pk || ms > 1e9) {
        printf("FAIL reverb: runs away at its extremes\n");
        fail++;
    }
    {
        clock_t c0 = clock();
        rv_run(1378 * 10, 1, &ms, &pk);
        printf("reverb: %.2f us a block on the host\n", (double)(clock() - c0) / CLOCKS_PER_SEC * 1e6 / (1378 * 10));
    }
    printf("reverb: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* SAVE: pressed and let go (held_ms 0), or held */
static void save_btn(uint32_t held_ms)
{
    host_press |= 1u << PANEL_BTN[B_SAVE];
    fm1_in.buttons |= 1u << PANEL_BTN[B_SAVE];
    ui_input();
    fm1_ms += held_ms;
    ui_input();
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_SAVE]);
    ui_input();
    run_blocks(200, 0);
    fm1_ms += 2000;                           /* past any flash */
    ui_draw();
}
/* SHIFT + SAVE: pressed and let go soon (the SESSIONS page), or held (GLOBAL SETUP) */
static void ses_btn(uint32_t held_ms)
{
    press_phys(KEY_SHIFT, 1);
    save_btn(held_ms);
    press_phys(KEY_SHIFT, 0);
}
static int same_machine(const char *what, const uint8_t *eng, const int8_t *lv, const int8_t *pn, const int8_t *sd,
                        const int8_t *oc, const fm_patch_t *fp, const an_design_t *ad, const int8_t *rvp,
                        const looper_t *lp)
{
    uint32_t l, bad = 0;
    for (l = 0; l < NLAYER; l++) {
        snd_ready(l, ENG_FM);                    /* (the sounds as they will play: measured, should they not be yet) */
        snd_ready(l, ENG_ANIMA);
        bad += ui.engine[l] != eng[l] || ui.level[l] != lv[l] || ui.pan[l] != pn[l] || ui.send[l] != sd[l] ||
               ui.oct[l] != oc[l];
        bad += memcmp(&fm_buf[l][fm_pub[l]], &fp[l], sizeof(fm_patch_t)) != 0;
        bad += memcmp(&an_buf[l][an_pub[l]], &ad[l], sizeof(an_design_t)) != 0;
        {
            uint32_t k;
            bad += loop[l].ntrk != lp[l].ntrk || loop[l].nev != lp[l].nev || loop[l].play != lp[l].play ||
                   memcmp(loop[l].ev, lp[l].ev, lp[l].nev * 4u) != 0;
            for (k = 0; k < lp[l].ntrk; k++)
                bad += loop[l].trk[k].len != lp[l].trk[k].len || loop[l].trk[k].n != lp[l].trk[k].n ||
                       loop[l].trk[k].first != lp[l].trk[k].first;
        }
    }
    bad += memcmp(ui.rvp, rvp, 4) != 0;
    if (bad)
        printf("FAIL sessions: %s: %u differences\n", what, bad);
    return bad != 0;
}
static int cmd_sessions(const char *dir)
{
    static uint8_t eng[NLAYER];
    static int8_t lv[NLAYER], pn[NLAYER], sd[NLAYER], oc[NLAYER], rvp[4];
    static fm_patch_t fp[NLAYER];
    static an_design_t ad[NLAYER];
    static looper_t lp[NLAYER];
    uint32_t l, fail = 0, i, e0;
    char path[512];
    rnd_t r;
    rnd_seed(&r, 99);
    memset(host_flash, 0xFF, sizeof host_flash);
    for (i = SES_LO; i < SES_LO + 20u * 4096u; i++)   /* the stock firmware's data there: garbage to the sessions */
        host_flash[i] = (uint8_t)rnd_next(&r);
    layers_init();
    ui_init();
    sounds_init();
    ses_scan(1);
    master_q12 = 4096;
    if (ses.n) {
        printf("FAIL sessions: found %u in the stock firmware's data\n", ses.n);
        fail++;
    }
    /* a machine: layer 2 ANIMA an octave up, quieter, panned, more reverb; the reverb larger; a loop on 3 */
    press_btn(B_SEL);
    host_enc[PANEL_ENC[EN_SELECT]] = -3;
    host_enc[PANEL_ENC[EN_ALGO]] = 7;
    host_enc[PANEL_ENC[EN_K4]] = 5;
    press_btn(B_OCTUP);
    press_btn(B_SEQ);                        /* (DELAY, then REVERB) */
    press_btn(B_SEQ);
    host_enc[PANEL_ENC[EN_K1]] = 8;
    ui_input();
    press_btn(B_SEQ);                        /* (MOD, then back) */
    press_btn(B_SEQ);
    press_btn(B_ENV);
    press_btn(B_REC);
    press_key(2, 1);
    run_blocks(300, 0);
    press_key(2, 0);
    press_key(7, 1);
    run_blocks(200, 0);
    press_btn(B_REC);
    press_key(7, 0);
    run_blocks(50, 0);
    press_btn(B_REC);                         /* and an overdub: a second loop on layer 3 */
    press_key(4, 1);
    run_blocks(120, 0);
    press_key(4, 0);
    run_blocks(90, 0);
    press_btn(B_REC);
    run_blocks(50, 0);
    if (loop[2].ntrk != 2u)
        printf("FAIL sessions: no overdub to save (%u loops)\n", loop[2].ntrk), fail++;
    /* SAVE held: asked about session 1 (YES), SAVE: saved */
    save_btn(900);
    if (ui.ses_page != SP_ASK || ui.ses_new != 1u) {
        printf("FAIL sessions: SAVE held did not ask about session 1 (page %d, %u)\n", ui.ses_page, ui.ses_new);
        fail++;
    }
    snprintf(path, sizeof path, "%s/screen-14-save-ask.ppm", dir);
    ppm(path);
    save_btn(0);
    if (ses.n != 1u || ses.current != 1u) {
        printf("FAIL sessions: session 1 not saved (%u, current %u)\n", ses.n, ses.current);
        fail++;
    }
    /* changed, and SAVE held again: over session 1, at once */
    press_btn(B_FX);
    host_enc[PANEL_ENC[EN_ALGO]] = -6;
    ui_input();
    new_sound(0);
    run_blocks(100, 0);
    e0 = host_erases;
    save_btn(900);
    if (ses.n != 1u || ui.ses_page) {
        printf("FAIL sessions: SAVE held did not save over session 1 (%u sessions, page %d)\n", ses.n, ui.ses_page);
        fail++;
    }
    if (host_erases != e0) {
        printf("FAIL sessions: saving erased %u sectors with blank ones free\n", host_erases - e0);
        fail++;
    }
    for (l = 0; l < NLAYER; l++) {            /* what session 1 holds now */
        eng[l] = ui.engine[l];
        lv[l] = ui.level[l];
        pn[l] = ui.pan[l];
        sd[l] = ui.send[l];
        oc[l] = ui.oct[l];
        snd_ready(l, ENG_FM);                /* (as it will play: saved unmeasured, it is measured when played) */
        snd_ready(l, ENG_ANIMA);
        fp[l] = fm_buf[l][fm_pub[l]];
        ad[l] = an_buf[l][an_pub[l]];
        lp[l] = loop[l];
    }
    memcpy(rvp, ui.rvp, 4);
    /* a second one: as if nothing were loaded */
    press_btn(B_LFO);
    host_enc[PANEL_ENC[EN_SELECT]] = -10;
    ui_input();
    ses.current = 0;
    save_btn(900);
    if (ui.ses_new != 2u)
        printf("FAIL sessions: the next number is %u, not 2\n", ui.ses_new), fail++;
    save_btn(0);
    /* a reboot: the list from the flash */
    ses_scan(1);
    if (ses.n != 2u || ses.num[0] != 1u || ses.num[1] != 2u) {
        printf("FAIL sessions: after a reboot %u sessions\n", ses.n);
        fail++;
    }
    /* another machine, then SAVE: the list; PRESETS to session 1; SAVE: loaded */
    layers_init();
    ui_init();
    sounds_init();
    run_blocks(100, 0);
    ses_btn(0);
    if (ui.ses_page != SP_LIST)
        printf("FAIL sessions: SHIFT + SAVE did not open the list\n"), fail++;
    host_enc[PANEL_ENC[EN_PRESET]] = 1;
    ui_input();
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-15-sessions.ppm", dir);
    ppm(path);
    host_enc[PANEL_ENC[EN_PRESET]] = -1;
    ui_input();
    save_btn(0);
    if (ui.ses_page || ses.current != 1u)
        printf("FAIL sessions: SAVE in the list did not load session 1\n"), fail++;
    fail += (uint32_t)same_machine("session 1 loaded", eng, lv, pn, sd, oc, fp, ad, rvp, lp);
    run_blocks(1500, 0);                      /* its loop plays */
    if (!loop[2].play || !loop[2].trk[0].pos)
        printf("FAIL sessions: the loaded loop does not play\n"), fail++;
    /* the seeds make the same sounds again (a later firmware's sessions) */
    for (l = 0; l < NLAYER; l++) {
        static fm_patch_t f2;
        static an_design_t a2;
        fm_generate(&f2, -1, fp[l].seed, fp[l].path, fp[l].gen);
        fm_measure(&f2);
        an_design(&a2, -1, ad[l].seed, ad[l].path, ad[l].gen);
        an_measure(&a2);
        if (memcmp(&f2, &fp[l], sizeof f2) || memcmp(&a2, &ad[l], sizeof a2)) {
            printf("FAIL sessions: layer %u's sounds are not made again from their seeds\n", l + 1);
            fail++;
        }
    }
    /* an empty slot chosen in the list (slot 9): a clean slate, as at start; then SAVE held: saved there, at once */
    ui.latch[1][0] = 1u;
    ui.scale = 3;
    ui.lx = 2;
    ui.rvp[0] = 12;
    ui.edit = 1;
    ses_btn(0);
    host_enc[PANEL_ENC[EN_PRESET]] = 8;
    ui_input();
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-16-empty-slot.ppm", dir);
    ppm(path);
    {
        uint32_t fseed = fm_buf[0][fm_pub[0]].seed, bad = 0;
        save_btn(0);
        run_blocks(200, 0);
        if (ses.current != 9u || ses_has(9))
            printf("FAIL sessions: the empty slot 9 was not chosen (current %u)\n", ses.current), fail++;
        for (l = 0; l < NLAYER; l++)
            bad += loop[l].ntrk || loop[l].play || ui.latch[l][0] || ui.engine[l] != ENG_START[l % 6u]
                   || lay[l].engine != ui.engine[l] || ui.level[l] != LEVEL_UNITY || ui.pan[l] != PAN_DEF[l]
                   || ui.send[l] != SEND_DEF || ui.oct[l] || ui.flt[l] || ui.gr[l] || ui.cr[l] || ui.path[l] != PATH_OPEN
                   || layer_sounding(l);
        if (bad || ui.lx || ui.rvp[0] != RV_DEF[0] || ui.edit || ui.sel || fm_buf[0][fm_pub[0]].seed == fseed)
            printf("FAIL sessions: an empty slot chosen does not start from a clean slate (%u layers)\n", bad), fail++;
    }
    save_btn(900);
    if (!ses_has(9) || ui.ses_page)
        printf("FAIL sessions: SAVE held did not save into slot 9\n"), fail++;
    /* none loaded, the list, a full slot (1): SAVE held asks OVERWRITE (NO first); NO keeps it, YES writes over it */
    ses.current = 0;
    ses_btn(0);
    if (ui.ses_page != SP_LIST || ui.ses_ix != 1u || !ses_has(1))
        printf("FAIL sessions: the list does not open on the full slot 1\n"), fail++;
    ui.level[0] = 5;
    save_btn(900);
    if (ui.ses_page != SP_ASK || ui.ses_new != 1u || !ui.ses_over || ui.ses_yes)
        printf("FAIL sessions: SAVE held on a full slot does not ask to overwrite it, NO first\n"), fail++;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-28-overwrite.ppm", dir);
    ppm(path);
    save_btn(0);
    ses_load_slot(1);
    if (ui.level[0] == 5 || ses.current != 1u)
        printf("FAIL sessions: NO wrote over session 1\n"), fail++;
    ses.current = 0;
    ui.level[0] = 5;
    ses_btn(0);
    save_btn(900);
    host_enc[PANEL_ENC[EN_PRESET]] = 1;           /* YES */
    ui_input();
    save_btn(0);
    if (ses.current != 1u || ui.ses_page)
        printf("FAIL sessions: YES did not save over session 1 (current %u)\n", ses.current), fail++;
    ui.level[0] = 9;
    ses_load_slot(1);
    if (ui.level[0] != 5)
        printf("FAIL sessions: session 1 was not overwritten (level %d)\n", ui.level[0]), fail++;
    /* full: sessions until there is no room, then the message, the others intact */
    ses.current = 0;
    for (i = 0; i < 100u; i++) {
        ses.current = 0;                      /* each a new one */
        save_btn(900);
        save_btn(0);
        if (!str_eq(ui.flash_l1, "SAVED"))
            break;
    }
    printf("sessions: %u saved before %s\n", ses.n, ui.flash_l1);
    {   /* (the SMK-37's 40 sectors fill before the 64 slots do: full is when no sector is left for one more) */
        uint32_t s, nfree = 0;
        for (s = 0; s < SES_NSECT; s++)
            nfree += !ses.used[s];
        if (ses.n > SES_SLOTS || nfree > 2u)
            printf("FAIL sessions: FULL with %u sessions and %u sectors free\n", ses.n, nfree), fail++;
    }
    if (!str_eq(ui.flash_l1, "FULL"))
        printf("FAIL sessions: no FULL when the flash is full\n"), fail++;
    /* a save cut short: two copies of session 1; the newer one wins at the next boot */
    {   /* (session 1 as saved, copied from the flash; its sequence number newer) */
        static uint8_t rec[SES_BUF];
        int i1 = ses_find(1);
        ses_head_t *rh = (ses_head_t *)rec;
        uint32_t len, ns;
        int at = -1;
        ses_flash_read(SES_LO + ses.sect[i1] * SES_SECT, rec, sizeof(ses_head_t));
        len = rh->len;
        ses_flash_read(SES_LO + ses.sect[i1] * SES_SECT, rec, len);
        rh->seq = ++ses.seq;
        rh->head_crc = ses_crc(rec, 30u, 0);
        ns = (len + 4095u) / 4096u;
        for (i = 0; i + ns <= SES_NSECT && at < 0; i++) {
            uint32_t k;
            for (k = 0; k < ns && !ses.used[i + k]; k++)
                ;
            if (k == ns)
                at = (int)i;
        }
        if (at < 0) {                          /* make room: drop the last one */
            ses_kill(ses.sect[ses.n - 1u], ses.nsect[ses.n - 1u]);
            ses.n--;
            at = ses_alloc(ns);
        }
        for (i = 0; i < ns; i++)
            ses_flash_erase(SES_LO + ((uint32_t)at + i) * 4096u);
        ses_flash_prog(SES_LO + (uint32_t)at * 4096u, rec, len);
        ses_scan(1);
        if (ses_find(1) < 0 || ses.sect[ses_find(1)] != (uint8_t)at)
            printf("FAIL sessions: after a save cut short, not the newer copy (%d)\n", i1), fail++;
    }
    /* a session of 0.5 .. 0.7 (format 1, one loop a layer): still loads, its loop as the layer's only one */
    {
        static uint8_t b[8192];
        ses_head_t *h = (ses_head_t *)b;
        uint8_t *q = b + sizeof *h;
        uint32_t ev[2] = {LE(10, 60, 1, 15u), LE(300, 60, 0, 15u)};
        int slot;
        memset(b, 0, sizeof b);
        q += 8;                                   /* globals: layer 1, reverb 0, C major */
        for (l = 0; l < NLAYER; l++) {
            ses_layer_t y;
            memset(&y, 0, sizeof y);
            y.level = 20;
            y.loop_state = l == 1 ? 3 : 0;        /* LP_PLAY of format 1 */
            y.loop_len = l == 1 ? 500 : 0;
            y.loop_n = l == 1 ? 2 : 0;
            memcpy(q, &y, sizeof y);
            q += sizeof y;
            memcpy(q, &fm_buf[l][fm_pub[l]], sizeof(fm_patch_t));
            q += sizeof(fm_patch_t);
            memcpy(q, &an_buf[l][an_pub[l]], sizeof(an_design_t));
            q += sizeof(an_design_t);
            if (l == 1) {
                memcpy(q, ev, sizeof ev);
                q += sizeof ev;
            }
        }
        h->magic = SES_MAGIC;
        h->num = 50;
        h->format = 1;
        h->len = (uint32_t)(q - b);
        h->seq = 1;
        h->fm_size = sizeof(fm_patch_t);
        h->an_size = sizeof(an_design_t);
        h->body_crc = ses_crc(b + sizeof *h, h->len - sizeof *h, 0);
        h->head_crc = ses_crc(b, 30u, 0);
        slot = ses_find(50);
        if (slot >= 0) {
            ses_kill(ses.sect[slot], ses.nsect[slot]);
            ses_scan(1);
        }
        while (ses_alloc(2) < 0 && ses.n) {      /* (the SMK-37's 40 sectors are full here: room for it) */
            ses_kill(ses.sect[ses.n - 1u], ses.nsect[ses.n - 1u]);
            ses_scan(1);
        }
        slot = ses_alloc(2);
        ses_flash_erase(SES_LO + (uint32_t)slot * 4096u);
        ses_flash_erase(SES_LO + ((uint32_t)slot + 1u) * 4096u);
        ses_flash_prog(SES_LO + (uint32_t)slot * 4096u, b, h->len);
        ses_scan(1);
        if (ses_load_slot(50) != SES_OK || loop[1].ntrk != 1u || loop[1].trk[0].len != 500u || loop[1].trk[0].n != 2u ||
            !loop[1].play || loop[1].ev[0] != ev[0])
            printf("FAIL sessions: a format-1 session does not load (%u loops)\n", loop[1].ntrk), fail++;
    }
    {   /* the largest session there can be -- six full loopers, ten loops each, every event used -- written a sector
         * at a time and read back the same, event for event */
        static looper_t keep[NLAYER];
        uint32_t l2, k2;
        for (l2 = 0; l2 < NLAYER; l2++)
            ev_post(EV_LOOP_CLEAR, l2, 0, 0);
        run_blocks(5, 0);
        memset(host_flash, 0xFF, sizeof host_flash);
        ses_scan(1);
        run_blocks(10, 0);
        for (l2 = 0; l2 < NLAYER; l2++) {
            looper_t *lp = &loop[l2];
            uint32_t per = LOOP_N / LOOP_TRK;
            for (k2 = 0; k2 < LOOP_TRK; k2++) {
                lp->trk[k2].first = (uint16_t)(k2 * per);
                lp->trk[k2].n = (uint16_t)per;
                lp->trk[k2].len = 5000u + k2 * 77u + l2;
            }
            for (k2 = 0; k2 < LOOP_N; k2++)
                lp->ev[k2] = LE((k2 % per) * 20u, 40u + (k2 * 7u + l2) % 40u, (k2 & 1u) == 0u, k2 & 15u);
            lp->nev = per * LOOP_TRK;
            lp->ntrk = LOOP_TRK;
            lp->mute = (uint16_t)(0x155u >> (l2 & 1u));
        }
        memcpy(keep, loop, sizeof keep);
        if (ses_save(7) != SES_OK)
            printf("FAIL sessions: the largest session does not save\n"), fail++;
        printf("sessions: the largest one, %u sectors\n", ses.nsect[ses_find(7)]);
        for (l2 = 0; l2 < NLAYER; l2++)
            ev_post(EV_LOOP_CLEAR, l2, 0, 0);
        run_blocks(5, 0);
        if (ses_load_slot(7) != SES_OK)
            printf("FAIL sessions: the largest session does not load\n"), fail++;
        run_blocks(5, 0);
        for (l2 = 0; l2 < NLAYER; l2++) {
            const looper_t *a2 = &keep[l2], *b2 = &loop[l2];
            if (a2->ntrk != b2->ntrk || a2->mute != b2->mute || memcmp(a2->ev, b2->ev, sizeof a2->ev))
                printf("FAIL sessions: layer %u's loops come back otherwise\n", l2 + 1), fail++;
            for (k2 = 0; k2 < LOOP_TRK; k2++)
                if (a2->trk[k2].len != b2->trk[k2].len || a2->trk[k2].n != b2->trk[k2].n ||
                    a2->trk[k2].first != b2->trk[k2].first) {
                    printf("FAIL sessions: layer %u loop %u comes back otherwise\n", l2 + 1, k2 + 1), fail++;
                    break;
                }
        }
    }
    printf("sessions: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the DJ filter as layer_block runs it, on a sine of hz (0: white noise): its RMS; the largest step */
static double flt_run(uint32_t l, uint32_t hz, double *jump)
{
    static rnd_t r;
    layer_t *y = &lay[l];
    uint32_t b, i, ph = 0, inc = (uint32_t)(hz * 97391.55);
    double sa = 0, prev = 0;
    *jump = 0;
    for (b = 0; b < 1378u; b++) {
        int32_t buf[CTL];
        for (i = 0; i < CTL; i++) {
            ph += inc;
            buf[i] = hz ? sin_ph(ph) >> 2 : rnd_bi(&r) >> 3;
        }
        flt_block(y, lay_flt[l], buf, 0);           /* (the track's own filter: layers.c) */
        for (i = 0; i < CTL; i++) {
            double x = buf[i];
            if (b > 300)
                sa += x * x;
            if (b > 0 && (x - prev > *jump || prev - x > *jump))
                *jump = x > prev ? x - prev : prev - x;
            prev = x;
        }
    }
    return sa;
}
static double flt_db(int32_t v, uint32_t hz)
{
    double j, ref, out;
    lay_flt[0] = 0;
    ref = flt_run(0, hz, &j);
    lay_flt[0] = (int8_t)v;
    out = flt_run(0, hz, &j);
    lay_flt[0] = 0;
    flt_run(0, hz, &j);
    return 10 * __builtin_log10(out / ref);
}
static int cmd_filter(const char *dir)
{
    double lp_lo, lp_hi, hp_lo, hp_hi, body, j, a, worst = 0;
    uint32_t fail = 0;
    int32_t v;
    char path[512];
    layers_init();
    ui_init();
    lp_lo = flt_db(-48, 110);                    /* the low-pass at ~1/4 of the way: ~150 Hz */
    lp_hi = flt_db(-48, 5000);
    hp_lo = flt_db(48, 110);                     /* the high-pass at ~2.4 kHz */
    hp_hi = flt_db(48, 8000);
    body = flt_db(-24, 110);                     /* full resonance, the cutoff far above: the body kept */
    printf("filter LP -48 (%d Hz): 110 Hz %.1f dB, 5 kHz %.1f dB\n", (int)exp2_q16(flt_oct(-48) - (16 << 16)), lp_lo, lp_hi);
    printf("filter HP +48 (%d Hz): 110 Hz %.1f dB, 8 kHz %.1f dB\n", (int)exp2_q16(flt_oct(48) - (16 << 16)), hp_lo, hp_hi);
    printf("filter LP -24 (Q 4, %d Hz) on 110 Hz: %.2f dB\n", (int)exp2_q16(flt_oct(-24) - (16 << 16)), body);
    if (lp_lo < -3.0 || lp_hi > -30.0)
        printf("FAIL filter: the low-pass does not keep the lows and cut the highs\n"), fail++;
    if (hp_lo > -30.0 || hp_hi < -3.0 || hp_hi > 3.0)
        printf("FAIL filter: the high-pass does not cut the lows and keep the highs\n"), fail++;
    if (body < -0.5)
        printf("FAIL filter: the resonance thins the body\n"), fail++;
    for (v = -64; v <= 64; v += 2) {             /* a sweep end to end: no blow-up */
        lay_flt[0] = (int8_t)v;
        a = flt_run(0, 0, &j);
        if (j > worst)
            worst = j;
        if (a != a || a > 1e15)
            printf("FAIL filter: runs away at %d\n", v), fail++;
    }
    printf("filter sweep on noise: largest step between samples %.0f (of 32768)\n", worst);
    {   /* a knob's click (two steps, the fastest turn's): the cutoff slides there over ~25 ms, in small moves (each
         * block's four quarters a 1/150 octave at most), never a jump */
        uint32_t b, n = 0;
        int32_t was, big = 0, target = flt_oct(-38);
        lay_flt[0] = -40;
        flt_run(0, 0, &j);
        was = lay[0].f_oct;
        lay_flt[0] = -38;
        for (b = 0; b < 400u && absi(lay[0].f_oct - target) > 655; b++) {
            int32_t blk[CTL] = {0};
            flt_block(&lay[0], lay_flt[0], blk, 0);
            big = absi(lay[0].f_oct - was) > big ? absi(lay[0].f_oct - was) : big;
            was = lay[0].f_oct;
            n++;
        }
        printf("filter: a click glides over %.1f ms, its largest move a block %.3f octave\n", n * CTL * 1000.0 / 44100.0,
               big / 65536.0);
        if (n < 10u || n > 200u || big > 65536 / 30)
            printf("FAIL filter: a click is a jump, or too slow (%u blocks, %.3f octave a block)\n", n, big / 65536.0), fail++;
    }
    lay_flt[0] = 0;
    {   /* the knob: a click turned slowly, one step; clicks coming fast, two each */
        int8_t f0;
        layers_init();
        ui_init();
        sounds_init();
        press_btn(B_FX);
        f0 = ui.flt[0];
        fm1_ms += 500u;
        host_enc[PANEL_ENC[EN_K1]] = -1;
        ui_input();
        if (ui.flt[0] != f0 - 1)
            printf("FAIL filter: a slow click is not one step (%d -> %d)\n", f0, ui.flt[0]), fail++;
        fm1_ms += 20u;
        host_enc[PANEL_ENC[EN_K1]] = -1;
        ui_input();
        if (ui.flt[0] != f0 - 3)
            printf("FAIL filter: a fast click is not two steps (%d)\n", ui.flt[0]), fail++;
        ui.flt[0] = 0;
        level_pan_apply(0);
    }
    /* the dial on the screen */
    sounds_init();
    ui.force = 1;
    ui_draw();
    host_enc[PANEL_ENC[EN_K1]] = -14;
    ui_input();
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-18-filter-lp.ppm", dir);
    ppm(path);
    host_enc[PANEL_ENC[EN_K1]] = 25;
    ui_input();
    fm1_ms += 50;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-19-filter-hp.ppm", dir);
    ppm(path);
    fm1_ms += 1100;
    ui_draw();
    if (ui.shown_page != 0)
        printf("FAIL filter: the dial does not go away\n"), fail++;
    printf("filter: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the granulator: off is the layer untouched; each side heard, stable, not clipping; a tail after the
 * voices; the worst cost (six layers at the far right); a WAV of each side; the dials */
static void grain_reset(void)                   /* the same sounds every time */
{
    host_ticks = 0;
    fm1_ms = 0;
    memset(lay, 0, sizeof lay);                 /* (on the FM-1 they start zeroed, once) */
    memset(loop, 0, sizeof loop);
    lay_age = blk_clock = 0;
    ev_r = ev_w = 0;
    fm1_in.keyw[0] = fm1_in.keyw[1] = fm1_in.buttons = 0;
    host_fn = 0;
    layers_init();
    ui_init();
    sounds_init();
    master_q12 = 4096;
}
static int cmd_grain(const char *dir)
{
    static const int8_t V[5] = {-64, -32, 0, 32, 64};
    static const char *const NM[5] = {"dark-full", "dark-half", "off", "scatter-half", "scatter-full"};
    uint32_t fail = 0, i, b, l;
    char path[512];
    double ms[5], pk[5];
    for (i = 0; i < 5u; i++) {                  /* layer 1 (FM) held 5 s, let go, 3 s */
        double sum = 0, peak = 0, tail = 0;
        grain_reset();
        wav_ch = 2;
        press_btn(B_FX);
        host_enc[PANEL_ENC[EN_K2]] = V[i] / 2;
        ui_input();
        press_key(3, 1);
        for (b = 0; b < 1378u * 8u; b++) {
            uint32_t k;
            if (b == 1378u * 5u)
                press_key(3, 0);
            host_pump();
            for (k = 0; k < 2 * CTL; k++) {
                double a = abs(mix_out[k]);
                wav_put(mix_out[k]);
                if (a > peak)
                    peak = a;
                if (b < 1378u * 5u)
                    sum += a * a;
                else if (b > 1378u * 5u + 700u)
                    tail += a * a;
            }
        }
        snprintf(path, sizeof path, "%s/grain-%s.wav", dir, NM[i]);
        wav_write(path);
        ms[i] = sum / (1378.0 * 5 * 2 * CTL);
        pk[i] = peak;
        printf("grain %-13s held %.1f dB  peak %.1f dB  after release %.1f dB\n", NM[i],
               10 * __builtin_log10(ms[i] / 1073741824.0 + 1e-12), dbp(peak),
               10 * __builtin_log10(tail / (1378.0 * 2.3 * 2 * CTL) / 1073741824.0 + 1e-12));
        if (peak != peak || peak >= 32767)
            printf("FAIL grain: %s clips or runs away\n", NM[i]), fail++;
    }
    for (i = 0; i < 5u; i++)
        if (i != 2 && (10 * __builtin_log10(ms[i] / ms[2]) < -12.0 || 10 * __builtin_log10(ms[i] / ms[2]) > 6.0))
            printf("FAIL grain: %s is %.1f dB from the dry layer\n", NM[i], 10 * __builtin_log10(ms[i] / ms[2])), fail++;
    {   /* off: bit for bit the layer without a granulator */
        static int32_t a[1378 * 2 * 32];
        uint32_t n = 0, diff = 0;
        for (i = 0; i < 2u; i++) {
            grain_reset();
            press_btn(B_FX);
            if (i) {                             /* turned and back to the middle */
                host_enc[PANEL_ENC[EN_K2]] = 10;
                ui_input();
                host_enc[PANEL_ENC[EN_K2]] = -10;
                ui_input();
            }
            press_key(3, 1);
            for (b = 0; b < 1378u; b++) {
                uint32_t k;
                host_pump();
                for (k = 0; k < 2 * CTL; k++) {
                    if (!i)
                        a[n++] = mix_out[k];
                    else
                        diff += a[b * 2 * CTL + k] != mix_out[k];
                }
            }
        }
        if (diff)
            printf("FAIL grain: off is not the layer untouched (%u samples differ)\n", diff), fail++;
    }
    {   /* the worst: six layers held, all at the far right, the engines all ANIMA; and without the grains */
        clock_t c0;
        double us[2];
        uint32_t pass;
        for (pass = 0; pass < 2u; pass++) {
        grain_reset();
        for (l = 0; l < NLAYER; l++) {
            press_btn(LAYER_BTN[l]);
            if (ui.engine[l] != ENG_ANIMA) {
                host_enc[PANEL_ENC[EN_PRESET]] = 1;
                ui_input();
            }
            host_enc[PANEL_ENC[EN_K2]] = pass ? 32 : 0;
            ui_input();
            press_key(l * 2u, 1);
            press_key(l * 2u + 1u, 1);
        }
        run_blocks(200, 0);
        {
            uint32_t nv = 0;
            for (l = 0; l < NLAYER; l++)
                nv += lay[l].engine == ENG_ANIMA ? nsounding(l) : 0;
            if (nv != 12u)
                printf("grain: (only %u ANIMA voices sounding)\n", nv);
        }
        c0 = clock();
        run_blocks(1378 * 3, 0);
        us[pass] = (double)(clock() - c0) / CLOCKS_PER_SEC * 1e6 / (1378 * 3);
        }
        printf("grain: six layers of two ANIMA voices: %.1f us a block on the host, %.1f with all of them scattering\n",
               us[0], us[1]);
    }
    layers_init();                              /* the dials */
    ui_init();
    sounds_init();
    ui.force = 1;
    ui_draw();
    host_enc[PANEL_ENC[EN_K2]] = -20;
    ui_input();
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-20-grain.ppm", dir);
    ppm(path);
    fm1_ms += 1100;
    ui_draw();
    host_enc[PANEL_ENC[EN_K4]] = 10;
    ui_input();
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-21-send.ppm", dir);
    ppm(path);
    fm1_ms += 1100;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-22-main.ppm", dir);
    ppm(path);
    printf("grain: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the crush: off is the layer untouched; left, at the far end, only a few levels; right, at the far end,
 * each sample held ~147 times (300 Hz); stable; its dial; saved in a session */
static int cmd_crush(const char *dir)
{
    static const int8_t V[3] = {0, -64, 64};
    uint32_t fail = 0, i, b, k;
    char path[512];
    static int32_t ref[1378 * 2 * CTL];
    faders_poll();                                /* (the faders' first reading applies the reverb's values: before
                                                   * the reverb is muted here) */
    for (i = 0; i < 3u; i++) {
        uint32_t diff = 0, runs = 0, changes = 0, n = 0;
        int32_t vals[64], nv = 0, prev = 0x7FFFFFFF;
        grain_reset();
        rv.mix = 0;                               /* (the layer alone: no reverb tail in the mix) */
        press_btn(B_FX);
        host_enc[PANEL_ENC[EN_K3]] = V[i] / 2;
        ui_input();
        press_key(3, 1);
        for (b = 0; b < 1378u; b++) {
            host_pump();
            for (k = 0; k < 2 * CTL; k += 2) {   /* the left side */
                int32_t x = lay[0].cr_hold, s_ = mix_out[k];
                (void)x;
                if (!i)
                    ref[n] = s_;
                else if (ref[n] != s_)
                    diff++;
                n++;
                if (s_ != prev)
                    changes++;
                prev = s_;
            }
        }
        if (i == 1) {                              /* the bits: the layer's own samples, before the mix */
            int32_t buf[CTL], j;
            for (j = 0; j < CTL; j++)
                buf[j] = (j - 16) * 1000;
            crush_block(&lay[0], buf, CTL, -64);
            for (j = 0; j < CTL; j++) {
                int32_t m, f = 0;
                for (m = 0; m < nv; m++)
                    f |= vals[m] == buf[j];
                if (!f && nv < 64)
                    vals[nv++] = buf[j];
            }
            printf("crush left, far end: %d levels across +-16000\n", nv);
            if (nv > 3)
                printf("FAIL crush: the far left keeps %d levels\n", nv), fail++;
        }
        if (i == 2) {
            runs = changes ? n / changes : 0;
            printf("crush right, far end: the output changes every %u samples (rate %d Hz)\n", runs, cr_hz(64));
            if (runs < 100u || runs > 200u)
                printf("FAIL crush: not ~300 Hz at the far right\n"), fail++;
        }
        if (i == 0 && 0)
            (void)diff;
    }
    {   /* off after a turn is the layer untouched */
        uint32_t diff = 0, n = 0;
        grain_reset();
        rv.mix = 0;
        press_btn(B_FX);
        host_enc[PANEL_ENC[EN_K3]] = 10;
        ui_input();
        host_enc[PANEL_ENC[EN_K3]] = -10;
        ui_input();
        press_key(3, 1);
        for (b = 0; b < 1378u; b++) {
            host_pump();
            for (k = 0; k < 2 * CTL; k += 2)
                diff += ref[n++] != mix_out[k];
        }
        if (diff)
            printf("FAIL crush: off is not the layer untouched (%u)\n", diff), fail++;
    }
    {   /* a session keeps it */
        grain_reset();
        memset(host_flash, 0xFF, sizeof host_flash);
        ses_scan(1);
        press_btn(B_SEL);
        host_enc[PANEL_ENC[EN_K3]] = 13;
        ui_input();
        ses_save(3);
        ui.cr[1] = 0;
        ses_load_slot(3);
        if (ui.cr[1] != 26 || lay_cr[1] != 26)
            printf("FAIL crush: a session does not keep it (%d)\n", ui.cr[1]), fail++;
    }
    grain_reset();                               /* the dial */
    ui.force = 1;
    ui_draw();
    host_enc[PANEL_ENC[EN_K3]] = -12;
    ui_input();
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-23-crush-bits.ppm", dir);
    ppm(path);
    fm1_ms += 1100;
    ui_draw();
    host_enc[PANEL_ENC[EN_K3]] = 30;
    ui_input();
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-24-crush-rate.ppm", dir);
    ppm(path);
    printf("crush: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* CALIGULA, played as the other engines: each species, several organisms (a key held, a second key on top,
 * both let go): heard while held, silent after its tail (16 s: the slowest release), never a sound of its own with no key; not running
 * away over a long life (bursts, surges); its cost, six layers of it; the flow (a loop, a session); a WAV of
 * each species */
static int cmd_caligula(const char *dir)
{
    uint32_t fail = 0, sp, n, b, k, l;
    char path[512];
    for (sp = 0; sp < CS_N; sp++)
        for (n = 0; n < 3u; n++) {
            double sum = 0, peak = 0, after = 0;
            uint32_t mind = 8;
            grain_reset();
            rv.mix = 0;
            press_btn(B_FX);
            while (ui.engine[0] != ENG_CAL) {
                host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[0] < ENG_CAL ? 1 : -1;
                ui_input();
            }
            run_blocks(40, 0);
            cal_design(&cal_buf[0][cal_use[0] ^ 1u], (int32_t)sp, 1000u + n * 7919u + sp * 31u, PATH_OPEN, GEN_NOW);
            cal_measure(&cal_buf[0][cal_use[0] ^ 1u]);
            cal_pub[0] = cal_use[0] ^ 1u;
            run_blocks(40, 0);
            if (cal_rt[0].live)
                printf("FAIL caligula: %s sounds with no key\n", CS_NAME[sp]), fail++;
            wav_ch = 2;
            for (b = 0; b < 1378u * 28u; b++) {
                uint32_t t = b / 1378u;
                if (b % 1378u == 0u) {
                    if (t == 0u)
                        press_key(0, 1);            /* the root */
                    if (t == 5u)
                        press_key(4, 1);            /* a fifth up, on top */
                    if (t == 8u)
                        press_key(4, 0);            /* back to the root */
                    if (t == 10u)
                        press_key(0, 0);            /* let go */
                }
                host_pump();
                if (t >= 1u && t < 10u) {
                    uint32_t d_ = (uint32_t)cal_fingers_down(&cal_rt[0]);
                    if (d_ < mind)
                        mind = d_;
                }
                for (k = 0; k < 2 * CTL; k++) {
                    double a = abs(mix_out[k]);
                    if (n == 0)
                        wav_put(mix_out[k]);
                    if (a > peak)
                        peak = a;
                    if (t >= 1u && t < 10u)
                        sum += a * a;
                    if (t >= 26u)
                        after += a * a;
                }
            }
            if (n == 0) {
                snprintf(path, sizeof path, "%s/caligula-%s.wav", dir, CS_NAME[sp]);
                wav_write(path);
            } else
                wav_n = 0;
            sum = 10 * __builtin_log10(sum / (1378.0 * 9 * 2 * CTL) / 1073741824.0 + 1e-12);
            printf("caligula %-8s %u: %.1f dB held, peak %.1f dB, fingers at least %u\n", CS_NAME[sp], n + 1, sum,
                   dbp(peak), mind);
            if (sum < -45.0 || peak != peak)
                printf("FAIL caligula: %s %u is silent or broken\n", CS_NAME[sp], n + 1), fail++;
            if (mind < 1u)
                printf("FAIL caligula: %s %u: the hand let go of everything while the key was held\n", CS_NAME[sp], n + 1), fail++;
            if (after > 0 || cal_rt[0].live)
                printf("FAIL caligula: %s %u still sounds 16 s after the key (live %d)\n", CS_NAME[sp], n + 1, cal_rt[0].live), fail++;
        }
    {   /* a long life: every species held two minutes, surging and bursting: no run-away */
        for (sp = 0; sp < CS_N; sp++) {
            int32_t out[CTL];
            int32_t worst = 0;
            cal_design(&cal_buf[0][0], (int32_t)sp, 77u + sp, PATH_OPEN, GEN_NOW);
            cal_buf[0][0].surge = 256 * 20;
            cal_buf[0][0].burst = 256 * 6;
            cal_init(&cal_rt[0], 5);
            cal_note_on(&cal_rt[0], &cal_buf[0][0], 48, 1u);
            for (b = 0; b < 1378u * 120u; b++) {
                uint32_t i;
                cal_render(&cal_rt[0], &cal_buf[0][0], out);
                for (i = 0; i < CTL; i++)
                    if (absi(out[i]) > worst)
                        worst = absi(out[i]);
            }
            if (worst > 8 * Q15)
                printf("FAIL caligula: %s runs away (%d)\n", CS_NAME[sp], worst), fail++;
        }
    }
    {   /* the cost: six layers of it, two keys held each, the hands as busy as they get (HIVE) */
        clock_t c0;
        grain_reset();
        for (l = 0; l < NLAYER; l++) {
            press_btn(LAYER_BTN[l]);
            while (ui.engine[l] != ENG_CAL) {
                host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[l] < ENG_CAL ? 1 : -1;
                ui_input();
            }
        }
        run_blocks(40, 0);
        for (l = 0; l < NLAYER; l++) {
            cal_design(&cal_buf[l][cal_use[l]], CS_HIVE, 50u + l, PATH_OPEN, GEN_NOW);
            cal_buf[l][cal_use[l]].fingers = 8;
            cal_note_on(&cal_rt[l], &cal_buf[l][cal_use[l]], 48, 1u);
            cal_note_on(&cal_rt[l], &cal_buf[l][cal_use[l]], 55, 1u);
            for (k = 0; k < 8u; k++)
                cal_land(&cal_rt[l], &cal_buf[l][cal_use[l]], k, 1);
        }
        run_blocks(200, 0);
        c0 = clock();
        run_blocks(1378 * 3, 0);
        printf("caligula: six layers, all eight plates down: %.1f us a block on the host\n",
               (double)(clock() - c0) / CLOCKS_PER_SEC * 1e6 / (1378 * 3));
    }
    {   /* the flow: layer 4 to it, a loop of it, a session, back */
        grain_reset();
        memset(host_flash, 0xFF, sizeof host_flash);
        ses_scan(1);
        press_btn(B_LFO);
        while (ui.engine[3] != ENG_CAL) {
            host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[3] < ENG_CAL ? 1 : -1;
            ui_input();
        }
        run_blocks(40, 0);
        if (lay[3].engine != ENG_CAL)
            printf("FAIL caligula: PRESETS does not reach it\n"), fail++;
        ui.force = 1;
        ui_draw();
        ppm("build/screens/screen-25-caligula.ppm");
        press_btn(B_REC);
        press_key(2, 1);
        run_blocks(300, 0);
        if (!cal_rt[3].nheld || !cal_rt[3].live || cal_rt[3].note[0] != key_note_of(2, 3))
            printf("FAIL caligula: a key does not play it at its note\n"), fail++;
        press_key(2, 0);
        run_blocks(200, 0);
        press_btn(B_REC);
        run_blocks(1000, 0);
        if (loop[3].ntrk != 1u)
            printf("FAIL caligula: its loop was not kept\n"), fail++;
        {
            cal_design_t keep = cal_buf[3][cal_pub[3]];
            ses_save(1);
            new_cal(3, 999u, PATH_OPEN);
            run_blocks(40, 0);
            ses_load_slot(1);
            if (memcmp(&keep, &cal_buf[3][cal_pub[3]], sizeof keep) || ui.engine[3] != ENG_CAL)
                printf("FAIL caligula: a session does not keep the organism\n"), fail++;
        }
    }
    {   /* overload with CALIGULA sounding: a note just played on ANIMA is never what goes; a released tail is,
         * then CALIGULA's own tail */
        uint32_t k2, held_ok = 1;
        grain_reset();
        press_btn(B_FX);
        while (ui.engine[0] != ENG_CAL) {
            host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[0] < ENG_CAL ? 1 : -1;
            ui_input();
        }
        press_btn(B_SEL);
        while (ui.engine[1] != ENG_ANIMA) {
            host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[1] < ENG_ANIMA ? 1 : -1;
            ui_input();
        }
        run_blocks(40, 0);
        press_btn(B_FX);
        press_key(0, 1);                             /* (C2, the lowest key in major: where the organism once rang on
                                                      * in a small residue and never went quiet -- cal.c's death test) */
        press_btn(B_SEL);
        run_blocks(300, 0);
        for (n = 0; n < 4u; n++) {                   /* hit after hit, an overload at each */
            press_key(4, 1);
            run_blocks(30, 0);
            shed_req = 1;
            run_blocks(30, 0);
            for (k2 = 0; k2 < NVOICE; k2++)
                if (vox[k2].gate && vox_owner(&vox[k2]) == 1u && (!vox[k2].sounding || vox[k2].fade || vox[k2].layer != 1u))
                    held_ok = 0;
            if (!lgate(1))
                held_ok = 0;
            press_key(4, 0);
            run_blocks(150, 0);
        }
        if (!held_ok)
            printf("FAIL caligula: an overload took the note just played\n"), fail++;
        press_btn(B_FX);
        press_key(0, 0);
        run_blocks(5, 0);
        for (n = 0; n < 6u; n++) {                   /* the ANIMA tails first, then CALIGULA's */
            shed_req = 1;
            run_blocks(20, 0);
        }
        run_blocks(60, 0);
        if (cal_rt[0].live || nsounding(1))
            printf("FAIL caligula: overload does not let the tails go (cal %d, anima %u)\n", cal_rt[0].live, nsounding(1)), fail++;
    }
    printf("caligula: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the latch: keys held, SHIFT (the rightmost black key) pressed: they latch and light; let go, they still sound;
 * SHIFT held and a lit key: it lets go; SHIFT held and an unlit key plays as usual; on another layer the same
 * key plays as usual; a session load lets go */
static int cmd_latch(void)
{
    uint32_t fail = 0, k0;
    for (k0 = 0; k0 < NKEY && white_ix(k0) != 0; k0++)
        ;
    grain_reset();
    run_blocks(40, 0);
    press_key(0, 1);
    run_blocks(50, 0);
    press_phys(KEY_SHIFT, 1);
    ui_leds();
    if (!key_on(KEY_SHIFT))
        printf("FAIL latch: SHIFT does not light\n"), fail++;
    press_phys(KEY_SHIFT, 0);
    press_key(0, 0);
    run_blocks(200, 0);
    ui_leds();
    if (!lgate(0) || !key_on(k0) || key_on(KEY_SHIFT))
        printf("FAIL latch: the key is not held and lit after it is let go (gate %d, lit %d)\n", lgate(0), key_on(k0)), fail++;
    press_key(0, 1);                             /* pressed again, no SHIFT: still latched */
    press_key(0, 0);
    run_blocks(200, 0);
    if (!lgate(0))
        printf("FAIL latch: a plain press of a latched key let go of it\n"), fail++;
    press_phys(KEY_SHIFT, 1);                    /* SHIFT held, then an unlit key: it latches at once */
    press_key(2, 1);
    run_blocks(50, 0);
    press_key(2, 0);
    press_phys(KEY_SHIFT, 0);
    run_blocks(50, 0);
    if (ui.latch[0][0] != (1u << k0 | 1u << 2) || nsounding(0) < 2u)
        printf("FAIL latch: SHIFT held and a key does not latch it (%x)\n", ui.latch[0][0]), fail++;
    press_phys(KEY_SHIFT, 1);                    /* SHIFT held and that key again: let go */
    press_key(2, 1);
    press_key(2, 0);
    press_phys(KEY_SHIFT, 0);
    run_blocks(50, 0);
    if (ui.latch[0][0] != 1u << k0 || nsounding(0) < 1u)
        printf("FAIL latch: SHIFT held and a latched key does not let it go (%x)\n", ui.latch[0][0]), fail++;
    press_btn(B_SEL);                            /* layer 2: dark, and the key plays there as usual */
    run_blocks(10, 0);
    ui_leds();
    if (key_on(k0))
        printf("FAIL latch: layer 1's latch is lit on layer 2\n"), fail++;
    press_key(0, 1);
    run_blocks(100, 0);
    if (!lgate(1))
        printf("FAIL latch: the key does not play on layer 2\n"), fail++;
    press_key(0, 0);
    run_blocks(100, 0);
    if (lgate(1) || !lgate(0))
        printf("FAIL latch: layer 2's note hangs, or layer 1's latch went\n"), fail++;
    press_btn(B_FX);                             /* back, SHIFT and the key: let go */
    run_blocks(10, 0);
    press_phys(KEY_SHIFT, 1);
    press_key(0, 1);
    press_key(0, 0);
    press_phys(KEY_SHIFT, 0);
    run_blocks(100, 0);
    ui_leds();
    if (lgate(0) || key_on(k0) || ui.latch[0][0])
        printf("FAIL latch: SHIFT and the lit key do not let it go\n"), fail++;
    press_key(1, 1);                             /* two held, SHIFT: both latch; a session load lets go of both */
    press_key(3, 1);
    press_phys(KEY_SHIFT, 1);
    press_phys(KEY_SHIFT, 0);
    press_key(1, 0);
    press_key(3, 0);
    run_blocks(100, 0);
    if (!ui.latch[0][0] || nsounding(0) < 2u || !lgate(0))
        printf("FAIL latch: two keys do not latch\n"), fail++;
    memset(host_flash, 0xFF, sizeof host_flash);    /* a session keeps them (and each layer's grain character) */
    ses_scan(1);
    {
        uint32_t keep = ui.latch[0][0], gs = gran[2].seed;
        ses_save(2);
        press_phys(KEY_SHIFT, 1);                     /* let go of them, the grains drawn anew, then the session */
        press_key(1, 1);
        press_key(1, 0);
        press_key(3, 1);
        press_key(3, 0);
        press_phys(KEY_SHIFT, 0);
        gran_profile(2, 12345u);
        run_blocks(100, 0);
        if (ui.latch[0][0] || lgate(0))
            printf("FAIL latch: SHIFT and the lit keys do not let both go\n"), fail++;
        ses_load_slot(2);
        run_blocks(100, 0);
        ui_leds();
        if (ui.latch[0][0] != keep || nsounding(0) < 2u || !lgate(0) || !key_on(1u))
            printf("FAIL latch: a session does not bring its latched notes back, sounding and lit\n"), fail++;
        if (gran[2].seed != gs)
            printf("FAIL latch: a session does not keep the granulator's character\n"), fail++;
    }
    {   /* SHIFT and PLAY, from a layer with no loop: every loop playing stops (kept); again, they all start together;
         * PLAY alone starts one */
        uint32_t l2;
        static const uint32_t LB[2] = {B_FX, B_ENV};
        grain_reset();
        run_blocks(40, 0);
        for (l2 = 0; l2 < 2u; l2++) {
            press_btn(LB[l2]);
            press_btn(B_REC);
            press_key(2, 1);
            run_blocks(100, 0);
            press_key(2, 0);
            run_blocks(100, 0);
            press_btn(B_REC);
            run_blocks(50, 0);
        }
        if (!loop[0].play || !loop[2].play)
            printf("FAIL latch: the loops for SHIFT and PLAY do not play\n"), fail++;
        press_btn(B_EDIT);
        press_phys(KEY_SHIFT, 1);
        press_btn(B_PLAY);
        press_phys(KEY_SHIFT, 0);
        run_blocks(20, 0);
        if (loop[0].play || loop[2].play || loop[4].play || loop[0].ntrk != 1u || loop[2].ntrk != 1u || lgate(0) || lgate(2))
            printf("FAIL latch: SHIFT and PLAY do not stop every loop (%d %d)\n", loop[0].play, loop[2].play), fail++;
        press_phys(KEY_SHIFT, 1);                /* again, nothing playing: every loop starts, together */
        press_btn(B_PLAY);
        press_phys(KEY_SHIFT, 0);
        run_blocks(20, 0);
        if (!loop[0].play || !loop[2].play || loop[4].play || loop[0].trk[0].pos != loop[2].trk[0].pos)
            printf("FAIL latch: SHIFT and PLAY with none playing do not start them all together (%d %d, at %u %u)\n",
                   loop[0].play, loop[2].play, loop[0].trk[0].pos, loop[2].trk[0].pos), fail++;
        press_phys(KEY_SHIFT, 1);
        press_btn(B_PLAY);
        press_phys(KEY_SHIFT, 0);
        run_blocks(20, 0);
        press_btn(B_FX);
        press_btn(B_PLAY);
        run_blocks(20, 0);
        if (!loop[0].play || loop[2].play)
            printf("FAIL latch: PLAY alone does not start its own layer's loop only\n"), fail++;
    }
    {   /* SHIFT tapped twice quickly: every latch let go, on every track */
        press_phys(KEY_SHIFT, 1);
        press_key(5, 1);
        press_key(5, 0);
        press_phys(KEY_SHIFT, 0);
        press_btn(B_SEL);
        press_phys(KEY_SHIFT, 1);
        press_key(7, 1);
        press_key(7, 0);
        press_phys(KEY_SHIFT, 0);
        run_blocks(50, 0);
        if (!kb(ui.latch[0], 5) || !kb(ui.latch[1], 7))
            printf("FAIL latch: not latched on two tracks (%x %x)\n", ui.latch[0][0], ui.latch[1][0]), fail++;
        fm1_ms += 400u;
        host_press |= 1u << SMK_BTN_KNOB_BANK;       /* (two taps 0.1 s apart, no keys) */
        ui_input();
        fm1_ms += 100u;
        host_press |= 1u << SMK_BTN_KNOB_BANK;
        ui_input();
        run_blocks(100, 0);
        if (ui.latch[0][0] | ui.latch[0][1] | ui.latch[1][0] | ui.latch[1][1] || lgate(0) || lgate(1) || strcmp(ui.msg, "LATCH OFF"))
            printf("FAIL latch: SHIFT tapped twice does not let every latch go\n"), fail++;
        press_btn(B_FX);
    }
    printf("latch: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the paths: what each engine draws on each (families, kinds, species); how the sounds come out on each,
 * measured (attack, brightness, tail); the keys (lit, toggled, per layer); HOME on a path; a session keeps it.
 * A few of each into dir to listen to */
static const char *const PATH_NAME[PATH_N] = {"OPEN", "AMBIENT", "EXPERIMENTAL"};
typedef struct { double att_ms, bright_hz, tail_ms, peak_db, flat, flux, us; } feel_t;
/* an in-place radix-2 FFT of n (a power of 2) complex points */
static void fft(double *re, double *im, uint32_t n)
{
    uint32_t i, j = 0, len, k;
    for (i = 1; i < n; i++) {
        uint32_t bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            double t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (len = 2; len <= n; len <<= 1) {
        double a = -6.283185307179586 / len, wr = __builtin_cos(a), wi = __builtin_sin(a);
        for (i = 0; i < n; i += len) {
            double cr = 1, ci = 0;
            for (k = 0; k < len / 2; k++) {
                double ur = re[i + k], ui = im[i + k];
                double vr = re[i + k + len / 2] * cr - im[i + k + len / 2] * ci;
                double vi = re[i + k + len / 2] * ci + im[i + k + len / 2] * cr;
                double t;
                re[i + k] = ur + vr, im[i + k] = ui + vi;
                re[i + k + len / 2] = ur - vr, im[i + k + len / 2] = ui - vi;
                t = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = t;
            }
        }
    }
}
static feel_t feel(uint32_t from, uint32_t hold, uint32_t n)
{
    feel_t f;
    double mx = 0, e = 0, d = 0, w[512];
    uint32_t nw = n / 1024u, i, k, att = 0, tail = nw;
    memset(&f, 0, sizeof f);
    for (k = 0; k < nw && k < 512u; k++) {
        double a = 0;
        for (i = 0; i < 1024u; i++) {
            double x = wav_buf[from + k * 1024u + i];
            a += x * x;
        }
        w[k] = a / 1024;
        if (k * 1024u < hold && w[k] > mx)
            mx = w[k];
    }
    for (k = 0; k < nw && w[k] < mx * 0.25; k++)
        ;
    att = k;
    for (k = hold / 1024u; k < nw; k++)
        if (w[k] < mx * 1e-4) {
            tail = k;
            break;
        }
    for (i = from + 1; i < from + hold; i++) {
        double x = wav_buf[i], y = wav_buf[i - 1];
        e += x * x;
        d += (x - y) * (x - y);
    }
    {   /* the texture, while held (after 0.5 s), 1024-point frames, 100 Hz .. 12 kHz: the spectral flatness (0 a
         * pure tone .. 1 white noise, the geometric over the arithmetic mean of the power) and the flux (how far the
         * normalised spectrum moves from one frame to the next, 0 .. 2) */
        static double re[1024], im[1024], prev[512];
        double sf = 0, sx = 0;
        uint32_t m = 0, lo = 1024u * 100u / 44100u + 1u, hi = 1024u * 12000u / 44100u;
        for (i = from + 22050u; i + 1024u <= from + hold; i += 1024u) {
            double lg = 0, ar = 0, tot = 0, fl = 0;
            for (k = 0; k < 1024u; k++) {
                re[k] = wav_buf[i + k] * (0.5 - 0.5 * __builtin_cos(6.283185307179586 * k / 1024));
                im[k] = 0;
            }
            fft(re, im, 1024u);
            for (k = lo; k < hi; k++) {
                double pw = re[k] * re[k] + im[k] * im[k] + 1e-3;
                lg += __builtin_log(pw), ar += pw;
                re[k] = __builtin_sqrt(pw);
                tot += re[k];
            }
            if (ar < 1e3 * (hi - lo))
                continue;                                     /* (silent: no texture to speak of) */
            sf += __builtin_exp(lg / (hi - lo)) / (ar / (hi - lo));
            for (k = lo; k < hi; k++) {
                double v = re[k] / tot;
                fl += __builtin_fabs(v - prev[k]);
                prev[k] = v;
            }
            if (m)
                sx += fl;
            m++;
        }
        f.flat = m ? sf / m : 0;
        f.flux = m > 1 ? sx / (m - 1) : 0;
    }
    f.att_ms = att * 1024.0 / 44.1;
    f.bright_hz = e > 0 ? 44100.0 / 6.2832 * __builtin_sqrt(d / e) : 0;
    f.tail_ms = (tail - hold / 1024.0) * 1024.0 / 44.1;
    f.peak_db = db(mx);
    return f;
}
static int cmd_paths(const char *dir)
{
    uint32_t fail = 0, pa, i, e, l;
    char path[512];
    static fm_patch_t fp;
    static an_design_t ad;
    static cal_design_t cd;
    feel_t avg[3][PATH_N];
    /* what each path draws */
    for (pa = 0; pa < PATH_N; pa++) {
        uint32_t nf[FF_N] = {0}, na[AK_N] = {0}, nc[CS_N] = {0};
        for (i = 0; i < 900u; i++) {
            fm_generate(&fp, -1, 77u + i * 7919u, pa, GEN_NOW);
            an_design(&ad, -1, 77u + i * 7919u, pa, GEN_NOW);
            cal_design(&cd, -1, 77u + i * 7919u, pa, GEN_NOW);
            nf[fp.family]++, na[ad.kind]++, nc[cd.kind]++;
            if (fp.path != pa || ad.path != pa || cd.path != pa)
                printf("FAIL paths: a sound does not keep its path\n"), fail++, i = 900u;
        }
        printf("paths %-12s FM", PATH_NAME[pa]);
        for (i = 0; i < FF_N; i++)
            printf(" %s %u", FF_NAME[i], nf[i]);
        printf("\n%18s ANIMA", "");
        for (i = 0; i < AK_N; i++)
            printf(" %s %u", AK_NAME[i], na[i]);
        printf("\n%18s CALIGULA", "");
        for (i = 0; i < CS_N; i++)
            printf(" %s %u", CS_NAME[i], nc[i]);
        printf("\n");
        if (pa == PATH_AMBIENT && (nf[FF_BRUIT] || nf[FF_FRICTION] || nf[FF_IMPACT] || na[AK_GRIT] || nc[CS_THORN] || nc[CS_HIVE]))
            printf("FAIL paths: AMBIENT draws the harshest\n"), fail++;
        if (pa == PATH_EXP && (nf[FF_SPECTRE] || nc[CS_VEIL]))
            printf("FAIL paths: EXPERIMENTAL draws the calmest\n"), fail++;
    }
    /* how they come out: 4 s held on C3, 4 s let go; the averages of 40 a path and an engine */
    wav_ch = 1;
    for (e = 0; e < 3u; e++)
        for (pa = 0; pa < PATH_N; pa++) {
            feel_t sum;
            uint32_t silent = 0;
            memset(&sum, 0, sizeof sum);
            for (i = 0; i < 40u; i++) {
                uint32_t seed = 5000u + i * 104729u;
                feel_t f;
                clock_t t0 = clock();
                wav_n = 0;
                if (e < 2u) {
                    host_path = pa;
                    render_sound((int)e, -1, seed, 48, 4.0, 4.0, 1);
                } else {
                    static cal_t c;
                    int32_t out[CTL];
                    uint32_t b, k;
                    cal_design(&cd, -1, seed, pa, GEN_NOW);
                    cal_measure(&cd);
                    cal_init(&c, seed);
                    cal_note_on(&c, &cd, 48, 1u);
                    for (b = 0; b < 1378u * 8u; b++) {
                        if (b == 1378u * 4u)
                            cal_note_off(&c, 48, 1u);
                        if (!cal_render(&c, &cd, out))
                            memset(out, 0, sizeof out);
                        for (k = 0; k < CTL; k++)
                            wav_put(mulq12(out[k], LAYER_GAIN));
                    }
                }
                f = feel(0, 44100u * 4u, wav_n);
                f.us = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e6 / (1378.0 * 8);
                if (f.peak_db < -50)
                    silent++;
                sum.att_ms += f.att_ms / 40, sum.bright_hz += f.bright_hz / 40, sum.tail_ms += f.tail_ms / 40;
                sum.peak_db += f.peak_db / 40, sum.flat += f.flat / 40, sum.flux += f.flux / 40, sum.us += f.us / 40;
                if (i < 4u && pa) {
                    snprintf(path, sizeof path, "%s/path-%s-%s-%u.wav", dir, PATH_NAME[pa], ENG_NAME[e], i + 1);
                    wav_write(path);
                }
            }
            avg[e][pa] = sum;
            printf("paths %-8s %-12s attack %5.0f ms  brightness %5.0f Hz  flatness %.3f  flux %.2f  tail %5.0f ms  "
                   "loudest %5.1f dB  silent %u  %.2f us/block\n", ENG_NAME[e], PATH_NAME[pa], sum.att_ms, sum.bright_hz,
                   sum.flat, sum.flux, sum.tail_ms, sum.peak_db, silent, sum.us);
            if (pa && silent)
                printf("FAIL paths: %s %s draws silent sounds\n", ENG_NAME[e], PATH_NAME[pa]), fail++;
        }
    for (e = 0; e < 3u; e++)
        if (avg[e][PATH_AMBIENT].bright_hz >= avg[e][PATH_EXP].bright_hz)
            printf("FAIL paths: %s AMBIENT is not darker than EXPERIMENTAL\n", ENG_NAME[e]), fail++;
    if (avg[ENG_ANIMA][PATH_EXP].flat < 3 * avg[ENG_ANIMA][PATH_AMBIENT].flat ||
        avg[ENG_ANIMA][PATH_EXP].flux < 1.6 * avg[ENG_ANIMA][PATH_AMBIENT].flux ||
        avg[ENG_ANIMA][PATH_EXP].flat < 1.3 * avg[ENG_ANIMA][PATH_OPEN].flat ||
        avg[ENG_ANIMA][PATH_EXP].flux < 1.2 * avg[ENG_ANIMA][PATH_OPEN].flux)
        printf("FAIL paths: ANIMA EXPERIMENTAL is not far more textured than AMBIENT\n"), fail++;
    for (e = 0; e < 2u; e++)
        if (avg[e][PATH_AMBIENT].tail_ms <= avg[e][PATH_EXP].tail_ms)
            printf("FAIL paths: %s AMBIENT's tails are not longer\n", ENG_NAME[e]), fail++;
    /* the keys: lit, toggled, a layer's own; HOME draws on it; a session keeps it */
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    run_blocks(40, 0);
    press_phys(KEY_AMB, 1);
    press_phys(KEY_AMB, 0);
    ui_leds();
    if (ui.path[0] != PATH_AMBIENT || !key_on(KEY_AMB) || key_on(KEY_EXP))
        printf("FAIL paths: the AMBIENT key does not choose it, lit\n"), fail++;
    for (i = 0; i < 6u; i++) {
        press_btn(B_HOME);
        run_blocks(20, 0);
        if (fm_buf[0][fm_pub[0]].path != PATH_AMBIENT || FF_W[PATH_AMBIENT][fm_buf[0][fm_pub[0]].family] == 0)
            printf("FAIL paths: HOME does not draw on the path\n"), fail++, i = 6u;
    }
    press_phys(KEY_EXP, 1);
    press_phys(KEY_EXP, 0);
    ui.force = 1;
    ui_draw();
    ppm("build/screens/screen-26-experimental.ppm");
    host_enc[PANEL_ENC[EN_SELECT]] = -3;         /* the volume, as a share of the knob */
    ui_input();
    ui_draw();
    ppm("build/screens/screen-27-volume.ppm");
    press_btn(B_SEL);
    run_blocks(10, 0);
    ui_leds();
    if (ui.path[0] != PATH_EXP || ui.path[1] != PATH_OPEN || key_on(KEY_AMB) || key_on(KEY_EXP))
        printf("FAIL paths: a path is not the layer's own\n"), fail++;
    press_btn(B_FX);
    press_btn(B_HOME);
    run_blocks(20, 0);
    press_phys(KEY_EXP, 1);                      /* the lit one again: open */
    press_phys(KEY_EXP, 0);
    ui_leds();
    if (ui.path[0] != PATH_OPEN || key_on(KEY_EXP))
        printf("FAIL paths: the lit key again does not go back to the open path\n"), fail++;
    press_phys(KEY_AMB, 1);
    press_phys(KEY_AMB, 0);
    {
        fm_patch_t keep = fm_buf[0][fm_pub[0]];
        an_design_t keep_a = an_buf[0][an_pub[0]];
        ses_save(3);
        for (l = 0; l < NLAYER; l++)
            ui.path[l] = PATH_OPEN;
        new_fm(0, 31337u, PATH_OPEN);
        run_blocks(20, 0);
        ses_load_slot(3);
        if (ui.path[0] != PATH_AMBIENT || memcmp(&keep, &fm_buf[0][fm_pub[0]], sizeof keep) ||
            an_buf[0][an_pub[0]].path != keep_a.path || an_buf[0][an_pub[0]].seed != keep_a.seed)
            printf("FAIL paths: a session does not keep the path (%u) or its sounds\n", ui.path[0]), fail++;
    }
    printf("paths: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* presets: SHIFT and ARP opens the layer's engine's (SHIFT and SAVE before 0.51); SAVE held saves into the slot
 * chosen (asked over a full one, NO first), SAVE loads; each engine its own 64; they outlive a restart and leave the
 * sessions be; the sound loaded is the sound saved, bit for bit */
static void shift_save(void)
{
    press_phys(KEY_SHIFT, 1);
    host_press |= 1u << PANEL_BTN[B_ARP];
    fm1_in.buttons |= 1u << PANEL_BTN[B_ARP];
    ui_input();
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_ARP]);
    ui_input();
    press_phys(KEY_SHIFT, 0);
}
static int cmd_presets(const char *dir)
{
    uint32_t fail = 0;
    char path[512];
    fm_patch_t keep;
    cal_design_t keep_c;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    run_blocks(40, 0);
    press_btn(B_FX);
    press_btn(B_HOME);
    run_blocks(40, 0);
    keep = fm_buf[0][fm_pub[0]];
    shift_save();
    if (ui.pre_page != SP_LIST || ui.pre_eng != ENG_FM || ui.pre_ix != 1u)
        printf("FAIL presets: SHIFT and ARP do not open FM's presets on P1\n"), fail++;
    save_btn(900);                                /* P1 empty: saved at once */
    if (pre_kind(ENG_FM, 1) != keep.family || ui.pre_page != SP_LIST)
        printf("FAIL presets: SAVE held did not save into P1 (%d)\n", pre_kind(ENG_FM, 1)), fail++;
    host_enc[PANEL_ENC[EN_PRESET]] = 1;           /* P2, beside the full P1 */
    ui_input();
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-31-presets-full.ppm", dir);
    ppm(path);
    host_enc[PANEL_ENC[EN_PRESET]] = 4;           /* P6: page 2 */
    ui_input();
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-29-presets.ppm", dir);
    ppm(path);
    host_enc[PANEL_ENC[EN_PRESET]] = -9;          /* back to P1 */
    ui_input();
    shift_save();                                 /* closed; a new sound; opened again on P1 */
    if (ui.pre_page)
        printf("FAIL presets: SHIFT and SAVE do not close the page\n"), fail++;
    press_btn(B_HOME);
    run_blocks(40, 0);
    shift_save();
    save_btn(900);                                /* P1 full: asked, NO */
    if (ui.pre_page != SP_ASK || ui.pre_yes)
        printf("FAIL presets: no OVERWRITE question (NO first) over a full slot\n"), fail++;
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-30-preset-overwrite.ppm", dir);
    ppm(path);
    save_btn(0);
    {
        static fm_patch_t now;
        now = fm_buf[0][fm_pub[0]];
        save_btn(0);                              /* P1 loaded: the first sound back, bit for bit */
        run_blocks(100, 0);
        if (ui.pre_page || memcmp(fm_buf[0][fm_pub[0]].p, keep.p, sizeof keep.p) || fm_buf[0][fm_pub[0]].gain != keep.gain ||
            fm_buf[0][fm_pub[0]].seed != keep.seed || lay[0].engine != ENG_FM)
            printf("FAIL presets: P1 does not load the sound saved into it\n"), fail++;
        if (!memcmp(now.p, keep.p, sizeof keep.p))
            printf("FAIL presets: (the test's second sound is the first)\n"), fail++;
    }
    /* CALIGULA's own presets: layer 2, P5; loaded into layer 4 */
    press_btn(B_SEL);
    while (ui.engine[1] != ENG_CAL) {
        host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[1] < ENG_CAL ? 1 : -1;
        ui_input();
    }
    run_blocks(40, 0);
    press_btn(B_HOME);
    run_blocks(40, 0);
    keep_c = cal_buf[1][cal_pub[1]];
    shift_save();
    host_enc[PANEL_ENC[EN_PRESET]] = 4;
    ui_input();
    save_btn(900);
    if (ui.pre_eng != ENG_CAL || pre_kind(ENG_CAL, 5) != keep_c.kind || pre_kind(ENG_CAL, 1) >= 0 || pre_kind(ENG_ANIMA, 5) >= 0)
        printf("FAIL presets: CALIGULA's P5 not saved, or not its own\n"), fail++;
    shift_save();
    ses_scan(1);                                  /* a restart */
    if (pre_kind(ENG_CAL, 5) != keep_c.kind || pre_kind(ENG_FM, 1) != keep.family)
        printf("FAIL presets: they do not outlive a restart\n"), fail++;
    press_btn(B_LFO);
    while (ui.engine[3] != ENG_CAL) {
        host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[3] < ENG_CAL ? 1 : -1;
        ui_input();
    }
    run_blocks(40, 0);
    shift_save();
    if (ui.pre_ix != 5u)
        printf("FAIL presets: the page does not come back on the slot last chosen\n"), fail++;
    host_enc[PANEL_ENC[EN_PRESET]] = -64;         /* to P1, then P5 */
    ui_input();
    host_enc[PANEL_ENC[EN_PRESET]] = 4;
    ui_input();
    save_btn(0);
    run_blocks(100, 0);
    if (memcmp(&cal_buf[3][cal_pub[3]], &keep_c, sizeof keep_c))
        printf("FAIL presets: CALIGULA's P5 does not load into layer 4 as saved (seed %u/%u kind %u/%u out %d/%d path %u/%u gen %u/%u)\n",
               cal_buf[3][cal_pub[3]].seed, keep_c.seed, cal_buf[3][cal_pub[3]].kind, keep_c.kind, cal_buf[3][cal_pub[3]].out,
               keep_c.out, cal_buf[3][cal_pub[3]].path, keep_c.path, cal_buf[3][cal_pub[3]].gen, keep_c.gen), fail++;
    /* the sessions: untouched, still saved and loaded */
    if (ses_next_number() != 1u || ses_has(1))
        printf("FAIL presets: the presets show as a session\n"), fail++;
    if (ses_save(1) != SES_OK || ses_load_slot(1) != SES_OK || pre_kind(ENG_FM, 1) != keep.family)
        printf("FAIL presets: sessions and presets get in each other's way\n"), fail++;
    printf("presets: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* EDIT's macros: none is the sound as drawn, bit for bit (FM); each macro of each engine moves the sound, the
 * brightening ones up and down as they turn, never to silence nor past the ceiling; the EDIT key, its light, the
 * dial's names; HOME clears them; each engine keeps its own; sessions and presets keep them (and 0.21's presets,
 * without them, still load) */
typedef struct { double rms, bright, peak, am; } mfeel_t;
static mfeel_t mfeel(const int32_t *x, uint32_t n)
{
    mfeel_t f;
    double e = 0, d = 0, w[256];
    uint32_t i, nw = 0;
    memset(&f, 0, sizeof f);
    for (i = 1; i < n; i++) {
        double a = x[i], b = x[i] - x[i - 1];
        e += a * a, d += b * b;
        if (fabs(a) > f.peak)
            f.peak = fabs(a);
    }
    for (i = 0; i + 1024u <= n && nw < 256u; i += 1024u, nw++) {
        uint32_t k;
        double a = 0;
        for (k = 0; k < 1024u; k++)
            a += (double)x[i + k] * x[i + k];
        w[nw] = sqrt(a / 1024);
    }
    {   /* the level's movement: the mean step between 23 ms windows over the mean level */
        double m = 0, st = 0;
        for (i = 0; i < nw; i++)
            m += w[i] / nw;
        for (i = 1; i < nw; i++)
            st += fabs(w[i] - w[i - 1]) / (nw - 1);
        f.am = m > 0 ? st / m : 0;
    }
    f.rms = sqrt(e / n);
    f.bright = e > 0 ? 7019.0 * sqrt(d / e) : 0;
    return f;
}
#define MAC_N (44100u * 3u)
static int32_t mac_buf[MAC_N];
/* the spectrogram (dB, 2048-point frames every 4096 samples, 50 Hz .. 12 kHz) of mac_buf, and the distance between
 * two, frame by frame: the mean |dB| over the bins either sounds in -- what changes over time (beating, a tremolo)
 * counts as well as the spectrum */
#define MSP_F 32u
#define MSP_B 560u
#define MSP_N (MSP_F * MSP_B)
static void mspec(double *sp)
{
    static double re[2048], im[2048];
    uint32_t f, k, lo = 2048u * 50u / 44100u;
    for (f = 0; f < MSP_F; f++) {
        uint32_t at = f * 4096u;
        for (k = 0; k < 2048u; k++) {
            re[k] = at + k < MAC_N ? mac_buf[at + k] * (0.5 - 0.5 * cos(6.283185307179586 * k / 2048)) : 0;
            im[k] = 0;
        }
        fft(re, im, 2048u);
        for (k = 0; k < MSP_B; k++)
            sp[f * MSP_B + k] = 10 * log10(re[lo + k] * re[lo + k] + im[lo + k] * im[lo + k] + 1e5);
    }
}
static double mspec_dist(const double *a, const double *b)
{
    uint32_t k, n = 0;
    double d = 0;
    for (k = 0; k < MSP_N; k++)
        if ((a[k] > b[k] ? a[k] : b[k]) > 70.0) {      /* (bins with sound in them: 20 dB over the floor) */
            d += fabs(a[k] - b[k]);
            n++;
        }
    return n ? d / n : 0;
}
/* engine e's sound (seed, kind) held, its first 3 s, with the macros m: into mac_buf */
static void mac_render(uint32_t e, int32_t kind, uint32_t seed, const int8_t *m)
{
    static fm_patch_t fp;
    static an_design_t ad;
    static an_voice_t av;
    static cal_design_t cd;
    static cal_t c;
    static rus_design_t rd;
    static rus_t rc;
    fm_voice_t fv;
    int32_t out[CTL];
    uint32_t b, i, n = 0;
    if (e == ENG_FM) {
        fm_generate(&fp, kind, seed, PATH_OPEN, GEN_NOW);
        fm_measure(&fp);
        memset(&fv, 0, sizeof fv);
        fm_note_on(&fv, &fp, 57, 1);
    } else if (e == ENG_ANIMA) {
        an_design(&ad, kind, seed, PATH_OPEN, GEN_NOW);
        an_measure(&ad);
        an_init(&av, seed);
        memcpy(av.mac, m, NMAC);
        an_note_on(&av, &ad, pitch_inc(57 * 16), 1);
    } else if (e == ENG_CAL) {
        cal_design(&cd, kind, seed, PATH_OPEN, GEN_NOW);
        cal_measure(&cd);
        cal_init(&c, seed);
        memcpy(c.mac, m, NMAC);
        cal_note_on(&c, &cd, 57, 1u);
    } else {
        rus_design(&rd, kind, seed, PATH_OPEN, GEN_NOW);
        rus_measure(&rd);
        rus_init(&rc, seed);
        memcpy(rc.mac, m, NMAC);
        rus_note_on(&rc, &rd, 57);
    }
    for (b = 0; b < 1378u * 7u / 2u; b++) {
        int alive = e == ENG_FM ? fm_render(&fv, &fp, out, m) : e == ENG_ANIMA ? an_render(&av, &ad, out, CTL)
                    : e == ENG_CAL ? cal_render(&c, &cd, out) : rus_render(&rc, &rd, out);
        if (!alive)
            memset(out, 0, sizeof out);
        for (i = 0; i < CTL && n < MAC_N; i++)     /* (the attack too: a macro is heard as notes are played) */
            mac_buf[n++] = out[i];
    }
}
/* how much each ANIMA macro changes the sound: the difference between the render with the macro at an end and
 * without it, against the sound (the hand moves alike in both: what differs is the macro's), dB; FM beside it */
static int cmd_macdiff(void)
{
    static int32_t base[MAC_N], alt[MAC_N];
    uint32_t e, j, kind, end;
    for (e = 0; e < 2u; e++)
        for (j = 0; j < NMAC; j++)
            for (end = 0; end < 2u; end++) {
                double v[64];
                uint32_t nv = 0, x, y;
                for (kind = 0; kind < (e ? (uint32_t)AK_N : (uint32_t)FF_N) && nv < 64u; kind++) {
                    int8_t m[NMAC] = {0, 0, 0, 0};
                    double d2 = 0, b2 = 0;
                    uint32_t i;
                    mac_render(e, (int32_t)kind, 4000u + kind * 31u, m);
                    memcpy(base, mac_buf, sizeof base);
                    m[j] = end ? MAC_MAX : -MAC_MAX;
                    mac_render(e, (int32_t)kind, 4000u + kind * 31u, m);
                    memcpy(alt, mac_buf, sizeof alt);
                    for (i = 0; i < MAC_N; i++) {
                        double dd = (double)alt[i] - base[i];
                        d2 += dd * dd;
                        b2 += (double)base[i] * base[i];
                    }
                    if (b2 > 1e3)
                        v[nv++] = 10 * log10(d2 / b2 + 1e-9);
                }
                for (x = 1; x < nv; x++)
                    for (y = x; y > 0 && v[y - 1] > v[y]; y--) {
                        double t = v[y];
                        v[y] = v[y - 1];
                        v[y - 1] = t;
                    }
                printf("macdiff %-6s %u %s: the change %+5.1f dB against the sound (median; the least %+5.1f)\n", e ? "ANIMA" : "FM",
                       j + 1, end ? "up  " : "down", nv ? v[nv / 2u] : 0.0, nv ? v[0] : 0.0);
            }
    return 0;
}

static int cmd_macros(const char *dir)
{
    static const uint32_t NK[4] = {FF_N, AK_N, CS_N, RK_N};
    static const char *const EN[4] = {"FM", "ANIMA", "CALIGULA", "RUSSOLO"};
    uint32_t fail = 0, e, j, kind, s;
    char path[512];
    /* none: bit for bit */
    for (kind = 0; kind < FF_N; kind++) {
        static fm_patch_t fp;
        fm_voice_t a, b2;
        int32_t oa[CTL], ob[CTL];
        static const int8_t Z[NMAC] = {0, 0, 0, 0};
        uint32_t blk;
        fm_generate(&fp, (int32_t)kind, 300u + kind, PATH_OPEN, GEN_NOW);
        fm_measure(&fp);
        memset(&a, 0, sizeof a);
        memset(&b2, 0, sizeof b2);
        fm_note_on(&a, &fp, 57, 1);
        fm_note_on(&b2, &fp, 57, 1);
        for (blk = 0; blk < 2000u; blk++) {
            int ra = fm_render(&a, &fp, oa, 0), rb = fm_render(&b2, &fp, ob, Z);
            if (ra != rb || (ra && memcmp(oa, ob, sizeof oa))) {
                printf("FAIL macros: FM %s with its macros at 0 is not as drawn\n", FF_NAME[kind]), fail++;
                break;
            }
        }
    }
    /* each macro moves each engine's sounds; the brightening ones brighten; none silences or blows up */
    for (e = 0; e < 4u; e++)
        for (j = 0; j < NMAC; j++) {
            uint32_t moved = 0, tried = 0, wrong = 0, bad = 0, nch = 0;
            static double chs[256];
            for (kind = 0; kind < NK[e]; kind++)
                for (s = 0; s < 2u; s++) {
                    int8_t m[NMAC] = {0, 0, 0, 0};
                    mfeel_t f0, fl, fh;
                    double ch;
                    static double s0[MSP_N], sl[MSP_N], sh[MSP_N];
                    mac_render(e, (int32_t)kind, 4000u + kind * 31u + s * 7919u, m);
                    f0 = mfeel(mac_buf, MAC_N);
                    mspec(s0);
                    if (f0.rms < 30)
                        continue;                         /* (a sound that is not sounding yet: nothing to move) */
                    m[j] = -MAC_MAX;
                    mac_render(e, (int32_t)kind, 4000u + kind * 31u + s * 7919u, m);
                    fl = mfeel(mac_buf, MAC_N);
                    mspec(sl);
                    m[j] = MAC_MAX;
                    mac_render(e, (int32_t)kind, 4000u + kind * 31u + s * 7919u, m);
                    fh = mfeel(mac_buf, MAC_N);
                    mspec(sh);
                    tried++;
                    ch = mspec_dist(sl, s0) + mspec_dist(sh, s0);   /* dB: how far each end takes the spectrum */
                    if (nch < 256u)
                        chs[nch++] = ch;
                    if (ch > 3.0 || fabs(fh.am - fl.am) > 0.05)
                        moved++;
                    else if (getenv("MACDBG"))
                        printf("  still: %s %s seed %u: %.1f dB, am %.3f/%.3f\n", EN[e],
                               e == ENG_FM ? FF_NAME[kind] : e == ENG_ANIMA ? AK_NAME[kind] : e == ENG_CAL ? CS_NAME[kind] : RK_NAME[kind],
                               4000u + kind * 31u + s * 7919u, ch, fl.am, fh.am);
                    if (j == 0u && fh.bright <= fl.bright && getenv("MACDBG"))
                        printf("  darker: %s %s: %.0f / %.0f / %.0f Hz\n", EN[e],
                               e == ENG_FM ? FF_NAME[kind] : e == ENG_ANIMA ? AK_NAME[kind] : e == ENG_CAL ? CS_NAME[kind] : RK_NAME[kind],
                               fl.bright, f0.bright, fh.bright);
                    if (j == 0u && e != ENG_RUS && fh.bright <= fl.bright)   /* BRIGHT, TONE, EDGE: brighter turned up */
                        wrong++;
                    if (fl.peak > 8.0 * 32768 || fh.peak > 8.0 * 32768 || fl.rms < f0.rms * 0.02 || fh.rms < f0.rms * 0.02) {
                        bad++;
                        if (getenv("MACDBG"))
                            printf("  bad: %s macro %u %s: rms %.0f / %.0f / %.0f, peak %.0f / %.0f\n", EN[e],
                                   j + 1, e == ENG_FM ? FF_NAME[kind] : e == ENG_ANIMA ? AK_NAME[kind] : e == ENG_CAL ? CS_NAME[kind] : RK_NAME[kind],
                                   fl.rms, f0.rms, fh.rms, fl.peak, fh.peak);
                    }
                }
            {   /* (how far, typically: the median of the two ends' distances from the sound as drawn) */
                uint32_t x, y;
                for (x = 1; x < nch; x++)
                    for (y = x; y > 0 && chs[y - 1] > chs[y]; y--) {
                        double t = chs[y];
                        chs[y] = chs[y - 1];
                        chs[y - 1] = t;
                    }
                printf("macros %-8s %u: moves %u of %u sounds, typically by %.1f dB%s%s\n", EN[e], j + 1, moved, tried,
                       nch ? chs[nch / 2u] : 0.0, wrong ? " (darker turned up on some)" : "", bad ? " (silent or wild at an end on some)" : "");
            }
            if (j < 4u && moved * 10u < tried * 8u)   /* (macros 5 .. 8 -- envelope times, LFO rate, velocity: not
                                                       * a held note's spectrum; only checked for silence or blow-up) */
                printf("FAIL macros: %s macro %u moves too few sounds\n", EN[e], j + 1), fail++;
            if (wrong * 10u > tried)
                printf("FAIL macros: %s macro 1 does not brighten\n", EN[e]), fail++;
            if (bad)
                printf("FAIL macros: %s macro %u silences or blows up %u sounds\n", EN[e], j + 1, bad), fail++;
        }
    /* the panel */
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    run_blocks(40, 0);
    press_btn(B_FX);
    press_phys(KEY_EDIT, 1);
    press_phys(KEY_EDIT, 0);
    ui_leds();
    if (!ui.edit || !key_on(KEY_EDIT))
        printf("FAIL macros: the EDIT key does not turn EDIT on, lit\n"), fail++;
    host_enc[PANEL_ENC[MAC_K[0]]] = 10;              /* MACRO on: K1 .. K8 the eight macros */
    host_enc[PANEL_ENC[MAC_K[2]]] = -5;
    host_enc[PANEL_ENC[MAC_K[7]]] = 4;
    ui_input();
    if (ui.mac[0][ui.engine[0]][0] != 20 || ui.mac[0][ui.engine[0]][2] != -10 || ui.mac[0][ui.engine[0]][7] != 8 ||
        lay_mac[0][0] != 20 || lay_mac[0][7] != 8 || ui.flt[0] || ui.cr[0] || ui.level[0] != LEVEL_UNITY)
        printf("FAIL macros: K1, K3 and K8 do not turn macros 1, 3 and 8 under MACRO\n"), fail++;
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-32-macro.ppm", dir);
    ppm(path);
    while (ui.engine[0] != ENG_CAL) {                 /* another engine: its own macros, none yet */
        host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[0] < ENG_CAL ? 1 : -1;
        ui_input();
    }
    run_blocks(40, 0);
    if (lay_mac[0][0] || lay_mac[0][2])
        printf("FAIL macros: another engine's sound takes the macros of the first\n"), fail++;
    host_enc[PANEL_ENC[MAC_K[3]]] = 7;
    ui_input();
    {
        int8_t keep[NLAYER][NENG][NMAC];
        memcpy(keep, ui.mac, sizeof keep);
        ses_save(1);                                  /* a session keeps them */
        memset(ui.mac, 0, sizeof ui.mac);
        ses_load_slot(1);
        if (memcmp(keep, ui.mac, sizeof keep) || lay_mac[0][3] != 14)
            printf("FAIL macros: a session does not keep them\n"), fail++;
        pre_save(0, ENG_CAL, 3);                      /* a preset keeps them */
        memset(ui.mac[0][ENG_CAL], 0, NMAC);
        pre_load(0, ENG_CAL, 3);
        run_blocks(40, 0);
        if (ui.mac[0][ENG_CAL][3] != 14 || lay_mac[0][3] != 14)
            printf("FAIL macros: a preset does not keep them\n"), fail++;
    }
    press_btn(B_HOME);                                /* a new sound: as drawn */
    run_blocks(40, 0);
    if (ui.mac[0][ENG_CAL][3] || lay_mac[0][3] || ui.mac[0][ENG_FM][0] != 20)
        printf("FAIL macros: HOME does not clear the new sound's macros (only)\n"), fail++;
    press_phys(KEY_EDIT, 1);
    press_phys(KEY_EDIT, 0);
    host_enc[PANEL_ENC[EN_K1]] = 3;
    ui_input();
    if (ui.edit || ui.flt[0] != 6)
        printf("FAIL macros: EDIT off does not give KNOB 1 back to the filter\n"), fail++;
    {   /* 0.21's presets (12 bytes a slot, no macros) still load, and are widened when one is saved */
        ses_head_t *h = (ses_head_t *)ses_chunk;
        uint32_t len = 32u + 3u * PRE_SLOTS * 12u;      /* (0.21's: three engines) */
        pre_rec_t old;
        int at;
        if ((at = ses_find(PRE5_NUM)) >= 0) {          /* (as before any format-5 save: they come first) */
            ses_kill(ses.sect[at], ses.nsect[at]);
            ses_scan(1);
        }
        memset(ses_chunk, 0, len);
        memset(&old, 0, sizeof old);
        old.seed = cal_buf[0][cal_pub[0]].seed;
        old.word = ses_c2_word(cal_buf[0][cal_pub[0]].out, GEN_NOW, PATH_OPEN);
        old.used = 1;
        old.kind = cal_buf[0][cal_pub[0]].kind;
        memcpy(ses_chunk + 32u + (ENG_CAL * PRE_SLOTS + 6u) * 12u, &old, 12u);
        h->magic = SES_MAGIC, h->num = PRE_NUM, h->format = 1, h->len = len, h->seq = ++ses.seq;
        h->body_crc = ses_crc(ses_chunk + 32u, len - 32u, 0);
        h->head_crc = ses_crc(ses_chunk, 30u, 0);
        ses_write_chunk(PRE_NUM, len);
        if (pre_kind(ENG_CAL, 7) != old.kind || pre_load(0, ENG_CAL, 7) != SES_OK || ui.mac[0][ENG_CAL][0])
            printf("FAIL macros: 0.21's presets do not load\n"), fail++;
        ui.mac[0][ENG_CAL][1] = 30;
        pre_save(0, ENG_CAL, 9);
        if (pre_kind(ENG_CAL, 7) != old.kind || pre_kind(ENG_CAL, 9) < 0)
            printf("FAIL macros: a save over 0.21's presets loses them\n"), fail++;
    }
    printf("macros: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* PLAY held: the chosen layer's loops on the white keys (lit: playing); a key takes its loop out (its notes let go,
 * the others on) or brings it back in from its start; stopped, the keys choose what PLAY then starts. PLAY let go
 * soon still plays and stops. A session keeps which are out */
static void play_btn(uint32_t held_ms, int key_w)
{
    host_press |= 1u << PANEL_BTN[B_PLAY];
    fm1_in.buttons |= 1u << PANEL_BTN[B_PLAY];
    ui_input();
    fm1_ms += held_ms;
    ui_input();
    if (key_w >= 0) {                                 /* (white key key_w from C3: its place on the keyboard) */
        uint32_t k = 0;
        while (white_ix(k) != key_w)
            k++;
        press_phys(k, 1);
        run_blocks(5, 0);
        press_phys(k, 0);
    }
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_PLAY]);
    ui_input();
    run_blocks(5, 0);
}
static int loop_note_on(uint32_t l, uint32_t note)   /* a voice of layer l holds note for the loop */
{
    uint32_t k;
    for (k = 0; k < NVOICE; k++)
        if (vox[k].gate && vox_owner(&vox[k]) == l && vox[k].src == SRC_LOOP && vox[k].note == note)
            return 1;
    return 0;
}
/* the notes the loops sound on layer l now (gated voices of the pool, from a loop): how many, and the lowest two */
static uint32_t loop_sounding(uint32_t l, uint32_t *lo, uint32_t *hi)
{
    uint32_t k, n = 0;
    *lo = *hi = 999u;
    for (k = 0; k < NVOICE; k++)
        if (vox[k].gate && vox_owner(&vox[k]) == l && vox[k].src == SRC_LOOP) {
            uint32_t nt = vox[k].note;
            n++;
            if (nt < *lo) {
                *hi = *lo;
                *lo = nt;
            } else if (nt < *hi)
                *hi = nt;
        }
    return n;
}
static void loop_to(uint32_t l, uint32_t pos)   /* run until loop 1 of layer l is at pos */
{
    uint32_t guard = 0;
    while (loop[l].trk[0].pos != pos && guard++ < 100000u)
        run_blocks(1, 0);
}
static void shift_oct_press(int up)
{
    press_phys(KEY_SHIFT, 1);
    ui_input();
    press_btn(up ? B_OCTUP : B_OCTDN);
    press_phys(KEY_SHIFT, 0);
    ui_input();
}
static void shift_oct(int up)
{
    shift_oct_press(up);
    run_blocks(2, 0);
}
/* SHIFT and OCT: every loop moved by steps of the scale, the notes sounding moving at once, nothing left hanging; an
 * overdub recorded while moved plays as played; the scale changed walks the new one; a session keeps it */
static int cmd_transpose(void)
{
    uint32_t fail = 0, n, lo, hi;
    uint32_t c3;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ui.scale = 0;
    ui.root = 0;
    ui.lx = 0;
    lx_post();
    c3 = scale_note(0, oct_eff(0));                   /* (the lowest key's note: the root, in the scale's octave) */
    run_blocks(4, 0);
    if (lx_map(60, 1, 0xAB5u) != 62u || lx_map(61, 1, 0xAB5u) != 63u || lx_map(60, -1, 0xAB5u) != 59u
        || lx_map(64, 2, 0xAB5u) != 67u || lx_map(60, 7, 0xAB5u) != 72u || lx_map(60, -14, 0xAB5u) != 36u)
        printf("FAIL transpose: the steps of C major are not walked right\n"), fail++;
    press_btn(B_FX);
    press_btn(B_REC);                                 /* a loop: C3 held through it */
    press_key(0, 1);
    run_blocks(400, 0);
    press_btn(B_REC);
    press_key(0, 0);
    loop_to(0, 100);
    n = loop_sounding(0, &lo, &hi);
    if (n != 1u || lo != c3)
        printf("FAIL transpose: the loop does not sound its C3 (%u notes, %u)\n", n, lo), fail++;
    shift_oct(1);
    n = loop_sounding(0, &lo, &hi);
    if (n != 1u || lo != c3 + 2u || ui.oct[0] != 0)
        printf("FAIL transpose: SHIFT OCT+ does not move it to D at once (%u notes, %u; octave %d)\n", n, lo, ui.oct[0]), fail++;
    shift_oct(1);
    shift_oct(1);
    n = loop_sounding(0, &lo, &hi);
    if (n != 1u || lo != c3 + 5u)
        printf("FAIL transpose: three steps up is not F (%u notes, %u)\n", n, lo), fail++;
    shift_oct(0);
    shift_oct(0);
    shift_oct(0);
    shift_oct(0);
    n = loop_sounding(0, &lo, &hi);
    if (n != 1u || lo != c3 - 1u || ui.lx != -1)
        printf("FAIL transpose: back down past the start is not B2 (%u notes, %u, lx %d)\n", n, lo, ui.lx), fail++;
    loop_to(0, 50);                                   /* and round the loop: the next C3 struck as B2 too */
    n = loop_sounding(0, &lo, &hi);
    if (n != 1u || lo != c3 - 1u)
        printf("FAIL transpose: round the loop it is not B2 (%u notes, %u)\n", n, lo), fail++;
    ui.scale = 5;                                     /* minor pentatonic, C: one step down from C3 is A#2 */
    lx_post();
    run_blocks(2, 0);
    n = loop_sounding(0, &lo, &hi);
    if (n != 1u || lo != c3 - 2u)
        printf("FAIL transpose: a new scale is not walked (%u notes, %u)\n", n, lo), fail++;
    press_btn(B_REC);                                 /* an overdub while moved: key 3 of the pentatonic, moved down a
                                                       * step with the loops (F3), and played back as played */
    loop_to(0, 0);
    press_key(3, 1);
    run_blocks(200, 0);
    press_btn(B_REC);
    press_key(3, 0);
    loop_to(0, 100);
    n = loop_sounding(0, &lo, &hi);
    if (loop[0].ntrk != 2u || n != 2u || lo != (c3 - 2u < scale_note(3 - 1, oct_eff(0)) ? c3 - 2u : scale_note(3 - 1, oct_eff(0))) ||
        hi != (c3 - 2u > scale_note(3 - 1, oct_eff(0)) ? c3 - 2u : scale_note(3 - 1, oct_eff(0))))
        printf("FAIL transpose: an overdub made while moved does not play as played (%u loops, %u notes, %u %u)\n",
               loop[0].ntrk, n, lo, hi), fail++;
    {   /* a session keeps it all */
        int32_t xb = loop[0].trk[1].xb;
        if (ses_save(1) != SES_OK)
            printf("FAIL transpose: the session was not saved\n"), fail++;
        ui.lx = 0;
        ui.scale = 0;
        lx_post();
        run_blocks(2, 0);
        ses_load_slot(1);
        loop_to(0, 100);
        n = loop_sounding(0, &lo, &hi);
        if (ui.lx != -1 || ui.scale != 5u || loop[0].trk[1].xb != xb || xb != -1 || n != 2u || lo != (c3 - 2u < scale_note(3 - 1, oct_eff(0)) ? c3 - 2u : scale_note(3 - 1, oct_eff(0))) ||
        hi != (c3 - 2u > scale_note(3 - 1, oct_eff(0)) ? c3 - 2u : scale_note(3 - 1, oct_eff(0))))
            printf("FAIL transpose: a session does not keep it (lx %d, xb %d/%d, %u notes, %u %u)\n", ui.lx, loop[0].trk[1].xb, xb,
                   n, lo, hi), fail++;
    }
    press_btn(B_PLAY);                                /* stopped: nothing left hanging */
    run_blocks(3, 0);
    n = loop_sounding(0, &lo, &hi);
    if (n)
        printf("FAIL transpose: %u notes hang after the loops stop\n", n), fail++;
    {   /* moved, no loop note sounding stays on: every step up and down while two loops play */
        uint32_t i, worst = 0;
        press_btn(B_PLAY);
        for (i = 0; i < 40u; i++) {
            shift_oct(i % 7u < 4u);
            run_blocks(37, 0);
            n = loop_sounding(0, &lo, &hi);
            if (n > worst)
                worst = n;
        }
        if (worst > 2u)
            printf("FAIL transpose: %u loop notes at once from two loops of one note each\n", worst), fail++;
    }
    printf("transpose: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* clicks: loops recorded, overdubbed, wrapped, stopped, started, taken out and in, transposed, on each engine --
 * the output searched for discontinuities (a jump in the second difference far above its neighbourhood), each
 * told with what happened just before it; and the blocks' cost at those moments against the others' */
#define CK_MAX (44100u * 40u)
static float ck_x[CK_MAX];
static uint32_t ck_n;
static double ck_ns[CK_MAX / CTL];
static struct { uint32_t blk; const char *what; } ck_ev[256];
static uint32_t ck_nev;
static void ck_mark(const char *what)
{
    if (ck_nev < 256u) {
        ck_ev[ck_nev].blk = ck_n / CTL;
        ck_ev[ck_nev++].what = what;
    }
}
static void ck_run(uint32_t nb)
{
    while (nb--) {
        struct timespec a, b;
        uint32_t i, w0 = loop[0].ntrk ? loop[0].trk[0].pos : 1u;
        clock_gettime(CLOCK_MONOTONIC, &a);
        host_pump();
        clock_gettime(CLOCK_MONOTONIC, &b);
        if (ck_n / CTL < CK_MAX / CTL)
            ck_ns[ck_n / CTL] = (b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec);
        if (loop[0].play && loop[0].ntrk && w0 != 1u && loop[0].trk[0].pos == 1u)
            ck_mark("loop 1 wraps");
        for (i = 0; i < CTL && ck_n < CK_MAX; i++)
            ck_x[ck_n++] = (float)mix_out[2u * i];
    }
}
static void ck_keys(const uint32_t *k, uint32_t n, int down)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        press_key(k[i], down);
}
/* the sounds every track starts with, drawn on generation gen (as sounds_init, which draws on GEN_NOW): a test of
 * the loops' mechanics keeps the sounds it was made with */
static void sounds_gen(uint32_t gen)
{
    uint32_t l;
    for (l = 0; l < NLAYER; l++) {
        uint32_t s = next_seed();
        fm_generate(&fm_buf[l][0], -1, s, PATH_OPEN, gen);
        fm_measure(&fm_buf[l][0]);
        an_design(&an_buf[l][0], -1, s * 7u + 3u, PATH_OPEN, gen);
        an_measure(&an_buf[l][0]);
        cal_design(&cal_buf[l][0], -1, s * 13u + 5u, PATH_OPEN, gen);
        cal_measure(&cal_buf[l][0]);
        rus_design(&rus_buf[l][0], -1, s * 17u + 9u, PATH_OPEN, gen);
        rus_measure(&rus_buf[l][0]);
        fm_pub[l] = fm_use[l] = an_pub[l] = an_use[l] = 0;
        cal_pub[l] = cal_use[l] = rus_pub[l] = rus_use[l] = 0;
        gran_profile(l, next_seed());
    }
}
static int cmd_clicks(void)
{
    static const char *const EN[4] = {"FM", "ANIMA", "CALIGULA", "RUSSOLO"};
    static const uint32_t CH1[3] = {0, 2, 4}, CH2[2] = {1, 5};
    uint32_t e, total = 0;
    for (e = 0; e < 4u; e++) {
        uint32_t i, j, nclk = 0, guard = 0;
        double base = 0, nb = 0;
        grain_reset();
        sounds_gen(2u);                       /* (after it: grain_reset draws them on GEN_NOW) */
        ck_n = ck_nev = 0;
        press_btn(B_FX);
        while (ui.engine[0] != e && guard++ < 20u) {
            host_enc[PANEL_ENC[EN_PRESET]] = 1;
            ui_input();
        }
        ui.send[0] = 0;
        level_pan_apply(0);
        ck_run(60);
        ck_mark("REC, a chord");
        press_btn(B_REC);
        ck_keys(CH1, 3, 1);
        ck_run(300);
        ck_mark("chord let go");
        ck_keys(CH1, 3, 0);
        ck_run(20);
        ck_mark("REC: loop 1 closed, plays");
        press_btn(B_REC);
        ck_run(700);
        ck_mark("REC armed, an overdub");
        press_btn(B_REC);
        ck_run(40);
        ck_keys(CH2, 2, 1);
        ck_run(150);
        ck_mark("overdub keys let go");
        ck_keys(CH2, 2, 0);
        ck_run(30);
        ck_mark("REC: overdub closed");
        press_btn(B_REC);
        ck_run(700);
        ck_mark("PLAY: stop");
        press_btn(B_PLAY);
        ck_run(250);
        ck_mark("PLAY: start");
        press_btn(B_PLAY);
        ck_run(500);
        ck_mark("overdub out");
        ev_post(EV_LOOP_TRK, 0, 1, 0);
        ck_run(300);
        ck_mark("overdub in");
        ev_post(EV_LOOP_TRK, 0, 1, 1);
        ck_run(300);
        ck_mark("SHIFT OCT+");
        shift_oct_press(1);
        ck_run(300);
        ck_mark("SHIFT OCT-");
        shift_oct_press(0);
        ck_run(300);
        ck_mark("SHIFT PLAY: all stop");
        press_phys(KEY_SHIFT, 1);
        press_btn(B_PLAY);
        press_phys(KEY_SHIFT, 0);
        ck_run(300);
        /* the clicks */
        for (i = 600; i + 2 < ck_n; i++) {
            double d2 = fabs(ck_x[i] - 2.0 * ck_x[i - 1] + ck_x[i - 2]), r = 0;
            uint32_t m;
            if (d2 < 200.0)
                continue;
            for (m = i - 520; m < i - 8; m++) {
                double d = ck_x[m] - 2.0 * ck_x[m - 1] + ck_x[m - 2];
                r += d * d;
            }
            r = sqrt(r / 512.0);
            if (d2 > 8.0 * r + 200.0) {
                const char *what = "(nothing)";
                uint32_t blk = i / CTL, since = 0;
                for (j = 0; j < ck_nev; j++)
                    if (ck_ev[j].blk <= blk) {
                        what = ck_ev[j].what;
                        since = blk - ck_ev[j].blk;
                    }
                if (nclk < 12u && e != ENG_RUS)
                    printf("clicks %-8s at %6.2f s: jump %5.0f against %4.0f, %3u blocks after: %s\n", EN[e], i / 44100.0, d2, r,
                           since, what);
                if (getenv("CKDUMP") && nclk < 3u) {
                    uint32_t q;
                    for (q = i - 6; q < i + 10; q++)
                        printf(" %d", (int)ck_x[q]);
                    printf("   (sample %u, block offset %u)\n", i, i % CTL);
                }
                nclk++;
                i += 400;
            }
        }
        for (i = 0; i < ck_n / CTL; i++) {
            base += ck_ns[i];
            nb++;
        }
        base /= nb;
        printf("clicks %-8s %u found; a block costs %.0f ns on average here", EN[e], nclk, base);
        for (j = 0; j < ck_nev; j++) {
            double mx = 0;
            for (i = ck_ev[j].blk; i < ck_ev[j].blk + 3u && i < ck_n / CTL; i++)
                if (ck_ns[i] > mx)
                    mx = ck_ns[i];
            if (mx > 3 * base)
                printf("; %s: %.0f", ck_ev[j].what, mx);
        }
        printf("\n");
        if (e <= ENG_ANIMA)                   /* (CALIGULA's squares and RUSSOLO's clicks are its sound: told, not judged) */
            total += nclk;
    }
    printf("clicks: %s\n", total ? "FAILED" : "ok");
    return total ? 1 : 0;
}

/* what one note on and one note off cost, on each engine, against a block of six sounding layers */
static double ns_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e9 + t.tv_nsec;
}
static int cmd_evcost(void)
{
    static const char *const EN[4] = {"FM", "ANIMA", "CALIGULA", "RUSSOLO"};
    uint32_t e, r, k;
    for (e = 0; e < 4u; e++) {
        double on = 0, off = 0, blk = 0, worst_on = 0, worst_off = 0;
        layers_init();
        ui_init();
        sounds_init();
        lay[0].engine = lay[0].want_engine = (uint8_t)e;
        run_blocks(10, 0);
        for (r = 0; r < 200u; r++) {
            double t0 = ns_now(), t1;
            for (k = 0; k < 4u; k++)
                note_on(0, 48u + 4u * k, SRC_LOOP);
            t1 = ns_now();
            on += t1 - t0;
            if (t1 - t0 > worst_on)
                worst_on = t1 - t0;
            t0 = ns_now();
            run_blocks(1, 0);
            blk += ns_now() - t0;
            run_blocks(20, 0);
            t0 = ns_now();
            loop_notes_off(0);
            t1 = ns_now();
            off += t1 - t0;
            if (t1 - t0 > worst_off)
                worst_off = t1 - t0;
            run_blocks(30, 0);
        }
        printf("evcost %-8s four notes on: %6.0f ns (worst %6.0f); all off: %6.0f ns (worst %6.0f); the block after: %6.0f ns\n",
               EN[e], on / 200, worst_on, off / 200, worst_off, blk / 200);
    }
    return 0;
}

/* a note held when REC closes the loop is tied over its end: going round it is neither let go nor struck again
 * (the same voice, never re-attacked; CALIGULA's hand stays down); taken out just as it goes round, it stops */
static int cmd_ties(void)
{
    uint32_t fail = 0, e;
    for (e = 0; e < 3u; e++) {               /* FM, ANIMA, CALIGULA */
        uint32_t guard = 0, k, v0 = NVOICE, born = 0, i, broke = 0, n, lo, hi;
        layers_init();
        ui_init();
        sounds_init();
        grain_reset();
        press_btn(B_FX);
        while (ui.engine[0] != e && guard++ < 20u) {
            host_enc[PANEL_ENC[EN_PRESET]] = 1;
            ui_input();
        }
        if (e == ENG_FM) {                   /* (sustained sounds: FM's DRONE, ANIMA's ORGAN -- a pluck or a bell
                                              * held so is struck again once died away: looptie) */
            sound_slot_free(&fm_pub[0], &fm_use[0]);
            fm_generate(&fm_buf[0][fm_use[0] ^ 1u], FF_DRONE, 4242u, PATH_OPEN, GEN_NOW);
            fm_measure(&fm_buf[0][fm_use[0] ^ 1u]);
            fm_pub[0] = fm_use[0] ^ 1u;
        } else if (e == ENG_ANIMA) {
            sound_slot_free(&an_pub[0], &an_use[0]);
            an_design(&an_buf[0][an_use[0] ^ 1u], 17, 4242u, PATH_OPEN, GEN_NOW);
            an_measure(&an_buf[0][an_use[0] ^ 1u]);
            an_pub[0] = an_use[0] ^ 1u;
        }
        run_blocks(40, 0);
        press_btn(B_REC);
        press_key(0, 1);                     /* a drone: held through REC */
        run_blocks(200, 0);
        press_key(3, 1);                     /* and a note let go before the end */
        run_blocks(50, 0);
        press_key(3, 0);
        run_blocks(50, 0);
        press_btn(B_REC);
        run_blocks(5, 0);
        press_key(0, 0);
        loop_to(0, 10);
        for (k = 0; k < NVOICE; k++)
            if (vox[k].gate && vox_owner(&vox[k]) == 0u && vox[k].src == SRC_LOOP && vox[k].note == key_note_of(0, 0)) {
                v0 = k;
                born = vox[k].born;
            }
        if (e != ENG_CAL && v0 == NVOICE)
            printf("FAIL ties: %u: the drone does not sound from the loop\n", e), fail++;
        for (i = 0; i < 3u * 300u + 40u; i++) {   /* three times round */
            run_blocks(1, 0);
            if (e == ENG_CAL) {
                if (!cal_rt[0].nheld)
                    broke++;
            } else if (!vox[v0].gate || vox[v0].born != born || vox[v0].note != key_note_of(0, 0))
                broke++;
        }
        if (broke)
            printf("FAIL ties: %u: the drone is let go or struck again going round (%u blocks)\n", e, broke), fail++;
        /* the other note does go and come back each time round */
        loop_to(0, 230);
        n = loop_sounding(0, &lo, &hi);
        if (e != ENG_CAL && (n != 2u || hi != key_note_of(3, 0)))
            printf("FAIL ties: %u: the note let go before the end does not come back (%u notes)\n", e, n), fail++;
        /* out just as it goes round: nothing left hanging */
        loop_to(0, loop[0].trk[0].len - 1u);
        run_blocks(1, 0);                     /* (it has gone round: wrap set, its first events not yet played) */
        if (!loop[0].trk[0].wrap)
            printf("FAIL ties: %u: the test missed the turn\n", e), fail++;
        loop_trk_set(0, 0, 0);
        run_blocks(20, 0);
        if (loop_sounding(0, &lo, &hi) || (e == ENG_CAL && cal_rt[0].nheld))
            printf("FAIL ties: %u: taken out as it goes round, the drone hangs\n", e), fail++;
    }
    printf("ties: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the burst heard as a loop first plays (two FM loops going, a third layer's loop closed): the layer's loudness
 * (12 ms RMS) as REC closes it and in its first round, against a later round and a start after a stop */
static double bu_rms[200000];
static uint32_t bu_n;
static void bu_run(uint32_t nb)
{
    while (nb--) {
        uint32_t i;
        double a = 0;
        host_pump();
        for (i = 0; i < CTL; i++)
            a += (double)mix_out[2u * i] * mix_out[2u * i];
        if (bu_n < 200000u)
            bu_rms[bu_n++] = a / CTL;
    }
}
static double bu_peak(uint32_t from, uint32_t n)   /* the loudest 16-block window, RMS */
{
    uint32_t i, j;
    double best = 0;
    for (i = from; i + 16u <= from + n && i + 16u <= bu_n; i++) {
        double a = 0;
        for (j = 0; j < 16u; j++)
            a += bu_rms[i + j];
        a = sqrt(a / 16);
        if (a > best)
            best = a;
    }
    return best;
}
static int cmd_burst(void)
{
    static const char *const EN[4] = {"FM", "ANIMA", "CALIGULA", "RUSSOLO"};
    uint32_t e, held, fail = 0, seed;
    for (seed = 0; seed < 6u; seed++)
    for (e = 1; e < 3u; e++)
        for (held = 0; held < 2u; held++) {
            uint32_t guard = 0, l, close, len, restart;
            double first, later, again;
            layers_init();
            ui_init();
            ui.seed = 0x1234u + seed * 7919u;
            sounds_init();
            grain_reset();
            bu_n = 0;
            for (l = 0; l < 2u; l++) {             /* two FM loops, playing (unheard: level 0) */
                press_btn(l ? B_SEL : B_FX);
                while (ui.engine[l] != ENG_FM && guard++ < 20u) {
                    host_enc[PANEL_ENC[EN_PRESET]] = 1;
                    ui_input();
                }
                ui.level[l] = 0;
                level_pan_apply(l);
                press_btn(B_REC);
                press_key(l * 2u, 1);
                press_key(l * 2u + 4u, 1);
                bu_run(300 + l * 77u);
                press_key(l * 2u, 0);
                press_key(l * 2u + 4u, 0);
                bu_run(40);
                press_btn(B_REC);
                bu_run(50);
            }
            press_btn(B_ENV);                      /* the third layer, CALIGULA or ANIMA: played, then looped */
            guard = 0;
            while (ui.engine[2] != e && guard++ < 20u) {
                host_enc[PANEL_ENC[EN_PRESET]] = 1;
                ui_input();
            }
            ui.send[2] = 0;
            level_pan_apply(2);
            bu_run(100);
            press_btn(B_REC);
            press_key(1, 1);
            bu_run(250);
            press_key(1, 0);
            press_key(3, 1);
            bu_run(250);
            if (!held) {
                press_key(3, 0);
                bu_run(60);
            }
            close = bu_n;
            press_btn(B_REC);
            bu_run(20);
            if (held)
                press_key(3, 0);
            len = loop[2].trk[0].len;
            bu_run(len * 3u);
            later = bu_peak(close + 2u * len, 200);
            first = bu_peak(close, 200);
            press_btn(B_PLAY);                     /* stopped, a while, started again */
            bu_run(len);
            restart = bu_n;
            press_btn(B_PLAY);
            bu_run(len * 2u);
            again = bu_peak(restart, 200);
            printf("burst %-8s %s seed %u: first round %6.0f, a later one %6.0f, after a restart %6.0f%s\n", EN[e],
                   held ? "key held at REC" : "keys let go   ", seed, first, later, again,
                   first > 1.6 * later && first > 1.6 * again ? "   <-- louder at first" : "");
            if (first > 1.6 * later && first > 1.6 * again)
                fail++;
        }
    printf("burst: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the budget: with a cost model (a block's time 1000: an FM voice 100, ANIMA 150, CALIGULA 300), release tails
 * piled up and held notes, then CALIGULA woken by a loop: no block over its time, release tails let go first,
 * never a held note */
static int cmd_budget(void)
{
    uint32_t fail = 0, b, k, n, worst = 0, tails0 = 0, tails1 = 0, held_lost = 0;
    host_cost_model[ENG_FM] = 100;
    host_cost_model[ENG_ANIMA] = 150;
    host_cost_model[ENG_CAL] = 300;
    host_cost_model[ENG_RUS] = 50;
    layers_init();
    ui_init();
    sounds_init();
    grain_reset();
    for (k = 0; k < NLAYER; k++)                  /* long releases on the ANIMA layers */
        an_buf[k][an_use[k]].rel = 8000;
    lay[2].engine = lay[2].want_engine = ui.engine[2] = ENG_CAL;
    ev_post(EV_ENGINE, 2, 0, ENG_CAL);
    run_blocks(20, 0);
    for (n = 0; n < 7u; n++) {                   /* ANIMA (layer 2): seven notes struck and let go */
        note_on(1, 50u + 3u * n, SRC_KEY);
        run_blocks(3, 0);
        note_off(1, 50u + 3u * n, SRC_KEY);
    }
    note_on(0, 60, SRC_KEY);                     /* FM (layer 1): two held */
    note_on(0, 64, SRC_KEY);
    run_blocks(2, 0);
    for (k = 0; k < NVOICE; k++)
        tails0 += vox[k].sounding && !vox[k].gate;
    for (b = 0; b < 400u; b++) {
        if (b == 100u)
            note_on(2, 48, SRC_LOOP);            /* CALIGULA wakes (a loop's note) */
        if (b == 200u)
            note_on(1, 70, SRC_KEY);             /* and a new ANIMA note on top */
        run_blocks(1, 0);
        if (b > 2u && blk_last > worst)
            worst = blk_last;
        for (k = 0; k < NVOICE; k++)
            if (vox[k].gate && vox[k].fade && !vox[k].pend)
                held_lost++;
    }
    for (k = 0; k < NVOICE; k++)
        tails1 += vox[k].sounding && !vox[k].gate;
    printf("budget: %u release tails before, %u after; the costliest block %u of 1000 (budget %u)\n", tails0, tails1, worst,
           BUDGET);
    if (worst > 1000u)
        printf("FAIL budget: a block took more than its time (%u)\n", worst), fail++;
    if (held_lost)
        printf("FAIL budget: a held note was let go (%u blocks)\n", held_lost), fail++;
    if (!cal_rt[2].live || !lgate(0))
        printf("FAIL budget: CALIGULA or the held FM notes do not sound\n"), fail++;
    if (tails0 < 3u)
        printf("FAIL budget: the test did not pile up tails (%u)\n", tails0), fail++;
    memset(host_cost_model, 0, sizeof host_cost_model);
    layers_init();
    printf("budget: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* a track's button held 0.8 s: copied (it blinks); another's held: pasted there (the tone and the loops), the
 * clipboard emptied; the source held again: copied again */
static void hold_btn(uint32_t label, uint32_t ms)
{
    uint32_t t;
    host_press |= 1u << PANEL_BTN[label];
    fm1_in.buttons |= 1u << PANEL_BTN[label];
    ui_input();
    for (t = 0; t < ms; t += 50u) {
        fm1_ms += 50u;
        ui_input();
        run_blocks(2, 0);
    }
    fm1_in.buttons &= ~(1u << PANEL_BTN[label]);
    ui_input();
}
static int cmd_clip(const char *dir)
{
    uint32_t fail = 0, k, i;
    static fm_patch_t f0;
    static an_design_t a0;
    char path[512];
    layers_init();
    ui_init();
    sounds_init();
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    press_btn(B_FX);                                  /* track 1: ANIMA, macros, settings, three loops, one out */
    while (ui.engine[0] != ENG_ANIMA) {
        host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[0] < ENG_ANIMA ? 1 : -1;
        ui_input();
    }
    ui.mac[0][ENG_ANIMA][1] = 30;
    mac_apply(0);
    ui.flt[0] = 7;
    ui.oct[0] = -1;
    ui.send[0] = 77;
    ui.level[0] = 11;
    ui.path[0] = PATH_EXP;
    for (i = 0; i < 3u; i++) {
        press_btn(B_REC);
        press_key(i * 2u, 1);
        run_blocks(300 + 50 * i, 0);
        press_key(i * 2u, 0);
        run_blocks(20, 0);
        press_btn(B_REC);
        run_blocks(30, 0);
    }
    loop_trk_set(0, 1, 0);
    run_blocks(10, 0);
    f0 = fm_buf[0][fm_pub[0]];
    a0 = an_buf[0][an_pub[0]];
    hold_btn(B_FX, 900);                              /* copied */
    ui_leds();
    if (clip_from() != 0 || !ui.flash_on || strcmp(ui.flash_l1, "COPIED"))
        printf("FAIL clip: holding track 1 does not copy it\n"), fail++;
    {
        uint32_t lit = 0, unlit = 0;
        for (k = 0; k < 8u; k++) {
            fm1_ms += 125u;
            ui_leds();
            if (host_led[PANEL_BTN[B_FX]])
                lit++;
            else
                unlit++;
        }
        if (!lit || !unlit)
            printf("FAIL clip: track 1 does not blink while it is on the clipboard\n"), fail++;
    }
    press_btn(B_ENV);                                 /* track 3: chosen, then held: pasted */
    ui.level[2] = 15;
    ui.latch[2][0] = 1u;
    ui_draw();
    hold_btn(B_ENV, 900);
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-35-pasted.ppm", dir);
    ppm(path);
    run_blocks(200, 0);
    if (clip_from() >= 0 || strcmp(ui.flash_l1, "PASTED"))
        printf("FAIL clip: holding track 3 does not paste (or the clipboard is not emptied)\n"), fail++;
    if (ui.engine[2] != ENG_ANIMA || lay[2].engine != ENG_ANIMA || memcmp(&an_buf[2][an_pub[2]], &a0, sizeof a0)
        || memcmp(&fm_buf[2][fm_pub[2]], &f0, sizeof f0) || ui.mac[2][ENG_ANIMA][1] != 30 || ui.flt[2] != 7
        || ui.oct[2] != -1 || ui.send[2] != 77 || ui.path[2] != PATH_EXP)
        printf("FAIL clip: track 3 does not have track 1's tone\n"), fail++;
    if (ui.level[2] != 15 || ui.latch[2][0])
        printf("FAIL clip: track 3's level was taken, or its latch kept\n"), fail++;
    if (loop[2].ntrk != 3u || loop[2].mute != loop[0].mute || loop[2].nev != loop[0].nev || !loop[2].play
        || memcmp(loop[2].ev, loop[0].ev, loop[0].nev * 4u))
        printf("FAIL clip: track 3 does not have track 1's loops, playing (%u loops)\n", loop[2].ntrk), fail++;
    for (k = 0; k < 3u; k++)
        if (loop[2].trk[k].len != loop[0].trk[k].len)
            printf("FAIL clip: loop %u's length differs\n", k + 1), fail++;
    {
        uint32_t n = 0;
        for (k = 0; k < NVOICE; k++)
            n += vox[k].gate && vox_owner(&vox[k]) == 2u && vox[k].src == SRC_LOOP;
        run_blocks(800, 0);
        for (k = 0; k < NVOICE; k++)
            n += vox[k].gate && vox_owner(&vox[k]) == 2u && vox[k].src == SRC_LOOP;
        if (!n)
            printf("FAIL clip: track 3's pasted loops do not play\n"), fail++;
    }
    if (loop[0].ntrk != 3u || !loop[0].play || ui.engine[0] != ENG_ANIMA)
        printf("FAIL clip: track 1 was changed by the copy\n"), fail++;
    hold_btn(B_ENV, 900);                             /* the next hold: a copy again (of track 3) */
    if (clip_from() != 2)
        printf("FAIL clip: after a paste, a hold does not copy again\n"), fail++;
    hold_btn(B_ENV, 900);                             /* the source held again: copied again, nothing pasted */
    if (clip_from() != 2 || strcmp(ui.flash_l1, "COPIED"))
        printf("FAIL clip: the source held again does not copy it again\n"), fail++;
    hold_btn(B_LFO, 300);                             /* a short press only chooses */
    if (clip_from() != 2 || ui.sel != 3u)
        printf("FAIL clip: a short press did something else than choose the track\n"), fail++;
    printf("clip: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* ANIMA's output, fingerprinted: every kind on every path, several seeds and notes, held then let go (a check that
 * a faster render is the same render, bit for bit) */
static int cmd_anref(void)
{
    static an_design_t d;
    static an_voice_t v;
    int32_t out[CTL], k;
    uint32_t pa, s, b, i, h = 2166136261u, clk = 0, cached = getenv("ANCACHE") != 0;
    for (pa = 0; pa < PATH_N; pa++)
        for (k = 0; k < AK_N; k++)
            for (s = 0; s < 4u; s++) {
                uint32_t hk = 2166136261u;
                an_design(&d, k, 77u + s * 7919u + (uint32_t)k * 31u, pa, GEN_NOW);
                an_measure(&d);
                an_init(&v, 5u + s);
                an_note_on(&v, &d, pitch_inc((int32_t)(36u + 9u * s) * 16), 1);
                for (b = 0; b < 2600u; b++) {
                    if (b == 1800u)
                        an_note_off(&v);
                    if (b == 900u)
                        an_note_on(&v, &d, pitch_inc((int32_t)(43u + 9u * s) * 16), 0);
                    if (cached)                       /* (as the ISR: the RAM copies, one copied a block) */
                        an_cache_now = ++clk;
                    if (!an_render(&v, &d, out, CTL))
                        memset(out, 0, sizeof out);
                    an_cache_fill();
                    an_cache_now = 0;
                    for (i = 0; i < CTL; i++)
                        hk = (hk ^ (uint32_t)out[i]) * 16777619u;
                }
                printf("anref %u %d %u %08x\n", pa, k, s, hk);
                h = (h ^ hk) * 16777619u;
            }
    printf("anref all %08x\n", h);
    return 0;
}

/* ANIMA's kinds: their loudness, their pitch (crossings at C3 and C4) and their peak, to set the half rate beside
 * the full one */
static int cmd_anstat(void)
{
    static an_design_t d;
    static an_voice_t v;
    int32_t out[CTL], k;
    uint32_t s, b, i, note;
    for (k = 0; k < AK_N; k++)
        for (s = 0; s < 3u; s++) {
            double rms[2] = {0, 0}, pk = 0;
            uint32_t cr[2] = {0, 0};
            an_design(&d, k, 400u + s * 7919u + (uint32_t)k * 31u, PATH_OPEN, GEN_NOW);
            an_measure(&d);
            for (note = 0; note < 2u; note++) {
                int32_t last = 0;
                an_init(&v, 5u + s);
                an_note_on(&v, &d, pitch_inc((int32_t)(48u + 12u * note) * 16), 1);
                for (b = 0; b < 2000u; b++) {
                    if (!an_render(&v, &d, out, CTL))
                        memset(out, 0, sizeof out);
                    if (b < 600u)
                        continue;
                    for (i = 0; i < CTL; i++) {
                        rms[note] += (double)out[i] * out[i];
                        cr[note] += (out[i] >= 0) != (last >= 0);
                        last = out[i];
                        if (fabs((double)out[i]) > pk)
                            pk = fabs((double)out[i]);
                    }
                }
            }
            printf("anstat %-8s %u: rms %6.0f, crossings C3 %6u C4 %6u, peak %6.0f\n", AK_NAME[k], s,
                   sqrt(rms[0] / (1400.0 * CTL)), cr[0], cr[1], pk);
        }
    return 0;
}

/* SHIFT, a track's button held, OCT: that track's loops moved along the scale, the others not; the moves of all
 * the loops on top; no copy; an overdub made while moved plays as played; a session keeps it; emptied, it goes;
 * SHIFT shows no load */
static void rec_loop(uint32_t btn, uint32_t key, uint32_t blocks)
{
    press_btn(btn);
    press_btn(B_REC);
    press_key(key, 1);
    run_blocks(blocks, 0);
    press_btn(B_REC);
    press_key(key, 0);
    run_blocks(20, 0);
}
static void shift_track_oct(uint32_t btn, int up)
{
    press_phys(KEY_SHIFT, 1);
    host_press |= 1u << PANEL_BTN[btn];
    fm1_in.buttons |= 1u << PANEL_BTN[btn];
    ui_input();
    fm1_ms += 300u;
    ui_input();
    press_btn(up ? B_OCTUP : B_OCTDN);
    fm1_ms += 1000u;                                  /* (held long: still no copy) */
    ui_input();
    fm1_in.buttons &= ~(1u << PANEL_BTN[btn]);
    press_phys(KEY_SHIFT, 0);
    ui_input();
    run_blocks(2, 0);
}
static int cmd_tracktransp(void)
{
    uint32_t fail = 0, n, lo, hi, c3 = scale_note(0, oct_eff(0)), e3 = scale_note(2, oct_eff(0));
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ui.scale = 0;
    ui.root = 0;
    lx_post();
    rec_loop(B_FX, 0, 400);                           /* track 1: C3; track 2: E3, both held across their loops */
    rec_loop(B_SEL, 2, 330);
    loop_to(0, 100);
    press_phys(KEY_SHIFT, 1);
    say("", 1);
    press_phys(KEY_SHIFT, 0);
    ui_input();
    if (strstr(ui.msg, "LOAD"))
        printf("FAIL tracktransp: SHIFT still shows the load\n"), fail++;
    shift_track_oct(B_SEL, 1);
    if (loop_sounding(0, &lo, &hi) != 1u || lo != c3)
        printf("FAIL tracktransp: track 1 moved with track 2 (%u)\n", lo), fail++;
    if (loop_sounding(1, &lo, &hi) != 1u || lo != scale_note(3, oct_eff(0)))
        printf("FAIL tracktransp: track 2 is not a step up at once (%u, want %u)\n", lo, scale_note(3, oct_eff(0))), fail++;
    if (clip_from() >= 0)
        printf("FAIL tracktransp: holding the track's button with SHIFT copied it\n"), fail++;
    if (!strstr(ui.msg, "T2 +1"))
        printf("FAIL tracktransp: the screen does not say TRANSP T2 +1 (%s)\n", ui.msg), fail++;
    shift_oct(1);                                     /* all of them, on top */
    loop_sounding(0, &lo, &hi);
    n = lo;
    loop_sounding(1, &lo, &hi);
    if (n != scale_note(1, oct_eff(0)) || lo != scale_note(4, oct_eff(0)))
        printf("FAIL tracktransp: every loop's move is not added (%u %u)\n", n, lo), fail++;
    press_btn(B_SEL);                                 /* an overdub on track 2 while moved: its key moved with the loops
                                                       * (two steps: key 4, G3, plays B3) and played back as played */
    press_btn(B_REC);
    loop_to(1, 0);
    press_key(4, 1);
    run_blocks(150, 0);
    press_btn(B_REC);
    press_key(4, 0);
    loop_to(1, 100);
    loop_sounding(1, &lo, &hi);
    if (loop[1].ntrk != 2u || lo != scale_note(4, oct_eff(0)) || hi != scale_note(6, oct_eff(0)))
        printf("FAIL tracktransp: an overdub made while moved does not play as played (%u %u)\n", lo, hi), fail++;
    if (ses_save(1) != SES_OK)
        printf("FAIL tracktransp: not saved\n"), fail++;
    ui.lxt[1] = 0;
    ui.lx = 0;
    lx_post();
    run_blocks(2, 0);
    ses_load_slot(1);
    loop_to(1, 100);
    loop_sounding(1, &lo, &hi);
    loop_sounding(1, &lo, &hi);
    if (ui.lxt[1] != 1 || ui.lx != 1 || lo != scale_note(4, oct_eff(0)) || hi != scale_note(6, oct_eff(0)))
        printf("FAIL tracktransp: a session does not keep it (lxt %d, lx %d, %u)\n", ui.lxt[1], ui.lx, lo), fail++;
    {   /* REC held: emptied, its own move gone */
        uint32_t t;
        press_btn(B_SEL);
        host_press |= 1u << PANEL_BTN[B_REC];
        fm1_in.buttons |= 1u << PANEL_BTN[B_REC];
        ui_input();
        for (t = 0; t < 1100u; t += 50u) {
            fm1_ms += 50u;
            ui_input();
        }
        fm1_in.buttons &= ~(1u << PANEL_BTN[B_REC]);
        ui_input();
        run_blocks(5, 0);
        if (loop[1].ntrk || ui.lxt[1])
            printf("FAIL tracktransp: emptied, track 2 keeps its move (%d)\n", ui.lxt[1]), fail++;
    }
    {   /* the keys follow the track's move: on track 2, moved two steps (one its own, one all the loops'), white key
         * 0 plays E3; on track 1, moved one, D3 */
        uint32_t k0;
        int sounding = 0;
        for (k0 = 0; k0 < NKEY && white_ix(k0) != 0; k0++)
            ;
        ui.lxt[1] = 1;
        ui.lx = 1;
        lx_post();
        press_btn(B_SEL);
        press_phys(k0, 1);
        run_blocks(3, 0);
        sounding = ui.key_note[k0] == e3;
        press_phys(k0, 0);
        press_btn(B_FX);
        press_phys(k0, 1);
        run_blocks(3, 0);
        if (!sounding || ui.key_note[k0] != scale_note(1, oct_eff(0)))
            printf("FAIL tracktransp: the keys do not follow the tracks' moves (%u)\n", ui.key_note[k0]), fail++;
        press_phys(k0, 0);
    }
    printf("tracktransp: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the loops' direction and speed (the 4th .. 7th black keys): backwards, PENDULUM; half, double; combined; turned
 * round mid-note without a note hanging or struck twice; overdubs made backwards or at half speed play as played;
 * sessions keep them; emptied, they reset */
static uint32_t lm_sounds(uint32_t l, uint32_t note)
{
    uint32_t k, n = 0;
    for (k = 0; k < NVOICE; k++)
        n += vox[k].gate && vox_owner(&vox[k]) == l && vox[k].src == SRC_LOOP && vox[k].note == note;
    return n;
}
static void lm_key(uint32_t k)
{
    press_phys(k, 1);
    press_phys(k, 0);
    run_blocks(1, 0);
}
static uint32_t lm_period(uint32_t l)                  /* blocks between two goings round of loop 1 */
{
    uint32_t b = 0, w = 0, first = 0, was = loop[l].trk[0].wrap;
    while (b++ < 40000u) {
        run_blocks(1, 0);
        if (loop[l].trk[0].wrap && !was) {            /* (the turn itself: at half speed the flag stays a block) */
            if (w++ == 1u)
                return b - first;
            first = b;
        }
        was = loop[l].trk[0].wrap;
    }
    return 0;
}
static int cmd_loopmodes(void)
{
    uint32_t fail = 0, c3 = key_note_of(0, 0), e3 = key_note_of(2, 0), g3 = key_note_of(4, 0), b, len, per, bad, hang;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    press_btn(B_FX);
    press_btn(B_REC);                                 /* C3 0 .. 100, E3 150 .. 250, closed at 300 (c3, e3, g3:
                                                       * keys 0, 2, 4 -- the scale's steps 0, 2, 4 from the lowest key) */
    press_key(0, 1);
    run_blocks(100, 0);
    press_key(0, 0);
    run_blocks(50, 0);
    press_key(2, 1);
    run_blocks(100, 0);
    press_key(2, 0);
    run_blocks(50, 0);
    press_btn(B_REC);
    run_blocks(1, 0);
    len = loop[0].trk[0].len;
    loop_to(0, 50);
    if (!lm_sounds(0, c3) || lm_sounds(0, e3))
        printf("FAIL loopmodes: forwards, C3 does not sound at 50\n"), fail++;
    loop_to(0, 200);                                  /* E3 sounding: backwards from here */
    lm_key(KEY_REV);
    ui_leds();
    if (loop[0].dmode != LD_REV || !key_on(KEY_REV) || strcmp(ui.msg, "REVERSE"))
        printf("FAIL loopmodes: the 4th black key does not turn REVERSE on, lit\n"), fail++;
    if (lm_sounds(0, e3) != 1u)
        printf("FAIL loopmodes: turned round mid-note, E3 does not sound on (once)\n"), fail++;
    run_blocks(20, 0);
    if (loop[0].trk[0].dir != -1 || loop[0].trk[0].pos > 185)
        printf("FAIL loopmodes: it does not go backwards (dir %d, pos %d)\n", loop[0].trk[0].dir, loop[0].trk[0].pos), fail++;
    for (b = 0; loop[0].trk[0].pos > 120 && b < 100000u; b++)
        run_blocks(1, 0);
    if (lm_sounds(0, e3) || lm_sounds(0, c3))
        printf("FAIL loopmodes: backwards at 120, a note sounds (E3 %u, C3 %u)\n", lm_sounds(0, e3), lm_sounds(0, c3)), fail++;
    for (b = 0; loop[0].trk[0].pos > 60 && b < 100000u; b++)
        run_blocks(1, 0);
    if (lm_sounds(0, c3) != 1u)
        printf("FAIL loopmodes: backwards at 60, C3 does not sound\n"), fail++;
    per = lm_period(0);
    if (per < len - 2u || per > len + 2u)
        printf("FAIL loopmodes: backwards, its period is %u (the loop is %u)\n", per, len), fail++;
    lm_key(KEY_HALF);                                 /* backwards at half speed */
    per = lm_period(0);
    if (per < 2u * len - 4u || per > 2u * len + 4u || loop[0].trk[0].dir != -1)
        printf("FAIL loopmodes: half speed, its period is %u (twice %u)\n", per, len), fail++;
    lm_key(KEY_DOUBLE);                               /* double: half is let go */
    ui_leds();
    if (loop[0].rate != LS_DOUBLE || key_on(KEY_HALF) || !key_on(KEY_DOUBLE))
        printf("FAIL loopmodes: DOUBLE does not replace HALF\n"), fail++;
    per = lm_period(0);
    if (per < len / 2u - 2u || per > len / 2u + 2u)
        printf("FAIL loopmodes: double speed, its period is %u (half %u)\n", per, len), fail++;
    lm_key(KEY_DOUBLE);                               /* normal again; PENDULUM: both ways in turn */
    lm_key(KEY_PEND);
    {
        uint32_t fw = 0, bw = 0;
        for (b = 0; b < 4u * len; b++) {
            run_blocks(1, 0);
            if (loop[0].trk[0].dir > 0)
                fw++;
            else
                bw++;
        }
        if (fw < len || bw < len || loop[0].dmode != LD_PEND)
            printf("FAIL loopmodes: PENDULUM does not go both ways (%u / %u)\n", fw, bw), fail++;
    }
    lm_key(KEY_PEND);
    if (loop[0].dmode != LD_FWD)
        printf("FAIL loopmodes: PENDULUM again is not forwards\n"), fail++;
    {   /* RANDOM: the loop's notes, in an order drawn anew (C3 and E3: either may follow either), never two at once */
        uint32_t last = 0, ce = 0, cc = 0, ee = 0, ec = 0, two = 0, onsets = 0, gaps = 0, gapsum = 0, since = 0;
        lm_key(KEY_RAND);
        ui_leds();
        if (loop[0].dmode != LD_RAND || !key_on(KEY_RAND) || strcmp(ui.msg, "RANDOM"))
            printf("FAIL loopmodes: the 6th black key does not turn RANDOM on, lit\n"), fail++;
        for (b = 0; b < 30000u; b++) {
            uint32_t c = lm_sounds(0, c3), e = lm_sounds(0, e3), now = c ? c3 : e ? e3 : 0;
            run_blocks(1, 0);
            since++;
            c = lm_sounds(0, c3);
            e = lm_sounds(0, e3);
            if (c && e)
                two++;
            if ((c && now != c3) || (e && now != e3)) {   /* a note starts */
                uint32_t nt = c ? c3 : e3;
                if (last == c3 && nt == e3) ce++;
                if (last == c3 && nt == c3) cc++;
                if (last == e3 && nt == c3) ec++;
                if (last == e3 && nt == e3) ee++;
                if (last) {
                    gaps++;
                    gapsum += since;
                }
                since = 0;
                last = nt;
                onsets++;
            }
        }
        if (!ce || !cc || !ec || !ee || two)
            printf("FAIL loopmodes: RANDOM does not draw the order anew (CE %u CC %u EC %u EE %u, both at once %u)\n", ce, cc, ec, ee, two), fail++;
        {   /* at half speed the notes come half as often */
            uint32_t g1 = gaps ? gapsum / gaps : 0, g2;
            gaps = gapsum = 0;
            last = 0;
            lm_key(KEY_HALF);
            for (b = 0; b < 30000u; b++) {
                uint32_t c = lm_sounds(0, c3), e = lm_sounds(0, e3), was = c || e;
                run_blocks(1, 0);
                since++;
                if ((lm_sounds(0, c3) || lm_sounds(0, e3)) && !was) {
                    if (last) {
                        gaps++;
                        gapsum += since;
                    }
                    last = 1;
                    since = 0;
                }
            }
            g2 = gaps ? gapsum / gaps : 0;
            if (g2 < g1 * 17u / 10u || g2 > g1 * 23u / 10u)
                printf("FAIL loopmodes: RANDOM at half speed, the notes do not come half as often (%u, %u)\n", g1, g2), fail++;
            lm_key(KEY_HALF);
        }
        lm_key(KEY_RAND);
        if (loop[0].dmode != LD_FWD)
            printf("FAIL loopmodes: RANDOM again is not forwards\n"), fail++;
        (void)onsets;
    }
    /* an overdub at half speed: G3 held 200 blocks is 100 of loop time, and sounds 200 blocks at half speed */
    lm_key(KEY_HALF);
    press_btn(B_REC);
    loop_to(0, 0);
    press_key(4, 1);
    run_blocks(200, 0);
    press_key(4, 0);
    run_blocks(10, 0);
    press_btn(B_REC);
    run_blocks(1, 0);
    {
        uint32_t i, on = 0, off = 0, dur = 0, b2;
        const loop_trk_t *t = &loop[0].trk[1];
        for (i = 0; i < t->n; i++) {
            uint32_t e = loop[0].ev[t->first + i];
            if (LE_NOTE(e) == g3)
                *(LE_ON(e) ? &on : &off) = LE_T(e);
        }
        if (off - on < 95u || off - on > 105u)
            printf("FAIL loopmodes: an overdub at half speed is not kept in loop time (%u)\n", off - on), fail++;
        for (b2 = 0; !lm_sounds(0, g3) && b2 < 100000u; b2++)   /* (bounded: a note never heard fails below) */
            run_blocks(1, 0);
        for (b2 = 0; b2 < 400u && lm_sounds(0, g3); b2++, dur++)
            run_blocks(1, 0);
        if (dur < 190u || dur > 210u)
            printf("FAIL loopmodes: at half speed it does not sound as long as it was played (%u)\n", dur), fail++;
    }
    lm_key(KEY_HALF);
    /* an overdub made backwards: played C3 then E3, heard backwards C3 then E3 */
    lm_key(KEY_REV);
    press_btn(B_REC);
    run_blocks(5, 0);
    press_key(7, 1);
    run_blocks(40, 0);
    press_key(7, 0);
    run_blocks(30, 0);
    press_key(9, 1);
    run_blocks(40, 0);
    press_key(9, 0);
    run_blocks(30, 0);
    press_btn(B_REC);
    run_blocks(1, 0);
    {
        uint32_t n1 = key_note_of(7, 0), n2 = key_note_of(9, 0), seen = 0, b2;
        for (b2 = 0; b2 < 3u * loop[0].trk[2].len && seen < 2u; b2++) {
            run_blocks(1, 0);
            if (!seen && lm_sounds(0, n2))
                break;                                /* (the second before the first: turned round) */
            if (!seen && lm_sounds(0, n1))
                seen = 1;
            else if (seen == 1u && lm_sounds(0, n2))
                seen = 2;
        }
        if (seen != 2u)
            printf("FAIL loopmodes: an overdub made backwards does not play as played (%u)\n", seen), fail++;
    }
    /* a session keeps them; emptied, they reset */
    lm_key(KEY_DOUBLE);
    if (ses_save(1) != SES_OK)
        printf("FAIL loopmodes: not saved\n"), fail++;
    loop[0].dmode = LD_FWD;
    loop[0].rate = LS_NORMAL;
    ses_load_slot(1);
    if (loop[0].dmode != LD_REV || loop[0].rate != LS_DOUBLE || !loop[0].play)
        printf("FAIL loopmodes: a session does not keep them (%u %u)\n", loop[0].dmode, loop[0].rate), fail++;
    /* turned about at random: never a note hanging, never one struck twice */
    {
        static const uint32_t KS[5] = {KEY_REV, KEY_PEND, KEY_RAND, KEY_HALF, KEY_DOUBLE};
        uint32_t r = 12345u;
        bad = 0;
        for (b = 0; b < 6000u; b++) {
            if (b % 37u == 0u) {
                r = r * 1103515245u + 12345u;
                lm_key(KS[(r >> 16) % 5u]);
            }
            run_blocks(1, 0);
            if (lm_sounds(0, c3) > 1u || lm_sounds(0, e3) > 1u || lm_sounds(0, g3) > 1u)
                bad++;
        }
        press_btn(B_PLAY);
        run_blocks(5, 0);
        hang = 0;
        for (b = 0; b < NVOICE; b++)
            hang += vox[b].gate && vox[b].src == SRC_LOOP;
        if (bad || hang)
            printf("FAIL loopmodes: turned about at random, %u blocks with a note twice, %u hanging after stop\n", bad, hang), fail++;
    }
    {   /* REC held: emptied, forwards at normal speed again */
        uint32_t t;
        host_press |= 1u << PANEL_BTN[B_REC];
        fm1_in.buttons |= 1u << PANEL_BTN[B_REC];
        ui_input();
        for (t = 0; t < 1100u; t += 50u) {
            fm1_ms += 50u;
            ui_input();
        }
        fm1_in.buttons &= ~(1u << PANEL_BTN[B_REC]);
        ui_input();
        run_blocks(3, 0);
        if (loop[0].ntrk || loop[0].dmode != LD_FWD || loop[0].rate != LS_NORMAL)
            printf("FAIL loopmodes: emptied, the direction or speed stays\n"), fail++;
    }
    printf("loopmodes: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the master delay: an echo at TIME (20 ms, 200 ms, 2 s); each repeat FEEDBACK x the one before; DAMP darkens
 * them; bounded at the most feedback, and dying away; a track's send through the mix (none at 0); the DELAY page
 * (SHIFT + SEQ), its knobs, SHIFT + KNOB 4 the send; sessions keep it; a fresh one resets it */
static int32_t dl_buf[44100 * 6];
static uint32_t dl_run(uint32_t samples, int impulse, int noise)  /* the delay alone: an impulse or noise, out to dl_buf */
{
    int32_t in[CTL], l[CTL], r[CTL], rv[CTL];
    uint32_t b, i, n = 0;
    static rnd_t rr;
    for (b = 0; n < samples; b++) {
        for (i = 0; i < CTL; i++) {
            in[i] = (impulse && b == 0 && i == 0) ? 20000 : (noise && n + i < (uint32_t)noise) ? rnd_bi(&rr) : 0;
            l[i] = r[i] = rv[i] = 0;
        }
        dl_block(in, l, r, rv);
        for (i = 0; i < CTL && n < samples; i++)
            dl_buf[n++] = l[i];
    }
    return n;
}
static int cmd_delay(const char *dir)
{
    uint32_t fail = 0, i;
    static const int32_t TIMES[3] = {0, 50, 100};
    char path[512];
    for (i = 0; i < 3u; i++) {                       /* the echo where TIME puts it */
        uint32_t n, k, at = 0;
        int32_t pk = 0, ms = dl_ms(TIMES[i]);
        dl_init();
        dl_param(TIMES[i], 0, 0, 100);
        dl.t = dl_t_want;
        n = dl_run(44100u * 5u / 2u, 1, 0);
        for (k = 0; k < n; k++)
            if (absi(dl_buf[k]) > pk) {
                pk = absi(dl_buf[k]);
                at = k;
            }
        printf("delay: TIME %3d = %4d ms, the echo at %.1f ms (%d)\n", TIMES[i], ms, at / 44.1, pk);
        if (fabs(at / 44.1 - ms) > 1.5 || pk < 5000)
            printf("FAIL delay: TIME %d's echo is not at %d ms\n", TIMES[i], ms), fail++;
    }
    {   /* FEEDBACK: each repeat the one before x 0.95 x fb (no damping) */
        uint32_t n, k, e;
        double pkk[3] = {0, 0, 0};
        dl_init();
        dl_param(30, 60, 0, 100);
        dl.t = dl_t_want;
        n = dl_run(44100u * 1u, 1, 0);
        for (e = 0; e < 3u; e++) {
            uint32_t c = (uint32_t)(dl_ms(30) * 44.1 * (e + 1));
            for (k = c - 40u; k < c + 40u && k < n; k++)
                if (fabs((double)dl_buf[k]) > pkk[e])
                    pkk[e] = fabs((double)dl_buf[k]);
        }
        printf("delay: FEEDBACK 60: repeats %.0f, %.0f, %.0f (ratio %.2f, %.2f)\n", pkk[0], pkk[1], pkk[2], pkk[1] / pkk[0], pkk[2] / pkk[1]);
        if (fabs(pkk[1] / pkk[0] - 0.57) > 0.06 || fabs(pkk[2] / pkk[1] - 0.57) > 0.06)
            printf("FAIL delay: the repeats do not fall by FEEDBACK\n"), fail++;
    }
    {   /* DAMP: the repeats of a noise burst darker */
        double hf[2];
        uint32_t d;
        for (d = 0; d < 2u; d++) {
            uint32_t n, k, c = (uint32_t)(dl_ms(30) * 44.1);
            double h = 0, a = 0;
            dl_init();
            dl_param(30, 0, d ? 90 : 0, 100);
            dl.t = dl_t_want;
            n = dl_run(c + 2000u, 0, 1500);
            for (k = c + 50u; k < c + 1400u && k + 1u < n; k++) {
                h += fabs((double)dl_buf[k + 1] - dl_buf[k]);
                a += fabs((double)dl_buf[k]);
            }
            hf[d] = h / (a + 1);
        }
        printf("delay: DAMP 0 / 90: the repeat's roughness %.3f / %.3f\n", hf[0], hf[1]);
        if (hf[1] > hf[0] * 0.6)
            printf("FAIL delay: DAMP does not darken the repeats\n"), fail++;
    }
    {   /* the most feedback, loud noise: bounded, and dying away */
        uint32_t n, k;
        int32_t pk = 0, tail = 0;
        dl_init();
        dl_param(20, 100, 0, 100);
        dl.t = dl_t_want;
        n = dl_run(44100u * 6u, 0, 44100);
        for (k = 0; k < n; k++) {
            if (absi(dl_buf[k]) > pk)
                pk = absi(dl_buf[k]);
            if (k > 44100u * 5u && absi(dl_buf[k]) > tail)
                tail = absi(dl_buf[k]);
        }
        printf("delay: the most feedback: peak %d, 4 s after the noise %d\n", pk, tail);
        if (pk > 40000 || tail > pk / 4)
            printf("FAIL delay: the most feedback is not bounded or does not die away\n"), fail++;
    }
    /* through the mix: track 1's send, a note let go: echoes after it; none at send 0 */
    {
        uint32_t s2, b;
        double after[2];
        for (s2 = 0; s2 < 2u; s2++) {
            double a = 0;
            grain_reset();
            ui.send[0] = 0;
            ui.dsend[0] = (int8_t)(s2 ? 80 : 0);
            ui.dlp[0] = 60;
            ui.dlp[1] = 50;
            ui.dlp[3] = 100;
            dl_param(ui.dlp[0], ui.dlp[1], ui.dlp[2], ui.dlp[3]);
            level_pan_apply(0);
            press_btn(B_FX);
            press_key(0, 1);
            run_blocks(30, 0);
            press_key(0, 0);
            for (b = 0; b < 44100u * 3u / CTL; b++) {
                uint32_t k;
                run_blocks(1, 0);
                if (b > 44100u / CTL)                 /* (from 1 s after: the note's own tail gone) */
                    for (k = 0; k < 2u * CTL; k++)
                        a += fabs((double)mix_out[k]);
            }
            {   /* (what went into its line: the echoes kept there) */
                uint32_t k;
                double line = 0;
                for (k = 0; k < DL_N; k++)
                    line += fabs((double)dl_get(k));
                after[s2] = line;
            }
            (void)a;
        }
        printf("delay: through the mix, in its line: send 0 %.0f, send 80 %.0f\n", after[0], after[1]);
        if (after[0] > 0 || after[1] < 1e5)
            printf("FAIL delay: a track's send does not reach the delay\n"), fail++;
    }
    /* the panel */
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    press_btn(B_SEQ);
    if (!ui.rv_page || ui.fx != 1u)
        printf("FAIL delay: SEQ does not open the DELAY page first\n"), fail++;
    host_enc[PANEL_ENC[EN_K1]] = -5;
    host_enc[PANEL_ENC[EN_K2]] = 10;
    ui_input();
    if (ui.dlp[0] != DL_DEF[0] - 10 || ui.dlp[1] != DL_DEF[1] + 20 || dl_fb != (DL_DEF[1] + 20) * (LV(0.95) / 100))
        printf("FAIL delay: the DELAY page's knobs do not set it (%d %d)\n", ui.dlp[0], ui.dlp[1]), fail++;
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-36-delay.ppm", dir);
    ppm(path);
    press_btn(B_SEQ);
    if (!ui.rv_page || ui.fx != 0u)
        printf("FAIL delay: SEQ does not go to the REVERB page\n"), fail++;
    press_btn(B_SEQ);
    if (ui.rv_page || !ui.mod_page)
        printf("FAIL delay: SEQ does not go on to the MOD page\n"), fail++;
    press_btn(B_SEQ);
    if (ui.rv_page || ui.mod_page)
        printf("FAIL delay: SEQ after MOD does not go back to playing\n"), fail++;
    press_btn(B_FX);
    {
        int8_t sd = ui.send[0];
        host_enc[PANEL_ENC[EN_DLY]] = 15;            /* K7: the track's delay send */
        ui_input();
        if (ui.dsend[0] != 30 || ui.send[0] != sd || ui.dial != DIAL_DSEND || lay_dsend[0] != 30 * 32767 / 100)
            printf("FAIL delay: K7 does not set the track's delay send (%d)\n", ui.dsend[0]), fail++;
        ui.force = 1;
        ui_draw();
        snprintf(path, sizeof path, "%s/screen-37-delay-send.ppm", dir);
        ppm(path);
        host_enc[PANEL_ENC[EN_K4]] = 2;
        ui_input();
        if (ui.dsend[0] != 30 || ui.send[0] != sd + 4)
            printf("FAIL delay: K8 is not the reverb send\n"), fail++;
    }
    if (ses_save(1) != SES_OK)
        printf("FAIL delay: not saved\n"), fail++;
    ui.dlp[0] = 0;
    ui.dsend[0] = 0;
    ses_load_slot(1);
    if (ui.dlp[0] != DL_DEF[0] - 10 || ui.dsend[0] != 30 || lay_dsend[0] != 30 * 32767 / 100)
        printf("FAIL delay: a session does not keep it (%d, %d)\n", ui.dlp[0], ui.dsend[0]), fail++;
    ses_fresh(9);
    if (ui.dlp[0] != DL_DEF[0] || ui.dsend[0])
        printf("FAIL delay: a fresh session does not reset it\n"), fail++;
    printf("delay: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the black keys with a function glow while off (lit when on); SHIFT and the keys with none stay dark */
static int key_glows(uint32_t k) { return (int)((fn_glow >> (k - KEY_FN0)) & 1u); }   /* (ui.c: kept for the pads) */
static int cmd_glow(void)
{
    static const uint8_t FN[10] = {KEY_AMB, KEY_EXP, KEY_CHORD, KEY_REV, KEY_PEND, KEY_RAND, KEY_HALF, KEY_DOUBLE, KEY_ENV, KEY_EDIT};
    uint32_t fail = 0, k, j;
    uint32_t pass;
    grain_reset();
    for (pass = 0; pass < 2u; pass++) {          /* no loop playing: the loop keys dark; playing: they glow */
        if (pass) {
            press_btn(B_FX);
            press_btn(B_REC);
            press_key(0, 1);
            run_blocks(100, 0);
            press_key(0, 0);
            press_btn(B_REC);
            run_blocks(5, 0);
        }
        ui_leds();
        for (k = 0; k < NKEY; k++) {
            int fn = 0, looping = k == KEY_REV || k == KEY_PEND || k == KEY_RAND || k == KEY_HALF || k == KEY_DOUBLE;
            if (white_ix(k) >= 0)
                continue;
            for (j = 0; j < 10u; j++)
                fn |= FN[j] == k;
            if (looping && !pass)
                fn = 0;
            if (key_glows(k) != fn)
                printf("FAIL glow: black key %u %s (%s)\n", k, fn ? "does not glow" : "glows", pass ? "loops playing" : "no loops"), fail++;
        }
    }
    lm_key(KEY_REV);                             /* playing, REVERSE on: lit; stopped: dark */
    ui_leds();
    if (!key_on(KEY_REV))
        printf("FAIL glow: REVERSE on while the loops play is not lit\n"), fail++;
    press_btn(B_PLAY);
    run_blocks(3, 0);
    ui_leds();
    if (key_on(KEY_REV) || key_glows(KEY_REV))
        printf("FAIL glow: the loops stopped, REVERSE is still lit\n"), fail++;
    printf("glow: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* chord mode: the 3rd black key held turns it on (CHO, lit), pressed steps the form; a white key, three notes of the
 * scale; one chord at a time; latched chords; latched notes and chords moved with the loops (SHIFT + track + OCT,
 * SHIFT + OCT); loops record chords; sessions keep them */
static uint32_t ch_notes(uint32_t l, uint32_t src, uint32_t *n)   /* the notes sounding (gated), sorted */
{
    uint32_t k, c = 0, i, j;
    for (k = 0; k < NVOICE; k++)
        if (vox[k].gate && vox_owner(&vox[k]) == l && vox[k].src == src && c < 8u)
            n[c++] = vox[k].note;
    for (i = 1; i < c; i++)
        for (j = i; j > 0 && n[j - 1] > n[j]; j--) {
            uint32_t t = n[j];
            n[j] = n[j - 1];
            n[j - 1] = t;
        }
    return c;
}
static int ch_is(uint32_t l, uint32_t src, uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t n[8];
    return ch_notes(l, src, n) == 3u && n[0] == a && n[1] == b && n[2] == c;
}
/* the bottom row's pad j hit (8 + j), as the chord pads read it */
static void ch_pad(uint32_t j)
{
    host_pads |= 1u << (8u + j);
    ui_input();
    run_blocks(2, 0);
}
static void ch_hold_key(uint32_t k, uint32_t ms)
{
    uint32_t t;
    press_phys(k, 1);
    for (t = 0; t < ms; t += 50u) {
        fm1_ms += 50u;
        ui_input();
    }
    press_phys(k, 0);
    run_blocks(2, 0);
}
static int cmd_chords(const char *dir)
{
    uint32_t fail = 0, c3, n[8];
    char path[512];
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ui.scale = 0;
    ui.root = 0;
    lx_post();
    press_btn(B_FX);
    c3 = key_note_of(0, 0);                          /* (the lowest key: the root) */
    ch_hold_key(KEY_CHORD, 100);                     /* pressed: chord mode on */
    ui_leds();
    if (!ui.chord_on[0] || !key_on(KEY_CHORD) || ui.pad_page != PP_NONE)
        printf("FAIL chords: pressing CHORD does not turn chord mode on, lit (pads %u)\n", ui.pad_page), fail++;
    ch_hold_key(KEY_CHORD, 700);                     /* held: the chords on the bottom row of pads */
    if (ui.pad_page != PP_CHORD || !ui.chord_on[0])
        printf("FAIL chords: holding CHORD does not put the chords on the pads (pads %u, on %u)\n", ui.pad_page, ui.chord_on[0]), fail++;
    ch_hold_key(KEY_CHORD, 100);                     /* pressed: chord mode off -- the shapes go with it */
    if (ui.chord_on[0] || ui.pad_page != PP_NONE)
        printf("FAIL chords: CHORD off does not take the shapes off the pads (on %u, pads %u)\n", ui.chord_on[0], ui.pad_page), fail++;
    ch_hold_key(KEY_CHORD, 700);                     /* held, chords off: the shapes up, chord mode on */
    if (ui.pad_page != PP_CHORD || !ui.chord_on[0])
        printf("FAIL chords: holding CHORD with chords off does not turn them on (pads %u, on %u)\n", ui.pad_page, ui.chord_on[0]), fail++;
    ch_pad(4);                                       /* (the screen at SUS4: SU4 under CHO) */
    if (ui.chord_form[0] != 4u)
        printf("FAIL chords: pad 5 does not choose SUS4 (%u)\n", ui.chord_form[0]), fail++;
    ui.msg_until = fm1_ms;
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-38-chords.ppm", dir);
    ppm(path);
    ch_pad(0);
    press_key(0, 1);                                 /* C: C E G */
    run_blocks(3, 0);
    if (!ch_is(0, SRC_KEY, c3, c3 + 4u, c3 + 7u))
        printf("FAIL chords: key C does not play C E G\n"), fail++;
    press_key(0, 0);
    run_blocks(3, 0);
    if (ch_notes(0, SRC_KEY, n))
        printf("FAIL chords: let go, the chord still sounds\n"), fail++;
    press_key(1, 1);                                 /* D: D F A (minor, as C major has it) */
    run_blocks(3, 0);
    if (!ch_is(0, SRC_KEY, c3 + 2u, c3 + 5u, c3 + 9u))
        printf("FAIL chords: key D does not play D F A\n"), fail++;
    press_key(2, 1);                                 /* E on top: only its chord, E G B */
    run_blocks(3, 0);
    if (!ch_is(0, SRC_KEY, c3 + 4u, c3 + 7u, c3 + 11u))
        printf("FAIL chords: a second chord does not replace the first\n"), fail++;
    press_key(2, 0);
    press_key(1, 0);
    run_blocks(3, 0);
    if (ch_notes(0, SRC_KEY, n))
        printf("FAIL chords: notes hang after both keys are let go (%u)\n", ch_notes(0, SRC_KEY, n)), fail++;
    ch_pad(1);                                       /* pad 2: INV 1 -- C: E G C' */
    if (ui.chord_form[0] != 1u || strcmp(ui.msg, "INV 1"))
        printf("FAIL chords: pad 2 does not choose INV 1\n"), fail++;
    press_key(0, 1);
    run_blocks(3, 0);
    if (!ch_is(0, SRC_KEY, c3 + 4u, c3 + 7u, c3 + 12u))
        printf("FAIL chords: INV 1 on C is not E G C\n"), fail++;
    press_key(0, 0);
    run_blocks(3, 0);
    ch_pad(0);                                       /* back to TRIAD */
    /* a latched chord, moved with its track and with every track, then let go */
    press_key(0, 1);
    run_blocks(2, 0);
    press_phys(KEY_SHIFT, 1);
    press_phys(KEY_SHIFT, 0);
    press_key(0, 0);
    run_blocks(3, 0);
    if (!ch_is(0, SRC_KEY, c3, c3 + 4u, c3 + 7u))
        printf("FAIL chords: the chord does not latch\n"), fail++;
    shift_track_oct(B_FX, 1);
    if (!ch_is(0, SRC_KEY, c3 + 2u, c3 + 5u, c3 + 9u))
        printf("FAIL chords: SHIFT + track + OCT+ does not move the latched chord to D F A\n"), fail++;
    {   /* the latched key moved along with it: from key 0 to key 1 (the keys contiguous steps) */
        uint32_t k0 = 0, k1 = 1;
        ui_leds();
        if (((ui.latch[0][0] >> k0) & 1u) || !((ui.latch[0][0] >> k1) & 1u) || !key_on(k1) || key_on(k0))
            printf("FAIL chords: the latched key does not move up a key\n"), fail++;
    }
    shift_oct(0);
    if (!ch_is(0, SRC_KEY, c3, c3 + 4u, c3 + 7u))
        printf("FAIL chords: SHIFT + OCT- does not move the latched chord back\n"), fail++;
    {
        uint32_t k0 = 0;
        press_phys(KEY_SHIFT, 1);
        press_phys(k0, 1);
        press_phys(k0, 0);
        press_phys(KEY_SHIFT, 0);
        run_blocks(3, 0);
        if (ch_notes(0, SRC_KEY, n))
            printf("FAIL chords: SHIFT + the lit key does not let the chord go (%u)\n", ch_notes(0, SRC_KEY, n)), fail++;
    }
    /* a single note latched (chords off), moved with its track */
    ch_hold_key(KEY_CHORD, 100);
    press_key(4, 1);
    run_blocks(2, 0);
    press_phys(KEY_SHIFT, 1);
    press_phys(KEY_SHIFT, 0);
    press_key(4, 0);
    run_blocks(2, 0);
    ui.lx = 0;
    ui.lxt[0] = 0;
    shift_track_oct(B_FX, 1);
    if (ch_notes(0, SRC_KEY, n) != 1u || n[0] != scale_note(5, oct_eff(0)))
        printf("FAIL chords: a latched note does not move with its track (%u)\n", n[0]), fail++;
    /* loops record chords; a session keeps a latched chord */
    ch_hold_key(KEY_CHORD, 100);
    press_btn(B_SEL);
    ch_hold_key(KEY_CHORD, 100);
    if (!ui.chord_on[1] || !ui.chord_on[0])
        printf("FAIL chords: chord mode is not each track's\n"), fail++;
    press_btn(B_REC);
    press_key(0, 1);
    run_blocks(100, 0);
    press_key(0, 0);
    run_blocks(20, 0);
    press_btn(B_REC);
    loop_to(1, 50);
    if (ch_notes(1, SRC_LOOP, n) != 3u)
        printf("FAIL chords: the loop does not play the chord recorded (%u)\n", ch_notes(1, SRC_LOOP, n)), fail++;
    press_btn(B_PLAY);
    run_blocks(3, 0);
    press_key(0, 1);                                 /* latched on track 2 */
    run_blocks(2, 0);
    press_phys(KEY_SHIFT, 1);
    press_phys(KEY_SHIFT, 0);
    press_key(0, 0);
    run_blocks(2, 0);
    if (ses_save(1) != SES_OK)
        printf("FAIL chords: not saved\n"), fail++;
    ses_fresh(9);
    if (ui.chord_on[1] || ch_notes(1, SRC_KEY, n))
        printf("FAIL chords: a fresh session does not clear them\n"), fail++;
    ses_load_slot(1);
    run_blocks(5, 0);
    if (!ui.chord_on[1] || ch_notes(1, SRC_KEY, n) != 3u)
        printf("FAIL chords: a session does not keep chord mode or the latched chord (%u notes)\n", ch_notes(1, SRC_KEY, n)), fail++;
    printf("chords: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* SHIFT + HOME: a new sound of the family (kind, species) the track plays; HOME: of another */
static int32_t sf_kind(uint32_t l, uint32_t *seed)
{
    uint32_t e = ui.engine[l];
    *seed = e == ENG_FM ? fm_buf[l][fm_pub[l]].seed : e == ENG_ANIMA ? an_buf[l][an_pub[l]].seed
            : e == ENG_CAL ? cal_buf[l][cal_pub[l]].seed : rus_buf[l][rus_pub[l]].seed;
    return e == ENG_FM ? fm_buf[l][fm_pub[l]].family : e == ENG_ANIMA ? an_buf[l][an_pub[l]].kind
           : e == ENG_CAL ? cal_buf[l][cal_pub[l]].kind : rus_buf[l][rus_pub[l]].kind;
}
static int cmd_samefam(void)
{
    uint32_t fail = 0, e, n;
    for (e = 0; e < 4u; e++) {
        uint32_t guard = 0, seed0, seed;
        int32_t k0, k;
        grain_reset();
        press_btn(B_FX);
        while (ui.engine[0] != e && guard++ < 20u) {
            host_enc[PANEL_ENC[EN_PRESET]] = 1;
            ui_input();
        }
        run_blocks(20, 0);
        k0 = sf_kind(0, &seed0);
        for (n = 0; n < 8u; n++) {
            press_phys(KEY_SHIFT, 1);
            press_btn(B_HOME);
            press_phys(KEY_SHIFT, 0);
            run_blocks(20, 0);
            k = sf_kind(0, &seed);
            if (k != k0 || seed == seed0)
                printf("FAIL samefam: engine %u, SHIFT + HOME: kind %d (was %d), a new sound %d\n", e, k, k0, seed != seed0), fail++;
            seed0 = seed;
        }
        if (strcmp(ui.msg, "SAME FAMILY"))
            printf("FAIL samefam: the screen does not say SAME FAMILY\n"), fail++;
        press_btn(B_HOME);
        run_blocks(20, 0);
        if (sf_kind(0, &seed) == k0)
            printf("FAIL samefam: engine %u, HOME keeps the family\n", e), fail++;
    }
    printf("samefam: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the ENVELOPE page: the sound's own envelope shown; the knobs take it over and shape the track's sounds; a short
 * release ends them soon, a long one keeps them; SHIFT + the key, HOME, a preset give the sound's own back; sessions
 * and the clipboard keep it */
static int32_t env_peak(uint32_t nb)
{
    int32_t pk = 0;
    uint32_t k;
    while (nb--) {
        run_blocks(1, 0);
        for (k = 0; k < 2u * CTL; k++)
            pk = absi(mix_out[k]) > pk ? absi(mix_out[k]) : pk;
    }
    return pk;
}
static int cmd_env(const char *dir)
{
    uint32_t fail = 0, e, guard;
    char path[512];
    for (e = 0; e < NENG; e++) {
        int32_t hold, after, lng;
        const int8_t *nat;
        grain_reset();
        ui.send[0] = 0;
        level_pan_apply(0);
        press_btn(B_FX);
        for (guard = 0; ui.engine[0] != e && guard < 20u; guard++) {
            host_enc[PANEL_ENC[EN_PRESET]] = 1;
            ui_input();
        }
        run_blocks(20, 0);
        lm_key(KEY_ENV);
        ui_leds();
        if (!ui.env_page || !key_on(KEY_ENV) || ui.env_on[0][e])
            printf("FAIL env: the key does not open the page, lit, as drawn\n"), fail++;
        ui_draw();
        nat = env_shown();
        printf("env: %s as drawn: A %d ms, D %d ms, S %d %%, R %d ms\n", ENG_NAME[e], env_ms(0, nat[0]), env_ms(1, nat[1]),
               nat[2], env_ms(3, nat[3]));
        if (e == ENG_FM) {
            snprintf(path, sizeof path, "%s/screen-38-envelope-as-drawn.ppm", dir);
            ppm(path);
        }
        host_enc[PANEL_ENC[EN_K1]] = -60;
        host_enc[PANEL_ENC[EN_K2]] = -60;
        host_enc[PANEL_ENC[EN_K3]] = 60;
        host_enc[PANEL_ENC[PAGE_K[3]]] = -60;        /* (the pages' fourth: K6) */
        ui_input();
        host_enc[PANEL_ENC[PAGE_K[3]]] = 10;
        ui_input();
        if (!ui.env_on[0][e] || !lay_env_on[0] || ui.env[0][e][0] || ui.env[0][e][1] || ui.env[0][e][2] != 100 ||
            ui.env[0][e][3] != 20 || lay_env[0][3] != 20)
            printf("FAIL env: %s: the knobs do not set it (%d %d %d %d)\n", ENG_NAME[e], ui.env[0][e][0], ui.env[0][e][1],
                   ui.env[0][e][2], ui.env[0][e][3]), fail++;
        ui_draw();
        if (e == ENG_FM) {
            snprintf(path, sizeof path, "%s/screen-39-envelope.ppm", dir);
            ppm(path);
        }
        press_key(0, 1);
        run_blocks(250, 0);
        hold = env_peak(60);
        press_key(0, 0);
        run_blocks(60, 0);
        after = env_peak(40);
        host_enc[PANEL_ENC[PAGE_K[3]]] = 60;         /* a long release: 20 s */
        ui_input();
        press_key(0, 1);
        run_blocks(310, 0);
        press_key(0, 0);
        run_blocks(300, 0);
        lng = env_peak(40);
        printf("env: %s: held %d, 70 ms after a 26 ms release %d, 0.2 s into a 20 s one %d\n", ENG_NAME[e], hold,
               after, lng);
        if (hold < 300 || after > hold / 300 || lng < hold / 20)
            printf("FAIL env: %s: the release does not follow the knob\n", ENG_NAME[e]), fail++;
        lm_key(KEY_ENV);
        if (ui.env_page)
            printf("FAIL env: the key does not close the page\n"), fail++;
        press_btn(B_HOME);                            /* (a new sound: its own envelope again) */
        run_blocks(10, 0);
        if (ui.env_on[0][e] || lay_env_on[0])
            printf("FAIL env: HOME does not give the sound's own envelope back\n"), fail++;
    }
    /* HOME, a session, the clipboard */
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    press_btn(B_FX);
    lm_key(KEY_ENV);
    host_enc[PANEL_ENC[EN_K2]] = 5;
    ui_input();
    {
        int8_t want[4];
        memcpy(want, ui.env[0][ui.engine[0]], 4);
        press_btn(B_HOME);
        if (ui.env_on[0][ui.engine[0]] || lay_env_on[0])
            printf("FAIL env: HOME keeps the track's own envelope\n"), fail++;
        host_enc[PANEL_ENC[EN_K2]] = 5;
        ui_input();
        memcpy(want, ui.env[0][ui.engine[0]], 4);
        if (ses_save(1) != SES_OK)
            printf("FAIL env: not saved\n"), fail++;
        ui.env_on[0][ui.engine[0]] = 0;
        memset(ui.env, 0, sizeof ui.env);
        ses_load_slot(1);
        if (!ui.env_on[0][ui.engine[0]] || !lay_env_on[0] || memcmp(want, ui.env[0][ui.engine[0]], 4) ||
            lay_env[0][1] != want[1])
            printf("FAIL env: a session does not keep it\n"), fail++;
        clip_copy(0);
        clip_paste(1);
        if (!ui.env_on[1][ui.engine[1]] || memcmp(want, ui.env[1][ui.engine[1]], 4) || !lay_env_on[1])
            printf("FAIL env: the clipboard does not copy it\n"), fail++;
        ses_fresh(9);
        if (ui.env_on[0][ui.engine[0]] || lay_env_on[0])
            printf("FAIL env: a fresh session keeps it\n"), fail++;
    }
    printf("env: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* each track's distortion: harmonics that grow with the amount, odd and even; the level kept (RMS within 1.5 dB
 * of the dry); bounded; a host cost; the knob (SHIFT + KNOB 3), sessions, the clipboard */
static double ds_bin(const int32_t *x, uint32_t n, double f)
{
    double re = 0, im = 0;
    uint32_t i;
    for (i = 0; i < n; i++) {
        double w = 0.5 - 0.5 * cos(2 * M_PI * i / n);
        re += x[i] * w * cos(2 * M_PI * f * i / 44100.0);
        im += x[i] * w * sin(2 * M_PI * f * i / 44100.0);
    }
    return sqrt(re * re + im * im);
}
static int cmd_dist(void)
{
    static const int AMT[5] = {0, 15, 40, 70, 100};
    static int32_t buf[44100 * 2];
    uint32_t fail = 0, k, i, b;
    double prev_thd = -1;
    for (k = 0; k < 5u; k++) {
        dist_t d;
        double ri = 0, ro = 0, h[16], thd = 0;
        int32_t pk = 0;
        uint32_t n = 44100u * 2u, nh = 0;
        memset(&d, 0, sizeof d);
        d.g = d.gp = Q16;
        for (i = 0; i < n; i++)
            buf[i] = (int32_t)(12000.0 * sin(2 * M_PI * 220.0 * i / 44100.0));
        for (i = 0; i + 4410u < n && i < 44100u; i++)
            ri += (double)buf[i + 44100u] * buf[i + 44100u];
        for (b = 0; b < n / CTL; b++)
            dist_block(&d, buf + b * CTL, CTL, AMT[k]);
        for (i = 44100u; i < n; i++) {
            ro += (double)buf[i] * buf[i];
            pk = absi(buf[i]) > pk ? absi(buf[i]) : pk;
        }
        for (i = 1; i <= 15u; i++) {
            h[i] = ds_bin(buf + 44100u, 44100u, 220.0 * i);
            if (i > 1u)
                thd += h[i] * h[i];
            if (i > 1u && h[i] > h[1] * 0.001)
                nh++;
        }
        thd = sqrt(thd) / h[1];
        printf("dist: amount %3d: level %+5.2f dB, peak %5d, THD %5.1f %%, H2 %6.1f dB, H3 %6.1f dB, H5 %6.1f dB, "
               "harmonics above -60 dB %u\n", AMT[k], 10 * log10(ro / ri), pk, thd * 100, 20 * log10(h[2] / h[1] + 1e-9),
               20 * log10(h[3] / h[1] + 1e-9), 20 * log10(h[5] / h[1] + 1e-9), nh);
        if (fabs(10 * log10(ro / ri)) > 1.5)
            printf("FAIL dist: amount %d changes the level\n", AMT[k]), fail++;
        if (pk > 32767)
            printf("FAIL dist: amount %d goes past full scale\n", AMT[k]), fail++;
        if (k && (thd <= prev_thd || h[2] < h[1] * 0.003))
            printf("FAIL dist: amount %d: the harmonics do not grow, or no even ones\n", AMT[k]), fail++;
        if (!k && thd > 0.001)
            printf("FAIL dist: at 0 it is not off\n"), fail++;
        prev_thd = thd;
    }
    {   /* the cost, on the host */
        dist_t d;
        struct timespec t0, t1;
        memset(&d, 0, sizeof d);
        d.g = d.gp = Q16;
        for (i = 0; i < 44100u; i++)
            buf[i] = (int32_t)(12000.0 * sin(2 * M_PI * 220.0 * i / 44100.0));
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (b = 0; b < 44100u / CTL; b++)
            dist_block(&d, buf + b * CTL, CTL, 100);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        printf("dist: %.2f us a block on the host\n", ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 1e3 / (44100.0 / CTL));
    }
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    press_btn(B_FX);
    {
        int8_t cr = ui.cr[0];
        host_enc[PANEL_ENC[EN_DIST]] = 20;           /* K6: the distortion */
        ui_input();
        if (ui.dist[0] != 40 || lay_dist[0] != 40 || ui.cr[0] != cr || ui.dial != DIAL_DIST)
            printf("FAIL dist: K6 does not set it (%d)\n", ui.dist[0]), fail++;
    }
    press_key(0, 1);
    run_blocks(200, 0);
    press_key(0, 0);
    if (ses_save(1) != SES_OK)
        printf("FAIL dist: not saved\n"), fail++;
    ui.dist[0] = 0;
    ses_load_slot(1);
    if (ui.dist[0] != 40 || lay_dist[0] != 40)
        printf("FAIL dist: a session does not keep it\n"), fail++;
    clip_copy(0);
    clip_paste(2);
    if (ui.dist[2] != 40 || lay_dist[2] != 40)
        printf("FAIL dist: the clipboard does not copy it\n"), fail++;
    ses_fresh(9);
    if (ui.dist[0] || lay_dist[0])
        printf("FAIL dist: a fresh session keeps it\n"), fail++;
    printf("dist: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* DRUID: every kind, C3 held 1.5 s then let go 2 s -- it sounds, at the note's pitch (autocorrelation), within
 * full scale, dies away once let go (all but the long rings), and its cost a block; WAVs to listen to */
static int dr_ac_period(const int32_t *x, uint32_t n)   /* the first lag within 10 % of the best correlation */
{
    static double ac[1200];
    uint32_t lag, i;
    double bv = 0;
    for (lag = 40; lag < 1200u; lag++) {
        double a = 0, e1 = 0, e2 = 0;
        for (i = 0; i + lag < n; i++) {
            a += (double)x[i] * x[i + lag];
            e1 += (double)x[i] * x[i];
            e2 += (double)x[i + lag] * x[i + lag];
        }
        ac[lag] = a / sqrt(e1 * e2 + 1);
        bv = ac[lag] > bv ? ac[lag] : bv;
    }
    for (lag = 41; lag < 1199u; lag++)
        if (ac[lag] >= bv * 0.9 && ac[lag] >= ac[lag - 1] && ac[lag] >= ac[lag + 1])
            return (int)lag;
    return 0;
}
static int cmd_druid(const char *dir)
{
    static dr_voice_t v;
    static int32_t rec[44100 * 4];
    uint32_t fail = 0, k, s;
    char path[512];
    wav_ch = 1;
    for (k = 0; k < DK_N; k++)
        for (s = 0; s < 2u; s++) {
            dr_design_t d;
            uint32_t b, i, n = 0;
            int32_t out[CTL], pk = 0;
            double held = 0, tail = 0, ns;
            struct timespec t0, t1;
            int per;
            dr_design(&d, (int32_t)k, 1200u + s * 7919u + k * 31u, s ? PATH_EXP : PATH_AMBIENT, GEN_NOW);
            dr_measure(&d);
            dr_init(&v, 99u);
            dr_note_on(&v, &d, 48, 1);
            clock_gettime(CLOCK_MONOTONIC, &t0);
            for (b = 0; b < 44100u * 7u / 2u / CTL; b++) {
                if (b == 2067u)
                    dr_note_off(&v);
                if (!dr_render(&v, &d, out, CTL))
                    memset(out, 0, sizeof out);
                for (i = 0; i < CTL; i++) {
                    rec[n++] = out[i];
                    wav_put(out[i]);
                    pk = absi(out[i]) > pk ? absi(out[i]) : pk;
                }
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / (double)(n / CTL);
            for (i = 8820; i < 44100u; i++)
                held += (double)rec[i] * rec[i];
            held = sqrt(held / (44100 - 8820));
            for (i = 44100u * 3u; i < n; i++)
                tail += (double)rec[i] * rec[i];
            tail = sqrt(tail / (n - 44100u * 3u));
            per = dr_ac_period(rec + 4410, 8820);
            snprintf(path, sizeof path, "%s/druid-%s-%s.wav", dir, DK_NAME[k], s ? "exp" : "amb");
            wav_write(path);
            printf("druid %-7s %s: out x%.2f, held %6.1f dB, peak %6.1f dB, 1.5 s after release %6.1f dB, period %4d "
                   "(C3 337), %.2f us a block\n", DK_NAME[k], s ? "exp" : "amb", d.out / 4096.0, dbp(held), dbp(pk),
                   dbp(tail), per, ns / 1000.0);
            if (held < 30.0 || pk >= 32767)
                printf("FAIL druid: %s does not sound, or clips\n", DK_NAME[k]), fail++;
            if (d.model != DM_MODAL && k != DK_RATTLE && k != DK_STRUCK && abs(per - 337) > 6 && abs(per - 674) > 12 && abs(per - 168) > 4)
                printf("FAIL druid: %s is not at the note's pitch (%d)\n", DK_NAME[k], per), fail++;
        }
    {   /* through a track: DRUID on track 1 (four steps of PRESETS), notes on it; then ANIMA on the same voices'
         * memory, clean; the sound kept by a session, a preset, the clipboard */
        uint32_t g, b, i;
        int32_t pk = 0, apk = 0;
        uint32_t seed;
        grain_reset();
        memset(host_flash, 0xFF, sizeof host_flash);
        ses_scan(1);
        ui.send[0] = 0;
        level_pan_apply(0);
        press_btn(B_FX);
        for (g = 0; ui.engine[0] != ENG_DRUID && g < 10u; g++) {
            host_enc[PANEL_ENC[EN_PRESET]] = 1;
            ui_input();
        }
        run_blocks(20, 0);
        if (ui.engine[0] != ENG_DRUID || lay[0].engine != ENG_DRUID || strcmp(ENG_NAME[ENG_DRUID], "DRUID"))
            printf("FAIL druid: PRESETS does not reach DRUID\n"), fail++;
        press_btn(B_HOME);
        run_blocks(10, 0);
        for (i = 0; i < 3u; i++)
            press_key(i * 2u, 1);
        for (b = 0; b < 600u; b++) {
            run_blocks(1, 0);
            for (i = 0; i < 2u * CTL; i++)
                pk = absi(mix_out[i]) > pk ? absi(mix_out[i]) : pk;
        }
        for (i = 0; i < 3u; i++)
            press_key(i * 2u, 0);
        run_blocks(3000, 0);
        printf("druid: a chord on track 1 (%s): peak %.1f dB\n", sound_name(0, ENG_DRUID), dbp(pk));
        if (pk < 300)
            printf("FAIL druid: a track on DRUID does not sound\n"), fail++;
        for (g = 0; ui.engine[0] != ENG_ANIMA && g < 10u; g++) {   /* ANIMA, on voices DRUID has had */
            host_enc[PANEL_ENC[EN_PRESET]] = -1;
            ui_input();
        }
        run_blocks(20, 0);
        press_key(0, 1);
        for (b = 0; b < 300u; b++) {
            run_blocks(1, 0);
            for (i = 0; i < 2u * CTL; i++)
                apk = absi(mix_out[i]) > apk ? absi(mix_out[i]) : apk;
        }
        press_key(0, 0);
        run_blocks(2000, 0);
        if (ui.engine[0] != ENG_ANIMA || apk < 100 || apk >= 32767)
            printf("FAIL druid: ANIMA after DRUID on the same voices is wrong (peak %d)\n", apk), fail++;
        for (g = 0; ui.engine[0] != ENG_DRUID && g < 10u; g++) {   /* back to DRUID: session, preset, clipboard */
            host_enc[PANEL_ENC[EN_PRESET]] = 1;
            ui_input();
        }
        run_blocks(20, 0);
        ui.mac[0][ENG_DRUID][1] = 20;
        seed = dr_buf[0][dr_pub[0]].seed;
        if (ses_save(1) != SES_OK)
            printf("FAIL druid: not saved\n"), fail++;
        press_btn(B_HOME);
        run_blocks(10, 0);
        ses_load_slot(1);
        run_blocks(10, 0);
        if (ui.engine[0] != ENG_DRUID || dr_buf[0][dr_pub[0]].seed != seed || ui.mac[0][ENG_DRUID][1] != 20)
            printf("FAIL druid: a session does not keep it\n"), fail++;
        if (pre_save(0, ENG_DRUID, 5) != SES_OK)
            printf("FAIL druid: the preset is not saved\n"), fail++;
        press_btn(B_HOME);
        run_blocks(10, 0);
        if (pre_load(0, ENG_DRUID, 5) != SES_OK || dr_buf[0][dr_pub[0]].seed != seed || pre_kind(ENG_DRUID, 5) != dr_buf[0][dr_pub[0]].kind)
            printf("FAIL druid: the preset does not give it back\n"), fail++;
        clip_copy(0);
        clip_paste(3);
        if (ui.engine[3] != ENG_DRUID || dr_buf[3][dr_pub[3]].seed != seed)
            printf("FAIL druid: the clipboard does not copy it\n"), fail++;
    }
    {   /* (for scale: an ANIMA voice's cost on the host, the same note) */
        static an_voice_t av;
        an_design_t ad;
        int32_t out[CTL];
        struct timespec t0, t1;
        uint32_t b;
        an_design(&ad, -1, 77u, PATH_OPEN, GEN_NOW);
        an_init(&av, 5u);
        an_note_on(&av, &ad, pitch_inc(48 * 16), 1);
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (b = 0; b < 2067u; b++)
            an_render(&av, &ad, out, CTL);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        printf("druid: an ANIMA voice, for scale: %.2f us a block\n",
               ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 2067.0 / 1000.0);
    }
    printf("druid: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the ball sequencer: SHIFT + EDIT on the chosen track (EDIT blinks, EDIT itself untouched); the walls' notes
 * rising clockwise from the octave below the keyboard's; the balls hitting and sounding, every wall in time; the
 * knobs; EDIT held: the page down (the knobs the track's again, the balls playing on) and up; a short press still
 * EDIT; sessions keeping it; off, its notes let go */
static void bb_run(uint32_t ms)
{
    uint32_t t0 = fm1_ms;
    while ((uint32_t)(fm1_ms - t0) < ms) {
        run_blocks(14, 0);
        ui_input();
    }
}
static int cmd_balls(const char *dir)
{
    uint32_t fail = 0, j, s, n, k, prev = 0, h0;
    int32_t pk = 0;
    char path[512];
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    press_btn(B_FX);
    lm_key(KEY_BALLS);
    if (!bb.on[0] || ui.edit)
        printf("FAIL balls: BALLSY's button does not turn them on (or turns EDIT on)\n"), fail++;
    ui_leds();
    if (!key_on(KEY_BALLS))
        printf("FAIL balls: BALLSY's button is not lit while they are on\n"), fail++;
    memset(bb.hits, 0, sizeof bb.hits);               /* on, they wait for PLAY */
    bb_run(1000);
    if (bb.run[0] || bb.hits[0] + bb.hits[1] + bb.hits[2] + bb.hits[3])
        printf("FAIL balls: they move before PLAY\n"), fail++;
    press_btn(B_PLAY);
    {   /* (PLAY blinks while they move: lit at one of two moments a blink apart) */
        int lit;
        ui_leds();
        lit = host_led[PANEL_BTN[B_PLAY]];
        fm1_ms += 250u;
        ui_leds();
        lit |= host_led[PANEL_BTN[B_PLAY]];
        if (!bb.run[0] || !lit || loop[0].play)
            printf("FAIL balls: PLAY does not start them (or is not lit, or plays the loops)\n"), fail++;
    }
    n = SCALE_N[ui.scale];
    for (j = 0; j < 4u; j++)                         /* clockwise, rising */
        for (s = 0; s < n; s++) {
            uint32_t note = bb_note(0, j, s);
            if (note <= prev && (j || s))
                printf("FAIL balls: wall %u step %u (%u) does not rise from the one before (%u)\n", j, s, note, prev), fail++;
            prev = note;
        }
    if (bb_note(0, 1, 0) != scale_note(0, 0) || bb_note(0, 0, 0) != scale_note(0, -1))
        printf("FAIL balls: the left wall is not the keyboard's octave, the bottom the one below\n"), fail++;
    memset(bb.hits, 0, sizeof bb.hits);
    for (k = 0; k < 10000u / 10u; k++) {
        uint32_t i;
        run_blocks(14, 0);
        ui_input();
        for (i = 0; i < 2u * CTL; i++)
            pk = absi(mix_out[i]) > pk ? absi(mix_out[i]) : pk;
    }
    h0 = bb.hits[0] + bb.hits[1] + bb.hits[2] + bb.hits[3];
    printf("balls: one ball, speed 50, 10 s: %u hits (bottom %u, left %u, top %u, right %u), peak %.1f dB\n", h0,
           bb.hits[0], bb.hits[1], bb.hits[2], bb.hits[3], dbp(pk));
    if (h0 < 5u || h0 > 30u || pk < 100)
        printf("FAIL balls: the ball does not hit and sound as it should\n"), fail++;
    host_enc[PANEL_ENC[EN_K1]] = 3;                   /* four balls, faster, lower, falling */
    host_enc[PANEL_ENC[EN_K2]] = 10;
    host_enc[PANEL_ENC[EN_K3]] = -1;
    host_enc[PANEL_ENC[EN_DIST]] = 40;
    ui_input();
    if (bb.n[0] != 4 || bb.speed[0] != 70 || bb.base[0] != -2 || bb.unst[0] != 80 || ui.flt[0] || ui.cr[0])
        printf("FAIL balls: the knobs do not set them (%d %d %d %d)\n", bb.n[0], bb.speed[0], bb.base[0], bb.unst[0]), fail++;
    {   /* instability: the pace no longer steady -- the way covered in 100 ms windows spreads */
        uint32_t w, lo = 0xFFFFFFFFu, hiw = 0;
        for (w = 0; w < 100u; w++) {
            int32_t x0 = bb.b[0][0].x, y0 = bb.b[0][0].y;
            uint32_t d;
            bb_run(100);
            d = (uint32_t)(absi(bb.b[0][0].x - x0) + absi(bb.b[0][0].y - y0));
            if (w > 2u) {
                lo = d < lo ? d : lo;
                hiw = d > hiw ? d : hiw;
            }
        }
        printf("balls: instability 80: the way a ball covers in 100 ms, %.3f .. %.3f boxes\n", lo / 16777216.0, hiw / 16777216.0);
        if (hiw < 4u * lo)
            printf("FAIL balls: at instability 80 the pace is still steady\n"), fail++;
    }
    for (k = 0; k < 10u; k++) {                      /* the window to its ends */
        host_enc[PANEL_ENC[EN_K3]] = -1;
        ui_input();
    }
    if (bb.base[0] != BB_LO || bb_note(0, 0, 0) < 12u)
        printf("FAIL balls: the octaves do not stop at the lowest (%d)\n", bb.base[0]), fail++;
    for (k = 0; k < 10u; k++) {
        host_enc[PANEL_ENC[EN_K3]] = 1;
        ui_input();
    }
    if (bb.base[0] != BB_HI || bb_note(0, 3, n - 1u) > 120u)
        printf("FAIL balls: the octaves do not stop at the highest (%d)\n", bb.base[0]), fail++;
    memset(bb.hits, 0, sizeof bb.hits);
    bb_run(30000);
    printf("balls: four balls, speed 70, instability 80, 30 s: bottom %u, left %u, top %u, right %u\n", bb.hits[0], bb.hits[1],
           bb.hits[2], bb.hits[3]);
    for (k = 0; k < 4u; k++)
        if (bb.hits[k] < (bb.hits[0] + bb.hits[1] + bb.hits[2] + bb.hits[3]) / 8u)
            printf("FAIL balls: wall %u is hardly ever hit\n", k), fail++;
    press_phys(KEY_BALLS, 1);                         /* BALLSY held: the page down, the knobs the track's */
    bb_run(700);
    press_phys(KEY_BALLS, 0);
    if (ui.bb_page || !bb.on[0] || ui.edit)
        printf("FAIL balls: BALLSY held does not put the page down (or stops them, or turns EDIT on)\n"), fail++;
    host_enc[PANEL_ENC[EN_K1]] = 3;
    ui_input();
    memset(bb.hits, 0, sizeof bb.hits);
    bb_run(3000);
    if (ui.flt[0] != 6 || bb.n[0] != 4 || !(bb.hits[0] + bb.hits[1] + bb.hits[2] + bb.hits[3]))
        printf("FAIL balls: the page down, KNOB 1 is not the filter, or the balls stopped\n"), fail++;
    lm_key(KEY_EDIT);                                 /* a short press: EDIT, as ever */
    if (!ui.edit || ui.bb_page)
        printf("FAIL balls: a short press of EDIT is not EDIT any more\n"), fail++;
    lm_key(KEY_EDIT);
    press_phys(KEY_BALLS, 1);                         /* held again: the page up */
    bb_run(700);
    press_phys(KEY_BALLS, 0);
    if (!ui.bb_page || ui.edit)
        printf("FAIL balls: BALLSY held does not bring the page back\n"), fail++;
    host_enc[PANEL_ENC[EN_DIST]] = 10;                  /* (instability shown, as just turned: 100) */
    ui_input();
    host_enc[PANEL_ENC[EN_DIST]] = -10;
    ui_input();
    bb.unst[0] = 100;
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-40-balls.ppm", dir);
    ppm(path);
    if (ses_save(1) != SES_OK)
        printf("FAIL balls: not saved\n"), fail++;
    lm_key(KEY_BALLS);
    run_blocks(400, 0);
    {
        uint32_t i, held = 0;
        for (i = 0; i < NVOICE; i++)
            held += vox[i].gate;
        for (i = 0; i < BB_OFFS; i++)
            held += bb.off[i].at != 0;
        if (bb.on[0] || held)
            printf("FAIL balls: off, notes still held (%u)\n", held), fail++;
    }
    ses_load_slot(1);
    if (!bb.on[0] || bb.n[0] != 4 || bb.unst[0] != 100 || bb.base[0] != BB_HI)
        printf("FAIL balls: a session does not keep them\n"), fail++;
    printf("balls: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* VARY switched on while long notes sound -- pads held over the loop's end -- lets them go at their recorded ends:
 * none hangs on */
static int vary_hang(void)
{
    uint32_t fail = 0, b, k, longest = 0, held[NVOICE] = {0};
    grain_reset();
    press_btn(B_FX);
    press_key(0, 1);                                  /* a pad held across the loop's end (tied), another inside it */
    press_btn(B_REC);
    run_blocks(400, 0);
    press_key(2, 1);
    run_blocks(1500, 0);
    press_key(2, 0);
    run_blocks(400, 0);
    press_btn(B_REC);                                 /* (the loop closes, key 0 still down) */
    run_blocks(800, 0);
    press_key(0, 0);
    run_blocks(1300, 0);                              /* round again: both sounding as recorded */
    press_phys(KEY_SHIFT, 1);
    press_btn(B_REC);                                 /* VARY on, mid-note */
    press_phys(KEY_SHIFT, 0);
    for (b = 0; b < 1378u * 12u; b++) {
        run_blocks(1, 0);
        for (k = 0; k < NVOICE; k++) {
            held[k] = vox[k].gate && vox[k].src == SRC_LOOP ? held[k] + 1u : 0u;
            longest = held[k] > longest ? held[k] : longest;
        }
    }
    printf("vary: switched on over long notes: the longest held after, %.2f s (the loop %.2f s)\n", longest / 1378.0,
           loop[0].trk[0].len / 1378.0);
    if (longest > loop[0].trk[0].len + 1378u)
        printf("FAIL vary: a note hangs on after VARY came on\n"), fail++;
    return (int)fail;
}
/* VARY (SHIFT + REC): the loop's notes at levels and for lengths drawn at random (the recorded ones 1 s long);
 * REC itself untouched; sessions keep it; emptying the loops ends it */
static int cmd_vary(void)
{
    uint32_t fail = (uint32_t)vary_hang(), b, k, nlen = 0, shorter = 0, longer = 0, lvl[128] = {0}, nlvl = 0;
    uint32_t held[NVOICE] = {0};
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    press_btn(B_FX);
    press_btn(B_REC);                                 /* a loop: two notes, each held 1 s, 2.5 s round */
    press_key(0, 1);
    run_blocks(1378, 0);
    press_key(0, 0);
    run_blocks(200, 0);
    press_key(4, 1);
    run_blocks(1378, 0);
    press_key(4, 0);
    run_blocks(400, 0);
    press_btn(B_REC);
    run_blocks(5, 0);
    press_phys(KEY_SHIFT, 1);
    press_btn(B_REC);
    press_phys(KEY_SHIFT, 0);
    run_blocks(2, 0);
    if (!loop[0].vary || loop[0].rec != LR_IDLE || loop[0].ntrk != 1u)
        printf("FAIL vary: SHIFT + REC does not set VARY (or it records)\n"), fail++;
    for (b = 0; b < 3445u * 6u; b++) {                /* six times round: the notes' lengths and levels */
        run_blocks(1, 0);
        for (k = 0; k < NVOICE; k++) {
            if (vox[k].gate && vox[k].src == SRC_LOOP) {
                if (!held[k] && !lvl[vox[k].vel & 127u]++)
                    nlvl++;
                held[k]++;
            } else if (held[k]) {
                nlen++;
                shorter += held[k] < 1100u;           /* (0.8 s) */
                longer += held[k] > 1240u;            /* (0.9 s) */
                held[k] = 0;
            }
        }
    }
    printf("vary: %u loop notes: %u shorter than 0.8 s, %u longer than 0.9 s, %u levels\n", nlen, shorter, longer, nlvl);
    if (nlen < 8u || shorter < 2u || longer < 1u || nlvl < 4u)
        printf("FAIL vary: the loop's notes are not varied in length and level\n"), fail++;
    {   /* forty times round: the notes struck beyond the recorded two, and whose pitch is not theirs (foreign,
         * harmony, octave, echo, grace) -- all in the scale */
        uint32_t n0 = scale_note(0, 0), n4 = scale_note(4, 0), ons = 0, other = 0, octs = 0, off_scale = 0, i;
        uint8_t was[NVOICE] = {0};
        uint32_t m = 0;
        for (i = 0; i < 12u; i++)
            m |= 0u;
        for (b = 0; b < 3445u * 40u; b++) {
            run_blocks(1, 0);
            for (k = 0; k < NVOICE; k++) {
                if (vox[k].gate && vox[k].src == SRC_LOOP && !was[k]) {
                    uint32_t nn = vox[k].note;
                    ons++;
                    if (nn != n0 && nn != n4) {
                        other++;
                        octs += nn == n0 + 12u || nn == n0 - 12u || nn == n4 + 12u || nn == n4 - 12u;
                    }
                    if (!((lx_mask >> (nn % 12u)) & 1u))
                        off_scale++;
                }
                was[k] = vox[k].gate && vox[k].src == SRC_LOOP;
            }
        }
        (void)m;
        printf("vary: 40 times round (80 notes recorded): %u struck, %u at other pitches (%u octaves), %u off the scale\n",
               ons, other, octs, off_scale);
        if (ons < 90u || ons > 200u || other < 15u || !octs || off_scale)
            printf("FAIL vary: the effects are not as meant\n"), fail++;
    }
    {   /* its time: the loop's way through loop time, in 0.25 s windows over 60 s -- halts, slow and fast stretches */
        uint32_t w, lo = 0xFFFFFFFFu, hi = 0, nom = 345u, zero = 0;
        for (w = 0; w < 240u; w++) {
            int32_t p0 = loop[0].trk[0].pos, d;
            run_blocks(345, 0);
            d = loop[0].trk[0].pos - p0;
            if (d < 0)
                d += (int32_t)loop[0].trk[0].len;
            lo = (uint32_t)d < lo ? (uint32_t)d : lo;
            hi = (uint32_t)d > hi ? (uint32_t)d : hi;
            zero += d < 20;
        }
        printf("vary: the loop's pace over 60 s, 0.25 s at a time: %.2f .. %.2f of steady, %u windows near a halt\n",
               lo / (double)nom, hi / (double)nom, zero);
        if (hi < nom * 3u / 2u || lo > nom / 2u || !zero)
            printf("FAIL vary: the loop's pace is not modulated\n"), fail++;
    }
    if (ses_save(1) != SES_OK)
        printf("FAIL vary: not saved\n"), fail++;
    ev_post(EV_LOOP_MODE, 0, 2, 0);
    run_blocks(2, 0);
    ses_load_slot(1);
    run_blocks(2, 0);
    if (!loop[0].vary)
        printf("FAIL vary: a session does not keep it\n"), fail++;
    ev_post(EV_LOOP_CLEAR, 0, 0, 0);
    run_blocks(2, 0);
    if (loop[0].vary)
        printf("FAIL vary: emptying the loops does not end it\n"), fail++;
    printf("vary: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* BAYAREA: every kind, C3 held 1.5 s then let go 2 s -- it sounds within full scale, the gates die away, the
 * sustains hold while held; its cost; WAVs. Then through a track: sessions, a preset (the second record), the
 * clipboard */
static int cmd_bayarea(const char *dir)
{
    static ba_voice_t v;
    static int32_t rec[44100 * 4];
    uint32_t fail = 0, k, s, g;
    char path[512];
    wav_ch = 1;
    for (k = 0; k < BK_N; k++)
        for (s = 0; s < 2u; s++) {
            ba_design_t d;
            uint32_t b, i, n = 0;
            int32_t out[CTL], pk = 0;
            double held = 0, late = 0, tail = 0, ns;
            struct timespec t0, t1;
            ba_design(&d, (int32_t)k, 700u + s * 7919u + k * 31u, s ? PATH_EXP : PATH_AMBIENT, GEN_NOW);
            ba_measure(&d);
            ba_init(&v, 99u);
            ba_note_on(&v, &d, 48, 127, 1);
            clock_gettime(CLOCK_MONOTONIC, &t0);
            for (b = 0; b < 44100u * 7u / 2u / CTL; b++) {
                if (b == 2067u)
                    ba_note_off(&v, &d);
                if (!ba_render(&v, &d, out, CTL))
                    memset(out, 0, sizeof out);
                for (i = 0; i < CTL; i++) {
                    rec[n++] = out[i];
                    wav_put(out[i]);
                    pk = absi(out[i]) > pk ? absi(out[i]) : pk;
                }
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / (double)(n / CTL);
            for (i = 0; i < 8820u; i++)
                held += (double)rec[i] * rec[i];
            held = sqrt(held / 8820);
            for (i = 44100u; i < 66150u; i++)
                late += (double)rec[i] * rec[i];
            late = sqrt(late / 22050);
            for (i = 44100u * 3u; i < n; i++)
                tail += (double)rec[i] * rec[i];
            tail = sqrt(tail / (n - 44100u * 3u));
            snprintf(path, sizeof path, "%s/bayarea-%s-%s.wav", dir, BK_NAME[k], s ? "exp" : "amb");
            wav_write(path);
            printf("bayarea %-6s %s (%s): out x%.2f, first 0.2 s %6.1f dB, 1 .. 1.5 s %6.1f dB, peak %6.1f dB, 1.5 s after "
                   "release %6.1f dB, %.2f us a block\n", BK_NAME[k], s ? "exp" : "amb", d.asr ? "sustain" : "gate",
                   d.out / 4096.0, dbp(held), dbp(late), dbp(pk), dbp(tail), ns / 1000.0);
            if (held < 30.0 || pk >= 32767)
                printf("FAIL bayarea: %s does not sound, or clips\n", BK_NAME[k]), fail++;
            if (d.asr && late < held / 8.0 && held > 300)
                printf("FAIL bayarea: %s (sustaining) does not hold while held\n", BK_NAME[k]), fail++;
            if (tail > (d.asr ? late : held) / 8.0 && tail > 100.0)
                printf("FAIL bayarea: %s does not die away once let go\n", BK_NAME[k]), fail++;
        }
    {   /* through a track */
        int32_t pk = 0;
        uint32_t b, i, seed;
        grain_reset();
        memset(host_flash, 0xFF, sizeof host_flash);
        ses_scan(1);
        ui.send[0] = 0;
        level_pan_apply(0);
        press_btn(B_FX);
        for (g = 0; ui.engine[0] != ENG_BAY && g < 10u; g++) {
            host_enc[PANEL_ENC[EN_PRESET]] = 1;
            ui_input();
        }
        run_blocks(20, 0);
        if (ui.engine[0] != ENG_BAY || lay[0].engine != ENG_BAY)
            printf("FAIL bayarea: PRESETS does not reach BAYAREA\n"), fail++;
        press_btn(B_HOME);
        run_blocks(10, 0);
        for (i = 0; i < 3u; i++)
            press_key(i * 2u, 1);
        for (b = 0; b < 600u; b++) {
            run_blocks(1, 0);
            for (i = 0; i < 2u * CTL; i++)
                pk = absi(mix_out[i]) > pk ? absi(mix_out[i]) : pk;
        }
        for (i = 0; i < 3u; i++)
            press_key(i * 2u, 0);
        run_blocks(3000, 0);
        printf("bayarea: a chord on track 1 (%s): peak %.1f dB\n", sound_name(0, ENG_BAY), dbp(pk));
        if (pk < 300)
            printf("FAIL bayarea: a track on BAYAREA does not sound\n"), fail++;
        ui.mac[0][ENG_BAY][1] = 30;
        seed = ba_buf[0][ba_pub[0]].seed;
        if (ses_save(1) != SES_OK)
            printf("FAIL bayarea: not saved\n"), fail++;
        press_btn(B_HOME);
        run_blocks(10, 0);
        ses_load_slot(1);
        run_blocks(10, 0);
        if (ui.engine[0] != ENG_BAY || ba_buf[0][ba_pub[0]].seed != seed || ui.mac[0][ENG_BAY][1] != 30)
            printf("FAIL bayarea: a session does not keep it\n"), fail++;
        if (pre_save(0, ENG_BAY, 7) != SES_OK || pre_save(0, ENG_DRUID, 7) != SES_OK)
            printf("FAIL bayarea: the presets are not saved\n"), fail++;
        press_btn(B_HOME);
        run_blocks(10, 0);
        if (pre_load(0, ENG_BAY, 7) != SES_OK || ba_buf[0][ba_pub[0]].seed != seed ||
            pre_kind(ENG_BAY, 7) != ba_buf[0][ba_pub[0]].kind || pre_kind(ENG_DRUID, 7) < 0 || pre_kind(ENG_BAY, 8) >= 0)
            printf("FAIL bayarea: the preset does not give it back (or DRUID's is lost)\n"), fail++;
        clip_copy(0);
        clip_paste(3);
        if (ui.engine[3] != ENG_BAY || ba_buf[3][ba_pub[3]].seed != seed)
            printf("FAIL bayarea: the clipboard does not copy it\n"), fail++;
    }
    printf("bayarea: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

static int cmd_hive(const char *dir)
{
    static hv_voice_t v;
    static int32_t rec[44100 * 4];
    uint32_t fail = 0, k, s, g;
    char path[512];
    wav_ch = 1;
    for (k = 0; k < HK_N; k++)
        for (s = 0; s < 2u; s++) {
            hv_design_t d;
            uint32_t b, i, n = 0;
            int32_t out[CTL], pk = 0;
            double held = 0, late = 0, tail = 0, ns;
            struct timespec t0, t1;
            hv_design(&d, (int32_t)k, 600u + s * 7919u + k * 31u, s ? PATH_EXP : PATH_AMBIENT, GEN_NOW);
            hv_measure(&d);
            hv_init(&v, 99u);
            hv_note_on(&v, &d, 48, 127, 1);
            clock_gettime(CLOCK_MONOTONIC, &t0);
            for (b = 0; b < 44100u * 7u / 2u / CTL; b++) {
                if (b == 2067u)
                    hv_note_off(&v);
                if (!hv_render(&v, &d, out, CTL))
                    memset(out, 0, sizeof out);
                for (i = 0; i < CTL; i++) {
                    rec[n++] = out[i];
                    wav_put(out[i]);
                    pk = absi(out[i]) > pk ? absi(out[i]) : pk;
                }
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / (double)(n / CTL);
            for (i = 0; i < 8820u; i++)
                held += (double)rec[i] * rec[i];
            held = sqrt(held / 8820);
            for (i = 44100u; i < 66150u; i++)
                late += (double)rec[i] * rec[i];
            late = sqrt(late / 22050);
            for (i = 44100u * 3u; i < n; i++)
                tail += (double)rec[i] * rec[i];
            tail = sqrt(tail / (n - 44100u * 3u));
            snprintf(path, sizeof path, "%s/bayarea-%s-%s.wav", dir, HK_NAME[k], s ? "exp" : "amb");
            wav_write(path);
            printf("hive %-6s %s (%s): out x%.2f, first 0.2 s %6.1f dB, 1 .. 1.5 s %6.1f dB, peak %6.1f dB, 1.5 s after "
                   "release %6.1f dB, %.2f us a block\n", HK_NAME[k], s ? "exp" : "amb", d.sus > 0 ? "sustain" : "decay",
                   d.out / 4096.0, dbp(held), dbp(late), dbp(pk), dbp(tail), ns / 1000.0);
            if (held < 30.0 || pk >= 32767)
                printf("FAIL hive: %s does not sound, or clips\n", HK_NAME[k]), fail++;
            if (d.sus > Q15 / 4 && late < held / 8.0 && held > 300)
                printf("FAIL hive: %s (sustaining) does not hold while held\n", HK_NAME[k]), fail++;
            if (tail > (d.sus > 0 ? late : held) / (d.rel > 1500 ? 1.5 : 8.0) && tail > 100.0)   /* (long releases: dying) */
                printf("FAIL hive: %s does not die away once let go\n", HK_NAME[k]), fail++;
        }
    for (k = 0; k < HK_N; k++)                       /* many seeds of each kind: each sounds, none clips (C2 .. C4;
                                                      * higher, the track's limiter takes it) */
        for (s = 0; s < 24u; s++) {
            hv_design_t d;
            uint32_t b, i, quiet = 0;
            int32_t out[CTL], pk = 0;
            double e = 0;
            hv_design(&d, (int32_t)k, 31u + s * 104729u, s % 3u, GEN_NOW);
            hv_measure(&d);
            hv_init(&v, s);
            hv_note_on(&v, &d, 36 + (int32_t)(s % 3u) * 12, 127, 1);
            for (b = 0; b < 2067u; b++) {
                if (!hv_render(&v, &d, out, CTL))
                    memset(out, 0, sizeof out);
                for (i = 0; i < CTL; i++) {
                    pk = absi(out[i]) > pk ? absi(out[i]) : pk;
                    e += (double)out[i] * out[i];
                }
            }
            quiet = sqrt(e / (2067.0 * CTL)) < 30.0;
            if (quiet || pk >= 32767)
                printf("FAIL hive: %s seed %u %s\n", HK_NAME[k], s, quiet ? "silent" : "clips"), fail++;
        }
    {   /* through a track */
        int32_t pk = 0;
        uint32_t b, i, seed;
        grain_reset();
        memset(host_flash, 0xFF, sizeof host_flash);
        ses_scan(1);
        ui.send[0] = 0;
        level_pan_apply(0);
        press_btn(B_FX);
        for (g = 0; ui.engine[0] != ENG_HIVE && g < 10u; g++) {
            host_enc[PANEL_ENC[EN_PRESET]] = 1;
            ui_input();
        }
        run_blocks(20, 0);
        if (ui.engine[0] != ENG_HIVE || lay[0].engine != ENG_HIVE)
            printf("FAIL hive: PRESETS does not reach HIVE\n"), fail++;
        press_btn(B_HOME);
        run_blocks(10, 0);
        for (i = 0; i < 3u; i++)
            press_key(i * 2u, 1);
        for (b = 0; b < 600u; b++) {
            run_blocks(1, 0);
            for (i = 0; i < 2u * CTL; i++)
                pk = absi(mix_out[i]) > pk ? absi(mix_out[i]) : pk;
        }
        for (i = 0; i < 3u; i++)
            press_key(i * 2u, 0);
        run_blocks(3000, 0);
        printf("hive: a chord on track 1 (%s): peak %.1f dB\n", sound_name(0, ENG_HIVE), dbp(pk));
        if (pk < 300)
            printf("FAIL hive: a track on HIVE does not sound\n"), fail++;
        ui.mac[0][ENG_HIVE][1] = 30;
        seed = hv_buf[0][hv_pub[0]].seed;
        if (ses_save(1) != SES_OK)
            printf("FAIL hive: not saved\n"), fail++;
        press_btn(B_HOME);
        run_blocks(10, 0);
        ses_load_slot(1);
        run_blocks(10, 0);
        if (ui.engine[0] != ENG_HIVE || hv_buf[0][hv_pub[0]].seed != seed || ui.mac[0][ENG_HIVE][1] != 30)
            printf("FAIL hive: a session does not keep it\n"), fail++;
        if (pre_save(0, ENG_HIVE, 7) != SES_OK || pre_save(0, ENG_BAY, 7) != SES_OK)
            printf("FAIL hive: the presets are not saved\n"), fail++;
        press_btn(B_HOME);
        run_blocks(10, 0);
        if (pre_load(0, ENG_HIVE, 7) != SES_OK || hv_buf[0][hv_pub[0]].seed != seed ||
            pre_kind(ENG_HIVE, 7) != hv_buf[0][hv_pub[0]].kind || pre_kind(ENG_BAY, 7) < 0 || pre_kind(ENG_HIVE, 8) >= 0)
            printf("FAIL hive: the preset does not give it back (or BAYAREA's is lost)\n"), fail++;
        clip_copy(0);
        clip_paste(3);
        if (ui.engine[3] != ENG_HIVE || hv_buf[3][hv_pub[3]].seed != seed)
            printf("FAIL hive: the clipboard does not copy it\n"), fail++;
    }
    printf("hive: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* HIVE's variety: per kind, eight seeds at C3 held 2 s; for each, its brightness (zero crossings a second, as
 * octaves), its motion (how much its level and brightness change from 50 ms to 50 ms), its pitch's clarity (the
 * autocorrelation's best peak between 1.5 and 20 ms), its attack (the time to half its peak). Printed: the spread
 * of each over the seeds, and the mean distance between two seeds (each measure in its own unit) */
static int cmd_hivediv(void)
{
    static hv_voice_t v;
    static float rec[88200];
    uint32_t k, s, fail = 0;
    double tot = 0;
    for (k = 0; k < HK_N; k++) {
        double f[8][4], dist = 0, sd[4] = {0};
        uint32_t a, b, j, np = 0;
        for (s = 0; s < 8u; s++) {
            hv_design_t d;
            int32_t out[CTL];
            uint32_t i, n = 0, zc = 0, w;
            double pk = 0, mot = 0, best = 0, prev_e = -1, prev_z = -1;
            hv_design(&d, (int32_t)k, 1234u + s * 7919u, PATH_OPEN, GEN_NOW);
            hv_measure(&d);
            hv_init(&v, 5u + s);
            hv_note_on(&v, &d, 48, 127, 1);
            for (b = 0; b < 88200u / CTL; b++) {
                if (!hv_render(&v, &d, out, CTL))
                    memset(out, 0, sizeof out);
                for (i = 0; i < CTL; i++)
                    rec[n++] = (float)out[i];
            }
            for (i = 1; i < n; i++)
                zc += (rec[i] >= 0) != (rec[i - 1] >= 0);
            for (i = 0; i < n; i++)
                pk = fabs(rec[i]) > pk ? fabs(rec[i]) : pk;
            for (i = 0; i < n && fabs(rec[i]) < pk / 2; i++)
                ;
            f[s][3] = log2(1.0 + i / 44.1);              /* the attack, log2 ms */
            for (w = 44100u; w + 2205u <= n; w += 2205u) {  /* (the second half: the sound as it is held) */
                double e = 0;
                uint32_t z = 0;
                for (i = w; i < w + 2205u; i++) {
                    e += (double)rec[i] * rec[i];
                    z += i > w && (rec[i] >= 0) != (rec[i - 1] >= 0);
                }
                e = 10 * log10(e / 2205 + 1);
                if (prev_e >= 0)
                    mot += fabs(e - prev_e) + 3 * fabs(log2((z + 1.0) / (prev_z + 1.0)));
                prev_e = e, prev_z = z;
            }
            f[s][1] = mot / 19;
            {
                double e0 = 0;
                uint32_t lag;
                for (i = 44100u; i < 44100u + 8192u; i++)
                    e0 += (double)rec[i] * rec[i];
                for (lag = 66u; lag < 882u; lag++) {
                    double c = 0;
                    for (i = 44100u; i < 44100u + 8192u; i++)
                        c += (double)rec[i] * rec[i + lag];
                    best = c / (e0 + 1) > best ? c / (e0 + 1) : best;
                }
            }
            f[s][2] = 4 * best;
            f[s][0] = log2(zc / 2.0 + 1);
        }
        for (j = 0; j < 4u; j++) {
            double m = 0;
            for (s = 0; s < 8u; s++)
                m += f[s][j] / 8;
            for (s = 0; s < 8u; s++)
                sd[j] += (f[s][j] - m) * (f[s][j] - m) / 8;
            sd[j] = sqrt(sd[j]);
        }
        for (a = 0; a < 8u; a++)
            for (b = a + 1u; b < 8u; b++, np++) {
                double q = 0;
                for (j = 0; j < 4u; j++)
                    q += (f[a][j] - f[b][j]) * (f[a][j] - f[b][j]);
                dist += sqrt(q);
            }
        dist /= np;
        tot += dist;
        printf("hivediv %-8s spread: brightness %.2f oct, motion %.2f, pitch clarity %.2f, attack %.2f oct; "
               "mean distance %.2f\n", HK_NAME[k], sd[0], sd[1], sd[2], sd[3], dist);
    }
    printf("hivediv: mean distance over the kinds %.2f\n", tot / HK_N);
    return fail ? 1 : 0;
}

/* the two cores: a busy piece (six layers on six engines, chords, the delay and the reverb fed) rendered with CPU1
 * (host_job at the join) or without; run as "cores 2" and "cores 1", the two hashes must be the same */
#define host_jobs host_jobs_n
static int cmd_cores(int ncores)
{
    static const uint8_t ENG[NLAYER] = {ENG_FM, ENG_ANIMA, ENG_CAL, ENG_DRUID, ENG_BAY, ENG_HIVE};
    uint32_t l, b, i, h = 2166136261u, g;
    audio_worker_online = ncores > 1;
    layers_init();
    ui_init();
    sounds_init();
    master_q12 = 4096;
    for (l = 0; l < NLAYER; l++) {
        press_btn(LAYER_BTN[l]);
        for (g = 0; ui.engine[l] != ENG[l] && g < 10u; g++) {
            host_enc[PANEL_ENC[EN_PRESET]] = 1;
            ui_input();
        }
        ui.dsend[l] = 50;
        level_pan_apply(l);
    }
    for (b = 0; b < 44100u * 14u / CTL; b++) {
        if (b % (44100u * 2u / CTL) == 0u && b / (44100u * 2u / CTL) < NLAYER) {
            l = b / (44100u * 2u / CTL);
            press_btn(LAYER_BTN[l]);
            for (i = 0; i < 3u; i++)
                press_key(i * 2u + l, 1);
        }
        if (b == 44100u * 12u / CTL)
            for (l = 0; l < NLAYER; l++) {
                press_btn(LAYER_BTN[l]);
                for (i = 0; i < 3u; i++)
                    press_key(i * 2u + l, 0);
            }
        run_blocks(1, 0);
        for (i = 0; i < 2u * CTL; i++)
            h = (h ^ (uint32_t)mix_out[i]) * 16777619u;
    }
    for (l = 0, i = 0; l < NVOICE; l++)
        i += vox[l].sounding;
    printf("cores %d: hash %08x, CPU1 jobs %d, ui engines %u %u %u %u %u %u\n", ncores, h, host_jobs, ui.engine[0],
           ui.engine[1], ui.engine[2], ui.engine[3], ui.engine[4], ui.engine[5]);
    if (ncores > 1 && host_jobs < 1000)
        printf("FAIL cores: CPU1 was given no work\n");
    return ncores > 1 && host_jobs < 1000;
}

/* 0.51: GLOBAL SETUP (SHIFT + SAVE) -- its pages, a value set and kept across a restart; the MIDI in by channel and
 * port, a CC on a track, the notes sent out; the presets on SHIFT + ARP; SHIFT + PRESETS through the families; the
 * battery and the octave at the top right */
static void host_midi(uint32_t pkt)
{
    midi_in_q[mi_w % MQ] = pkt;
    mi_w++;
}
static int cmd_setup(void)
{
    uint32_t fail = 0, k, found;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    setup_load();
    press_phys(KEY_SHIFT, 1);                         /* SHIFT + SAVE held 0.8 s */
    host_press |= 1u << PANEL_BTN[B_SAVE];
    fm1_in.buttons |= 1u << PANEL_BTN[B_SAVE];
    ui_input();
    fm1_ms += 900u;
    ui_input();
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_SAVE]);
    ui_input();
    press_phys(KEY_SHIFT, 0);
    setup_poll();                                     /* (the main loop's pass: the page seen up) */
    ui_draw();
    ppm("build/screens/screen-30-setup.ppm");
    if (!ui.set_page)
        printf("FAIL setup: SHIFT + SAVE does not open GLOBAL SETUP\n"), fail++;
    press_btn(B_SAVE);                                /* MIDI */
    host_enc[PANEL_ENC[EN_PRESET]] = 3;               /* IN CHAN -> SEND */
    ui_input();
    press_btn(B_SAVE);                                /* SEND: NOTES */
    press_btn(B_SAVE);                                /* its value .. */
    host_enc[PANEL_ENC[EN_PRESET]] = 1;               /* .. ON */
    ui_input();
    ui_draw();
    ppm("build/screens/screen-31-setup-value.ppm");
    press_btn(B_SAVE);                                /* set */
    if (!mcfg.send_note)
        printf("FAIL setup: MIDI > SEND > NOTES was not set ON\n"), fail++;
    for (k = 0; k < 3u; k++) {                        /* back, back, out */
        press_phys(KEY_SHIFT, 1);
        press_btn(B_SAVE);
        press_phys(KEY_SHIFT, 0);
    }
    if (ui.set_page)
        printf("FAIL setup: SHIFT + SAVE does not go back and out\n"), fail++;
    setup_poll();
    mcfg.send_note = 0;
    ses_scan(1);                                      /* (a restart) */
    setup_load();
    if (!mcfg.send_note)
        printf("FAIL setup: the setting is not kept\n"), fail++;
    /* the MIDI in: channel 3 to track 3, channel 16 to the chosen track, CC 7 to a track's level, the TRS port off */
    press_btn(LAYER_BTN[1]);
    host_midi(0x09u | 0x92u << 8 | 60u << 16 | 100u << 24);
    host_midi(0x09u | 0x9Fu << 8 | 64u << 16 | 100u << 24);
    host_midi(0x0Bu | 0xB0u << 8 | 7u << 16 | 0u << 24);
    ui_input();
    run_blocks(10, 0);
    for (k = 0, found = 0; k < NVOICE; k++) {
        found |= (vox[k].gate && vox[k].layer == 2u && vox[k].note == 60u) ? 1u : 0u;
        found |= (vox[k].gate && vox[k].layer == 1u && vox[k].note == 64u) ? 2u : 0u;
    }
    for (k = 0; k < cal_rt[2].nheld; k++)             /* (track 3 starts on CALIGULA: its organism holds the note) */
        found |= cal_rt[2].note[k] == 60u ? 1u : 0u;
    if (found != 3u)
        printf("FAIL setup: the MIDI notes do not reach their tracks by channel (%u)\n", found), fail++;
    if (ui.level[0] != 0)
        printf("FAIL setup: CC 7 does not set track 1's level (%d)\n", ui.level[0]), fail++;
    host_midi(0x08u | 0x82u << 8 | 60u << 16);
    host_midi(0x08u | 0x8Fu << 8 | 64u << 16);
    host_midi(0x19u | 0x92u << 8 | 67u << 16 | 100u << 24);   /* (cable 1: a jack -- the SMK-37 has none in) */
    ui_input();
    run_blocks(10, 0);
    for (k = 0, found = 0; k < NVOICE; k++)
        found |= vox[k].gate && (vox[k].note == 60u || vox[k].note == 64u || vox[k].note == 67u);
    if (found)
        printf("FAIL setup: a note-off is lost, or a jack's note is heard\n"), fail++;
    /* the notes out (SEND NOTES on): a key on track 1, its note on and off on channel 1 */
    press_btn(LAYER_BTN[0]);
    host_mout_n = 0;
    press_key(0, 1);
    run_blocks(10, 0);
    press_key(0, 0);
    run_blocks(10, 0);
    for (k = 0, found = 0; k < host_mout_n && k < 256u; k++)
        found |= ((host_mout[k] >> 8) & 0xFFu) == 0x90u ? 1u : ((host_mout[k] >> 8) & 0xFFu) == 0x80u ? 2u : 0u;
    if (found != 3u)
        printf("FAIL setup: a key's note is not sent on and off (%u packets, %u)\n", host_mout_n, found), fail++;
    /* the presets: SHIFT + ARP */
    press_phys(KEY_SHIFT, 1);
    press_btn(B_ARP);
    press_phys(KEY_SHIFT, 0);
    if (!ui.pre_page || ui.sc_page)
        printf("FAIL setup: SHIFT + ARP does not open the presets\n"), fail++;
    press_phys(KEY_SHIFT, 1);
    press_btn(B_ARP);
    press_phys(KEY_SHIFT, 0);
    if (ui.pre_page)
        printf("FAIL setup: SHIFT + ARP again does not close them\n"), fail++;
    /* the presets: ARP held saves the track's sound into the slot chosen, ARP pressed loads it */
    press_phys(KEY_SHIFT, 1);
    press_btn(B_ARP);
    press_phys(KEY_SHIFT, 0);
    ui.pre_ix = 9;
    host_press |= 1u << PANEL_BTN[B_ARP];
    fm1_in.buttons |= 1u << PANEL_BTN[B_ARP];
    ui_input();
    fm1_ms += 900;
    ui_input();
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_ARP]);
    ui_input();
    if (pre_kind(ui.engine[0], 9) < 0 || !ui.pre_page)
        printf("FAIL setup: ARP held on the PRESETS page does not save into the slot\n"), fail++;
    press_btn(B_ARP);
    if (ui.pre_page || ui.sc_page)
        printf("FAIL setup: ARP pressed on the PRESETS page does not load the slot\n"), fail++;
    /* SHIFT + PRESETS: the family after, then (at the last) that one again */
    {
        int32_t k0 = cur_kind(0), k1, n = FF_N;
        press_phys(KEY_SHIFT, 1);
        host_enc[PANEL_ENC[EN_PRESET]] = 1;
        ui_input();
        press_phys(KEY_SHIFT, 0);
        run_blocks(40, 0);
        k1 = cur_kind(0);
        if (ui.engine[0] != ENG_FM || k1 != (k0 + 1 < n ? k0 + 1 : n - 1))
            printf("FAIL setup: SHIFT + PRESETS does not go to the next family (%d -> %d)\n", k0, k1), fail++;
        printf("setup: SHIFT + PRESETS: %s -> %s\n", FF_NAME[k0 % FF_N], FF_NAME[k1 % FF_N]);
    }
    /* the top right: the battery, the octave */
    batt_raw = 600;
    ui.oct[0] = 2;
    ui.force = 1;
    ui_draw();
    ppm("build/screens/screen-32-battery-octave.ppm");
    usb.config = 1;
    ui_draw();
    ppm("build/screens/screen-33-battery-usb.ppm");
    usb.config = 0;
    {   /* every row: its name and its widest value side by side, 8 px apart at least (no overlap) */
        uint32_t pi, r;
        for (pi = 0; pi < SET_NPART; pi++)
            for (r = 0; r < SET_PART[pi].n; r++) {
                const set_row_t *w = &SET_PART[pi].rows[r];
                int32_t v, wide = 0;
                char b[12];
                for (v = set_lo(w); v <= set_hi(w); v++) {
                    set_text(w, v, b);
                    if (text_w(&FONT_S, b) > wide)
                        wide = text_w(&FONT_S, b);
                }
                if (8 + text_w(&FONT_S, w->name) + 8 + wide > 232)
                    printf("FAIL setup: %s's row: the name and its value overlap (%d + %d px)\n", w->name,
                           text_w(&FONT_S, w->name), wide), fail++;
            }
    }
    {   /* AUDIO > USB > OUT: STEREO -> TRACKS, set and kept; a record from before AUDIO (format 2) loads STEREO */
        ses_head_t *hh = (ses_head_t *)ses_chunk;
        int at;
        setup_open();
        setup_preset(2);                              /* MIDI -> AUDIO */
        setup_press(0);                               /* its parts: USB */
        setup_press(0);                               /* its rows: OUT */
        setup_press(0);                               /* its value .. */
        setup_preset(1);                              /* .. TRACKS */
        fm1_ms += 2000u;                              /* (past any flash) */
        ui.force = 1;
        ui_draw();
        ppm("build/screens/screen-49-setup-audio.ppm");
        setup_press(0);                               /* set */
        if (set.lvl != 2u || strcmp(SET_PART[set.part].name, "USB") || mcfg.usb_aud != 1u)
            printf("FAIL setup: AUDIO > USB > OUT was not set to TRACKS (%u)\n", mcfg.usb_aud), fail++;
        setup_poll();                                 /* (the main loop's pass: the page seen up) */
        ui.set_page = 0;
        setup_poll();                                 /* (left: written) */
        mcfg.usb_aud = 0;
        ses_scan(1);
        setup_load();
        if (mcfg.usb_aud != 1u)
            printf("FAIL setup: TRACKS is not kept\n"), fail++;
        at = ses_find(SET_NUM);                       /* the record rewritten as format 2 wrote it: no AUDIO */
        ses_flash_read(SES_LO + ses.sect[at] * SES_SECT, ses_chunk, SET_LEN);
        hh->format = 2u;
        hh->len = SET_LEN2;
        hh->seq = ++ses.seq;
        hh->body_crc = ses_crc(ses_chunk + 32u, SET_LEN2 - 32u, 0);
        hh->head_crc = ses_crc(ses_chunk, 30u, 0);
        ses_write_chunk(SET_NUM, SET_LEN2);
        mcfg.usb_aud = 1;
        ses_scan(1);
        setup_load();
        if (mcfg.usb_aud != 0u || !mcfg.send_note)
            printf("FAIL setup: a record from before AUDIO does not load as it was, STEREO (%u)\n", mcfg.usb_aud), fail++;
    }
    {   /* AUDIO > BLUETOOTH > POWER: ON, written at once and kept (from the next start: here no stack, no extra rows);
         * a record from before BLUETOOTH (format 3) loads it OFF, with no devices */
        ses_head_t *hh = (ses_head_t *)ses_chunk;
        int at;
        setup_open();
        setup_preset(2);                              /* MIDI -> AUDIO */
        setup_press(0);                               /* its parts: USB .. */
        setup_preset(1);                              /* .. BLUETOOTH */
        setup_press(0);                               /* its rows: POWER */
        if (set.lvl != 2u || strcmp(SET_PART[set.part].name, "BLUETOOTH") || set_nrows(set.part) != 1u)
            printf("FAIL setup: AUDIO > BLUETOOTH is not the part with POWER alone\n"), fail++;
        setup_press(0);                               /* its value .. */
        setup_preset(1);                              /* .. ON */
        fm1_ms += 2000u;
        ui.force = 1;
        ui_draw();
        ppm("build/screens/screen-50-setup-bluetooth.ppm");
        setup_press(0);                               /* set: written at once */
        mcfg.bt = 0;
        ses_scan(1);
        setup_load();
        if (mcfg.bt != 1u)
            printf("FAIL setup: BLUETOOTH ON is not kept\n"), fail++;
        at = ses_find(SET_NUM);
        ses_flash_read(SES_LO + ses.sect[at] * SES_SECT, ses_chunk, SET_LEN);
        if (((ses_head_t *)ses_chunk)->format != 4u)
            printf("FAIL setup: the record is not format 4\n"), fail++;
        hh->format = 3u;                              /* as format 3 wrote it: no BLUETOOTH */
        hh->len = SET_LEN3;
        hh->seq = ++ses.seq;
        hh->body_crc = ses_crc(ses_chunk + 32u, SET_LEN3 - 32u, 0);
        hh->head_crc = ses_crc(ses_chunk, 30u, 0);
        ses_write_chunk(SET_NUM, SET_LEN3);
        mcfg.bt = 1;
        mcfg.bt_nmem = 3;
        ses_scan(1);
        setup_load();
        if (mcfg.bt != 0u || mcfg.bt_nmem != 0u || mcfg.usb_aud != 0u)
            printf("FAIL setup: a record from before BLUETOOTH does not load OFF (%u %u)\n", mcfg.bt, mcfg.bt_nmem), fail++;
        ui.set_page = 0;
        setup_poll();
    }
    printf("setup: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* 0.53: the modulation matrix -- SEQ's third page; an LFO on the filter moving it while a note holds; kept by a
 * session and a copy; HOME's draws: often on FM's drones, never on ANIMA's or CALIGULA's */
static int cmd_mod(const char *dir)
{
    uint32_t fail = 0, b, k, n;
    int32_t lo = 0, hi = 0;
    char path[512];
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    press_btn(B_FX);
    for (k = 0; k < 3u; k++)
        press_btn(B_SEQ);                             /* DELAY, REVERB, MOD */
    if (!ui.mod_page)
        printf("FAIL mod: the third SEQ is not the MOD page\n"), fail++;
    host_enc[PANEL_ENC[EN_K2]] = 70;                  /* LFO 1: RATE 70 (~2 Hz) */
    ui_input();
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-38-mod-lfo.ppm", dir);
    ppm(path);
    host_enc[PANEL_ENC[EN_PRESET]] = 2;               /* MOD A */
    ui_input();
    host_enc[PANEL_ENC[EN_K1]] = 1;                   /* SOURCE LFO 1 */
    host_enc[PANEL_ENC[EN_K2]] = MD_FLT;              /* DEST FILTER */
    host_enc[PANEL_ENC[EN_K3]] = 30;                  /* AMOUNT +60 */
    ui_input();
    if (lay_mod[0].lfo[0].rate != 70u || lay_mod[0].s[0].src != MSRC_L1 || lay_mod[0].s[0].dst != MD_FLT ||
        lay_mod[0].s[0].amt != 60)
        printf("FAIL mod: the knobs do not set the LFO and the slot (%u %u %u %d)\n", lay_mod[0].lfo[0].rate,
               lay_mod[0].s[0].src, lay_mod[0].s[0].dst, lay_mod[0].s[0].amt), fail++;
    press_key(0, 1);
    for (b = 0; b < 2000u; b++) {
        run_blocks(1, 0);
        if (mst[0].off[MD_FLT] < lo)
            lo = mst[0].off[MD_FLT];
        if (mst[0].off[MD_FLT] > hi)
            hi = mst[0].off[MD_FLT];
        if (b == 1000u) {
            ui.force = 1;
            ui_draw();
            snprintf(path, sizeof path, "%s/screen-39-mod-slot.ppm", dir);
            ppm(path);
        }
    }
    press_key(0, 0);
    printf("mod: LFO 1 at RATE 70 on the filter, +60: the offset swings %d .. %d (of +-%d)\n", lo, hi, FLT_MAX);
    if (lo > -30 || hi < 30)
        printf("FAIL mod: the LFO does not swing the filter\n"), fail++;
    if (ses_save(1) != SES_OK)
        printf("FAIL mod: not saved\n"), fail++;
    memset(lay_mod, 0, sizeof lay_mod);
    ses_load_slot(1);
    if (lay_mod[0].s[0].dst != MD_FLT || lay_mod[0].s[0].amt != 60 || lay_mod[0].lfo[0].rate != 70u)
        printf("FAIL mod: a session does not keep it\n"), fail++;
    clip_copy(0);
    clip_paste(3);
    if (memcmp(&lay_mod[3], &lay_mod[0], sizeof lay_mod[0]))
        printf("FAIL mod: a copy does not take it\n"), fail++;
    {   /* HOME's draws, by engine and family */
        static const struct { uint32_t e, kind; const char *name; } C[] = {
            {ENG_FM, 1, "FM DRONE"}, {ENG_FM, 3, "FM IMPACT"}, {ENG_HIVE, HK_PAD, "HIVE PAD"}, {ENG_HIVE, HK_STAB, "HIVE STAB"},
            {ENG_BAY, 5, "BAYAREA DRONE"}, {ENG_DRUID, 6, "DRUID DRONE"}, {ENG_ANIMA, 0, "ANIMA"}, {ENG_CAL, 0, "CALIGULA"}};
        uint32_t c;
        for (c = 0; c < NELEM(C); c++) {
            for (n = 0, k = 0; k < 200u; k++) {
                mod_draw(5, C[c].e, C[c].kind, 1000u + k * 7919u, PATH_OPEN);
                n += mod_on(5);
            }
            printf("mod: HOME on %-14s: %3u of 200 with a modulation\n", C[c].name, n);
            if ((C[c].e == ENG_ANIMA || C[c].e == ENG_CAL) ? n != 0u : C[c].kind == 1u && C[c].e == ENG_FM && n < 120u)
                printf("FAIL mod: %s's draws\n", C[c].name), fail++;
        }
    }
    {   /* SHIFT + SEQ: thrown anew -- two to four slots, every value in its range, the destinations of all sorts */
        mod_t before = lay_mod[0];
        uint32_t seen = 0, bad = 0, i;
        press_btn(B_FX);
        press_phys(KEY_SHIFT, 1);
        press_btn(B_SEQ);
        press_phys(KEY_SHIFT, 0);
        if (!memcmp(&before, &lay_mod[0], sizeof before) || !mod_on(0) || ui.rv_page || ui.mod_page)
            printf("FAIL mod: SHIFT + SEQ does not throw track 1's modulation anew (or opens a page)\n"), fail++;
        for (k = 0; k < 300u; k++) {
            mod_random(5, 77u + k * 2654435761u);
            for (i = 0, n = 0; i < NMSLOT; i++)
                if (lay_mod[5].s[i].src) {
                    n++;
                    seen |= 1u << lay_mod[5].s[i].dst;
                }
            bad += n < 2u;
            memcpy(&before, &lay_mod[5], sizeof before);
            mod_check();
            bad += memcmp(&before, &lay_mod[5], sizeof before) != 0;
        }
        printf("mod: SHIFT + SEQ, 300 throws: %u destinations of %u seen, %u bad\n", (unsigned)__builtin_popcount(seen), MD_N, bad);
        if (bad || __builtin_popcount(seen) < (int)MD_N)
            printf("FAIL mod: the throws\n"), fail++;
    }
    printf("mod: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* BRICKLAYER: SHIFT + the envelope key (the key blinks; the track's envelope left as it is); REC its entry (lit,
 * the looper untouched); notes added, spread evenly over LENGTH, played; SHIFT + a key, SHIFT + REC, REC held:
 * notes out; the loops' transposition moving them; the page down and up by holding the key, a short press still
 * the ENVELOPE page; harmony adding notes; instability unsteadying the pace; sessions; the clipboard */
static uint32_t bl_count(uint32_t ms, uint32_t *distinct)   /* loop-free notes struck on track 1 in ms */
{
    uint32_t t0 = fm1_ms, ons = 0, k, seen[128] = {0};
    uint8_t was[NVOICE] = {0};
    *distinct = 0;
    while ((uint32_t)(fm1_ms - t0) < ms) {
        run_blocks(7, 0);
        ui_input();
        for (k = 0; k < NVOICE; k++) {
            if (vox[k].gate && vox[k].layer == 0u && !was[k]) {
                ons++;
                if (!seen[vox[k].note & 127u]++)
                    (*distinct)++;
            }
            was[k] = vox[k].gate && vox[k].layer == 0u;
        }
    }
    return ons;
}
static int cmd_bricks(const char *dir)
{
    uint32_t fail = 0, i, k, hits = 0, d, ons, ons2;
    char path[512];
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    press_btn(B_FX);
    ui.env_on[0][ui.engine[0]] = 1;
    lm_key(KEY_BRICKS);
    if (!bl.on[0] || !ui.bl_page || !ui.env_on[0][ui.engine[0]] || ui.env_page)
        printf("FAIL bricks: BRICKLAYER's button does not start it (or touches the envelope)\n"), fail++;
    ui_leds();
    if (!key_on(KEY_BRICKS))
        printf("FAIL bricks: BRICKLAYER's button is not lit while it is on\n"), fail++;
    if (bl.run[0])
        printf("FAIL bricks: it runs before PLAY\n"), fail++;
    press_btn(B_PLAY);
    if (!bl.run[0])
        printf("FAIL bricks: PLAY does not start it\n"), fail++;
    press_btn(B_REC);                                 /* entry on */
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_REC]);
    ui_input();
    ui_leds();
    if (!bl.rec[0] || loop[0].rec != LR_IDLE || !host_led[PANEL_BTN[B_REC]])
        printf("FAIL bricks: REC is not its entry (or not lit, or the looper armed)\n"), fail++;
    for (i = 0; i < 3u; i++) {
        press_key(i * 2u, 1);
        run_blocks(50, 0);
        press_key(i * 2u, 0);
        run_blocks(20, 0);
    }
    if (bl.n[0] != 3u || bl.len[0] != 3u || bl_pitch(0, 1, 0) != scale_note(2, oct_eff(0)))
        printf("FAIL bricks: the keys are not added (%u notes, %u steps)\n", bl.n[0], bl.len[0]), fail++;
    host_enc[PANEL_ENC[EN_K1]] = 5;                   /* eight steps: three notes spread over them */
    ui_input();
    for (i = 0; i < 8u; i++)
        hits += bl_note_at(0, i) >= 0;
    if (bl.len[0] != 8u || hits != 3u || (bl_note_at(0, 0) >= 0 && bl_note_at(0, 1) >= 0))
        printf("FAIL bricks: LENGTH does not spread the notes (%u of %u)\n", hits, bl.len[0]), fail++;
    ons = bl_count(4000, &d);
    printf("bricks: 3 notes in 8 steps, rate 50 (%u ms a step), 4 s: %u struck, %u pitches\n", bl_step_ms(0), ons, d);
    if (ons < 4u || d != 3u)
        printf("FAIL bricks: it does not play its notes\n"), fail++;
    {   /* the loops' transposition moves them, a step of the scale */
        uint32_t before = bl_pitch(0, 0, 0);
        host_press |= 1u << PANEL_BTN[LAYER_BTN[0]];
        fm1_in.buttons |= 1u << PANEL_BTN[LAYER_BTN[0]];
        press_phys(KEY_SHIFT, 1);
        press_btn(B_OCTUP);
        press_phys(KEY_SHIFT, 0);
        fm1_in.buttons &= ~(1u << PANEL_BTN[LAYER_BTN[0]]);
        ui_input();
        if (bl_pitch(0, 0, 0) != scale_note(1, oct_eff(0)) || bl_pitch(0, 0, 0) == before)
            printf("FAIL bricks: the track's transposition does not move them\n"), fail++;
        ui.lxt[0] = 0;
        lx_post();
        ui.bl_page = 1;                               /* (the track's button put the page down: up again) */
    }
    host_enc[PANEL_ENC[EN_K3]] = 50;                  /* harmony 100: more notes than steps */
    ui_input();
    ons2 = bl_count(4000, &d);
    printf("bricks: harmony 100, 4 s: %u struck, %u pitches\n", ons2, d);
    if (ons2 < ons + ons / 2u || d < 4u)
        printf("FAIL bricks: HARMONY adds no notes\n"), fail++;
    host_enc[PANEL_ENC[EN_K3]] = -50;
    host_enc[PANEL_ENC[EN_DIST]] = 50;                  /* instability 100 */
    ui_input();
    {
        uint32_t w, lo = 0xFFFFFFFFu, hi = 0, dd;
        for (w = 0; w < 16u; w++) {
            uint32_t n = bl_count(1000, &dd);
            lo = n < lo ? n : lo;
            hi = n > hi ? n : hi;
        }
        printf("bricks: variation 100: notes a second from %u to %u\n", lo, hi);
        if (hi < lo + 3u)
            printf("FAIL bricks: VARIATION does not unsteady it\n"), fail++;
    }
    {   /* its page: the loop keys its own -- backwards, half speed, at random; the looper untouched; lit */
        uint32_t seq[6], j, back = 1, ms0 = bl_step_ms(0);
        host_enc[PANEL_ENC[PAGE_K[3]]] = -50;             /* (steady, to follow its steps) */
        ui_input();
        lm_key(KEY_REV);
        ui_leds();
        if (bl.dir[0] != LD_REV || loop[0].dmode != LD_FWD || !key_on(KEY_REV))
            printf("FAIL bricks: REVERSE on its page is not its own (or not lit)\n"), fail++;
        for (j = 0; j < 6u; j++) {
            uint8_t was = bl.last[0];
            uint32_t g = 0;
            while (bl.last[0] == was && g++ < 400u) {
                run_blocks(7, 0);
                ui_input();
            }
            seq[j] = bl.last[0];
        }
        for (j = 1; j < 6u; j++)
            back &= seq[j] == (seq[j - 1] + 7u) % 8u;
        if (!back)
            printf("FAIL bricks: REVERSE does not play it backwards (%u %u %u)\n", seq[0], seq[1], seq[2]), fail++;
        lm_key(KEY_HALF);
        {
            uint32_t t0, t1;
            uint8_t was = bl.last[0];
            while (bl.last[0] == was) {
                run_blocks(1, 0);
                ui_input();
            }
            t0 = fm1_ms;
            was = bl.last[0];
            while (bl.last[0] == was) {
                run_blocks(1, 0);
                ui_input();
            }
            t1 = fm1_ms;
            if (bl.spd[0] != LS_HALF || (t1 - t0) < ms0 * 3u / 2u || loop[0].rate != LS_NORMAL)
                printf("FAIL bricks: HALF SPEED is not its own (%u ms a step)\n", t1 - t0), fail++;
        }
        lm_key(KEY_HALF);
        lm_key(KEY_RAND);
        if (bl.dir[0] != LD_RAND)
            printf("FAIL bricks: RANDOM is not its own\n"), fail++;
        lm_key(KEY_RAND);                             /* (forwards again) */
        if (bl.dir[0] != LD_FWD)
            printf("FAIL bricks: RANDOM again is not forwards\n"), fail++;
        host_enc[PANEL_ENC[PAGE_K[3]]] = 50;
        ui_input();
    }
    {   /* VARIATION: the notes' levels spread */
        uint32_t t0 = fm1_ms, k, lo = 127, hi = 0;
        while ((uint32_t)(fm1_ms - t0) < 6000u) {
            run_blocks(7, 0);
            ui_input();
            for (k = 0; k < NVOICE; k++)
                if (vox[k].gate && vox[k].layer == 0u) {
                    lo = vox[k].vel < lo ? vox[k].vel : lo;
                    hi = vox[k].vel > hi ? vox[k].vel : hi;
                }
        }
        printf("bricks: variation 100: levels %u .. %u\n", lo, hi);
        if (hi < lo + 30u)
            printf("FAIL bricks: VARIATION does not spread the levels\n"), fail++;
    }
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-41-bricklayer.ppm", dir);
    ppm(path);
    press_phys(KEY_SHIFT, 1);                         /* SHIFT + key 2 (entry still on): out */
    press_key(2, 1);
    press_key(2, 0);
    press_phys(KEY_SHIFT, 0);
    if (bl.n[0] != 2u)
        printf("FAIL bricks: SHIFT + a key does not take it out (%u)\n", bl.n[0]), fail++;
    if (ses_save(1) != SES_OK)
        printf("FAIL bricks: not saved\n"), fail++;
    press_phys(KEY_SHIFT, 1);                         /* SHIFT + REC: the last out */
    press_btn(B_REC);
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_REC]);
    ui_input();
    press_phys(KEY_SHIFT, 0);
    if (bl.n[0] != 1u || loop[0].vary)
        printf("FAIL bricks: SHIFT + REC does not take out the last (or sets VARY)\n"), fail++;
    fm1_in.buttons |= 1u << PANEL_BTN[B_REC];        /* REC held 1 s: emptied */
    press_btn(B_REC);
    for (i = 0; i < 80u; i++) {
        run_blocks(20, 0);
        ui_input();
    }
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_REC]);
    ui_input();
    if (bl.n[0] || !bl.rec[0])
        printf("FAIL bricks: REC held does not empty it (or turns entry off)\n"), fail++;
    for (k = 0; k < 2u; k++) {                       /* the button held: its options on the pads; held again, off them */
        press_phys(KEY_BRICKS, 1);
        for (i = 0; i < 60u; i++) {
            run_blocks(20, 0);
            ui_input();
        }
        press_phys(KEY_BRICKS, 0);
        if (ui.pad_page != (k ? PP_NONE : PP_BRICKS) || !bl.on[0])
            printf("FAIL bricks: holding the button does not %s its pads (%u)\n", k ? "free" : "show", ui.pad_page), fail++;
    }
    ui.bl_page = 0;                                   /* (another view: the knobs the track's) */
    host_enc[PANEL_ENC[EN_K1]] = 2;
    ui_input();
    if (ui.env_page || !bl.on[0] || ui.flt[0] != 4)
        printf("FAIL bricks: off its page, K3 is not the filter\n"), fail++;
    lm_key(KEY_ENV);                                  /* a short press: the ENVELOPE page */
    if (!ui.env_page)
        printf("FAIL bricks: a short press is not the ENVELOPE page\n"), fail++;
    lm_key(KEY_ENV);
    lm_key(KEY_BALLS);                                /* one sequencer a track: BALLSY refused while it runs */
    if (bb.on[0] || !bl.on[0] || strcmp(ui.msg, "NOT ALLOWED"))
        printf("FAIL bricks: BALLSY starts beside it\n"), fail++;
    if (ui.bl_page || ui.bb_page)                     /* PLAY: the sequencer's on its page (blinking), else the looper's */
        printf("FAIL bricks: its page is up\n"), fail++;
    press_btn(B_PLAY);                                /* off its page, playing: PLAY stops it (not the looper) */
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_PLAY]);
    ui_input();
    if (bl.run[0] || loop[0].play)
        printf("FAIL bricks: PLAY off its page does not stop it while it plays\n"), fail++;
    ui.bl_page = 1;
    press_btn(B_PLAY);                                /* on its page: started again */
    if (!bl.run[0])
        printf("FAIL bricks: PLAY on its page does not start it\n"), fail++;
    {
        int a1, a2;
        ui_leds();
        a1 = host_led[PANEL_BTN[B_PLAY]];
        fm1_ms += 250;
        ui_leds();
        a2 = host_led[PANEL_BTN[B_PLAY]];
        if (a1 == a2)
            printf("FAIL bricks: PLAY does not blink on its page while it plays\n"), fail++;
    }
    press_btn(B_PLAY);
    if (bl.run[0] || strcmp(ui.msg, "STOP"))
        printf("FAIL bricks: PLAY on its page does not stop it\n"), fail++;
    press_btn(B_PLAY);
    if (!bl.run[0])
        printf("FAIL bricks: PLAY on its page does not start it again\n"), fail++;
    ui.bl_page = 0;
    press_phys(KEY_SHIFT, 1);                         /* SHIFT + PLAY: every sequencer and loop stops, then starts */
    press_btn(B_PLAY);
    press_phys(KEY_SHIFT, 0);
    if (bl.run[0] || strcmp(ui.msg, "ALL STOPPED"))
        printf("FAIL bricks: SHIFT + PLAY does not stop it\n"), fail++;
    press_phys(KEY_SHIFT, 1);
    press_btn(B_PLAY);
    press_phys(KEY_SHIFT, 0);
    if (!bl.run[0] || strcmp(ui.msg, "ALL PLAYING"))
        printf("FAIL bricks: SHIFT + PLAY does not start it\n"), fail++;
    {   /* the looper beside it, its page down: a loop recorded, playing; PLAY blinks (BRICKLAYER plays) */
        int a1, a2;
        bl_add(0, 2, 0);                              /* (two notes for it to play meanwhile) */
        bl_add(0, 4, 0);
        press_btn(B_REC);
        fm1_in.buttons &= ~(1u << PANEL_BTN[B_REC]);
        ui_input();
        run_blocks(4, 0);
        press_key(0, 1);
        for (i = 0; i < 40u; i++) {                   /* (1.5 s: BRICKLAYER plays meanwhile) */
            run_blocks(50, 0);
            ui_input();
        }
        press_key(0, 0);
        run_blocks(40, 0);
        press_btn(B_REC);
        fm1_in.buttons &= ~(1u << PANEL_BTN[B_REC]);
        ui_input();
        run_blocks(4, 0);
        if (!loop[0].ntrk || !loop[0].play || !bl.run[0])
            printf("FAIL bricks: the looper does not record and play beside it (%u loops)\n", loop[0].ntrk), fail++;
        if (loop[0].nev != 2u)                        /* (the key's note, on and off: none of BRICKLAYER's) */
            printf("FAIL bricks: the looper records BRICKLAYER's notes (%u events, not the key's 2)\n", loop[0].nev), fail++;
        ui_leds();
        a1 = host_led[PANEL_BTN[B_PLAY]];
        fm1_ms += 250;
        ui_leds();
        a2 = host_led[PANEL_BTN[B_PLAY]];
        if (a1 == a2)                                 /* (a sequencer playing: PLAY blinks for it, anywhere) */
            printf("FAIL bricks: PLAY does not blink for BRICKLAYER, loops playing beside it\n"), fail++;
        ev_post(EV_LOOP_CLEAR, 0, 0, 0);
        run_blocks(4, 0);
    }
    ses_load_slot(1);
    if (!bl.on[0] || !bl.run[0] || bl.n[0] != 2u || bl.len[0] != 8u || bl.unst[0] != 100)
        printf("FAIL bricks: a session does not keep it (%u %u)\n", bl.n[0], bl.len[0]), fail++;
    clip_copy(0);
    clip_paste(2);
    if (!bl.on[2] || bl.n[2] != 2u || bl.w[2][1] != bl.w[0][1])
        printf("FAIL bricks: the clipboard does not copy it\n"), fail++;
    printf("bricks: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* backup.c: the host's side of it -- sessions and a preset listed, read whole, the flash wiped (another firmware),
 * written back, the store scanned again (a restart): the same records, sessions loading as they were; a record
 * with a bad body refused */
static uint8_t bkr[600];
static uint32_t bkr_n;
static int bk_serving;                            /* (bkserve: the replies to stdout, as hex) */
static int bk_wire(const uint8_t *p, uint32_t n)
{
    uint32_t i, acc = 0, nb = 0;
    if (bk_serving) {
        for (i = 0; i < n; i++)
            printf("%02x", p[i]);
        printf("\n");
        fflush(stdout);
    }
    bkr_n = 0;
    for (i = 1; i + 1u < n; i++) {                   /* (unpacked as the page will) */
        acc |= (uint32_t)(p[i] & 0x7Fu) << nb;
        nb += 7u;
        while (nb >= 8u) {
            bkr[bkr_n++] = (uint8_t)acc;
            acc >>= 8;
            nb -= 8u;
        }
    }
    return 0;
}
static uint32_t bk_done_n;
static void bk_done(uint32_t num) { (void)num; bk_done_n++; }
static void bk_ask(uint32_t cmd, const uint8_t *b, uint32_t n)
{
    static uint8_t m[600];
    uint32_t i, sm = 0;
    m[0] = 0, m[1] = 0x59, m[2] = (uint8_t)cmd, m[3] = (uint8_t)n, m[4] = (uint8_t)(n >> 8), m[5] = 0;
    for (i = 0; i < n; i++)
        sm += (m[6 + i] = b[i]);
    m[6 + n] = (uint8_t)~sm;
    bk_handle(m, 7u + n);
}
static int bk_put(uint32_t num, const uint8_t *rec, uint32_t len)   /* a record written back: the last status */
{
    uint8_t q[8 + 256];
    uint32_t off;
    q[0] = (uint8_t)num, q[1] = (uint8_t)(num >> 8);
    bk_wr32(q + 2, len);
    bk_ask(0x52, q, 6);
    if (bkr[6])
        return bkr[6];
    for (off = 0; off < len; off += 256u) {
        uint32_t c = len - off < 256u ? len - off : 256u;
        bk_wr32(q, off);
        memcpy(q + 4, rec + off, c);
        bk_ask(0x53, q, 4 + c);
        if (bkr[6])
            return bkr[6];
    }
    bk_ask(0x54, q, 0);
    return bkr[6];
}
/* the looper keeps each note's velocity: two notes recorded, soft and hard, played back as they were struck (to the
 * loop's 16 steps) */
static int cmd_loopvel(void)
{
    uint32_t fail = 0, k, b, seen_soft = 0, seen_hard = 0;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    press_btn(B_REC);                                 /* armed: the first note starts it */
    fm1_in.key_vel[0] = 40;
    press_phys(0, 1);
    run_blocks(200, 0);
    press_phys(0, 0);
    run_blocks(100, 0);
    fm1_in.key_vel[4] = 120;
    press_phys(4, 1);
    run_blocks(200, 0);
    press_phys(4, 0);
    run_blocks(100, 0);
    press_btn(B_REC);                                 /* the loop closed: it plays */
    run_blocks(20, 0);
    if (loop[0].ntrk != 1u)
        printf("FAIL loopvel: no loop recorded (%u)\n", loop[0].ntrk), fail++;
    for (b = 0; b < 1400u; b++) {                     /* (round it twice: its notes struck by the looper) */
        run_blocks(1, 0);
        for (k = 0; k < NVOICE; k++)
            if (vox[k].gate && vox[k].vel) {
                seen_soft |= vox[k].vel == LE_VEL(LE_CODE(40u));
                seen_hard |= vox[k].vel == LE_VEL(LE_CODE(120u));
            }
    }
    if (!seen_soft || !seen_hard)
        printf("FAIL loopvel: the loop does not play its notes as struck (soft %u, hard %u)\n", seen_soft, seen_hard), fail++;
    fm1_in.key_vel[0] = fm1_in.key_vel[4] = 0;
    printf("loopvel: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* LOOP (the second button of the top row) puts the loops' direction and speed on the bottom row of pads: pad 9 .. 11
 * REVERSE PENDULUM RANDOM, 15 HALF, 16 DOUBLE; the lit one again: forward / normal; direction and speed together */
static int cmd_looppads(void)
{
    uint32_t fail = 0;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    host_press |= 1u << BTN_LOOP;                    /* LOOP: its pads */
    ui_input();
    if (ui.pad_page != PP_LOOP)
        printf("FAIL looppads: LOOP does not put its options on the pads (%u)\n", ui.pad_page), fail++;
    ch_pad(0);
    if (loop[0].dmode != LD_REV)
        printf("FAIL looppads: pad 9 is not REVERSE (%u)\n", loop[0].dmode), fail++;
    ch_pad(7);
    if (loop[0].rate != LS_DOUBLE || loop[0].dmode != LD_REV)
        printf("FAIL looppads: pad 16 is not DOUBLE, with REVERSE kept (%u %u)\n", loop[0].rate, loop[0].dmode), fail++;
    ch_pad(1);
    ch_pad(6);
    if (loop[0].dmode != LD_PEND || loop[0].rate != LS_HALF)
        printf("FAIL looppads: pads 10 and 15 are not PENDULUM at HALF (%u %u)\n", loop[0].dmode, loop[0].rate), fail++;
    ch_pad(1);
    ch_pad(6);
    if (loop[0].dmode != LD_FWD || loop[0].rate != LS_NORMAL)
        printf("FAIL looppads: the lit pads again are not forward, normal (%u %u)\n", loop[0].dmode, loop[0].rate), fail++;
    ch_pad(2);
    if (loop[0].dmode != LD_RAND)
        printf("FAIL looppads: pad 11 is not RANDOM (%u)\n", loop[0].dmode), fail++;
    ch_pad(3);                                       /* pads 12 .. 14: STUTTER, CLIMB DOWN, CLIMB UP, each on or off */
    ch_pad(5);
    if (lfx[0] != (LF_STUTTER | LF_CUP))
        printf("FAIL looppads: pads 12 and 14 are not STUTTER and CLIMB UP (%x)\n", lfx[0]), fail++;
    ch_pad(4);                                       /* CLIMB DOWN: CLIMB UP off */
    if (lfx[0] != (LF_STUTTER | LF_CDOWN))
        printf("FAIL looppads: CLIMB DOWN does not take CLIMB UP's place (%x)\n", lfx[0]), fail++;
    ch_pad(4);
    ch_pad(3);
    if (lfx[0] || lclimb[0])
        printf("FAIL looppads: STUTTER and CLIMB do not go off (%x, %d)\n", lfx[0], lclimb[0]), fail++;
    ui.scale = 0;
    ui.root = 0;
    lx_post();
    run_blocks(2, 0);
    ch_pad(2);                                       /* (RANDOM again: forward) */
    rec_loop(B_FX, 0, 200);
    {   /* CLIMB UP, then DOWN: a loop of one note, each pass a step higher, then lower */
        uint32_t b, k, d, seen[8], ns, last;
        for (d = 0; d < 2u; d++) {
            ch_pad(d ? 4 : 5);
            for (ns = 0, last = 0, b = 0; b < 4000u && ns < 4u; b++) {
                run_blocks(1, 0);
                for (k = 0; k < NVOICE; k++)
                    if (vox[k].gate && vox[k].src == SRC_LOOP && vox[k].note != last) {
                        last = vox[k].note;
                        seen[ns++] = last;
                    }
            }
            if (ns < 4u || (d ? !(seen[1] < seen[0] && seen[2] < seen[1] && seen[3] < seen[2])
                              : !(seen[1] > seen[0] && seen[2] > seen[1] && seen[3] > seen[2])))
                printf("FAIL looppads: CLIMB %s does not move the loop a step each pass (%u notes: %u %u %u %u)\n",
                       d ? "DOWN" : "UP", ns, seen[0], seen[1], seen[2], seen[3]), fail++;
        }
        ch_pad(4);
    }
    {   /* STUTTER: a loop of eight notes, one an eighth, rising -- on, it wanders: an eighth again, back, or ahead */
        uint32_t b, k, len, last = 0, n = 0, odd = 0, foreign = 0, seen[8] = {0};
        press_btn(B_SEL);                            /* (track 2: its looper empty) */
        press_btn(B_REC);
        for (k = 0; k < 8u; k++) {
            press_key(k, 1);
            seen[k] = key_note_of(k, 1);
            run_blocks(100, 0);
            press_key(k, 0);
            run_blocks(10, 0);
        }
        press_btn(B_REC);
        run_blocks(20, 0);
        len = loop[1].trk[0].len;
        ch_pad(3);
        for (b = 0; b < 3u * len; b++) {
            run_blocks(1, 0);
            for (k = 0; k < NVOICE; k++)
                if (vox[k].gate && vox[k].src == SRC_LOOP && vox_owner(&vox[k]) == 1u && vox[k].note != last) {
                    uint32_t i2, in = 0;
                    for (i2 = 0; i2 < 8u; i2++)
                        in |= seen[i2] == vox[k].note;
                    foreign += !in;
                    if (last && vox[k].note != (uint32_t)lx_map(last, 1, scale_mask()) && vox[k].note != seen[0])
                        odd++;                       /* (not the next step of the loop) */
                    last = vox[k].note;
                    n++;
                }
        }
        if (n < 8u || !odd || foreign)
            printf("FAIL looppads: STUTTER does not wander its eighths (%u notes, %u out of order, %u not the loop's)\n",
                   n, odd, foreign), fail++;
        ch_pad(3);
    }
    host_press |= 1u << BTN_LOOP;                    /* LOOP again: the pads free; the pads do nothing */
    ui_input();
    ch_pad(0);
    if (ui.pad_page != PP_NONE || loop[0].dmode != LD_FWD)
        printf("FAIL looppads: LOOP again does not free the pads (%u, %u)\n", ui.pad_page, loop[0].dmode), fail++;
    printf("looppads: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* a sequencer playing: PLAY stops it from anywhere (blinking there); BRICKLAYER held: its direction and speed on the
 * bottom row of pads (pads 9 .. 11, 15, 16), its own colour */
static int cmd_seqplay(void)
{
    uint32_t fail = 0, i;
    int lit;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    lm_key(KEY_BRICKS);                              /* on: its page up */
    press_btn(B_PLAY);
    if (!bl.run[0])
        printf("FAIL seqplay: PLAY on its page does not start BRICKLAYER\n"), fail++;
    ui.bl_page = 0;                                  /* (another view) */
    ui_leds();
    lit = host_led[PANEL_BTN[B_PLAY]];
    fm1_ms += 250u;
    ui_leds();
    lit += host_led[PANEL_BTN[B_PLAY]];
    if (lit != 1)
        printf("FAIL seqplay: PLAY does not blink off its page while it plays (%d)\n", lit), fail++;
    press_btn(B_PLAY);
    if (bl.run[0] || loop[0].play)
        printf("FAIL seqplay: PLAY off its page does not stop it (or plays the loops)\n"), fail++;
    press_phys(KEY_BRICKS, 1);                       /* held: its pads */
    for (i = 0; i < 40u; i++) {
        fm1_ms += 25u;
        ui_input();
    }
    press_phys(KEY_BRICKS, 0);
    if (ui.pad_page != PP_BRICKS || !bl.on[0])
        printf("FAIL seqplay: BRICKLAYER held does not put its options on the pads (%u)\n", ui.pad_page), fail++;
    ch_pad(0);
    ch_pad(7);
    if (bl.dir[0] != LD_REV || bl.spd[0] != LS_DOUBLE || loop[0].dmode != LD_FWD || loop[0].rate != LS_NORMAL)
        printf("FAIL seqplay: pads 9 and 16 do not set BRICKLAYER's direction and speed (only) (%u %u)\n", bl.dir[0], bl.spd[0]), fail++;
    ch_pad(0);
    ch_pad(7);
    if (bl.dir[0] != LD_FWD || bl.spd[0] != LS_NORMAL)
        printf("FAIL seqplay: the lit pads again do not go back (%u %u)\n", bl.dir[0], bl.spd[0]), fail++;
    ch_pad(3);                                       /* pads 12 .. 14: its STUTTER, CLIMB DOWN, CLIMB UP */
    ch_pad(5);
    if (bl.fx[0] != (LF_STUTTER | LF_CUP) || lfx[0])
        printf("FAIL seqplay: pads 12 and 14 are not BRICKLAYER's STUTTER and CLIMB UP (only) (%x %x)\n", bl.fx[0], lfx[0]), fail++;
    ch_pad(4);
    if (bl.fx[0] != (LF_STUTTER | LF_CDOWN))
        printf("FAIL seqplay: CLIMB DOWN does not take CLIMB UP's place (%x)\n", bl.fx[0]), fail++;
    ch_pad(3);
    ch_pad(4);
    if (bl.fx[0] || bl.climb[0])
        printf("FAIL seqplay: its options do not go off (%x %d)\n", bl.fx[0], bl.climb[0]), fail++;
    lm_key(KEY_BRICKS);                              /* off: its pads go too */
    if (bl.on[0] || ui.pad_page != PP_NONE)
        printf("FAIL seqplay: BRICKLAYER off does not take its pads off (%u)\n", ui.pad_page), fail++;
    {   /* PLAY held: the overdubs on the pads, each in or out; held again, the pads free */
        uint32_t t;
        for (t = 0; t < 3u; t++)
            rec_loop(B_FX, t, 100);
        for (t = 0; t < 2u; t++) {
            host_press |= 1u << PANEL_BTN[B_PLAY];
            fm1_in.buttons |= 1u << PANEL_BTN[B_PLAY];
            ui_input();
            fm1_ms += 700u;
            ui_input();
            fm1_in.buttons &= ~(1u << PANEL_BTN[B_PLAY]);
            ui_input();
            if (ui.pad_page != (t ? PP_NONE : PP_OVD))
                printf("FAIL seqplay: PLAY held does not %s the overdubs' pads (%u)\n", t ? "free" : "show", ui.pad_page), fail++;
            if (!t) {
                ch_pad(1);
                if (loop[0].mute != 2u)
                    printf("FAIL seqplay: pad 10 does not take loop 2 out (%x)\n", loop[0].mute), fail++;
                ch_pad(1);
                ch_pad(5);                           /* (no loop 6: nothing) */
                if (loop[0].mute)
                    printf("FAIL seqplay: pad 10 again does not bring loop 2 back (%x)\n", loop[0].mute), fail++;
            }
        }
    }
    printf("seqplay: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* a transposition keeps the velocities: a latched note struck soft, moved with SHIFT + OCT, sounds soft still; a loop's
 * soft note moved while it sounds, too */
/* REACT: SHIFT + FADER BANK on (its pads up, not the ENVELOPE page); the guide's pad not taken (red); the others taken
 * in, the ensemble formed; a tune with chords and rests, in an uneven rhythm: the others play, never on the guide, in
 * the scale, each in a rhythm of the guide's (no steady pulse of its own); long chords alone (an ambient guide): they
 * move -- many notes, many pitches, fitting the chords held; silence, silence; the guide's loops heard; another track
 * chosen leads; off: every note let go */
static uint32_t rx_seen[NLAYER], rx_bad, rx_onsets, rx_fitn, rx_pitch[NLAYER][4], rx_gapn[NLAYER], rx_lastt[NLAYER];
static uint8_t rx_prev[RX_Q], rx_prevn[RX_Q];
static uint16_t rx_gaps[NLAYER][64];
static uint32_t rx_held_mask;
static void rx_watch(void)
{
    uint32_t i, m = scale_mask();
    for (i = 0; i < RX_Q; i++) {
        if (rx.q[i].on == 2u && (rx_prev[i] != 2u || rx_prevn[i] != rx.q[i].note)) {
            uint32_t l = rx.q[i].layer, n = rx.q[i].note;
            rx_onsets++;
            rx_seen[l]++;
            rx_pitch[l][n >> 5] |= 1u << (n & 31u);
            if (l == rx.guide || !((m >> (n % 12u)) & 1u))
                rx_bad++;
            if ((rx_held_mask >> (n % 12u)) & 1u)
                rx_fitn++;
            if (rx_lastt[l] && fm1_ms - rx_lastt[l] > 30u && rx_gapn[l] < 64u)
                rx_gaps[l][rx_gapn[l]++] = (uint16_t)(fm1_ms - rx_lastt[l]);
            rx_lastt[l] = fm1_ms;
        }
        rx_prev[i] = rx.q[i].on;
        rx_prevn[i] = rx.q[i].note;
    }
}
static void rx_run(uint32_t ms)
{
    uint32_t t0 = fm1_ms;
    while (fm1_ms - t0 < ms) {
        run_blocks(2, 0);
        ui_input();
        rx_watch();
    }
}
static void rx_clear(void)
{
    memset(rx_seen, 0, sizeof rx_seen);
    memset(rx_pitch, 0, sizeof rx_pitch);
    memset(rx_gapn, 0, sizeof rx_gapn);
    memset(rx_lastt, 0, sizeof rx_lastt);
    rx_onsets = rx_fitn = 0;
}
static uint32_t rx_npitch(uint32_t l)
{
    uint32_t k, c = 0;
    for (k = 0; k < 128u; k++)
        c += (rx_pitch[l][k >> 5] >> (k & 31u)) & 1u;
    return c;
}
static void rx_shift_fb(void)                    /* SHIFT + FADER BANK: on or off */
{
    press_phys(KEY_SHIFT, 1);
    press_phys(KEY_ENV, 1);
    press_phys(KEY_ENV, 0);
    press_phys(KEY_SHIFT, 0);
}
static void rx_hold_fb(void)                     /* FADER BANK held: the page and its pads */
{
    press_phys(KEY_ENV, 1);
    fm1_ms += 700u;
    ui_input();
    press_phys(KEY_ENV, 0);
}
static void rx_chord_keys(const uint8_t *k3, int down)
{
    uint32_t j;
    rx_held_mask = 0;
    for (j = 0; j < 3u; j++) {
        press_key(k3[j], down);
        if (down)
            rx_held_mask |= 1u << (key_note_of(k3[j], 0) % 12u);
    }
}
static int cmd_react(void)
{
    static const uint8_t PROG[6][3] = {{0, 2, 4}, {5, 7, 9}, {3, 5, 7}, {4, 6, 8}, {1, 3, 5}, {4, 6, 8}};
    static const uint16_t GAP[7] = {180, 420, 260, 640, 330, 150, 520};
    uint32_t fail = 0, c, j, l, n0, act = 0;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    rx_shift_fb();
    if (!rx.on || ui.rx_page || ui.env_page || rx_ear != 0u)
        printf("FAIL react: SHIFT + FADER BANK does not turn it on (alone, no page) (on %u, page %u, env %u)\n", rx.on,
               ui.rx_page, ui.env_page), fail++;
    rx_hold_fb();
    if (ui.pad_page != PP_REACT || ui.env_page)
        printf("FAIL react: FADER BANK held does not bring its page and pads (pads %u, env %u)\n", ui.pad_page, ui.env_page), fail++;
    if (!ui.rx_page || rx.mode != RXM_REACT)
        printf("FAIL react: held, its page is not up, or not REACT's\n"), fail++;
    for (j = 0; j < 4u; j++) {                       /* its rows at the large size, values 100 %% wide */
        uint32_t w = (uint32_t)(text_w(&FONT_M, RX_KNAME[j]) + text_w(&FONT_M, "100%"));
        printf("react: row %s %u px%s\n", RX_KNAME[j], w, w > 220u ? " (a size smaller)" : "");
    }
    host_enc[PANEL_ENC[PAGE_K[0]]] = 10;             /* K3: DENSITY up 20 */
    ui_input();
    host_enc[PANEL_ENC[EN_SELECT]] = -2;             /* K1: still the track's level */
    {
        int32_t lv = ui.level[ui.sel];
        ui_input();
        if (rx.k[0] != 70 || ui.level[ui.sel] == lv)
            printf("FAIL react: K3 does not set DENSITY (%d), or K1 is no longer the level\n", rx.k[0]), fail++;
    }
    ui_draw();                                       /* the page, as shown: DENSITY turned, then COMPLEXITY */
    ppm("build/screens/react-density.ppm");
    host_enc[PANEL_ENC[PAGE_K[1]]] = 5;
    ui_input();
    ui_draw();
    ppm("build/screens/react-complexity.ppm");
    if (rx.k[1] != 50)
        printf("FAIL react: K4 does not set COMPLEXITY (%d)\n", rx.k[1]), fail++;
    rx.k[0] = 50;
    rx.k[1] = 40;
    ch_pad(0);
    if (rx.mask || (int32_t)(fm1_ms - rx.red_until) >= 0)
        printf("FAIL react: the guide's pad is taken, or not red\n"), fail++;
    for (j = 1; j < NLAYER; j++)
        ch_pad(j);
    for (l = 1; l < NLAYER; l++)
        act += rx_role(l) > RM_REST;
    if (rx.mask != 0x3Eu || !act)
        printf("FAIL react: the tracks taken in (%02x), or none plays (%u)\n", rx.mask, act), fail++;
    rx_clear();                                      /* a tune with chords and rests, unevenly */
    for (c = 0; c < 12u; c++) {
        rx_chord_keys(PROG[c % 4u], 1);
        for (j = 0; j < 5u; j++) {
            uint32_t k = 9u + (c * 3u + j * 2u) % 7u;
            fm1_in.key_vel[k] = (uint8_t)(60u + 13u * ((j + c) % 4u));
            press_key(k, 1);
            rx_run(GAP[(j + c) % 7u]);
            press_key(k, 0);
            rx_run(90);
        }
        rx_chord_keys(PROG[c % 4u], 0);
        rx_run(c % 3u ? 1500u : 400u);           /* (rests, long and short) */
    }
    printf("react: a tune --");
    n0 = 0;
    for (l = 1; l < NLAYER; l++) {
        uint32_t k, dist = 0;
        printf(" %u %s %u notes %u pitches;", l + 1u, RM_NAME[rx.a[l].mode], rx_seen[l], rx_npitch(l));
        n0 += rx_seen[l];
        for (k = 0; k < rx_gapn[l]; k++) {       /* the gaps it played: more than one or two values (no pulse of its own) */
            uint32_t m, same = 0;
            for (m = 0; m < k; m++)
                same |= (rx_gaps[l][m] + 25u) / 50u == (rx_gaps[l][k] + 25u) / 50u;
            dist += !same;
        }
        if (rx_gapn[l] >= 10u && dist < 4u)
            printf("\nFAIL react: track %u plays a steady pulse (%u gaps, %u kinds)\n", l + 1u, rx_gapn[l], dist), fail++;
    }
    printf("\n");
    if (n0 < 30u)
        printf("FAIL react: the others hardly play (%u notes)\n", n0), fail++;
    if (rx_seen[0] || rx_bad)
        printf("FAIL react: notes on the guide or out of the scale (%u, %u)\n", rx_seen[0], rx_bad), fail++;
    rx_clear();                                      /* long chords alone: an ambient guide */
    for (c = 0; c < 6u; c++) {
        rx_chord_keys(PROG[c], 1);
        rx_run(4000);
        rx_chord_keys(PROG[c], 0);
        rx_run(60);
    }
    n0 = 0;
    printf("react: long chords --");
    {
        uint32_t np = 0;
        for (l = 1; l < NLAYER; l++) {
            printf(" %u %s %u notes %u pitches;", l + 1u, RM_NAME[rx.a[l].mode], rx_seen[l], rx_npitch(l));
            n0 += rx_seen[l];
            np += rx_npitch(l);
        }
        printf(" fitting the chord %u of %u\n", rx_fitn, n0);
        if (n0 < 15u || np < 8u)
            printf("FAIL react: under long chords they hardly move (%u notes, %u pitches)\n", n0, np), fail++;
        if (rx_fitn * 2u < n0)
            printf("FAIL react: under long chords most notes do not fit the chord (%u of %u)\n", rx_fitn, n0), fail++;
    }
    {   /* the same tune at DENSITY 10 and 90, SPREAD 0 and 100: fewer notes, more; a narrower range, a wider */
        uint32_t cnt[2], rng[2], d;
        for (d = 0; d < 2u; d++) {
            uint32_t k, lo2 = 127, hi2 = 0;
            rx.k[0] = (int8_t)(d ? 90 : 10);
            rx.k[3] = (int8_t)(d ? 100 : 0);
            rx.form_t = fm1_ms - 7000u;
            rx_clear();
            for (c = 0; c < 8u; c++) {
                rx_chord_keys(PROG[c % 4u], 1);
                for (j = 0; j < 5u; j++) {
                    uint32_t k2 = 9u + (c * 3u + j * 2u) % 7u;
                    press_key(k2, 1);
                    rx_run(GAP[(j + c) % 7u]);
                    press_key(k2, 0);
                    rx_run(90);
                }
                rx_chord_keys(PROG[c % 4u], 0);
                rx_run(c % 3u ? 1500u : 400u);
            }
            cnt[d] = 0;
            for (l = 1; l < NLAYER; l++) {
                cnt[d] += rx_seen[l];
                for (k = 0; k < 128u; k++)
                    if ((rx_pitch[l][k >> 5] >> (k & 31u)) & 1u) {
                        lo2 = k < lo2 ? k : lo2;
                        hi2 = k > hi2 ? k : hi2;
                    }
            }
            rng[d] = hi2 >= lo2 ? hi2 - lo2 : 0u;
        }
        printf("react: DENSITY 10: %u notes, 90: %u; SPREAD 0: %u semitones, 100: %u\n", cnt[0], cnt[1], rng[0], rng[1]);
        if (cnt[1] < cnt[0] * 2u || rng[1] <= rng[0])
            printf("FAIL react: DENSITY or SPREAD does little\n"), fail++;
        rx.k[0] = 50;
        rx.k[3] = 40;
    }
    rx_run(14000);                                   /* silence: all let go */
    for (j = 0; j < RX_Q; j++)
        if (rx.q[j].on)
            printf("FAIL react: a part still sounds after the guide fell silent\n"), fail++, j = RX_Q;
    rx_clear();
    rx_run(5000);
    if (rx_onsets)
        printf("FAIL react: %u notes while the guide is silent\n", rx_onsets), fail++;
    press_btn(B_REC);                                /* the guide's loop, heard */
    press_key(0, 1);
    rx_run(300);
    press_key(0, 0);
    press_key(2, 1);
    rx_run(300);
    press_key(2, 0);
    press_btn(B_REC);
    rx_run(1000);
    c = rx.hn;
    rx_run(1500);
    if (rx.hn == c)
        printf("FAIL react: the guide's loop is not heard\n"), fail++;
    press_btn(B_PLAY);                               /* (stopped) */
    rx_run(100);
    press_btn(B_SEL);                                /* track 2 leads */
    rx_run(50);
    if (rx.guide != 1u || rx_ear != 1u || rx_role(1) != -1 || rx_role(0) != -1 || rx_role(2) < 0)
        printf("FAIL react: another track chosen does not lead (guide %u)\n", rx.guide), fail++;
    press_key(0, 1);
    rx_run(600);
    rx_shift_fb();
    rx_run(50);
    press_key(0, 0);
    for (j = 0; j < RX_Q; j++)
        if (rx.q[j].on)
            printf("FAIL react: off, a note still sounds\n"), fail++, j = RX_Q;
    if (rx.on || rx_ear != 0xFFu)
        printf("FAIL react: SHIFT + FADER BANK does not turn it off\n"), fail++;
    press_phys(KEY_ENV, 1);                          /* (FADER BANK alone: the ENVELOPE page, as before) */
    press_phys(KEY_ENV, 0);
    if (!ui.env_page)
        printf("FAIL react: FADER BANK alone no longer opens the ENVELOPE page\n"), fail++;
    press_phys(KEY_ENV, 1);
    press_phys(KEY_ENV, 0);
    printf("react: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}
/* SHADOW: < > on the page switch REACT and SHADOW; every knob at 0, each shadow plays the guide's notes as played, a
 * moment behind; DELAY high, nothing for seconds, then the phrase; DRIFT high, paces apart; VARIATION high, backwards
 * or to and fro, and rests; TRANSPOSE high, moved along the scale (still in it); the guide silent, all quiet; leaving
 * the page keeps it running */
static uint32_t sh_seq[NLAYER][64], sh_t[NLAYER][64], sh_n[NLAYER];
static void sh_watch(void)
{
    uint32_t i;
    for (i = 0; i < RX_Q; i++) {
        if (rx.q[i].on == 2u && (rx_prev[i] != 2u || rx_prevn[i] != rx.q[i].note)) {
            uint32_t l = rx.q[i].layer;
            if (sh_n[l] < 64u) {
                sh_seq[l][sh_n[l]] = rx.q[i].note;
                sh_t[l][sh_n[l]++] = fm1_ms;
            }
            if (l == rx.guide || !((scale_mask() >> (rx.q[i].note % 12u)) & 1u))
                rx_bad++;
        }
        rx_prev[i] = rx.q[i].on;
        rx_prevn[i] = rx.q[i].note;
    }
}
static void sh_run(uint32_t ms)
{
    uint32_t t0 = fm1_ms;
    while (fm1_ms - t0 < ms) {
        run_blocks(2, 0);
        ui_input();
        sh_watch();
    }
}
static uint32_t sh_tune(uint32_t *notes)             /* eight notes, unevenly; their notes */
{
    static const uint8_t K[8] = {9, 11, 13, 12, 10, 14, 9, 7};
    static const uint16_t G[8] = {200, 350, 150, 500, 250, 300, 180, 400};
    uint32_t j;
    for (j = 0; j < 8u; j++) {
        notes[j] = key_note_of(K[j], 0);
        press_key(K[j], 1);
        sh_run(G[j]);
        press_key(K[j], 0);
        sh_run(60);
    }
    return 8;
}
static int cmd_shadow(void)
{
    uint32_t fail = 0, l, j, g[8], t0;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    rx_shift_fb();
    rx_hold_fb();
    host_press |= 1u << SMK_BTN_RIGHT;               /* > : SHADOW */
    ui_input();
    if (rx.mode != RXM_SHADOW || !rx.on)
        printf("FAIL shadow: > on the page does not switch to SHADOW (mode %u)\n", rx.mode), fail++;
    ui_draw();
    ppm("build/screens/shadow-page.ppm");
    for (j = 1; j < 4u; j++)
        ch_pad(j);
    memset(rx.sk, 0, sizeof rx.sk);                  /* all at 0: the tune as played, a moment behind */
    memset(sh_n, 0, sizeof sh_n);
    rx_bad = 0;
    t0 = fm1_ms;
    sh_tune(g);
    sh_run(3000);
    for (l = 1; l < 4u; l++) {
        uint32_t ok = sh_n[l] >= 8u;
        for (j = 0; ok && j < 8u; j++)
            ok = sh_seq[l][j] % 12u == g[j] % 12u;
        printf("shadow: all at 0, track %u: %u notes, the first %u ms after the guide's\n", l + 1u, sh_n[l], sh_n[l] ? sh_t[l][0] - t0 : 0);
        if (sh_n[l] && sh_t[l][0] - t0 > 600u)
            printf("FAIL shadow: all at 0, track %u is not right behind the guide\n", l + 1u), fail++;
        if (!ok)
            printf("FAIL shadow: all at 0, track %u does not play the tune as played\n", l + 1u), fail++;
    }
    rx.sk[0] = 100;                                  /* DELAY 100: seconds behind */
    rx.sv[1].until = rx.sv[2].until = rx.sv[3].until = 0;
    sh_run(25000);                                   /* (silent longer than the delay: the tune before all shadowed) */
    memset(sh_n, 0, sizeof sh_n);
    j = fm1_ms;
    sh_tune(g);
    sh_run(25000);
    for (l = 1; l < 4u; l++)
        if (!sh_n[l] || sh_t[l][0] - j < 8000u)
            printf("FAIL shadow: DELAY 100, track %u comes in after %u ms (%u notes)\n", l + 1u, sh_n[l] ? sh_t[l][0] - j : 0, sh_n[l]), fail++;
        else
            printf("shadow: DELAY 100, track %u comes in after %u ms\n", l + 1u, sh_t[l][0] - j);
    {   /* DRIFT, VARIATION, TRANSPOSE high: a long improvisation */
        uint32_t rates = 0, rev = 0, rest = 0, moved = 0, c;
        rx.sk[0] = 20;
        rx.sk[1] = rx.sk[2] = rx.sk[3] = 100;
        rx.sv[1].until = rx.sv[2].until = rx.sv[3].until = 0;
        for (c = 0; c < 12u; c++) {
            memset(sh_n, 0, sizeof sh_n);
            sh_tune(g);
            for (l = 1; l < 4u; l++) {
                rates |= rx.sv[l].rate != 65536u;
                rev |= rx.sv[l].dir != SD_FWD;
                rest |= rx.sv[l].paused;
                moved |= rx.sv[l].tx != 0 || rx.sv[l].oct != 0;
            }
        }
        printf("shadow: all high -- paces apart %u, backwards or to and fro %u, a rest %u, moved %u\n", rates, rev, rest, moved);
        if (!rates || !rev || !rest || !moved)
            printf("FAIL shadow: DRIFT, VARIATION or TRANSPOSE high does little\n"), fail++;
    }
    if (rx_bad)
        printf("FAIL shadow: %u notes on the guide or out of the scale\n", rx_bad), fail++;
    press_btn(B_SEL);                                /* off the page (a track chosen): SHADOW runs on */
    press_btn(B_FX);
    if (!rx.on || rx_page_up())
        printf("FAIL shadow: leaving the page stops it, or the page stays\n"), fail++;
    sh_run(30000);                                   /* the guide silent: quiet */
    memset(sh_n, 0, sizeof sh_n);
    sh_run(5000);
    if (sh_n[1] + sh_n[2] + sh_n[3])
        printf("FAIL shadow: notes while the guide is silent\n"), fail++;
    rx_shift_fb();
    printf("shadow: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}
/* FM generation 5: GLISSE and RUBBER drawn no more (WARP has them); asked for, a WARP; generation 4 as it was */
static int cmd_warp5(void)
{
    static fm_patch_t pt;
    uint32_t fail = 0, s, path, cnt[FF_N];
    memset(cnt, 0, sizeof cnt);
    for (path = 0; path < PATH_N; path++)
        for (s = 0; s < 3000u; s++) {
            fm_generate(&pt, -1, 1000u + s * 7u, path, 5u);
            cnt[pt.family]++;
        }
    if (cnt[FF_GLISSE] || cnt[FF_RUBBER] || cnt[FF_WARP] < 300u)
        printf("FAIL warp5: generation 5 draws GLISSE %u, RUBBER %u, WARP %u\n", cnt[FF_GLISSE], cnt[FF_RUBBER], cnt[FF_WARP]), fail++;
    fm_generate(&pt, FF_GLISSE, 77u, PATH_OPEN, 5u);
    if (pt.family != FF_WARP)
        printf("FAIL warp5: a GLISSE asked for on generation 5 is not a WARP\n"), fail++;
    fm_generate(&pt, FF_RUBBER, 77u, PATH_OPEN, 4u);
    if (pt.family != FF_RUBBER)
        printf("FAIL warp5: generation 4's RUBBER is gone\n"), fail++;
    {   /* the new warps: their pitch envelopes as various as the three were */
        uint32_t glide = 0, bounce = 0;
        for (s = 0; s < 400u; s++) {
            fm_generate(&pt, FF_WARP, 5000u + s, PATH_OPEN, 5u);
            glide += pt.p[FP_PL1 + 3] <= 30u || pt.p[FP_PL1 + 3] >= 70u;
            bounce += pt.p[FP_PR1 + 3] == 99u && pt.p[FP_PL1 + 2] == 50u;
        }
        printf("warp5: WARP %u of %u drawn; of 400 warps, %u glide in from far, %u bounce\n", cnt[FF_WARP], 3000u * PATH_N, glide, bounce);
        if (glide < 40u || bounce < 30u)
            printf("FAIL warp5: the warps have little of GLISSE or RUBBER\n"), fail++;
    }
    {   /* generation 6: the five learned from the DX7 collection drawn, GLISSE and RUBBER still not */
        uint32_t f;
        memset(cnt, 0, sizeof cnt);
        for (path = 0; path < PATH_N; path++)
            for (s = 0; s < 3000u; s++) {
                fm_generate(&pt, -1, 9000u + s * 7u, path, 6u);
                cnt[pt.family]++;
            }
        printf("warp5: generation 6 --");
        for (f = FF_N5; f < FF_N; f++)
            printf(" %s %u", FF_NAME[f], cnt[f]);
        printf("\n");
        for (f = FF_N5; f < FF_N; f++)
            if (cnt[f] < 100u)
                printf("FAIL warp5: generation 6 hardly draws %s (%u)\n", FF_NAME[f], cnt[f]), fail++;
        if (cnt[FF_GLISSE] || cnt[FF_RUBBER])
            printf("FAIL warp5: generation 6 draws GLISSE or RUBBER\n"), fail++;
    }
    printf("warp5: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}
/* ARP: the third mode (> twice on the page); the tracks taken in break the guide's chord into arpeggios, on RATE's
 * step, up (MOTION 0), all at one pace (RELATION 0), only the chord's notes; a new chord, followed at once; let go,
 * the last chord goes on a while, then quiet; RELATION and MOTION high, paces and ways apart; CHANCE high, steps left
 * out; MUTATE high, patterns changed; one note held, over RANGE's octaves; a looped chord, arpeggiated */
static uint32_t ar_pcs(const uint8_t *k3, uint32_t n)
{
    uint32_t j, m = 0;
    for (j = 0; j < n; j++)
        m |= 1u << (key_note_of(k3[j], 0) % 12u);
    return m;
}
static int cmd_arp(void)
{
    static const uint8_t C1[3] = {0, 2, 4}, C2[3] = {3, 5, 7};
    uint32_t fail = 0, l, j, t0, m1, m2, base;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    rx_shift_fb();
    rx_hold_fb();
    for (j = 0; j < 2u; j++) {
        host_press |= 1u << SMK_BTN_RIGHT;
        ui_input();
    }
    if (rx.mode != RXM_ARP || !rx.on)
        printf("FAIL arp: > twice on the page does not reach ARP (mode %u)\n", rx.mode), fail++;
    host_enc[PANEL_ENC[MAC_K[7]]] = 5;               /* K8: CHANCE, from 10 to 20 (ARP's six on K3 .. K8) */
    ui_input();
    if (rx.ak[5] != 20)
        printf("FAIL arp: K8 does not set CHANCE (%d)\n", rx.ak[5]), fail++;
    ui_draw();
    ppm("build/screens/arp-page.ppm");
    for (j = 1; j < 4u; j++)
        ch_pad(j);
    rx.ak[0] = 50;                                   /* RATE 50, all else 0: plain */
    rx.ak[1] = rx.ak[2] = rx.ak[3] = rx.ak[4] = rx.ak[5] = 0;
    ar_form();
    base = ar_base();
    m1 = ar_pcs(C1, 3);
    m2 = ar_pcs(C2, 3);
    memset(sh_n, 0, sizeof sh_n);
    rx_bad = 0;
    rx_chord_keys(C1, 1);
    t0 = fm1_ms;
    sh_run(3000);
    for (l = 1; l < 4u; l++) {
        uint32_t st = ar_step_ms(l), ok = sh_n[l] + 1u >= 3000u / st, k;   /* (a texture: four times slower) */
        for (k = 0; k < sh_n[l]; k++)
            ok &= ((m1 >> (sh_seq[l][k] % 12u)) & 1u) != 0u;
        ok &= sh_n[l] >= 3u && sh_seq[l][0] < sh_seq[l][1] && sh_seq[l][1] < sh_seq[l][2];
        for (k = 1; k < sh_n[l] && k < 6u; k++)
            ok &= sh_t[l][k] - sh_t[l][k - 1u] + 12u >= st && sh_t[l][k] - sh_t[l][k - 1u] <= st + 12u;
        printf("arp: plain, track %u: %u notes, first %u ms after the chord, step %u ms (RATE's %u%s)\n", l + 1u, sh_n[l],
               sh_n[l] ? sh_t[l][0] - t0 : 0, sh_n[l] > 1u ? sh_t[l][1] - sh_t[l][0] : 0, base, st != base ? ", a texture's x4" : "");
        if (!ok)
            printf("FAIL arp: plain, track %u is not the chord's notes up on RATE's step\n", l + 1u), fail++;
    }
    memset(sh_n, 0, sizeof sh_n);                    /* the next chord: followed at once */
    rx_chord_keys(C1, 0);
    rx_chord_keys(C2, 1);
    t0 = fm1_ms;
    sh_run(2000);
    for (l = 1; l < 4u; l++) {
        uint32_t st = ar_step_ms(l), k, first = 0xFFFFFFFFu, ok;   /* (at its next step after the chord settles) */
        for (k = 0; k < sh_n[l]; k++)
            if (((m2 >> (sh_seq[l][k] % 12u)) & 1u) && first == 0xFFFFFFFFu)
                first = sh_t[l][k] - t0;
            else if (first != 0xFFFFFFFFu && !((m2 >> (sh_seq[l][k] % 12u)) & 1u))
                first = 0xFFFFFFFEu;                 /* (the old chord again, after the new: wrong) */
        ok = first < st + AR_SETTLE + 30u;
        if (!ok)
            printf("FAIL arp: track %u does not take the new chord at its next step (%u ms; step %u)\n", l + 1u, first, st), fail++;
    }
    {   /* a clumsy change -- the new chord's notes 0, 40, 75 ms apart, the old let go 60 ms late: never a note between
         * two steps; the pulse unbroken */
        uint32_t k, bad = 0;
        memset(sh_n, 0, sizeof sh_n);
        sh_run(500);
        press_key(C1[0], 1);
        sh_run(40);
        press_key(C1[1], 1);
        sh_run(35);
        press_key(C1[2], 1);
        sh_run(60);
        rx_chord_keys(C2, 0);
        rx_chord_keys(C1, 1);
        sh_run(2000);
        for (l = 1; l < 4u; l++) {
            uint32_t st = ar_step_ms(l);
            for (k = 1; k < sh_n[l]; k++)
                if (sh_t[l][k] - sh_t[l][k - 1u] + 12u < st && sh_t[l][k] - sh_t[l][k - 1u] > st / 2u + 12u)
                    bad++;                           /* (a gap shorter than a step: the pulse broken) */
        }
        if (bad)
            printf("FAIL arp: a clumsy chord change breaks the arpeggios' pulse (%u)\n", bad), fail++;
        rx_chord_keys(C2, 1);
        rx_chord_keys(C1, 0);
    }
    rx_chord_keys(C2, 0);                            /* let go: on a while, then quiet */
    memset(sh_n, 0, sizeof sh_n);
    sh_run(1000);
    j = sh_n[1] + sh_n[2] + sh_n[3];
    sh_run(2000);
    memset(sh_n, 0, sizeof sh_n);
    sh_run(3000);
    if (!j || sh_n[1] + sh_n[2] + sh_n[3])
        printf("FAIL arp: let go, it does not go on a while (%u) or does not fall quiet (%u)\n", j, sh_n[1] + sh_n[2] + sh_n[3]), fail++;
    {   /* RELATION, MOTION, CHANCE, MUTATE high */
        uint32_t steps[NLAYER], dirs = 0, mult = 0, muts = 0, played = 0, expect = 0;
        rx.ak[1] = rx.ak[2] = rx.ak[3] = rx.ak[5] = 100;
        ar_form();
        memset(sh_n, 0, sizeof sh_n);
        rx_chord_keys(C1, 1);
        sh_run(6000);
        for (l = 1; l < 4u; l++) {
            steps[l] = ar_step_ms(l);
            dirs |= 1u << rx.av[l].dir;
            mult |= 1u << (rx.av[l].mult >> 6);
            muts += rx.av[l].mut;
            played += sh_n[l] > 63u ? 63u : sh_n[l];
            expect += 6000u / steps[l] > 63u ? 63u : 6000u / steps[l];
        }
        rx_chord_keys(C1, 0);
        printf("arp: high -- steps %u %u %u ms, ways %x, paces %x, mutated %u, %u notes of %u steps\n", steps[1], steps[2],
               steps[3], dirs, mult, muts, played, expect);
        if (steps[1] == steps[2] && steps[2] == steps[3])
            printf("FAIL arp: RELATION high, every track at one pace\n"), fail++;
        if (__builtin_popcount(dirs) < 2)
            printf("FAIL arp: MOTION high, every track the same way\n"), fail++;
        if (!muts)
            printf("FAIL arp: MUTATE high, no pattern changed\n"), fail++;
        if (played * 10u > expect * 9u)
            printf("FAIL arp: CHANCE high, hardly a step left out\n"), fail++;
        sh_run(6000);
    }
    {   /* one note, RANGE high: over its octaves */
        uint32_t lo = 127, hi = 0, k;
        rx.ak[1] = rx.ak[2] = rx.ak[3] = rx.ak[5] = 0;
        rx.ak[4] = 100;
        ar_form();
        memset(sh_n, 0, sizeof sh_n);
        press_key(0, 1);
        sh_run(4000);
        press_key(0, 0);
        for (k = 0; k < sh_n[1]; k++) {
            lo = sh_seq[1][k] < lo ? sh_seq[1][k] : lo;
            hi = sh_seq[1][k] > hi ? sh_seq[1][k] : hi;
            if (sh_seq[1][k] % 12u != key_note_of(0, 0) % 12u)
                rx_bad++;
        }
        printf("arp: one note, RANGE 100: %u notes over %u semitones\n", sh_n[1], hi >= lo ? hi - lo : 0);
        if (hi < lo + 24u)
            printf("FAIL arp: one note, RANGE high, not over its octaves\n"), fail++;
        sh_run(6000);
    }
    rx.ak[4] = 0;                                    /* a looped chord, the hands off: arpeggiated */
    ar_form();
    press_btn(B_REC);
    rx_chord_keys(C2, 1);
    sh_run(800);
    rx_chord_keys(C2, 0);
    sh_run(200);
    press_btn(B_REC);
    sh_run(3000);
    memset(sh_n, 0, sizeof sh_n);
    sh_run(4000);
    if (sh_n[1] + sh_n[2] + sh_n[3] < 6u)
        printf("FAIL arp: a looped chord is not arpeggiated (%u notes)\n", sh_n[1] + sh_n[2] + sh_n[3]), fail++;
    press_btn(B_PLAY);
    if (rx_bad)
        printf("FAIL arp: %u notes on the guide, out of the scale or off the note\n", rx_bad), fail++;
    rx_shift_fb();
    printf("arp: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}
/* tails: on each engine, sounds drawn as HOME draws them, a note played and let go; 12 s on, what still sounds (a
 * long release, said); 45 s on, nothing may: a sound must end (a voice whose tail stopped falling, or fell far under
 * its loudest, is let go: layers.c TAIL_*) */
static int cmd_tails(void)
{
    uint32_t e, t, fail = 0;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    for (e = 0; e < NENG; e++) {
        uint32_t stuck = 0;
        double worst = -200;
        ui.engine[0] = (uint8_t)e;
        ev_post(EV_ENGINE, 0, 0, e);
        run_blocks(200, 0);
        for (t = 0; t < 20u; t++) {
            double ms = 0;
            uint32_t i, n = 0;
            ui.path[0] = (uint8_t)(t % 3u);
            new_sound_of(-1, 0);
            run_blocks(40, 0);
            press_key(5, 1);
            run_blocks(600, 0);
            press_key(5, 0);
            run_blocks(44100u * 12u / CTL, 0);
            for (i = 0; i < 700u; i++, n += 2u * CTL) {   /* (the next half second's level) */
                uint32_t j;
                run_blocks(1, 0);
                for (j = 0; j < 2u * CTL; j++)
                    ms += (double)mix_out[j] * mix_out[j];
            }
            ms /= n;
            if (layer_sounding(0)) {
                run_blocks(44100u * 33u / CTL, 0);
                if (!layer_sounding(0)) {
                    printf("tails: %s %s (path %u): a long release, over by 45 s\n", ENG_NAME[e], sound_name(0, e), t % 3u);
                    goto next;
                }
            }
            if (layer_sounding(0)) {
                char l4[40] = "";
                if (e == ENG_FM) {
                    const uint8_t *p = fm_buf[0][fm_pub[0]].p;
                    uint32_t k, car = fm6_carriers(p[FP_ALG] & 31u), o = 0;
                    for (k = 0; k < 6u; k++)
                        if ((car >> k) & 1u)
                            o += (uint32_t)snprintf(l4 + o, sizeof l4 - o, " %u", p[k * FP_OP + FP_L1 + 3]);
                }
                stuck++;
                printf("tails: %s %s (path %u) still sounding 45 s after (%.1f dBFS at 12 s)%s%s\n", ENG_NAME[e], sound_name(0, e), t % 3u,
                       ms > 0 ? 10.0 * __builtin_log10(ms / (32768.0 * 32768.0 * 256.0)) : -200.0, *l4 ? ", carriers' L4:" : "", l4);
            }
        next:
            if (ms > 0 && 10.0 * __builtin_log10(ms / (32768.0 * 32768.0 * 256.0)) > worst)
                worst = 10.0 * __builtin_log10(ms / (32768.0 * 32768.0 * 256.0));
            ev_post(EV_STOP, 0, 0, 0);
            run_blocks(200, 0);
        }
        printf("tails: %-8s %2u of 20 still sounding after 45 s; the loudest at 12 s %.1f dBFS\n", ENG_NAME[e], stuck, worst);
        fail += stuck;
    }
    printf("tails: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}
/* tails2: the ones still sounding, followed for a minute: do they fall, or stay? */
static double tl_level(uint32_t blocks)
{
    double ms = 0;
    uint32_t i, j;
    for (i = 0; i < blocks; i++) {
        run_blocks(1, 0);
        for (j = 0; j < 2u * CTL; j++)
            ms += (double)mix_out[j] * mix_out[j];
    }
    ms /= blocks * 2.0 * CTL;
    return ms > 0 ? 10.0 * __builtin_log10(ms / (32768.0 * 32768.0 * 256.0)) : -200.0;
}
static int cmd_tails2(void)
{
    static const uint8_t EN[2] = {ENG_FM, ENG_DRUID};
    uint32_t q, t;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    for (q = 0; q < 2u; q++) {
        uint32_t e = EN[q], shown = 0;
        ui.engine[0] = (uint8_t)e;
        ev_post(EV_ENGINE, 0, 0, e);
        run_blocks(200, 0);
        for (t = 0; t < 60u && shown < 8u; t++) {
            double a, b, c, d;
            ui.path[0] = (uint8_t)(t % 3u);
            new_sound_of(-1, 0);
            run_blocks(40, 0);
            press_key(5, 1);
            run_blocks(600, 0);
            a = tl_level(200);
            press_key(5, 0);
            run_blocks(44100u * 12u / CTL, 0);
            b = tl_level(700);
            if (layer_sounding(0)) {
                run_blocks(44100u * 18u / CTL, 0);
                c = tl_level(700);
                run_blocks(44100u * 30u / CTL, 0);
                d = tl_level(700);
                printf("tails2: %s %s path %u: held %.1f, +12 s %.1f, +30 s %.1f, +60 s %.1f dBFS%s\n", ENG_NAME[e], sound_name(0, e),
                       t % 3u, a, b, c, d, layer_sounding(0) ? " -- still sounding" : "");
                shown++;
            }
            ev_post(EV_STOP, 0, 0, 0);
            run_blocks(200, 0);
        }
    }
    return 0;
}
/* keys: on each engine, sounds drawn as HOME draws them; every key of the keybed played alone on each: is any silent
 * (or far quieter than the keys around it)? */
static int cmd_keys(void)
{
    uint32_t e, t, k, fail = 0;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    for (e = 0; e < NENG; e++) {
        uint32_t bad = 0;
        ui.engine[0] = (uint8_t)e;
        ev_post(EV_ENGINE, 0, 0, e);
        run_blocks(200, 0);
        for (t = 0; t < 24u; t++) {
            double lv[NKEY], med;
            double srt[NKEY];
            uint32_t i, j;
            ui.path[0] = (uint8_t)(t % 3u);
            new_sound_of(-1, 0);
            run_blocks(40, 0);
            for (k = 0; k < NKEY; k++) {
                double ms = 0;
                press_phys(k, 1);
                for (i = 0; i < 400u; i++) {        /* (0.3 s held: the loudest block) */
                    double b = 0;
                    run_blocks(1, 0);
                    for (j = 0; j < 2u * CTL; j++)
                        b += (double)mix_out[j] * mix_out[j];
                    ms = b > ms ? b : ms;
                }
                press_phys(k, 0);
                ev_post(EV_STOP, 0, 0, 0);
                run_blocks(300, 0);
                lv[k] = ms > 0 ? 10.0 * __builtin_log10(ms / (2.0 * CTL * 32768.0 * 32768.0 * 256.0)) : -200.0;
                srt[k] = lv[k];
            }
            for (i = 1; i < NKEY; i++)              /* (the median key's level) */
                for (j = i; j > 0u && srt[j - 1u] > srt[j]; j--) {
                    double x = srt[j];
                    srt[j] = srt[j - 1u];
                    srt[j - 1u] = x;
                }
            med = srt[NKEY / 2u];
            for (k = 0; k < NKEY; k++) {
                double nb = k ? lv[k - 1u] : lv[k + 1u], nb2 = k + 1u < NKEY ? lv[k + 1u] : lv[k - 1u];
                if (med > -90.0 && lv[k] < med - 30.0 && lv[k] < nb - 25.0 && lv[k] < nb2 - 25.0) {
                    printf("keys: %s %s (path %u): key %u (note %u) silent -- %.1f dB against %.1f around it\n", ENG_NAME[e],
                           sound_name(0, e), t % 3u, k, key_note_of(k, 0), lv[k], med);
                    bad++;
                }
            }
        }
        printf("keys: %-8s %u silent keys in 24 sounds\n", ENG_NAME[e], bad);
        fail += bad;
    }
    printf("keys: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}
static uint32_t vox_age_max(uint32_t l)            /* (the newest note's age on layer l) */
{
    uint32_t k, a = 0;
    for (k = 0; k < NVOICE; k++)
        if (vox[k].sounding && vox_owner(&vox[k]) == l && vox[k].age > a)
            a = vox[k].age;
    return a;
}
/* drone: the owner's case -- two notes latched on track 1 (FM), a loop on track 2 (ANIMA) and on track 3 (CALIGULA), a
 * note on track 4 (HIVE): the latched notes go on; overload (the guard's held shed) never takes them; a latched key
 * pressed alone strikes it again (never a dead key) */
static int cmd_drone(void)
{
    uint32_t fail = 0, k, n0, n1;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    run_blocks(200, 0);
    press_btn(B_FX);                                 /* track 1: two notes latched */
    press_phys(KEY_SHIFT, 1);
    press_phys(3, 1);
    press_phys(5, 1);
    press_phys(3, 0);
    press_phys(5, 0);
    press_phys(KEY_SHIFT, 0);
    run_blocks(2000, 0);
    press_btn(B_SEL);                                /* track 2: a loop of one note */
    press_btn(B_REC);
    press_key(7, 1);
    run_blocks(700, 0);
    press_key(7, 0);
    run_blocks(200, 0);
    press_btn(B_REC);
    press_btn(B_ENV);                                /* track 3: the same */
    press_btn(B_REC);
    press_key(9, 1);
    run_blocks(700, 0);
    press_key(9, 0);
    run_blocks(200, 0);
    press_btn(B_REC);
    run_blocks(3000, 0);
    press_btn(B_LFO);                                /* track 4 (HIVE): a note */
    press_key(4, 1);
    run_blocks(400, 0);
    shed(1);                                         /* (the audio late: the guard's hardest shed, twice) */
    shed(1);
    run_blocks(400, 0);
    press_key(4, 0);
    n0 = 0;
    for (k = 0; k < NVOICE; k++)
        n0 += vox[k].gate && vox_owner(&vox[k]) == 0u && vox[k].sounding && !vox[k].fade;
    if (n0 != 2u)
        printf("FAIL drone: track 1's two latched notes are not both sounding (%u)\n", n0), fail++;
    press_btn(B_FX);                                 /* a latched key pressed alone: struck again, still latched */
    n0 = vox_age_max(0);
    press_phys(3, 1);
    run_blocks(50, 0);
    press_phys(3, 0);
    run_blocks(200, 0);
    n1 = vox_age_max(0);
    if (n1 == n0 || !kb(ui.latch[0], 3))
        printf("FAIL drone: a latched key pressed alone does not strike again (or lets go)\n"), fail++;
    printf("drone: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}
/* bench: what each engine costs here, a voice (or an organism) a block, against an idle block; and the effects */
#include <time.h>
static double bn_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
static double bn_run(uint32_t blocks)                /* (us a block, the median of 5 runs) */
{
    double r[5], x;
    uint32_t i, j;
    for (i = 0; i < 5u; i++) {
        double t0 = bn_now();
        run_blocks(blocks, 0);
        r[i] = (bn_now() - t0) / blocks;
    }
    for (i = 1; i < 5u; i++)
        for (j = i; j > 0u && r[j - 1u] > r[j]; j--) {
            x = r[j];
            r[j] = r[j - 1u];
            r[j - 1u] = x;
        }
    return r[2];
}
static int cmd_bench(void)
{
    uint32_t e, t, k;
    double idle;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    for (k = 0; k < NLAYER; k++)                      /* (the other tracks silent and dry) */
        ui.send[k] = 0;
    run_blocks(2000, 0);
    idle = bn_run(2000);
    printf("bench: idle block %.2f us (the mix, the master effects)\n", idle);
    for (e = 0; e < NENG; e++) {
        double sum1 = 0, max1 = 0, sum4 = 0;
        ui.engine[0] = (uint8_t)e;
        ev_post(EV_ENGINE, 0, 0, e);
        run_blocks(200, 0);
        for (t = 0; t < 12u; t++) {
            double c1, c4;
            ui.path[0] = (uint8_t)(t % 3u);
            new_sound_of(-1, 0);
            run_blocks(40, 0);
            press_key(5, 1);
            run_blocks(300, 0);
            c1 = bn_run(400) - idle;
            press_key(7, 1);
            press_key(9, 1);
            press_key(11, 1);
            run_blocks(300, 0);
            c4 = bn_run(400) - idle;
            press_key(5, 0);
            press_key(7, 0);
            press_key(9, 0);
            press_key(11, 0);
            ev_post(EV_STOP, 0, 0, 0);
            run_blocks(400, 0);
            sum1 += c1;
            sum4 += c4;
            max1 = c1 > max1 ? c1 : max1;
        }
        printf("bench: %-8s one note %.2f us (the costliest sound %.2f), four notes %.2f us\n", ENG_NAME[e], sum1 / 12, max1, sum4 / 12);
    }
    {   /* the track's effects, on an FM note */
        static const char *const NM[4] = {"filter", "grain", "crush", "distortion"};
        double base;
        ui.engine[0] = ENG_FM;
        ev_post(EV_ENGINE, 0, 0, ENG_FM);
        run_blocks(200, 0);
        new_sound_of(-1, 0);
        press_key(5, 1);
        run_blocks(300, 0);
        base = bn_run(800);
        for (k = 0; k < 4u; k++) {
            double c;
            if (k == 0u) ui.flt[0] = 20;
            if (k == 1u) ui.gr[0] = 20;
            if (k == 2u) ui.cr[0] = 20;
            if (k == 3u) ui.dist[0] = 60;
            level_pan_apply(0);
            mac_apply(0);
            ui_input();
            run_blocks(300, 0);
            c = bn_run(800);
            printf("bench: + %-10s %.2f us\n", NM[k], c - base);
            base = c;
        }
        ui.send[0] = SEND_DEF;
        level_pan_apply(0);
        ui_input();
        run_blocks(300, 0);
        printf("bench: + reverb/delay send %.2f us\n", bn_run(800) - base);
        press_key(5, 0);
    }
    printf("bench: a block lasts %.0f us on the chip (32 samples at 44.1 kHz)\n", 32e6 / 44100);
    return 0;
}
static int cmd_xpvel(void)
{
    uint32_t fail = 0, k, b, v0 = 0, v1 = 0;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    fm1_in.key_vel[3] = 30;                          /* a soft key, latched with SHIFT */
    press_phys(KEY_SHIFT, 1);
    press_phys(3, 1);
    press_phys(3, 0);
    press_phys(KEY_SHIFT, 0);
    run_blocks(20, 0);
    for (k = 0; k < NVOICE; k++)
        if (vox[k].gate && vox_owner(&vox[k]) == 0u)
            v0 = vox[k].vel;
    shift_oct(1);                                    /* SHIFT + OCT+: a step up */
    run_blocks(20, 0);
    for (k = 0; k < NVOICE; k++)
        if (vox[k].gate && vox_owner(&vox[k]) == 0u)
            v1 = vox[k].vel;
    if (!v0 || v0 >= 100u || v1 != v0)
        printf("FAIL xpvel: a latched note moved does not keep its velocity (%u, then %u)\n", v0, v1), fail++;
    for (b = 0; b < 2u; b++) {                       /* let go (SHIFT and the key), back down */
        press_phys(KEY_SHIFT, 1);
        press_phys(3, 1);
        press_phys(3, 0);
        press_phys(KEY_SHIFT, 0);
    }
    run_blocks(20, 0);
    ui.lx = 0;
    lx_post();
    run_blocks(20, 0);
    while (ui.latch[0][0] | ui.latch[0][1]) {
        press_phys(KEY_SHIFT, 1);
        for (k = 0; k < NKEY; k++)
            if (kb(ui.latch[0], k)) {
                press_phys(k, 1);
                press_phys(k, 0);
            }
        press_phys(KEY_SHIFT, 0);
    }
    fm1_in.key_vel[0] = 30;                          /* a loop: a soft note held through it */
    press_btn(B_REC);
    press_phys(0, 1);
    run_blocks(400, 0);
    press_btn(B_REC);
    press_phys(0, 0);
    loop_to(0, 100);
    v0 = v1 = 0;
    for (k = 0; k < NVOICE; k++)
        if (vox[k].gate && vox[k].src == SRC_LOOP)
            v0 = vox[k].vel;
    shift_oct(1);                                    /* moved while it sounds */
    run_blocks(4, 0);
    for (k = 0; k < NVOICE; k++)
        if (vox[k].gate && vox[k].src == SRC_LOOP)
            v1 = vox[k].vel;
    if (!v0 || v0 >= 100u || v1 != v0)
        printf("FAIL xpvel: a loop's note moved while it sounds does not keep its velocity (%u, then %u)\n", v0, v1), fail++;
    fm1_in.key_vel[0] = fm1_in.key_vel[3] = 0;
    printf("xpvel: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

static int cmd_backup(void)
{
    static uint8_t rec[8][60000];
    uint32_t fail = 0, nrec, i, num[8], len[8];
    int8_t want_dist;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    press_btn(B_FX);                                  /* two sessions (one with a loop), a preset */
    press_btn(B_REC);
    press_key(0, 1);
    run_blocks(300, 0);
    press_key(0, 0);
    press_btn(B_REC);
    run_blocks(50, 0);
    ui.dist[0] = 44;
    if (ses_save(3) != SES_OK || ses_save(17) != SES_OK || pre_save(0, ENG_FM, 9) != SES_OK)
        printf("FAIL backup: the store not made\n"), fail++;
    want_dist = ui.dist[0];
    bk_ask(0x50, 0, 0);                               /* the list */
    nrec = bkr[6];
    printf("backup: %u records listed\n", nrec);
    if (nrec != 3u)
        printf("FAIL backup: the list is not the three records\n"), fail++;
    for (i = 0; i < nrec && i < 8u; i++) {            /* each read whole, 256 bytes at a time */
        uint32_t off = 0;
        num[i] = bkr[7 + i * 6] | (uint32_t)bkr[8 + i * 6] << 8;
        len[i] = bk_rd32(bkr + 9 + i * 6);
        while (off < len[i]) {
            uint8_t q[8];
            uint32_t c;
            uint8_t keep[600];
            memcpy(keep, bkr, sizeof keep);
            q[0] = (uint8_t)num[i], q[1] = (uint8_t)(num[i] >> 8);
            bk_wr32(q + 2, off);
            q[6] = 0, q[7] = 1;
            bk_ask(0x51, q, 8);
            c = bkr[12] | (uint32_t)bkr[13] << 8;
            memcpy(rec[i] + off, bkr + 14, c);
            off += c;
            memcpy(bkr, keep, sizeof keep);
            if (!c)
                break;
        }
    }
    memset(host_flash, 0x5A, sizeof host_flash);      /* another firmware's things over it all */
    ses_scan(1);
    ses_fresh(1);
    if (ses_has(3) || pre_kind(ENG_FM, 9) >= 0)
        printf("FAIL backup: the flash not wiped\n"), fail++;
    {   /* a record with a bad body: refused */
        static uint8_t bad[60000];
        memcpy(bad, rec[0], len[0]);
        bad[len[0] - 1u] ^= 0x55u;
        if (bk_put(num[0], bad, len[0]) != 4)
            printf("FAIL backup: a damaged record is not refused\n"), fail++;
    }
    for (i = 0; i < nrec && i < 8u; i++)
        if (bk_put(num[i], rec[i], len[i]) != 0)
            printf("FAIL backup: record %u not written back\n", num[i]), fail++;
    ses_scan(1);                                      /* a restart */
    if (!ses_has(3) || !ses_has(17) || pre_kind(ENG_FM, 9) < 0 || bk_done_n != nrec)
        printf("FAIL backup: the records are not back after a restart\n"), fail++;
    ui.dist[0] = 0;
    if (ses_load_slot(3) != SES_OK || ui.dist[0] != want_dist || !loop[0].ntrk)
        printf("FAIL backup: a session put back does not load as it was\n"), fail++;
    {   /* the records read again are the same, but for their sequence number and its CRC */
        uint32_t same = 0;
        for (i = 0; i < nrec; i++) {
            int at = ses_find(num[i]);
            static uint8_t again[60000];
            if (at < 0)
                continue;
            ses_flash_read(SES_LO + ses.sect[at] * SES_SECT, again, len[i]);
            same += !memcmp(again + 32, rec[i] + 32, len[i] - 32u) && !memcmp(again, rec[i], 12);
        }
        if (same != nrec)
            printf("FAIL backup: the records put back differ\n"), fail++;
    }
    printf("backup: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* bkserve: the FM-1's side of the backup page, for tests/web/test_backup.mjs -- a store with two sessions and a
 * preset; F0..F7 frames in as hex lines (decoded and checked as ota.c's ota_take), the replies out; WIPE (another
 * firmware over the flash), SCAN (a restart), LOAD n (a session loaded: OK or FAIL) */
static int cmd_bkserve(void)
{
    char line[2048];
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    press_btn(B_FX);
    press_btn(B_REC);
    press_key(0, 1);
    run_blocks(300, 0);
    press_key(0, 0);
    press_btn(B_REC);
    run_blocks(50, 0);
    ses_save(3);
    ses_save(17);
    pre_save(0, ENG_FM, 9);
    pre_save(0, ENG_BAY, 2);
    bk_serving = 1;
    printf("READY\n");
    fflush(stdout);
    while (fgets(line, sizeof line, stdin)) {
        static uint8_t w[1024], m[1024];
        uint32_t n = 0, i, d = 0, acc = 0, nb = 0, sm = 0;
        if (!strncmp(line, "WIPE", 4)) {
            memset(host_flash, 0x5A, sizeof host_flash);
            ses_scan(1);
            printf("OK\n");
        } else if (!strncmp(line, "SCAN", 4)) {
            ses_scan(1);
            printf("OK\n");
        } else if (!strncmp(line, "LOAD", 4)) {
            printf(ses_load_slot((uint32_t)atoi(line + 5)) == SES_OK ? "OK\n" : "FAIL\n");
        } else {
            for (i = 0; line[i] && line[i + 1] && line[i] != '\n'; i += 2) {
                unsigned v;
                sscanf(line + i, "%2x", &v);
                w[n++] = (uint8_t)v;
            }
            for (i = 1; i + 1u < n; i++) {             /* (ota_unpack7) */
                acc |= (uint32_t)(w[i] & 0x7Fu) << nb;
                nb += 7u;
                while (nb >= 8u) {
                    m[d++] = (uint8_t)acc;
                    acc >>= 8;
                    nb -= 8u;
                }
            }
            for (i = 6; i + 1u < d; i++)
                sm += m[i];
            if (d >= 7u && m[0] == 0 && m[1] == 0x59 && (uint32_t)(m[3] | m[4] << 8 | m[5] << 16) + 7u == d &&
                (uint8_t)~sm == m[d - 1u] && m[2] >= 0x50 && m[2] <= 0x54)
                bk_handle(m, d);
            else
                printf("BAD\n");
        }
        fflush(stdout);
    }
    return 0;
}

static int cmd_overdubs(const char *dir)
{
    uint32_t fail = 0, i, heard;
    uint32_t n0 = key_note_of(0, 0), n2 = key_note_of(4, 0);
    char path[512];
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    run_blocks(40, 0);
    press_btn(B_FX);
    for (i = 0; i < 3u; i++) {                       /* three loops: keys 0, 2, 4 held through each */
        press_btn(B_REC);
        press_key(i * 2u, 1);
        run_blocks(400, 0);
        press_btn(B_REC);
        press_key(i * 2u, 0);
        run_blocks(30, 0);
    }
    if (loop[0].ntrk != 3u || !loop[0].play || loop[0].mute)
        printf("FAIL overdubs: three loops not recorded, playing, all in (%u)\n", loop[0].ntrk), fail++;
    /* held, a moment (0.6 s): the view, the three lit on the white keys, the overdubs on the bottom row of pads; let
     * go: still playing (no PLAY) */
    host_press |= 1u << PANEL_BTN[B_PLAY];
    fm1_in.buttons |= 1u << PANEL_BTN[B_PLAY];
    ui_input();
    fm1_ms += 700;
    ui_input();
    ui_leds();
    if (!ui.ovd || ui.pad_page != PP_OVD || !key_on(0) || !key_on(2) || !key_on(4) || key_on(5))
        printf("FAIL overdubs: PLAY held does not show the three loops lit on the white keys\n"), fail++;
    ch_pad(2);                                        /* loop 3 out (the bottom row's third pad) */
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-33-overdubs.ppm", dir);
    ppm(path);
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_PLAY]);
    ui_input();
    run_blocks(5, 0);
    if (ui.ovd || !loop[0].play || loop[0].mute != 4u)
        printf("FAIL overdubs: loop 3 not out, or PLAY held stopped the loops (mute %x play %u)\n", loop[0].mute, loop[0].play), fail++;
    heard = 0;
    for (i = 0; i < 900u; i++) {
        host_pump();
        heard |= (uint32_t)loop_note_on(0, n2);
    }
    if (heard)
        printf("FAIL overdubs: loop 3, out, still sounds\n"), fail++;
    play_btn(700, 2);                                 /* back in (white key 2): from its start, at once */
    if (loop[0].mute || loop[0].trk[2].pos > 10u)
        printf("FAIL overdubs: loop 3 does not come back in from its start (pos %u)\n", loop[0].trk[2].pos), fail++;
    play_btn(50, -1);                                 /* PLAY let go soon: stopped */
    if (loop[0].play)
        printf("FAIL overdubs: a short PLAY does not stop the loops\n"), fail++;
    play_btn(700, 0);                                 /* stopped: only loop 2 chosen */
    play_btn(700, 2);
    if (loop[0].play || loop[0].mute != 5u)
        printf("FAIL overdubs: stopped, the keys do not choose (mute %x play %u)\n", loop[0].mute, loop[0].play), fail++;
    ses_save(1);
    play_btn(50, -1);                                 /* PLAY: only loop 2 */
    heard = 0;
    for (i = 0; i < 900u; i++) {
        host_pump();
        heard |= (uint32_t)loop_note_on(0, n0) << 1 | (uint32_t)loop_note_on(0, key_note_of(2, 0));
    }
    if (!loop[0].play || heard != 1u)
        printf("FAIL overdubs: PLAY does not start only the loop chosen (heard %x)\n", heard), fail++;
    ses_load_slot(1);
    run_blocks(20, 0);
    if (loop[0].mute != 5u || loop[0].ntrk != 3u)
        printf("FAIL overdubs: a session does not keep the loops held out (%x)\n", loop[0].mute), fail++;
    printf("overdubs: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the pool: NVOICE voices for all the layers. A chord on one layer takes as many as it needs; the pool full, a note
 * takes the oldest tail, else its layer's oldest held note, else the oldest held of all; a voice taken from another
 * layer sounds with its new layer's engine, and the old layer's key lifted does not end it; a layer changing its
 * engine leaves the other layers' voices be (one handed over in its fade too); nothing stuck at the end */
static uint32_t owned(uint32_t l)               /* voices with a note of layer l held, or ringing on it */
{
    uint32_t k, n = 0;
    for (k = 0; k < NVOICE; k++)
        n += (vox[k].gate && vox_owner(&vox[k]) == l) || (vox[k].sounding && vox[k].layer == l);
    return n;
}
static int cmd_voices(void)
{
    uint32_t fail = 0, i, k, n;
    grain_reset();
    run_blocks(40, 0);
    press_btn(B_FX);                                 /* layer 1: FM; a six-note chord */
    for (i = 0; i < 6u; i++)
        press_key(i, 1);
    run_blocks(50, 0);
    if (nsounding(0) != 6u)
        printf("FAIL voices: a six-note chord sounds on %u voices\n", nsounding(0)), fail++;
    for (i = 6; i < 12u; i++)                        /* twelve held: the pool full */
        press_key(i, 1);
    run_blocks(50, 0);
    if (nsounding(0) != 12u)
        printf("FAIL voices: twelve notes on one layer sound on %u voices\n", nsounding(0)), fail++;
    press_key(12, 1);                                /* a thirteenth: the layer's oldest held note (key 0) goes */
    run_blocks(50, 0);
    for (k = 0, n = 0; k < NVOICE; k++)
        n += vox[k].gate && vox[k].note == key_note_of(0, 0);
    if (n || nsounding(0) != 12u)
        printf("FAIL voices: the thirteenth note did not take the oldest held (%u)\n", n), fail++;
    press_btn(B_SEL);                                /* layer 2: ANIMA; a note: layer 1's oldest held goes */
    press_key(15, 1);
    run_blocks(60, 0);
    if (nsounding(1) != 1u || nsounding(0) != 11u)
        printf("FAIL voices: layer 2's note did not take a voice from layer 1 (%u, %u)\n", nsounding(1), nsounding(0)), fail++;
    for (k = 0; k < NVOICE; k++)                     /* .. and sounds as ANIMA */
        if (vox[k].layer == 1u && vox[k].sounding && !vmem[k].an.live)
            printf("FAIL voices: the voice layer 2 took does not sound as ANIMA\n"), fail++;
    press_btn(B_FX);                                 /* layer 1's keys up: their tails ring; layer 2 keeps its note */
    for (i = 0; i <= 12u; i++)
        press_key(i, 0);
    run_blocks(20, 0);
    if (nsounding(1) != 1u || !lgate(1))
        printf("FAIL voices: lifting layer 1's keys touched layer 2's note\n"), fail++;
    press_btn(B_SEL);                                /* layer 2: four more notes take layer 1's tails, not each other */
    for (i = 0; i < 4u; i++)
        press_key(i, 1);
    run_blocks(60, 0);
    if (nsounding(1) != 5u)
        printf("FAIL voices: layer 2's chord over layer 1's tails sounds on %u voices\n", nsounding(1)), fail++;
    /* layer 1 changes its engine while one of its tails fades to be layer 2's: layer 2 keeps all it plays */
    press_btn(B_FX);
    press_key(14, 1);
    run_blocks(3, 0);
    press_key(14, 0);
    press_btn(B_SEL);
    press_key(5, 1);                                 /* (takes a tail of layer 1: it fades) */
    press_btn(B_FX);
    host_enc[PANEL_ENC[EN_PRESET]] = 1;              /* layer 1 to ANIMA, now */
    ui_input();
    run_blocks(60, 0);
    if (owned(1) != 6u || nsounding(1) != 6u)
        printf("FAIL voices: layer 1's engine change cost layer 2 its notes (%u held, %u sounding)\n", owned(1), nsounding(1)), fail++;
    press_btn(B_SEL);                                /* every key up: nothing stuck */
    for (i = 0; i < 16u; i++)
        press_key(i, 0);
    run_blocks(1378u * 12u, 0);
    for (k = 0, n = 0; k < NVOICE; k++)
        n += vox[k].sounding || vox[k].gate || vox[k].pend;
    if (n)
        printf("FAIL voices: %u voices still busy once every key is up\n", n), fail++;
    printf("voices: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* what an older Tonitor saved loads here: a session of 0.25 (format 8, three engines) and its presets (format 2) --
 * every layer's engine, level, sounds (by their seeds), macros, the reverb, the loop, the granulator; the presets
 * found and loaded; then a preset saved over them, the old ones kept */
#include "../compat/expected_025.h"
static uint32_t file_into_flash(const char *path, uint32_t sect)
{
    FILE *f = fopen(path, "rb");
    uint32_t n;
    if (!f)
        return 0;
    n = (uint32_t)fread(host_flash + SES_LO + sect * SES_SECT, 1, 65536, f);
    fclose(f);
    return n;
}
static int cmd_compat(void)
{
    uint32_t fail = 0, l;
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    if (!file_into_flash("tests/compat/ses_025_f8.bin", 3) || !file_into_flash("tests/compat/pre_025_f2.bin", 20)) {
        printf("FAIL compat: the 0.25 files are missing\n");
        return 1;
    }
    ses_scan(1);
    run_blocks(20, 0);
    if (ses_load_slot(5) != SES_OK)
        printf("FAIL compat: 0.25's session does not load\n"), fail++;
    run_blocks(100, 0);
    for (l = 0; l < NLAYER; l++) {
        if (ui.engine[l] != C25_ENGINE[l] || ui.level[l] != C25_LEVEL[l] || ui.mac[l][ui.engine[l]][1] != C25_MAC1[l])
            printf("FAIL compat: layer %u's engine, level or macro\n", l + 1), fail++;
        if (fm_buf[l][fm_pub[l]].seed != C25_FM[l] || an_buf[l][an_pub[l]].seed != C25_AN[l] ||
            cal_buf[l][cal_pub[l]].seed != C25_CAL[l])
            printf("FAIL compat: layer %u's sounds\n", l + 1), fail++;
        if (ui.mac[l][ENG_RUS][0] || ui.mac[l][ENG_RUS][3])
            printf("FAIL compat: layer %u: RUSSOLO's macros not in the middle\n", l + 1), fail++;
    }
    for (l = 0; l < 4u; l++)
        if (ui.rvp[l] != C25_RVP[l])
            printf("FAIL compat: the reverb\n"), fail++, l = 4u;
    if (loop[0].ntrk != C25_LOOP0 || gran[0].seed != C25_GRAN0)
        printf("FAIL compat: the loop or the granulator\n"), fail++;
    if (pre_kind(ENG_FM, 3) != C25_PRE_FM3_KIND || pre_kind(ENG_CAL, 10) != C25_PRE_CAL10_KIND || pre_kind(ENG_RUS, 1) >= 0)
        printf("FAIL compat: 0.25's presets are not found as they were\n"), fail++;
    if (pre_load(1, ENG_CAL, 10) != SES_OK || cal_buf[1][cal_pub[1]].seed != C25_PRE_CAL10_SEED)
        printf("FAIL compat: 0.25's CALIGULA P10 does not load\n"), fail++;
    if (pre_save(0, ENG_RUS, 2) != SES_OK || pre_kind(ENG_FM, 3) != C25_PRE_FM3_KIND ||
        pre_kind(ENG_CAL, 10) != C25_PRE_CAL10_KIND || pre_kind(ENG_RUS, 2) < 0)
        printf("FAIL compat: a preset saved over 0.25's loses them\n"), fail++;
    printf("compat: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* RUSSOLO: every kind sounds while a key is held and only then, falls silent after, never clips; the pitched kinds
 * follow the key (an octave up: twice the crossings); a WAV of each; six layers' cost */
static double rus_crossings(uint32_t kind, uint32_t note, uint32_t seed)
{
    static rus_design_t d;
    static rus_t c;
    int32_t out[CTL], prev = 0;
    uint32_t b, i, n = 0;
    rus_design(&d, (int32_t)kind, seed, PATH_OPEN, GEN_NOW);
    d.bits = 10, d.hold = 1, d.p2 = kind == RK_HOLD ? Q15 : 0, d.chaos = kind == RK_HOLD ? Q15 : 0;   /* (the pitch alone) */
    rus_measure(&d);
    rus_init(&c, seed);
    rus_note_on(&c, &d, note);
    for (b = 0; b < 1378u; b++) {
        rus_render(&c, &d, out);
        if (b >= 400u)
            for (i = 0; i < CTL; i++) {
                if ((prev < 0) != (out[i] < 0))
                    n++;
                prev = out[i];
            }
    }
    return n;
}
static int cmd_russolo(const char *dir)
{
    static rus_design_t d;
    static rus_t c;
    uint32_t fail = 0, k, b, i, s;
    char path[512];
    wav_ch = 1;
    for (k = 0; k < RK_N; k++)
        for (s = 0; s < 3u; s++) {
            int32_t out[CTL];
            double held = 0, peak = 0, after = 0, before = 0;
            rus_design(&d, (int32_t)k, 900u + s * 7919u + k * 31u, s == 1u ? PATH_AMBIENT : s == 2u ? PATH_EXP : PATH_OPEN, GEN_NOW);
            rus_measure(&d);
            rus_init(&c, 77u + k);
            wav_n = 0;
            for (b = 0; b < 1378u * 14u; b++) {
                if (b == 1378u)
                    rus_note_on(&c, &d, s == 2u ? 60 : 48);
                if (b == 1378u * 5u)
                    rus_note_off(&c, s == 2u ? 60 : 48);
                if (!rus_render(&c, &d, out))
                    memset(out, 0, sizeof out);
                for (i = 0; i < CTL; i++) {
                    double a = fabs((double)mulq12(out[i], LAYER_GAIN));
                    wav_put(mulq12(out[i], LAYER_GAIN));
                    if (fabs((double)out[i]) >= 32767.0)   /* (the engine's own output: a layer's limiter follows) */
                        peak = 32767.0;
                    if (a > peak && peak < 32767.0)
                        peak = a < 32766.0 ? a : 32766.0;
                    if (b < 1378u)
                        before += a;
                    else if (b < 1378u * 5u)
                        held += a * a;
                    else if (b >= 1378u * 13u)       /* (8 s after: the longest release, 5 s, and its tail) */
                        after += a;
                }
            }
            if (s == 0u) {
                snprintf(path, sizeof path, "%s/russolo-%s.wav", dir, RK_NAME[k]);
                wav_write(path);
            }
            held = 10 * log10(held / (1378.0 * 4 * CTL) / 1073741824.0 + 1e-12);
            printf("russolo %-8s %u: %.1f dB held, peak %.1f dB\n", RK_NAME[k], s + 1, held, dbp(peak));
            if (before > 0)
                printf("FAIL russolo: %s sounds with no key\n", RK_NAME[k]), fail++;
            if (held < -45.0)
                printf("FAIL russolo: %s %u is silent\n", RK_NAME[k], s + 1), fail++;
            if (after > 0 || c.live)
                printf("FAIL russolo: %s %u still sounds 8 s after the key\n", RK_NAME[k], s + 1), fail++;
            if (peak >= 32767.0)
                printf("FAIL russolo: %s %u clips\n", RK_NAME[k], s + 1), fail++;
        }
    {   /* the key's pitch, where the kind has one */
        static const uint8_t PITCHED[] = {RK_NOR, RK_XOR, RK_RING, RK_CASCADE, RK_CHORD, RK_HOLD};
        for (k = 0; k < sizeof PITCHED; k++) {
            double lo = rus_crossings(PITCHED[k], 48, 31u + k), hi = rus_crossings(PITCHED[k], 60, 31u + k);
            printf("russolo %-8s crossings at C3 %.0f, at C4 %.0f (x%.2f)\n", RK_NAME[PITCHED[k]], lo, hi, hi / (lo + 1));
            if (hi < lo * 1.6 || hi > lo * 2.5)
                printf("FAIL russolo: %s does not follow the key\n", RK_NAME[PITCHED[k]]), fail++;
        }
    }
    {   /* six layers of it: the cost */
        clock_t t0;
        static rus_t six[NLAYER];
        static rus_design_t ds[NLAYER];
        int32_t out[CTL];
        for (k = 0; k < NLAYER; k++) {
            rus_design(&ds[k], (int32_t)(RK_CHUNKS + (k % 5u)), 5u + k, PATH_EXP, GEN_NOW);
            rus_init(&six[k], k);
            rus_note_on(&six[k], &ds[k], 48 + k);
        }
        t0 = clock();
        for (b = 0; b < 1378u * 3u; b++)
            for (k = 0; k < NLAYER; k++)
                rus_render(&six[k], &ds[k], out);
        printf("russolo: six layers: %.2f us a block on the host\n", (double)(clock() - t0) / CLOCKS_PER_SEC * 1e6 / (1378 * 3));
    }
    {   /* the flow: layer 4 to it on PRESETS, a key, a loop of it, a session, back */
        grain_reset();
        memset(host_flash, 0xFF, sizeof host_flash);
        ses_scan(1);
        press_btn(B_LFO);
        while (ui.engine[3] != ENG_RUS) {
            host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[3] < ENG_RUS ? 1 : -1;
            ui_input();
        }
        run_blocks(40, 0);
        if (lay[3].engine != ENG_RUS)
            printf("FAIL russolo: PRESETS does not reach it\n"), fail++;
        ui.force = 1;
        ui_draw();
        ppm("build/screens/screen-34-russolo.ppm");
        press_btn(B_REC);
        press_key(2, 1);
        run_blocks(300, 0);
        if (!rus_rt[3].nheld || !rus_rt[3].live)
            printf("FAIL russolo: a key does not play it\n"), fail++;
        press_key(2, 0);
        run_blocks(200, 0);
        press_btn(B_REC);
        run_blocks(1000, 0);
        if (loop[3].ntrk != 1u)
            printf("FAIL russolo: its loop was not kept\n"), fail++;
        {
            rus_design_t keep = rus_buf[3][rus_pub[3]];
            ses_save(1);
            new_rus(3, 999u, PATH_OPEN);
            run_blocks(40, 0);
            ses_load_slot(1);
            if (memcmp(&keep, &rus_buf[3][rus_pub[3]], sizeof keep) || ui.engine[3] != ENG_RUS)
                printf("FAIL russolo: a session does not keep its sound\n"), fail++;
        }
    }
    printf("russolo: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* SCALE held 0.8 s: a scale and root drawn at random, the SCALE page shown 1.5 s over the page that was up, then
 * that page again; SCALE let go soon: the SCALE page up and down, nothing drawn. An empty session draws them too */
static void scale_hold(uint32_t ms)
{
    host_press |= 1u << PANEL_BTN[B_ARP];
    fm1_in.buttons |= 1u << PANEL_BTN[B_ARP];
    ui_input();
    fm1_ms += ms;
    ui_input();
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_ARP]);
    ui_input();
}
static int cmd_scaledraw(const char *dir)
{
    uint32_t fail = 0, i, seen = 0, changed = 0;
    char path[512];
    layers_init();
    ui_init();
    sounds_init();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    scale_hold(50);
    if (!ui.sc_page || ui.sc_peek)
        printf("FAIL scaledraw: SCALE let go soon does not open the SCALE page\n"), fail++;
    scale_hold(50);
    if (ui.sc_page)
        printf("FAIL scaledraw: SCALE again does not close it\n"), fail++;
    press_btn(B_SEQ);                            /* (the DELAY page up: shown again after) */
    for (i = 0; i < 12u; i++) {
        uint32_t was = ui.scale * 12u + ui.root;
        scale_hold(900);
        changed += ui.scale * 12u + ui.root != was;
        seen |= 1u << ui.scale;
        if (!ui.sc_peek || ui.sc_page || !ui.rv_page)
            printf("FAIL scaledraw: SCALE held does not show the SCALE page a moment over the page up\n"), fail++;
        if (lx_want_mask != scale_mask())
            printf("FAIL scaledraw: the loops do not follow the new scale\n"), fail++;
        if (!i) {
            ui_draw();
            snprintf(path, sizeof path, "%s/screen-48-scale-drawn.ppm", dir);
            ppm(path);
        }
        fm1_ms += 1600u;
        ui_draw();
        if (ui.sc_peek)
            printf("FAIL scaledraw: the SCALE page stays after 1.5 s\n"), fail++;
    }
    if (changed < 10u || !(seen & (seen - 1u)))
        printf("FAIL scaledraw: SCALE held draws the same scale and root again and again (%u changed)\n", changed), fail++;
    for (i = 0, seen = 0; i < 12u; i++) {
        ses_fresh(1);
        seen |= 1u << ui.scale;
    }
    if (!(seen & (seen - 1u)))
        printf("FAIL scaledraw: an empty session always starts on the same scale\n"), fail++;
    printf("scaledraw: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* notes held over the loop's end (as REC ends it). (1) The same note at the start and, again, held at the end: two
 * notes -- the first struck at every round, the last let go at the end. (2) A pluck (DRUID) held from the first
 * block to the last, a second note over it (as session 2 of a report): died away at the end, it is struck again
 * at every round. (3) A drone (FM's DRONE) held so: still sounding, it goes on, one note, never struck again */
static uint32_t lt_gated(uint32_t note)
{
    uint32_t k, n = 0;
    for (k = 0; k < NVOICE; k++)
        n += vox[k].gate && vox_owner(&vox[k]) == 0u && vox[k].src == SRC_LOOP && vox[k].note == note;
    return n;
}
static void lt_empty(void)
{
    host_press |= 1u << PANEL_BTN[B_REC];
    fm1_in.buttons |= 1u << PANEL_BTN[B_REC];
    ui_input();
    fm1_ms += 1500u;
    ui_input();
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_REC]);
    ui_input();
    run_blocks(44100u * 10u / CTL, 0);
}
static int lt_engine(uint32_t e)
{
    uint32_t g = 0;
    while (ui.engine[0] != e && g++ < NENG) {
        host_enc[PANEL_ENC[EN_PRESET]] = ui.engine[0] < e ? 1 : -1;
        ui_input();
    }
    run_blocks(100, 0);
    return ui.engine[0] == e;
}
static int cmd_looptie(void)
{
    uint32_t fail = 0, a, c, r, len, sec = 44100u / CTL;
    layers_init();
    ui_init();
    sounds_init();
    press_btn(B_FX);
    lt_engine(ENG_FM);
    a = key_note_of(0, 0);                       /* (the notes keys 1 and 5 play on track 1) */
    c = key_note_of(4, 0);
    /* (1) A 0 .. 100, C 150 .. 250, A again from 300, held as REC ends it */
    press_btn(B_REC);
    press_key(0, 1);
    run_blocks(100, 0);
    press_key(0, 0);
    run_blocks(50, 0);
    press_key(4, 1);
    run_blocks(100, 0);
    press_key(4, 0);
    run_blocks(50, 0);
    press_key(0, 1);
    run_blocks(100, 0);
    press_btn(B_REC);
    run_blocks(20, 0);
    press_key(0, 0);
    len = loop[0].trk[0].len;
    for (r = 0; r < 3u; r++) {
        loop_to(0, len - 1u);
        run_blocks(1, 0);
        if (lt_gated(a) && loop[0].trk[0].pos)
            printf("FAIL looptie: round %u: the last A is held over the end, as one note with the first\n", r + 1u), fail++;
        loop_to(0, 3u);
        if (lt_gated(a) != 1u)
            printf("FAIL looptie: round %u: the first A is not struck (%u)\n", r + 2u, lt_gated(a)), fail++;
    }
    lt_empty();
    /* (2) a DRUID pluck held all through, a second note over it */
    if (!lt_engine(ENG_DRUID))
        printf("FAIL looptie: no DRUID\n"), fail++;
    sound_slot_free(&dr_pub[0], &dr_use[0]);
    dr_design(&dr_buf[0][dr_use[0] ^ 1u], 0, 4242u, PATH_OPEN, GEN_NOW);   /* (PLUCK) */
    dr_measure(&dr_buf[0][dr_use[0] ^ 1u]);
    dr_pub[0] = dr_use[0] ^ 1u;
    run_blocks(10, 0);
    press_btn(B_REC);
    press_key(0, 1);
    run_blocks(4u * sec, 0);
    press_key(4, 1);
    run_blocks(4u * sec, 0);
    press_btn(B_REC);
    run_blocks(sec, 0);
    press_key(0, 0);
    press_key(4, 0);
    len = loop[0].trk[0].len;
    for (r = 0; r < 3u; r++) {
        uint32_t k, fresh = 0;
        loop_to(0, 40u);
        for (k = 0; k < NVOICE; k++)              /* (struck anew: loud again, not the faded string) */
            fresh += vox[k].gate && vox_owner(&vox[k]) == 0u && vox[k].note == a && vox[k].lvl * 4u >= vox[k].pk &&
                     blk_clock - vox[k].born < 60u;
        if (fresh != 1u)
            printf("FAIL looptie: round %u: the pluck held all through is not struck again (%u)\n", r + 2u, fresh), fail++;
        loop_to(0, len / 2u);
    }
    lt_empty();
    /* (3) FM's DRONE held all through, a second note over it: one note, never let go */
    lt_engine(ENG_FM);
    sound_slot_free(&fm_pub[0], &fm_use[0]);
    fm_generate(&fm_buf[0][fm_use[0] ^ 1u], FF_DRONE, 4242u, PATH_OPEN, GEN_NOW);
    fm_measure(&fm_buf[0][fm_use[0] ^ 1u]);
    fm_pub[0] = fm_use[0] ^ 1u;
    run_blocks(10, 0);
    press_btn(B_REC);
    press_key(0, 1);
    run_blocks(2u * sec, 0);
    press_key(4, 1);
    run_blocks(sec, 0);
    press_key(4, 0);
    run_blocks(sec, 0);
    press_btn(B_REC);
    run_blocks(20, 0);
    press_key(0, 0);
    len = loop[0].trk[0].len;
    for (r = 0; r < 3u; r++) {
        uint32_t g = 0, blk;
        for (blk = 0; blk < len + 10u; blk++) {
            g += !lt_gated(a);
            run_blocks(1, 0);
        }
        if (g)
            printf("FAIL looptie: round %u: the drone is let go going round (%u blocks)\n", r + 1u, g), fail++;
    }
    (void)c;
    printf("looptie: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* a new session and the start measure only the sound each track plays (issue #5 on the FM-1: every engine's, 42,
 * took seconds); another engine's is measured when the track first comes to it (< >), the same sound as measured at
 * once; a session, the clipboard and a snapshot keep sounds unmeasured as they are, measured when played */
static int cmd_fastfresh(void)
{
    uint32_t fail = 0, l, e, k;
    clock_t c0;
    double t_fresh, t_all;
    static fm_patch_t f_ref;
    layers_init();
    ui_init();
    sounds_init();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    for (l = 0; l < NLAYER; l++)
        if (snd_raw[l] != (uint8_t)(((1u << NENG) - 1u) & ~(1u << ui.engine[l])))
            printf("FAIL fastfresh: at start track %u has %02x unmeasured (engine %u)\n", l + 1u, snd_raw[l], ui.engine[l]), fail++;
    c0 = clock();
    ses_fresh(1);
    t_fresh = (double)(clock() - c0) / CLOCKS_PER_SEC;
    c0 = clock();
    for (l = 0; l < NLAYER; l++)                   /* (what an empty session cost before: every engine's measured) */
        for (e = 0; e < NENG; e++)
            snd_ready(l, e);
    t_all = (double)(clock() - c0) / CLOCKS_PER_SEC + t_fresh;
    printf("fastfresh: an empty session %.3f s on the host, %.3f s with every sound measured (%.1f x)\n", t_fresh, t_all,
           t_all / (t_fresh > 1e-6 ? t_fresh : 1e-6));
    ses_fresh(1);
    /* < >: the next engine measured as the track comes to it -- the sound measured at once from its seed */
    press_btn(B_FX);
    k = ui.engine[0];
    host_enc[PANEL_ENC[EN_PRESET]] = k ? -1 : 1;
    ui_input();
    e = ui.engine[0];
    if (e == k || (snd_raw[0] >> e & 1u))
        printf("FAIL fastfresh: the engine come to is not measured (%u -> %u, %02x)\n", k, e, snd_raw[0]), fail++;
    if (e == ENG_FM) {
        f_ref = fm_buf[0][fm_pub[0]];
        fm_generate(&f_ref, f_ref.family, f_ref.seed, f_ref.path, f_ref.gen);
        fm_measure(&f_ref);
        if (memcmp(&f_ref, &fm_buf[0][fm_pub[0]], sizeof f_ref))
            printf("FAIL fastfresh: measured later, FM's sound is not the one measured at once\n"), fail++;
    }
    /* a session keeps track 2's unmeasured sounds unmeasured (level 0), and they sound when played */
    k = snd_raw[1];
    if (ses_save(1) != SES_OK || ses_load_slot(1) != SES_OK || snd_raw[1] != k)
        printf("FAIL fastfresh: a session does not keep the sounds unmeasured (%02x, %02x)\n", k, snd_raw[1]), fail++;
    clip_copy(1);
    clip_paste(4);
    if (snd_raw[4] != k)
        printf("FAIL fastfresh: the clipboard does not carry them (%02x)\n", snd_raw[4]), fail++;
    for (e = 0; e < NENG; e++)
        if (k >> e & 1u)
            break;
    if (e < NENG) {                                  /* a snapshot: stored and recalled, the track moved to that engine */
        uint32_t seed, word;
        uint8_t kind;
        snap_store(0);
        sound_rec(1, e, &seed, &word, &kind);
        if (word & 0xFFFFFu)
            printf("FAIL fastfresh: an unmeasured sound reads as measured\n"), fail++;
        ui.engine[1] = (uint8_t)e;                   /* (the snapshot's: track 2 on engine e, its sound unmeasured) */
        snap_store(1);
        ui.engine[1] = ENG_START[1];
        snap_recall(0, 0);
        snap_recall(1, 0);
        for (k = 0; k < 120u; k++) {
            fm1_ms += 16;
            ui_input();
            run_blocks(2, 0);
        }
        sound_rec(1, e, &seed, &word, &kind);
        if (ui.engine[1] != e || (snd_raw[1] >> e & 1u) || !(word & 0xFFFFFu))
            printf("FAIL fastfresh: a snapshot's unmeasured sound is not measured when played (%u, %02x)\n", ui.engine[1], snd_raw[1]), fail++;
    }
    printf("fastfresh: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* PLAY flashes with each of the guide's notes while REACT, SHADOW or ARP is on (70 ms), and is dark between them;
 * off, PLAY shows the loops again */
static int cmd_playflash(void)
{
    uint32_t fail = 0;
    layers_init();
    ui_init();
    sounds_init();
    master_q12 = 4096;
    rx_set(1);
    rx.mask = 0x06u;
    ui_leds();
    if (host_led[PANEL_BTN[B_PLAY]])
        printf("FAIL playflash: PLAY lit before the guide plays\n"), fail++;
    press_key(0, 1);                                 /* the guide (track 1) plays */
    ui_leds();
    if (!host_led[PANEL_BTN[B_PLAY]])
        printf("FAIL playflash: PLAY does not light with the guide's note\n"), fail++;
    fm1_ms += 100u;
    ui_leds();
    if (host_led[PANEL_BTN[B_PLAY]])
        printf("FAIL playflash: PLAY stays lit after the note\n"), fail++;
    press_key(0, 0);
    rx_set(0);
    press_key(2, 1);
    ui_leds();
    if (host_led[PANEL_BTN[B_PLAY]])
        printf("FAIL playflash: off, PLAY still flashes with the keys\n"), fail++;
    press_key(2, 0);
    printf("playflash: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* ------------------------------------------------------------- snapshots --- */
/* REC held (1 s): the chosen track's looper emptied */
static void host_hold_rec(void)
{
    host_press |= 1u << PANEL_BTN[B_REC];
    fm1_in.buttons |= 1u << PANEL_BTN[B_REC];
    ui_input();
    fm1_ms += 1100;
    ui_input();
    fm1_in.buttons &= ~(1u << PANEL_BTN[B_REC]);
    ui_input();
    run_blocks(10, 0);
}
/* the whole machine, as the snapshots are to keep it: every setting; every engine's sound on every track; the latched
 * notes; BRICKLAYER's notes; PLAY ALONG; each looper's loops as their events (not where they lie) */
typedef struct {
    uint8_t engine[NLAYER], path[NLAYER], chord_on[NLAYER], chord_form[NLAYER];
    int8_t oct[NLAYER], lxt[NLAYER], level[NLAYER], pan[NLAYER], send[NLAYER], dsend[NLAYER], flt[NLAYER], gr[NLAYER];
    int8_t cr[NLAYER], dist[NLAYER], mac[NLAYER][NENG][NMAC], env[NLAYER][NENG][4];
    uint8_t env_on[NLAYER][NENG];
    uint32_t seed[NLAYER][NENG], word[NLAYER][NENG];
    uint8_t kind[NLAYER][NENG];
    uint32_t latch[NLAYER][2];
    uint8_t latch_note[NLAYER][NKEY], latch_form[NLAYER][NKEY], latch_vel[NLAYER][NKEY];
    uint32_t gseed[NLAYER];
    mod_t mod[NLAYER];
    uint8_t bb_on[NLAYER], bb_run[NLAYER], bl_on[NLAYER], bl_run[NLAYER], bl_n[NLAYER], bl_len[NLAYER], bl_dir[NLAYER], bl_spd[NLAYER];
    int8_t bb_n[NLAYER], bb_speed[NLAYER], bb_base[NLAYER], bb_unst[NLAYER], bl_rate[NLAYER], bl_harm[NLAYER], bl_unst[NLAYER];
    int8_t bl_w[NLAYER][BL_MAX], bl_o[NLAYER][BL_MAX];
    uint8_t bl_fx[NLAYER], lfx[NLAYER];
    uint8_t ntrk[NLAYER], play[NLAYER], dmode[NLAYER], rate[NLAYER], vary[NLAYER];
    uint16_t mute[NLAYER];
    uint32_t tlen[NLAYER][LOOP_TRK], tn[NLAYER][LOOP_TRK];
    int8_t txb[NLAYER][LOOP_TRK];
    uint32_t ev[NLAYER][LOOP_N];
    int8_t rvp[4], dlp[4];
    uint8_t scale, root, rx_on, rx_mode, rx_mask;
    int8_t lx, rx_k[4], rx_sk[4], rx_ak[6];
} machine_t;
static void machine_get(machine_t *m)
{
    uint32_t l, e, k, n;
    memset(m, 0, sizeof *m);
    for (l = 0; l < NLAYER; l++) {
        const looper_t *p = &loop[l];
        m->engine[l] = ui.engine[l], m->path[l] = ui.path[l], m->chord_on[l] = ui.chord_on[l], m->chord_form[l] = ui.chord_form[l];
        m->oct[l] = ui.oct[l], m->lxt[l] = ui.lxt[l], m->level[l] = ui.level[l], m->pan[l] = ui.pan[l], m->send[l] = ui.send[l];
        m->dsend[l] = ui.dsend[l], m->flt[l] = ui.flt[l], m->gr[l] = ui.gr[l], m->cr[l] = ui.cr[l], m->dist[l] = ui.dist[l];
        memcpy(m->mac[l], ui.mac[l], sizeof m->mac[l]);
        memcpy(m->env[l], ui.env[l], sizeof m->env[l]);
        memcpy(m->env_on[l], ui.env_on[l], sizeof m->env_on[l]);
        for (e = 0; e < NENG; e++)
            sound_rec(l, e, &m->seed[l][e], &m->word[l][e], &m->kind[l][e]);
        m->latch[l][0] = ui.latch[l][0], m->latch[l][1] = ui.latch[l][1];
        for (k = 0; k < NKEY; k++)
            if (kb(ui.latch[l], k))
                m->latch_note[l][k] = ui.latch_note[l][k], m->latch_form[l][k] = ui.latch_form[l][k],
                m->latch_vel[l][k] = ui.latch_vel[l][k];
        m->gseed[l] = gran[l].seed;
        m->mod[l] = lay_mod[l];
        m->bb_on[l] = bb.on[l], m->bb_run[l] = bb.run[l], m->bb_n[l] = bb.n[l], m->bb_speed[l] = bb.speed[l];
        m->bb_base[l] = bb.base[l], m->bb_unst[l] = bb.unst[l];
        m->bl_on[l] = bl.on[l], m->bl_run[l] = bl.run[l], m->bl_n[l] = bl.n[l], m->bl_len[l] = bl.len[l];
        m->bl_dir[l] = bl.dir[l], m->bl_spd[l] = bl.spd[l], m->bl_rate[l] = bl.rate[l], m->bl_harm[l] = bl.harm[l];
        m->bl_unst[l] = bl.unst[l], m->bl_fx[l] = bl.fx[l], m->lfx[l] = lfx[l];
        memcpy(m->bl_w[l], bl.w[l], bl.n[l]);
        memcpy(m->bl_o[l], bl.o[l], bl.n[l]);
        m->ntrk[l] = p->ntrk, m->play[l] = p->play, m->dmode[l] = p->dmode, m->rate[l] = p->rate, m->vary[l] = p->vary;
        m->mute[l] = p->mute;
        for (k = 0, n = 0; k < p->ntrk; k++) {
            m->tlen[l][k] = p->trk[k].len, m->tn[l][k] = p->trk[k].n, m->txb[l][k] = p->trk[k].xb;
            memcpy(m->ev[l] + n, p->ev + p->trk[k].first, p->trk[k].n * 4u);
            n += p->trk[k].n;
        }
    }
    memcpy(m->rvp, ui.rvp, 4);
    memcpy(m->dlp, ui.dlp, 4);
    m->scale = ui.scale, m->root = ui.root, m->lx = ui.lx;
    m->rx_on = rx.on, m->rx_mode = rx.mode, m->rx_mask = rx.mask;
    memcpy(m->rx_k, rx.k, 4);
    memcpy(m->rx_sk, rx.sk, 4);
    memcpy(m->rx_ak, rx.ak, 6);
}
static machine_t snap_m1, snap_m2, snap_now;
/* frames for the sounds still to be drawn again, and the loopers to be packed */
static void snap_settle(void)
{
    uint32_t i;
    for (i = 0; i < 120u; i++) {
        fm1_ms += 16;
        ui_input();
        run_blocks(2, 0);
    }
}
static uint32_t machine_diff(const char *what, const machine_t *a, const machine_t *b)
{
    if (!memcmp(a, b, sizeof *a))
        return 0;
    {
        const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
        uint32_t i;
        for (i = 0; i < sizeof *a && x[i] == y[i]; i++)
            ;
        printf("FAIL snaps: %s is not the machine as stored (it differs at byte %u of %u)\n", what, i, (uint32_t)sizeof *a);
    }
    return 1;
}
/* pad p (0 .. 15) on the SNAPSHOTS page: down for ms, let go (the top row's are buttons, the bottom row's hits) */
static void snap_tap(uint32_t p, uint32_t ms)
{
    if (p < 8u) {
        host_press |= 1u << (SMK_PADBTN0 + p);
        fm1_in.buttons |= 1u << (SMK_PADBTN0 + p);
    } else
        host_pads |= 1u << p;
    smk_pad_on[p] = 1;
    ui_input();
    fm1_ms += ms;
    ui_input();
    if (p < 8u)
        fm1_in.buttons &= ~(1u << (SMK_PADBTN0 + p));
    smk_pad_on[p] = 0;
    ui_input();
    run_blocks(20, 0);
}
/* track l: a loop recorded, of notes k0, k0 + 2 */
static void snap_record(uint32_t l, uint32_t k0)
{
    press_btn(LAYER_BTN[l]);
    press_btn(B_REC);
    press_key(k0, 1);
    run_blocks(150, 0);
    press_key(k0, 0);
    press_key(k0 + 2u, 1);
    run_blocks(150, 0);
    press_key(k0 + 2u, 0);
    run_blocks(100, 0);
    press_btn(B_REC);
    run_blocks(10, 0);
}
/* snapshots: SAVE opens the SNAPSHOTS page, SHIFT + SAVE the SESSIONS page, SHIFT + SAVE held GLOBAL SETUP; a pad held
 * stores, let go soon recalls, SHIFT + held empties (the top row's and the bottom row's alike); < > move the frame and
 * SAVE held stores into it. A snapshot is the whole machine: a loop and its overdub stored apart come back apart, and
 * back together; the latched notes, BRICKLAYER's notes, every engine's sound, PLAY ALONG, the loops' STUTTER; the
 * looper emptied and recorded anew, the snapshots' loops still there. Recalled over a morph: what glides moves only
 * between the two, the pitch changes once, at the middle; a track whose sound changes goes down to silence at the
 * middle and back; at the end the snapshot exactly. Kept with the session; none in a new one. On the page the pads
 * choose no track */
static int cmd_snaps(const char *dir)
{
    uint32_t fail = 0, l, step, half = 0;
    char path[512];
    layers_init();
    ui_init();
    sounds_init();
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    save_btn(0);
    if (!ui.snap_page || ui.ses_page)
        printf("FAIL snaps: SAVE does not open the SNAPSHOTS page\n"), fail++;
    save_btn(0);
    if (ui.snap_page)
        printf("FAIL snaps: SAVE again does not leave it\n"), fail++;
    ses_btn(0);
    if (ui.ses_page != SP_LIST || ui.snap_page)
        printf("FAIL snaps: SHIFT + SAVE does not open the SESSIONS page\n"), fail++;
    ses_btn(0);
    if (ui.ses_page)
        printf("FAIL snaps: SHIFT + SAVE again does not leave it\n"), fail++;
    ses_btn(900);
    if (!ui.set_page || ui.ses_page)
        printf("FAIL snaps: SHIFT + SAVE held does not open GLOBAL SETUP\n"), fail++;
    ui.set_page = 0;
    setup_poll();
    /* state 1: a loop on track 1; settings; stored by holding pad 1 */
    for (l = 0; l < NLAYER; l++) {
        ui.level[l] = 10;
        ui.flt[l] = -40;
        ui.oct[l] = 0;
        level_pan_apply(l);
    }
    ui.scale = 0;
    ui.root = 0;
    ui.rvp[3] = 20;
    snap_record(0, 0);
    if (loop[0].ntrk != 1u)
        printf("FAIL snaps: no loop recorded (%u)\n", loop[0].ntrk), fail++;
    save_btn(0);
    snap_tap(0, 900);
    if (!snap_has(0) || snap_current() != 0 || !str_eq(ui.flash_l1, "STORED") || ui.sel != 0u)
        printf("FAIL snaps: holding pad 1 did not store snapshot 1\n"), fail++;
    machine_get(&snap_m1);
    fm1_ms += 2000;
    save_btn(0);                                 /* (out, to play) */
    /* state 2: an overdub on track 1, STUTTER on its loops; a latched note on track 2; BRICKLAYER's notes on track 4;
     * another CALIGULA on track 3 (not the engine it plays); PLAY ALONG on; track 1 on the next engine; other values and
     * pitch; into 2 by > and SAVE held */
    snap_record(0, 4);
    if (loop[0].ntrk != 2u)
        printf("FAIL snaps: no overdub recorded (%u loops)\n", loop[0].ntrk), fail++;
    ev_post(EV_LOOP_MODE, 0, 3, LF_STUTTER);
    press_btn(LAYER_BTN[1]);
    press_key(5, 1);
    press_phys(KEY_SHIFT, 1);
    press_phys(KEY_SHIFT, 0);
    press_key(5, 0);
    if (!ui.latch[1][0])
        printf("FAIL snaps: no note latched on track 2\n"), fail++;
    bl_add(3, 2, 0);
    bl_add(3, 4, 1);
    new_cal(2, 0xC0FFEEu, PATH_OPEN);
    rx_set(1);
    rx.mask = 0x0Cu;
    for (l = 0; l < NLAYER; l++) {
        ui.level[l] = 20;
        ui.flt[l] = 40;
        ui.oct[l] = 2;
        level_pan_apply(l);
    }
    ui.scale = 4;
    ui.root = 7;
    ui.rvp[3] = 80;
    press_btn(LAYER_BTN[0]);
    host_enc[PANEL_ENC[EN_PRESET]] = 1;          /* track 1: the next engine */
    ui_input();
    run_blocks(100, 0);
    save_btn(0);
    host_enc[PANEL_ENC[EN_PRESET]] = 1;
    ui_input();
    save_btn(900);
    if (!snap_has(1) || snap_current() != 1)
        printf("FAIL snaps: > and SAVE held did not store snapshot 2\n"), fail++;
    machine_get(&snap_m2);
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-46-snapshots.ppm", dir);
    ppm(path);
    /* recalled at once, each: the machine as stored -- one loop, then the two */
    ui.morph = 0;
    snap_tap(0, 50);
    snap_settle();
    machine_get(&snap_now);
    fail += machine_diff("snapshot 1 recalled", &snap_now, &snap_m1);
    if (loop[0].ntrk != 1u || ui.latch[1][0] || bl.n[3] || rx.on || lfx[0])
        printf("FAIL snaps: snapshot 1 has the overdub, the latch, BRICKLAYER's notes, PLAY ALONG or STUTTER (%u loops)\n", loop[0].ntrk), fail++;
    snap_tap(1, 50);
    snap_settle();
    machine_get(&snap_now);
    fail += machine_diff("snapshot 2 recalled", &snap_now, &snap_m2);
    /* the looper emptied and a new loop recorded: the snapshots' loops are still there */
    save_btn(0);
    press_btn(LAYER_BTN[0]);
    host_hold_rec();
    snap_settle();
    if (loop[0].ntrk)
        printf("FAIL snaps: REC held did not empty the looper\n"), fail++;
    snap_record(0, 9);
    snap_settle();
    save_btn(0);
    snap_tap(0, 50);
    snap_settle();
    machine_get(&snap_now);
    fail += machine_diff("snapshot 1 after the looper was emptied", &snap_now, &snap_m1);
    snap_tap(1, 50);
    snap_settle();
    machine_get(&snap_now);
    fail += machine_diff("snapshot 2 after the looper was emptied", &snap_now, &snap_m2);
    /* recalled over 2 s, from 1: in between, never beyond either; the pitch and the loops once, at the middle; the new
     * sound through silence */
    snap_tap(0, 50);
    snap_settle();
    host_enc[PANEL_ENC[PAGE_K[0]]] = 4;
    ui_input();
    if (ui.morph != 4u)
        printf("FAIL snaps: the first page knob does not set the morph time (%u)\n", ui.morph), fail++;
    ui.force = 1;
    ui_draw();
    snprintf(path, sizeof path, "%s/screen-47-morph.ppm", dir);
    ppm(path);
    fm1_ms += 2000;
    snap_tap(1, 20);
    if (snap_morph_target() != 1)
        printf("FAIL snaps: no morph to snapshot 2\n"), fail++;
    for (step = 0; step < 50u && snap_morph_target() == 1; step++) {
        int to1 = ui.scale == snap_m1.scale && ui.root == snap_m1.root && ui.oct[0] == snap_m1.oct[0] && loop[0].ntrk == 1u;
        int to2 = ui.scale == snap_m2.scale && ui.root == snap_m2.root && ui.oct[0] == snap_m2.oct[0] && loop[0].ntrk == 2u;
        if (!to1 && !to2)
            printf("FAIL snaps: the pitch and loops are neither snapshot's on the way (step %u)\n", step), fail++;
        if (to2)
            half = half ? half : step;
        for (l = 0; l < NLAYER; l++)
            if (ui.level[l] < 10 || ui.level[l] > 20 || ui.flt[l] < -40 || ui.flt[l] > 40)
                printf("FAIL snaps: track %u beyond both snapshots on the way\n", l + 1), fail++;
        if (step == 16u && lay_duck[0] < Q15 / 4)
            printf("FAIL snaps: track 1's new engine comes in without going down\n"), fail++;
        if (lay_duck[4])
            printf("FAIL snaps: track 5 (the same sound) goes down\n"), fail++;
        fm1_ms += 50;
        ui_input();
        run_blocks(4, 0);
    }
    printf("snaps: the morph in %u steps of 50 ms, the pitch and loops at %u\n", step, half);
    if (snap_morph_target() >= 0 || step < 30u || half < 15u || half > 25u)
        printf("FAIL snaps: the morph took %u steps, changed at %u (of 40)\n", step, half), fail++;
    snap_settle();
    machine_get(&snap_now);
    if (machine_diff("the end of the morph", &snap_now, &snap_m2) || snap_current() != 1 || lay_duck[0])
        printf("FAIL snaps: at the end of the morph, not snapshot 2 exactly\n"), fail++;
    /* a bottom-row pad: pad 12 stored, recalled; then emptied with SHIFT, alone */
    snap_tap(11, 900);
    if (!snap_has(11))
        printf("FAIL snaps: holding pad 12 did not store snapshot 12\n"), fail++;
    pads_show();
    if (!padled_rgb[11] || padled_rgb[12])
        printf("FAIL snaps: pad 12 is not lit (or the empty pad 13 is)\n"), fail++;
    press_phys(KEY_SHIFT, 1);
    snap_tap(11, 900);
    press_phys(KEY_SHIFT, 0);
    if (snap_has(11) || !snap_has(0) || !snap_has(1))
        printf("FAIL snaps: SHIFT + pad 12 held did not empty snapshot 12 alone\n"), fail++;
    /* kept with the session: saved, the machine changed, loaded, each snapshot as it was */
    if (ses_save(1) != SES_OK)
        printf("FAIL snaps: the session was not saved\n"), fail++;
    ses_fresh(2);
    if (snap_has(0) || snap_has(1) || snap_current() >= 0 || loop[0].ntrk)
        printf("FAIL snaps: a new session has snapshots or loops\n"), fail++;
    ui.morph = 0;
    if (ses_load_slot(1) != SES_OK || !snap_has(0) || !snap_has(1) || snap_has(11) || snap_current() >= 0 || ui.morph != 4u)
        printf("FAIL snaps: the session did not bring its snapshots back\n"), fail++;
    ui.morph = 0;
    ui.snap_page = 1;
    snap_tap(0, 50);
    snap_settle();
    machine_get(&snap_now);
    fail += machine_diff("snapshot 1 from the session", &snap_now, &snap_m1);
    snap_tap(1, 50);
    snap_settle();
    machine_get(&snap_now);
    fail += machine_diff("snapshot 2 from the session", &snap_now, &snap_m2);
    ui.snap_page = 0;
    printf("snaps: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* faders 1 .. 3: the master filter cuts as it should and glides; SPACE raises every send, the decay and the repeats,
 * and leaves the stored values be; the morph by hand takes hold only from the bottom, glides between two snapshots,
 * switches what has no in-between at the middle either way, and gives each exactly at its end */
static double mf_db(int32_t v, uint32_t hz)          /* the master filter at v on a sine: its level against none, dB */
{
    static int32_t l_[CTL], r_[CTL];
    uint32_t b, i, ph = 0, inc = (uint32_t)(hz * 97391.55);
    double e[2] = {0, 0};
    int k;
    for (k = 0; k < 2; k++) {
        mflt_v = (int8_t)(k ? v : 0);
        memset(&mflt, 0, sizeof mflt);
        for (b = 0; b < 1000u; b++) {
            for (i = 0; i < CTL; i++) {
                ph += inc;
                l_[i] = r_[i] = sin_ph(ph) >> 2;
            }
            mflt_block(l_, r_);
            for (i = 0; i < CTL && b > 300u; i++)
                e[k] += (double)l_[i] * l_[i];
        }
    }
    mflt_v = 0;
    return 10 * __builtin_log10(e[1] / e[0]);
}
static int cmd_faders(void)
{
    uint32_t fail = 0, l, b;
    double lp_lo = mf_db(-40, 100), lp_hi = mf_db(-40, 6000), hp_lo = mf_db(40, 100), hp_hi = mf_db(40, 8000);
    printf("faders: master LP -40: 100 Hz %.1f dB, 6 kHz %.1f dB; HP +40: 100 Hz %.1f dB, 8 kHz %.1f dB\n", lp_lo, lp_hi,
           hp_lo, hp_hi);
    if (lp_lo < -3.0 || lp_hi > -20.0 || hp_lo > -20.0 || hp_hi < -3.0)
        printf("FAIL faders: the master filter does not cut as it should\n"), fail++;
    layers_init();
    ui_init();
    sounds_init();
    grain_reset();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    host_fader[0] = host_fader[1] = 0;
    host_fader[2] = 64;
    ui_input();
    if (mflt_v)
        printf("FAIL faders: the master filter is not off at the middle (%d)\n", mflt_v), fail++;
    host_fader[2] = 66;                              /* (within the dead zone) */
    ui_input();
    if (mflt_v)
        printf("FAIL faders: the master filter is not off near the middle\n"), fail++;
    host_fader[2] = 0;
    ui_input();
    if (mflt_v != -MF_MAX || ui.fd_dial != 3u)
        printf("FAIL faders: fader 3 down is not the low-pass's end (%d)\n", mflt_v), fail++;
    {   /* the glide: small moves, never a jump */
        static int32_t l_[CTL], r_[CTL];
        int32_t was, big = 0;
        mflt_v = -30;
        for (b = 0; b < 300u; b++)
            mflt_block(l_, r_);
        was = mflt.oct;
        mflt_v = -10;
        for (b = 0; b < 200u; b++) {
            mflt_block(l_, r_);
            big = absi(mflt.oct - was) > big ? absi(mflt.oct - was) : big;
            was = mflt.oct;
        }
        if (big > 65536 / 8)
            printf("FAIL faders: the master filter jumps (%.3f octave a block)\n", big / 65536.0), fail++;
    }
    host_fader[2] = 64;
    ui_input();
    ui.send[0] = 20;
    ui.dsend[0] = 10;
    level_pan_apply(0);
    host_fader[1] = 127;                             /* SPACE all the way */
    ui_input();
    if (lay_send[0] != 32767 || lay_dsend[0] != 32767 || ui.send[0] != 20 || ui.dsend[0] != 10)
        printf("FAIL faders: SPACE does not raise the sends, or changes the stored ones (%d)\n", lay_send[0]), fail++;
    ui.fd_until = 0;
    host_fader[1] = 0;
    ui_input();
    if (lay_send[0] != 20 * 32767 / 100)
        printf("FAIL faders: SPACE down does not give the sends back (%d)\n", lay_send[0]), fail++;
    /* the morph by hand: snapshot 1 (level 10, scale 0), snapshot 2 (level 20, scale 4) */
    for (l = 0; l < NLAYER; l++) {
        ui.level[l] = 10;
        level_pan_apply(l);
    }
    ui.scale = 0;
    snap_store(0);
    machine_get(&snap_m1);
    for (l = 0; l < NLAYER; l++) {
        ui.level[l] = 20;
        level_pan_apply(l);
    }
    ui.scale = 4;
    new_cal(2, 0xBEEFu, PATH_OPEN);                  /* (track 3 another sound: through silence at the middle) */
    snap_store(1);
    machine_get(&snap_m2);
    /* not MANUAL: a pad recalls at once; fader 1 does nothing */
    snap_recall(0, 0);
    snap_settle();
    ui.snap_page = 1;
    ui.morph = 0;
    host_fader[0] = 0;
    ui_input();
    snap_tap(1, 30);
    snap_settle();
    if (snap_current() != 1 || fmorph_on())
        printf("FAIL faders: not MANUAL, a pad does not recall at once\n"), fail++;
    snap_tap(0, 30);
    snap_settle();
    /* MANUAL (the morph knob below OFF): a pad tapped is the target, nothing changes until fader 1 moves */
    host_enc[PANEL_ENC[PAGE_K[0]]] = -1;
    ui_input();
    if (ui.morph != MORPH_MANUAL)
        printf("FAIL faders: the morph knob below OFF is not MANUAL (%u)\n", ui.morph), fail++;
    host_fader[0] = 20;                              /* (the fader somewhere low) */
    ui_input();
    snap_tap(1, 30);
    snap_settle();
    machine_get(&snap_now);
    if (!fmorph_on() || snap_morph_target() != 1 || snap_current() != 0)
        printf("FAIL faders: MANUAL, a pad tapped is not the target\n"), fail++;
    fail += machine_diff("MANUAL, the target tapped, the fader not moved", &snap_now, &snap_m1);
    for (b = 20; b <= 127u; b += 6u) {               /* from where it stood to the top */
        host_fader[0] = (uint8_t)b;
        ui_input();
        run_blocks(2, 0);
        for (l = 0; l < NLAYER; l++)
            if (ui.level[l] < 10 || ui.level[l] > 20)
                printf("FAIL faders: the morph goes beyond the two (track %u, %d)\n", l + 1u, ui.level[l]), fail++;
        if ((b >= 20u + (127u - 20u) / 2u + 1u) != (ui.scale == 4u))
            printf("FAIL faders: the scale is not switched at the half-way (fader %u, scale %u)\n", b, ui.scale), fail++;
        if (b > 55u && b < 85u && !lay_duck[2])
            printf("FAIL faders: the new sound does not go through silence (fader %u)\n", b), fail++;
        if (lay_duck[0])
            printf("FAIL faders: a track whose sound stays goes down\n"), fail++;
        if (b == 80u) {
            ui.force = 1;
            ui_draw();
            ppm("build/screens/screen-50-fader-morph.ppm");
        }
    }
    host_fader[0] = 127;
    ui_input();
    snap_settle();
    machine_get(&snap_now);
    fail += machine_diff("fader 1 at the top", &snap_now, &snap_m2);
    if (snap_current() != 1 || fmorph_on())
        printf("FAIL faders: at the top, snapshot 2 is not the current one, or the morph holds on\n"), fail++;
    host_fader[0] = 40;                              /* (moved after: nothing) */
    ui_input();
    snap_settle();
    machine_get(&snap_now);
    fail += machine_diff("fader 1 moved after the end", &snap_now, &snap_m2);
    /* the fader near the top: snapshot 1 tapped, down to the bottom takes the machine there */
    host_fader[0] = 120;
    ui_input();
    snap_tap(0, 30);
    for (b = 120; b > 6u; b -= 6u) {
        host_fader[0] = (uint8_t)b;
        ui_input();
        run_blocks(2, 0);
    }
    host_fader[0] = 0;
    ui_input();
    snap_settle();
    machine_get(&snap_now);
    fail += machine_diff("fader 1 down to the bottom", &snap_now, &snap_m1);
    if (snap_current() != 0 || fmorph_on())
        printf("FAIL faders: at the bottom, snapshot 1 is not the current one, or the morph holds on\n"), fail++;
    ui.snap_page = 0;
    ui.morph = 0;
    host_fader[2] = 30;                              /* (the master filter's dial) */
    ui_input();
    ui.force = 1;
    ui_draw();
    ppm("build/screens/screen-51-fader-filter.ppm");
    host_fader[2] = 64;
    ui_input();
    printf("faders: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* the gesture loops (the sixth top button's pads, eight a track): a pad held arms it (an empty one pressed: nothing);
 * the first move of a knob or fader 2 / 3 records, the pad pressed ends it (its length from that first move) and it
 * loops; played back over and over at its own length, the note loops nothing to it; pressed on and off; an armed pad
 * pressed: armed no more; a recorded one held: emptied and armed again; one emptied, the others' events close up and
 * still play; a session keeps them */
static void gtap(uint32_t p, uint32_t ms)              /* a bottom pad (8 .. 15) down for ms */
{
    host_pads |= 1u << p;
    smk_pad_on[p] = 1;
    ui_input();
    fm1_ms += ms;
    ui_input();
    smk_pad_on[p] = 0;
    ui_input();
}
static void gknob(uint32_t ms, int32_t s)            /* ms on, then K3 (the filter) s clicks, slowly */
{
    fm1_ms += ms;
    host_enc[PANEL_ENC[EN_K1]] = s;
    ui_input();
}
static int8_t gflt_at(uint32_t from, uint32_t ms)    /* the filter ms after from (passes 10 ms apart) */
{
    while ((uint32_t)(fm1_ms - from) < ms) {
        fm1_ms += 10u;
        ui_input();
    }
    return ui.flt[0];
}
static int cmd_gestures(void)
{
    uint32_t fail = 0, t0;
    int8_t a, b, c;
    layers_init();
    ui_init();
    sounds_init();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    ses_fresh(1);
    press_btn(B_FX);
    host_press |= 1u << BTN_GEST;                    /* the sixth top button: the GESTURES pads */
    ui_input();
    ui_leds();
    if (ui.pad_page != PP_GEST || !host_led[BTN_GEST])
        printf("FAIL gestures: the sixth button does not bring the gesture loops on the pads\n"), fail++;
    pads_show();
    if (!padled_rgb[8] || !padled_rgb[15] || (padled_rgb[8] & 0xFFu) < (padled_rgb[8] >> 8 & 0xFFu))
        printf("FAIL gestures: the empty gesture pads are dark, or not sky blue (%06x)\n", padled_rgb[8]), fail++;
    gtap(8u, 50);                                    /* an empty pad pressed: nothing */
    if (gest_armed(0) || gest_has(0, 0) || !str_eq(ui.msg, "HOLD TO ARM"))
        printf("FAIL gestures: an empty pad pressed does something (%s)\n", ui.msg), fail++;
    gtap(8u, 900);                                   /* held: armed */
    if (!gest_armed_on(0, 0) || gest_rec_on(0, 0))
        printf("FAIL gestures: a pad held does not arm it\n"), fail++;
    ui_leds();
    fm1_ms += 3000u;                                 /* (nothing moved: still armed, not recording) */
    ui_input();
    if (!gest_armed_on(0, 0))
        printf("FAIL gestures: armed, it starts without a move\n"), fail++;
    gknob(0, -5);                                    /* the first move: recording, from now (the filter -10) */
    t0 = fm1_ms;
    if (!gest_rec_on(0, 0))
        printf("FAIL gestures: the first move does not start the recording\n"), fail++;
    gknob(300, -10);                                 /* (at ~300 ms the filter to -30) */
    fm1_ms += 100u;
    host_fader[1] = 64;                              /* (at ~400 ms fader 2: SPACE 50) */
    ui_input();
    fm1_ms = t0 + 1000u;
    gtap(8u, 20);                                    /* the end: ~1 s, and it loops */
    if (gest_rec_on(0, 0) || !gest_has(0, 0) || !gest_is_on(0, 0) || gl[0][0].len < 990u || gl[0][0].len > 1040u ||
        gl[0][0].n != 3u)
        printf("FAIL gestures: G1 not recorded as played (%u ms, %u events)\n", gl[0][0].len, gl[0][0].n), fail++;
    ui.flt[0] = 0;                                   /* (by hand: the knob, the fader back) */
    host_fader[1] = 0;
    ui_input();
    t0 = fm1_ms;
    gl[0][0].pos = 0;
    gl[0][0].ix = 0;
    a = gflt_at(t0, 150);
    b = gflt_at(t0, 450);
    if (fd_space != 50u)
        printf("FAIL gestures: fader 2 (SPACE) is not played back (%u)\n", fd_space), fail++;
    ui.flt[0] = 0;
    c = gflt_at(t0, 1000u + 150u);                   /* (round again: the first move again) */
    if (a != -10 || b != -30 || c != -10)
        printf("FAIL gestures: G1 does not play back (%d %d %d)\n", a, b, c), fail++;
    /* the note loops nothing to it: a loop recorded and stopped, it plays on */
    press_btn(B_REC);
    press_key(0, 1);
    run_blocks(100, 0);
    press_key(0, 0);
    press_btn(B_REC);
    run_blocks(10, 0);
    press_btn(B_PLAY);
    run_blocks(10, 0);
    ui.flt[0] = 0;
    gl[0][0].pos = 0;
    gl[0][0].ix = 0;
    if (loop[0].play || loop[0].ntrk != 1u || gflt_at(fm1_ms, 150) != -10)
        printf("FAIL gestures: with the loops stopped it does not play\n"), fail++;
    gtap(8u, 50);                                    /* off */
    ui.flt[0] = 5;
    if (gest_is_on(0, 0) || gflt_at(fm1_ms, 1500) != 5)
        printf("FAIL gestures: G1 off still plays\n"), fail++;
    gtap(8u, 50);                                    /* on again */
    gtap(8u + 7u, 900);                              /* pad 8 armed, then pressed: armed no more */
    gtap(8u + 7u, 20);
    if (gest_armed(0) || gest_has(0, 7))
        printf("FAIL gestures: an armed pad pressed is still armed\n"), fail++;
    /* G1 on track 2 too; then track 1's held (emptied, armed) and let go: track 2's events close up, still play */
    press_btn(B_SEL);
    gtap(8u, 900);
    host_enc[PANEL_ENC[EN_SELECT]] = -3;             /* (its level) */
    ui_input();
    t0 = fm1_ms;
    fm1_ms = t0 + 400u;
    gtap(8u, 20);
    press_btn(B_FX);
    gtap(8u, 900);
    gtap(8u, 20);
    if (gest_has(0, 0) || !gest_has(1, 0) || gl[1][0].first != 0u || gev_used != gl[1][0].n)
        printf("FAIL gestures: emptying G1 of track 1 does not close the store up (%u %u)\n", gl[1][0].first, gev_used), fail++;
    ui.level[1] = 5;
    if (gflt_at(fm1_ms, 600) , ui.level[1] != LEVEL_UNITY - 3)
        printf("FAIL gestures: track 2's loop does not play after the store closed up (%d)\n", ui.level[1]), fail++;
    /* a session keeps them; a new one has none */
    if (ses_save(1) != SES_OK)
        printf("FAIL gestures: not saved\n"), fail++;
    ses_fresh(2);
    if (gest_has(1, 0))
        printf("FAIL gestures: a new session has gesture loops\n"), fail++;
    if (ses_load_slot(1) != SES_OK || !gest_has(1, 0) || gl[1][0].n != 1u || gl[1][0].len < 390u || !gest_is_on(1, 0))
        printf("FAIL gestures: the session does not bring them back\n"), fail++;
    printf("gestures: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* OBRADOR: the eighth engine, chosen with PRESETS; each family sounds (the output in range), a chord's voices end
 * once let go; its eight macros named and felt; the pitch bend moves it; a session keeps its sound in full (the track
 * on it) and as its seed (not); a preset and the clipboard keep it; a preset record of before OBRADOR (HIVE alone in
 * it) leaves its slots empty */
static int cmd_obrador(void)
{
    uint32_t fail = 0, k, g = 0, sec = 44100u / CTL;
    static ob_design_t keep;
    layers_init();
    ui_init();
    sounds_init();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    master_q12 = 4096;
    press_btn(B_FX);
    while (ui.engine[0] != ENG_OB && g++ < NENG) {
        host_enc[PANEL_ENC[EN_PRESET]] = 1;
        ui_input();
    }
    run_blocks(20, 0);
    if (ui.engine[0] != ENG_OB || lay[0].engine != ENG_OB || strcmp(ENG_NAME[ENG_OB], "OBRADOR"))
        printf("FAIL obrador: PRESETS does not reach OBRADOR (%u)\n", ui.engine[0]), fail++;
    if (strcmp(mac_name(0, 0), "CUTOFF") || strcmp(mac_name(0, 3), "DETUNE") || strcmp(mac_name(0, 4), "FILTER ENV") ||
        strcmp(mac_name(0, 7), "VINTAGE"))
        printf("FAIL obrador: its macros are not CUTOFF .. VINTAGE (%s)\n", mac_name(0, 7)), fail++;
    for (k = 0; k < OBK_N; k++) {
        int32_t pk = 0;
        uint32_t b, i;
        new_sound_of((int32_t)k, 0);
        run_blocks(20, 0);
        if (ob_buf[0][ob_pub[0]].kind != k || strcmp(sound_name(0, ENG_OB), OBK_NAME[k]))
            printf("FAIL obrador: no %s drawn\n", OBK_NAME[k]), fail++;
        press_key(0, 1);
        press_key(2, 1);
        press_key(4, 1);
        for (b = 0; b < 2u * sec; b++) {
            run_blocks(1, 0);
            for (i = 0; i < 2u * CTL; i++)
                pk = absi(mix_out[i]) > pk ? absi(mix_out[i]) : pk;
        }
        if (!lsound(0) || pk < 300 || pk > 32767)
            printf("FAIL obrador: %s does not sound, or out of range (peak %d)\n", OBK_NAME[k], pk), fail++;
        press_key(0, 0);
        press_key(2, 0);
        press_key(4, 0);
        run_blocks(12u * sec, 0);
        if (lsound(0))
            printf("FAIL obrador: %s still sounds 12 s after the chord was let go\n", OBK_NAME[k]), fail++;
    }
    {   /* the four macros of the SMK-37's and the wheels: each changes the sound of one voice (rendered alone) */
        static ob_design_t d;
        static ob_voice_t v;
        int32_t out[CTL];
        uint32_t j, b, h0 = 0, h;
        ob_design(&d, OBK_PWM, 777u, PATH_OPEN, GEN_NOW);   /* (its LFO at once: no delay) */
        ob_measure(&d);
        for (j = 0; j <= NMAC; j++) {
            ob_init(&v, 5u);
            ob_note_on(&v, &d, 60, 100, 1);
            if (j < NMAC)
                v.mac[j] = (int8_t)(j == 5u ? MAC_MAX : MAC_MAX / 2);
            h = 2166136261u;
            for (b = 0; b < 400u; b++) {
                if (!ob_render_p(&v, &d, out, CTL, j == NMAC ? 2 * Q16 : 0))
                    memset(out, 0, sizeof out);
                h = (h ^ (uint32_t)out[CTL - 1]) * 16777619u;
            }
            if (j == 0u) {
                ob_init(&v, 5u);
                ob_note_on(&v, &d, 60, 100, 1);
                h0 = 2166136261u;
                for (b = 0; b < 400u; b++) {
                    if (!ob_render_p(&v, &d, out, CTL, 0))
                        memset(out, 0, sizeof out);
                    h0 = (h0 ^ (uint32_t)out[CTL - 1]) * 16777619u;
                }
            }
            if (h == h0)
                printf("FAIL obrador: %s does not change the sound\n", j < NMAC ? ob_mac_name(&d, j) : "the pitch bend"), fail++;
        }
    }
    new_sound_of(OBK_STRINGS, 0);                      /* a session: the track on OBRADOR, its sound in full */
    run_blocks(10, 0);
    ui.mac[0][ENG_OB][6] = 20;
    keep = ob_buf[0][ob_pub[0]];
    if (ses_save(1) != SES_OK)
        printf("FAIL obrador: the session was not saved\n"), fail++;
    new_sound_of(OBK_BASS, 0);
    run_blocks(10, 0);
    ses_load_slot(1);
    run_blocks(10, 0);
    if (ui.engine[0] != ENG_OB || memcmp(&ob_buf[0][ob_pub[0]], &keep, sizeof keep) || ui.mac[0][ENG_OB][6] != 20)
        printf("FAIL obrador: the session does not bring its sound back (engine %u)\n", ui.engine[0]), fail++;
    g = 0;                                            /* .. and on another engine: its seed, the same sound */
    while (ui.engine[0] != ENG_FM && g++ < NENG) {
        host_enc[PANEL_ENC[EN_PRESET]] = -1;
        ui_input();
    }
    ses_save(2);
    ses_load_slot(2);
    run_blocks(10, 0);
    if (memcmp(&ob_buf[0][ob_pub[0]], &keep, sizeof keep))
        printf("FAIL obrador: kept as its seed, the sound does not come back\n"), fail++;
    clip_copy(0);
    clip_paste(3);
    if (memcmp(&ob_buf[3][ob_pub[3]], &keep, sizeof keep))
        printf("FAIL obrador: the clipboard does not copy it\n"), fail++;
    {   /* the presets: HIVE's and OBRADOR's slots share a record; one written before OBRADOR (HIVE's alone) keeps
         * HIVE's and gives OBRADOR none */
        uint32_t num, k0, ne, len;
        int i;
        ses_head_t *hh = (ses_head_t *)ses_chunk;
        if (pre_save(0, ENG_HIVE, 3) != SES_OK || pre_save(0, ENG_OB, 3) != SES_OK)
            printf("FAIL obrador: the presets are not saved\n"), fail++;
        if (pre_kind(ENG_OB, 3) != (int)keep.kind || pre_kind(ENG_HIVE, 3) < 0)
            printf("FAIL obrador: the presets are not kept\n"), fail++;
        pre_where(ENG_OB, &num, &k0, &ne, &len);
        i = ses_find(num);
        if (i < 0)
            printf("FAIL obrador: no preset record\n"), fail++;
        else {                                         /* the record rewritten as before: HIVE's 64 slots alone */
            uint32_t n1 = PRE5_LEN(1u);
            ses_flash_read(SES_LO + ses.sect[i] * SES_SECT, ses_chunk, n1);
            memset(ses_chunk + n1, 0xA5, PRE_SLOTS * PRE5_STRIDE);   /* (what follows in the flash: anything) */
            hh->len = n1;
            hh->seq = ++ses.seq;
            hh->body_crc = ses_crc(ses_chunk + 32u, n1 - 32u, 0);
            hh->head_crc = ses_crc(ses_chunk, 30u, 0);
            ses_write_chunk(num, n1);
            if (pre_kind(ENG_HIVE, 3) < 0 || pre_kind(ENG_OB, 3) >= 0)
                printf("FAIL obrador: a record of before OBRADOR is not read as it was\n"), fail++;
            if (pre_save(0, ENG_OB, 4) != SES_OK || pre_kind(ENG_HIVE, 3) < 0 || pre_kind(ENG_OB, 4) < 0 || pre_kind(ENG_OB, 3) >= 0)
                printf("FAIL obrador: saving into a record of before OBRADOR loses or invents slots\n"), fail++;
        }
    }
    printf("obrador: %s\n", fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

/* every engine's sounds chosen by family (SHIFT + PRESETS) come back the same when kept as their seed: from a
 * session, the track on another engine, and from a preset */
static const void *fam_sound(uint32_t e, uint32_t *size, int32_t *kind)
{
    switch (e) {
    case ENG_FM: *size = sizeof(fm_patch_t), *kind = fm_buf[0][fm_pub[0]].family; return &fm_buf[0][fm_pub[0]];
    case ENG_ANIMA: *size = sizeof(an_design_t), *kind = an_buf[0][an_pub[0]].kind; return &an_buf[0][an_pub[0]];
    case ENG_CAL: *size = sizeof(cal_design_t), *kind = cal_buf[0][cal_pub[0]].kind; return &cal_buf[0][cal_pub[0]];
    case ENG_RUS: *size = sizeof(rus_design_t), *kind = rus_buf[0][rus_pub[0]].kind; return &rus_buf[0][rus_pub[0]];
    case ENG_DRUID: *size = sizeof(dr_design_t), *kind = dr_buf[0][dr_pub[0]].kind; return &dr_buf[0][dr_pub[0]];
    case ENG_BAY: *size = sizeof(ba_design_t), *kind = ba_buf[0][ba_pub[0]].kind; return &ba_buf[0][ba_pub[0]];
    case ENG_HIVE: *size = sizeof(hv_design_t), *kind = hv_buf[0][hv_pub[0]].kind; return &hv_buf[0][hv_pub[0]];
    default: *size = sizeof(ob_design_t), *kind = ob_buf[0][ob_pub[0]].kind; return &ob_buf[0][ob_pub[0]];
    }
}
static void fam_engine(uint32_t e)
{
    uint32_t g = 0;
    while (ui.engine[0] != e && g++ < NENG) {
        host_enc[PANEL_ENC[EN_PRESET]] = e > ui.engine[0] ? 1 : -1;   /* (PRESETS: the engines in turn, no wrap) */
        ui_input();
    }
    run_blocks(20, 0);
}
static int cmd_famseed(void)
{
    static const uint32_t NK[NENG] = {FF_N, AK_N, CS_N, RK_N, DK_N, BK_N, HK_N, OBK_N};
    static uint8_t keep[4096];
    uint32_t fail = 0, e, k, size, checked = 0;
    int32_t kind;
    layers_init();
    ui_init();
    sounds_init();
    memset(host_flash, 0xFF, sizeof host_flash);
    ses_scan(1);
    master_q12 = 4096;
    press_btn(B_FX);
    for (e = 0; e < NENG; e++)
        for (k = 0; k < NK[e]; k++) {
            const void *now;
            fam_engine(e);
            if (ui.engine[0] != e) {
                printf("FAIL famseed: PRESETS does not reach engine %u\n", e), fail++;
                break;
            }
            new_sound_of((int32_t)k, 0);
            run_blocks(20, 0);
            now = fam_sound(e, &size, &kind);
            if (kind != (int32_t)k || size > sizeof keep)
                continue;                              /* (a family no longer drawn: FM's GLISSE, RUBBER) */
            memcpy(keep, now, size);
            checked++;
            if (pre_save(0, e, 1) != SES_OK)
                printf("FAIL famseed: engine %u: the preset was not saved\n", e), fail++;
            new_sound_of((int32_t)((k + 1u) % NK[e]), 0);
            run_blocks(20, 0);
            if (pre_load(0, e, 1) != SES_OK)
                printf("FAIL famseed: engine %u: the preset was not loaded\n", e), fail++;
            run_blocks(20, 0);
            now = fam_sound(e, &size, &kind);
            if (memcmp(now, keep, size))
                printf("FAIL famseed: engine %u family %u: the preset brings another sound back (family %d)\n", e, k, kind), fail++;
            fam_engine((e + 1u) % NENG);               /* the session: the sound kept as its seed */
            memset(host_flash, 0xFF, sizeof host_flash);
            ses_scan(1);
            if (ses_save(1) != SES_OK)
                printf("FAIL famseed: engine %u: the session was not saved\n", e), fail++;
            ses_load_slot(1);
            run_blocks(10, 0);
            now = fam_sound(e, &size, &kind);
            if (memcmp(now, keep, size))
                printf("FAIL famseed: engine %u family %u: the session brings another sound back (family %d)\n", e, k, kind), fail++;
        }
    if (checked < 60u)
        printf("FAIL famseed: only %u sounds checked\n", checked), fail++;
    printf("famseed: %u sounds, %s\n", checked, fail ? "FAILED" : "ok");
    return fail ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "caligula"))
        return cmd_caligula(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "crush"))
        return cmd_crush(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "grain"))
        return cmd_grain(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "filter"))
        return cmd_filter(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "sessions"))
        return cmd_sessions(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "reverb"))
        return cmd_reverb(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "paths"))
        return cmd_paths(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "russolo"))
        return cmd_russolo(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "compat"))
        return cmd_compat();
    if (argc >= 2 && !strcmp(argv[1], "voices"))
        return cmd_voices();
    if (argc >= 2 && !strcmp(argv[1], "evcost"))
        return cmd_evcost();
    if (argc >= 3 && !strcmp(argv[1], "clip"))
        return cmd_clip(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "macdiff"))
        return cmd_macdiff();
    if (argc >= 2 && !strcmp(argv[1], "anstat"))
        return cmd_anstat();
    if (argc >= 2 && !strcmp(argv[1], "anref"))
        return cmd_anref();
    if (argc >= 2 && !strcmp(argv[1], "budget"))
        return cmd_budget();
    if (argc >= 2 && !strcmp(argv[1], "burst"))
        return cmd_burst();
    if (argc >= 2 && !strcmp(argv[1], "ties"))
        return cmd_ties();
    if (argc >= 2 && !strcmp(argv[1], "clicks"))
        return cmd_clicks();
    if (argc >= 3 && !strcmp(argv[1], "chords"))
        return cmd_chords(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "samefam"))
        return cmd_samefam();
    if (argc >= 3 && !strcmp(argv[1], "env"))
        return cmd_env(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "dist"))
        return cmd_dist();
    if (argc >= 3 && !strcmp(argv[1], "druid"))
        return cmd_druid(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "balls"))
        return cmd_balls(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "vary"))
        return cmd_vary();
    if (argc >= 3 && !strcmp(argv[1], "bayarea"))
        return cmd_bayarea(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "hivediv"))
        return cmd_hivediv();
    if (argc >= 3 && !strcmp(argv[1], "mod"))
        return cmd_mod(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "setup"))
        return cmd_setup();
    if (argc >= 3 && !strcmp(argv[1], "cores"))
        return cmd_cores(atoi(argv[2]));
    if (argc >= 2 && !strcmp(argv[1], "gestures"))
        return cmd_gestures();
    if (argc >= 2 && !strcmp(argv[1], "faders"))
        return cmd_faders();
    if (argc >= 2 && !strcmp(argv[1], "playflash"))
        return cmd_playflash();
    if (argc >= 2 && !strcmp(argv[1], "fastfresh"))
        return cmd_fastfresh();
    if (argc >= 2 && !strcmp(argv[1], "looptie"))
        return cmd_looptie();
    if (argc >= 3 && !strcmp(argv[1], "scaledraw"))
        return cmd_scaledraw(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "snaps"))
        return cmd_snaps(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "obrador"))
        return cmd_obrador();
    if (argc >= 2 && !strcmp(argv[1], "famseed"))
        return cmd_famseed();
    if (argc >= 3 && !strcmp(argv[1], "hive"))
        return cmd_hive(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "bricks"))
        return cmd_bricks(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "bkserve"))
        return cmd_bkserve();
    if (argc >= 2 && !strcmp(argv[1], "react"))
        return cmd_react();
    if (argc >= 2 && !strcmp(argv[1], "shadow"))
        return cmd_shadow();
    if (argc >= 2 && !strcmp(argv[1], "warp5"))
        return cmd_warp5();
    if (argc >= 2 && !strcmp(argv[1], "arp"))
        return cmd_arp();
    if (argc >= 2 && !strcmp(argv[1], "tails"))
        return cmd_tails();
    if (argc >= 2 && !strcmp(argv[1], "tails2"))
        return cmd_tails2();
    if (argc >= 2 && !strcmp(argv[1], "keys"))
        return cmd_keys();
    if (argc >= 2 && !strcmp(argv[1], "drone"))
        return cmd_drone();
    if (argc >= 2 && !strcmp(argv[1], "bench"))
        return cmd_bench();
    if (argc >= 2 && !strcmp(argv[1], "xpvel"))
        return cmd_xpvel();
    if (argc >= 2 && !strcmp(argv[1], "seqplay"))
        return cmd_seqplay();
    if (argc >= 2 && !strcmp(argv[1], "looppads"))
        return cmd_looppads();
    if (argc >= 2 && !strcmp(argv[1], "loopvel"))
        return cmd_loopvel();
    if (argc >= 2 && !strcmp(argv[1], "backup"))
        return cmd_backup();
    if (argc >= 2 && !strcmp(argv[1], "glow"))
        return cmd_glow();
    if (argc >= 3 && !strcmp(argv[1], "delay"))
        return cmd_delay(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "loopmodes"))
        return cmd_loopmodes();
    if (argc >= 2 && !strcmp(argv[1], "tracktransp"))
        return cmd_tracktransp();
    if (argc >= 2 && !strcmp(argv[1], "transpose"))
        return cmd_transpose();
    if (argc >= 3 && !strcmp(argv[1], "overdubs"))
        return cmd_overdubs(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "macros"))
        return cmd_macros(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "presets"))
        return cmd_presets(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "latch"))
        return cmd_latch();
    if (argc >= 2 && !strcmp(argv[1], "flows"))
        return cmd_flows();
    if (argc >= 5 && !strcmp(argv[1], "dbg")) {   /* dbg KIND SEED NOTE: a design's controllers, block by block */
        static an_design_t d;
        static an_voice_t av;
        int32_t out[CTL];
        uint32_t b, i, seed = (uint32_t)atoi(argv[3]);
        double mx = 0;
        an_design(&d, atoi(argv[2]), seed, PATH_OPEN, GEN_NOW);
        an_measure(&d);
        printf("out %d filter %d cut %d..%d src %d q %d..%d amp %d..%d src %d env att %d dec %d sus %d\n", d.out, d.filter,
               d.cutoff.lo, d.cutoff.hi, d.cutoff.src, d.q.lo, d.q.hi, d.amp.lo, d.amp.hi, d.amp.src, d.att, d.dec, d.sus);
        an_init(&av, seed);
        an_note_on(&av, &d, pitch_inc(atoi(argv[4]) * 16), 1);
        for (b = 0; b < 8000; b++) {
            an_render(&av, &d, out, CTL);
            for (i = 0; i < CTL; i++)
                if (abs(out[i]) > mx)
                    mx = abs(out[i]);
            if (b % 500 == 0) {
                printf("b %5u env %.3f amp %.3f lA %.2f lFM %.2f idx %.2f cut %5d q %.1f x %.2f y %.2f size %.2f level %.2f pk %.0f\n", b,
                       av.ev / 16777216.0, av.amp / 32768.0, av.lA / 32768.0, av.lFM / 32768.0, av.index / 4096.0,
                       an_at(&d.cutoff, (int32_t[]){Q15, av.f.x, Q15 - av.f.y, av.f.size, av.f.speed, 0, 0, 0, av.f.x, Q15 - av.f.y, 0, 0, 0}),
                       0.0, av.f.x / 32768.0, av.f.y / 32768.0, av.f.size / 32768.0, av.level / 268435456.0, mx);
                mx = 0;
            }
        }
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "render")) {
        cmd_render(argv[2], argc > 3 ? atoi(argv[3]) : 3);
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "mix")) {
        cmd_mix(argv[2]);
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "screens")) {
        cmd_screens(argv[2]);
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "check"))
        return cmd_check();
    fprintf(stderr, "host render DIR [SEEDS] | mix DIR | screens DIR | check\n");
    return 2;
}
