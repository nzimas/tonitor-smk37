/* SPDX-License-Identifier: MPL-2.0 */
/* Bluetooth audio (TONITOR_BT): the keyboard's mix to a speaker or headphones over Bluetooth Classic (A2DP, SBC).
 *
 * The stack is Henri David's own BR/EDR stack from Optimist (w0ts/optimist, GPL-3.0 OR MPL-2.0), as fm1-base
 * (charlesvestal/fm1-base, MPL-2.0) packages it in bt/br: the inquiry, the page, Secure Simple Pairing, L2CAP, AVDTP
 * and AOSP's SBC encoder. The radio's drivers and its calibration at every start are felucca-bsp's (hal/fm1_ble.h,
 * fm1_ble_rf.h, fm1_rf_cal.h, fm1_bredr.h): nothing stored is read, so the stock VM's trims (which Tonitor's own data
 * may have overwritten) are not needed. No JieLi library.
 *
 * Memory: the radio engine's table (DMA) stays in main RAM; the stack's receive ring and audio queue are CPU-only and
 * live in the data cache turned into RAM (hal/fm1_cache.h), only on starts with Bluetooth on (GLOBAL SETUP > AUDIO >
 * BLUETOOTH): with it off the cache is whole and nothing here runs.
 *
 * Part of tonitor.c (the unity build). */
#ifndef TONITOR_BT
#define TONITOR_BT 0
#endif
#if TONITOR_BT

#define FELUCCA_BT_AUDIO 1
#define FELUCCA_FLASH 1                           /* (bt_inq.c asks for it; with BTI_RADIO_TRIMS nothing is read) */
#define FELUCCA_BLE 0                             /* no BLE stack: the radio is BR/EDR's alone */
#define FELUCCA_CDC 0                             /* no console: the probe's printing compiles away */
#define FELUCCA_BT_DIAG 0
#define FELUCCA_DUAL 0                            /* (CPU1 is stopped around the radio's start-up: bta_radio_up) */
#define FELUCCA_BT_AFH 1                          /* the channels a device fails on leave the hopping */
#define IN_POOL                                   /* (the radio table: main RAM, .bss -- the pool is full) */
#define BTI_RING 12u                              /* receptions waiting for the main loop */
#define FM1B_BTA_MEM 1                            /* the ring and the audio queue in a block lent at start (cache RAM) */
#define BT_CRAM __attribute__((section(".cram")))   /* the stack's CPU-only state in the cache's RAM too (app.ld .cram:
                                                   * zeroed by the ways' test; touched only on a start that took them) */
#define BA_ATTR BT_CRAM                           /* (the link's state) */
#define BP_MQ 28u                                 /* the audio packets queued: ~245 ms (fm1-base 40, ~350 ms; Optimist
                                                   * measured 16, 140 ms, too few against a headset's refusals). With the
                                                   * stack's state it fills 5 of the 8 data-cache ways (app.ld CRAM) */

static void con_puts(const char *s) { (void)s; }
static void con_putc(char c) { (void)c; }
static void con_hex(uint32_t v, uint32_t n) { (void)v, (void)n; }
static void con_dec(uint32_t v) { (void)v; }
static uint32_t con_num(const char **p, int *ok)
{
    const char *s = *p;
    uint32_t v = 0, n = 0;
    while (*s == ' ')
        s++;
    for (; *s >= '0' && *s <= '9'; s++, n++)
        v = v * 10u + (uint32_t)(*s - '0');
    *ok = n > 0;
    *p = s;
    return v;
}
static int con_word(const char **p, const char *w)
{
    const char *s = *p;
    while (*s == ' ')
        s++;
    while (*w && *s == *w)
        s++, w++;
    if (*w || (*s && *s != ' '))
        return 0;
    *p = s;
    return 1;
}

static uint8_t flash_ok;                          /* (main.c's: bt_inq.c's VM reader, unused here) */
static int st_read(uint32_t off, void *dst, uint32_t n);
#define SY_TPS_Q8 (24000000u * 256u / 44100u)    /* TIMER4 ticks a sample, Q8 (bt_acl.c's latency figure) */
#include "bt/br/bt_audio.h"
#include "bt/ble/ble_vm.h"                         /* (struct ble_rf_trims) */
static int tn_bt_trims(struct ble_rf_trims *t);
#define BTI_RADIO_TRIMS tn_bt_trims                 /* (bt_inq.c bti_radio_up: the SDK board's constants, 187 measured) */
#include "bt/br/bt_inq.c"

/* the SDK board's values for the three constant records (RF-CALIBRATION.md §3.1, §3.3, §3.4): crystal load, PA bias,
 * Wi-Fi per-rate gains (zero: the defaults kept). Record 187 is measured at every start (fm1_rf_cal_on) */
static const struct ble_rf_trims TN_BT_TRIMS = {{0x0B, 0x0B}, {1, 7, 4, 7, 11, 1, 7}, {0}, {0}};
static int tn_bt_trims(struct ble_rf_trims *t)
{
    *t = TN_BT_TRIMS;
    fm1_rf_cal_on = 1;
    return 1;
}

/* ------------------------------------------------------------ Tonitor's side --- */
#include "fm1_cache_ram.h"
#define TN_BT_WAYS_MAX 5u                         /* the data-cache ways taken at most: 3 stay a cache (ANIMA's wavetables
                                                   * and the other flash data are read through it; app.ld's CRAM is 5) */
_Static_assert(sizeof ((midi_cfg_t *)0)->bt_mem == sizeof bta.mem && sizeof ((midi_cfg_t *)0)->bt_own == sizeof bta.own,
               "midi.c midi_cfg_t bt_*: bt_audio.h's");
#define TN_BT_TRY_MS 20000u                       /* a connect given up after this (pages of ~5 s again till then) */
#define TN_BT_SAVE_MS 3000u                       /* a new key or address kept once this quiet */
static struct {
    uint8_t live;                                 /* this start took the memory and the radio: Bluetooth runs */
    uint8_t want;                                 /* a connect wanted (AUTO at the start, SAVE on a device) */
    uint8_t save;                                 /* the devices to keep (settings record) */
    uint8_t booted;                               /* the start's AUTO connect done */
    uint8_t fail;                                 /* ON but not running: why (TN_BT_F_*) */
    uint32_t want_at, save_at;
    const char *msg;                              /* what happened, on the STATUS row a while */
    uint32_t msg_until;
} tbt;
static void setup_write(void);
enum { TN_BT_F_NONE, TN_BT_F_BOOT, TN_BT_F_WAYS, TN_BT_F_CACHE, TN_BT_F_RADIO };

static int tn_bt_streaming(void) { return tbt.live && bta_state() == BTA_S_STREAMING; }

/* fm1_main, before CPU1 and the interrupts: with BLUETOOTH on, the data cache's ways as RAM (tested), the radio up and
 * calibrated (no flash fetch may race its crystal ramp: CPU1 not started yet), its two interrupts attached (held) */
static uint8_t tn_bt_block[BP_MEM_BYTES] BT_CRAM __attribute__((aligned(4)));   /* the ring and the audio queue */
extern uint8_t _cram_end[];                       /* (app.ld: the .cram objects end; the linker keeps them in CRAM) */
#define TN_BT_CRAM_USE ((uint32_t)(uintptr_t)_cram_end - FM1_CR_LO)
static void tn_bt_boot(void)
{
    uint32_t ways = (TN_BT_CRAM_USE + FM1_CR_WAY - 1u) / FM1_CR_WAY;
    if (!mcfg.bt)
        return;
    if (bootguard.failed) {                       /* (the last start never got far: this one without Bluetooth, as
                                                   * without CPU1 -- a radio that hangs the start cannot lock you out) */
        tbt.fail = TN_BT_F_BOOT;
        return;
    }
    if (ways > TN_BT_WAYS_MAX) {
        tbt.fail = TN_BT_F_WAYS;
        return;
    }
    fm1_cache_ram_init(ways);
    if (fm1_cache_ram_bytes() < TN_BT_CRAM_USE) {
        tbt.fail = TN_BT_F_CACHE;                 /* (the ways would not turn into RAM, or failed the test) */
        return;
    }
    bp_mem_set(tn_bt_block);
    bti_attach();
    fm1_wdt_feed();
    if (!bti_radio_up()) {                        /* (its start-up and calibration: under a second) */
        tbt.fail = TN_BT_F_RADIO;
        return;
    }
    fm1_wdt_feed();
    memcpy(bta.own, mcfg.bt_own, sizeof bta.own);
    bta.own_set = mcfg.bt_own_set;
    memcpy((uint8_t *)bta.mem, mcfg.bt_mem, sizeof bta.mem);
    bta.nmem = mcfg.bt_nmem <= BTA_MEMS ? mcfg.bt_nmem : 0u;
    bta_start(BTA_AUTO);
    tbt.live = 1;
}

static void tn_bt_say(const char *m)
{
    tbt.msg = m;
    tbt.msg_until = fm1_ms + 4000u;
}
static void tn_bt_go(void)                        /* the last device paged (AUTO goes round the remembered ones) */
{
    tbt.want = 1;
    tbt.want_at = fm1_ms;
    (void)bta_page(bta.mem[bta.page_i].addr);
}

/* the main loop */
static void tn_bt_poll(void)
{
    const char *w;
    if (!tbt.live)
        return;
    bti_poll();
    if (bta.key_new) {                            /* (our address made, a device paired or forgotten: kept) */
        bta.key_new = 0;
        memcpy(mcfg.bt_own, bta.own, sizeof mcfg.bt_own);
        mcfg.bt_own_set = bta.own_set;
        memcpy(mcfg.bt_mem, (const uint8_t *)bta.mem, sizeof mcfg.bt_mem);
        mcfg.bt_nmem = bta.nmem;
        tbt.save = 1;
        tbt.save_at = fm1_ms;
    }
    if (tbt.save && (uint32_t)(fm1_ms - tbt.save_at) >= TN_BT_SAVE_MS && bta_state() != BTA_S_PAGING &&
        bta_state() != BTA_S_LINKED && bta_state() != BTA_S_SETUP) {
        tbt.save = 0;                             /* (a flash write: not while a link is being set up) */
        setup_write();
    }
    if (!tbt.booted && fm1_ms >= 1500u) {         /* the start: the last device, if there is one */
        tbt.booted = 1;
        if (bta.nmem)
            tn_bt_go();
    }
    if (bta_rejoin()) {                           /* (paired, let go, connecting again with the key: bt_acl.c) */
        tbt.want = 1;
        tbt.want_at = fm1_ms;
    }
    if ((w = bta_lost()) != 0) {                  /* (the link ended by itself: where it had got to) */
        tn_bt_say(w);
        tbt.want = 0;
    }
    if (!tbt.want)
        return;
    if (bta_state() == BTA_S_STREAMING) {
        tbt.want = 0;
        bta_settle(1);                            /* (the device that answered first in the list now) */
        tn_bt_say("CONNECTED");
        return;
    }
    if ((uint32_t)(fm1_ms - tbt.want_at) >= TN_BT_TRY_MS) {
        tbt.want = 0;
        bta_hangup();
        bta_settle(0);
        tn_bt_say("NO ANSWER");
        return;
    }
    if (bta_state() == BTA_S_REFUSED) {           /* (it answered and said no: not asked again) */
        tbt.want = 0;
        bta_hangup();
        tn_bt_say(bta_gave_up() ? "TIMED OUT" : "REFUSED");
    } else if (bta_state() != BTA_S_PAGING && bta_state() != BTA_S_LINKED && bta_state() != BTA_S_SETUP && bta.nmem) {
        if (bta.tried)
            (void)bta_next();                     /* (the next remembered device, the last one first) */
        (void)bta_page(bta.mem[bta.page_i].addr); /* (a page is ~5 s: again until TN_BT_TRY_MS) */
    }
}

/* the audio ISR: a block of the mix (Q15, after MASTER) -> 1: it went to Bluetooth (the jack silent) */
static int tn_bt_feed(const int32_t *o, uint32_t n) { return tbt.live && bt_audio_feed(o, n); }

/* ---- GLOBAL SETUP > AUDIO > BLUETOOTH (setup.c): after its ON / OFF row, SCAN and the devices */
static void tn_bt_set(int on)
{
    if (!on && tbt.live) {
        tbt.want = 0;
        bta_stop();                               /* (the link let go; the memory stays taken until the next start) */
        tbt.live = 0;
    } else if (on && !tbt.live && fm1_cache_ram_bytes() >= TN_BT_CRAM_USE && bti_st.rf_up) {
        bta_start(BTA_AUTO);                      /* (OFF and ON again in one start: the memory and the radio still up) */
        tbt.booted = 0;
        tbt.live = 1;
    }
}
static uint32_t tn_bt_rows(void)
{
    if (!tbt.live)
        return mcfg.bt ? 1u : 0u;                 /* (ON, not running: "RESTART TO START") */
    return 1u + bta_rows();
}
/* text for the screen's font: capitals, digits and a few signs; the rest a space */
static void tn_bt_text(char *d, const char *s, uint32_t max)
{
    static const char OK[] = " !#%+-./0123456789?";
    uint32_t n = 0, k;
    for (; *s && n + 1u < max; s++) {
        char c = *s >= 'a' && *s <= 'z' ? (char)(*s - 32) : *s;
        int keep = c >= 'A' && c <= 'Z';
        for (k = 0; !keep && OK[k]; k++)
            keep = c == OK[k];
        d[n++] = keep ? c : ' ';
    }
    d[n] = 0;
}
static const char *tn_bt_status(void)             /* the BLUETOOTH page's title: what happened a moment ago, or the state */
{
    static const char *const ST[] = {"", "SCANNING", "", "", "CONNECTING", "PAIRING", "SETTING UP", "PLAYING",
                                     "REFUSED", "", "NO ANSWER", ""};
    uint32_t st;
    if (!tbt.live)
        return "";
    if (tbt.msg && (int32_t)(tbt.msg_until - fm1_ms) > 0)
        return tbt.msg;
    st = bta_state();
    return st < NELEM(ST) ? ST[st] : "";
}
/* row k after POWER: SCAN, then the devices (the remembered ones first): a name cut to fit, ON while it plays, ...
 * while it connects */
static void tn_bt_row(uint32_t k, char *name, char *val)
{
    int r;
    uint32_t n;
    val[0] = 0;
    if (!tbt.live) {                              /* (ON: from the next start, RESTART; or why it could not start) */
        static const char *const F[] = {"RESTART", "SKIPPED", "NO ROOM", "NO CACHE", "NO RADIO"};
        str_cpy(name, F[tbt.fail < NELEM(F) ? tbt.fail : 0], 18);
        if (tbt.fail == TN_BT_F_CACHE)
            fmt_int(val, (int32_t)fm1_cr.status);
        return;
    }
    if (!k) {
        str_cpy(name, bta_state() == BTA_S_SCANNING ? "SCANNING" : "SCAN", 18);
        return;
    }
    r = bta_row(k - 1u);
    if (r >= 0 && r == bta.page_i) {              /* (the device paged, linked or playing) */
        uint32_t st = bta_state();
        str_cpy(val, st == BTA_S_STREAMING ? "ON" : st >= BTA_S_PAGING && st <= BTA_S_SETUP ? "..." : "", 4);
    }
    tn_bt_text(name, r >= 0 ? bta.mem[r].name : bta_dev_name((uint32_t)(-1 - r)), 18);
    for (n = str_len(name); n && text_w(&FONT_S, name) + (val[0] ? text_w(&FONT_S, val) + 8 : 0) > 216; )
        name[--n] = 0;                            /* (cut to fit beside the value: the font is wide) */
    while (n && name[n - 1u] == ' ')
        name[--n] = 0;
    if (!n)
        str_cpy(name, "DEVICE", 18);
}
static void tn_bt_press(uint32_t k)
{
    int r;
    if (!tbt.live)
        return;
    if (!k) {                                     /* SCAN */
        tbt.want = 0;
        bta_scan(1);
        return;
    }
    r = bta_row(k - 1u);
    if (r >= 0 && r == bta.page_i && bta_state() >= BTA_S_PAGING && bta_state() <= BTA_S_STREAMING) {
        tbt.want = 0;                             /* (the connected one: let go) */
        bta_hangup();
        tn_bt_say("DISCONNECTED");
        return;
    }
    bta_pick_row(k - 1u);                         /* (it becomes the last device, its key kept) */
    tbt.want = 1;
    tbt.want_at = fm1_ms;
}
static int32_t tn_bt_sig(void)                    /* (what the rows show: drawn again when it changes) */
{
    const char *m;
    if (!tbt.live)
        return mcfg.bt;                           /* (bta lives in the cache's RAM: not read on a start without it) */
    m = tbt.msg && (int32_t)(tbt.msg_until - fm1_ms) > 0 ? tbt.msg : 0;
    return (int32_t)(tbt.live * 1000003u + bta.n * 7919u + bta_state() * 131u + bta.nmem * 17u + bta.page_i +
                     (uint32_t)(uintptr_t)m);
}

/* ---- over USB-MIDI, for a check from a computer (tools/bt_probe.py): F0 7D 4C 41 cmd [arg] F7, each answer a line
 * F0 7D 4C 41 10 <text> F7, then F0 7D 4C 41 11 F7.  1 status  3 scan  5 the rows (remembered, then found)
 * 2 v: POWER on / off (kept)  4: restart the keyboard  6 i: connect row i  9 let go */
static void tn_bt_line(const char *t)
{
    uint8_t f[64];
    uint32_t n = 0;
    f[n++] = 0xF0; f[n++] = 0x7D; f[n++] = 0x4C; f[n++] = 0x41; f[n++] = 0x10;
    while (*t && n < sizeof f - 1u)
        f[n++] = (uint8_t)(*t++ & 0x7Fu);
    f[n++] = 0xF7;
    (void)ota_wire_send(f, n);
}
static char *tn_bt_put(char *b, const char *k, int32_t v)
{
    str_cpy(b, k, 16);
    b += str_len(b);
    fmt_int(b, v);
    b += str_len(b);
    *b++ = ' ';
    *b = 0;
    return b;
}
static int tn_bt_frame(const uint8_t *p, uint32_t n)
{
    static const uint8_t end[6] = {0xF0, 0x7D, 0x4C, 0x41, 0x11, 0xF7};
    char b[64], *q = b;
    uint32_t i;
    if (n < 4u || p[0] != 0x7Du || p[1] != 0x4Cu || p[2] != 0x41u)
        return 0;
    switch (p[3]) {
    case 1:
        q = tn_bt_put(q, "on ", mcfg.bt);
        q = tn_bt_put(q, "live ", tbt.live);
        q = tn_bt_put(q, "fail ", tbt.fail);
        q = tn_bt_put(q, "cache ", (int32_t)fm1_cr.status);
        q = tn_bt_put(q, "ways ", (int32_t)fm1_cr.ways);
        if (tbt.live) {
            q = tn_bt_put(q, "st ", (int32_t)bta_state());
            q = tn_bt_put(q, "found ", bta.n);
            q = tn_bt_put(q, "known ", bta.nmem);
        }
        tn_bt_line(b);
        q = b;
        q = tn_bt_put(q, "rf ", (int32_t)bti_st.rf_up);
        q = tn_bt_put(q, "scan ", fm1_rfc_scan_rc);
        q = tn_bt_put(q, "trim ", fm1_rfc_trim_rc);
        q = tn_bt_put(q, "fhs ", (int32_t)bti_st.fhs);
        q = tn_bt_put(q, "eir ", (int32_t)bti_st.eir);
        q = tn_bt_put(q, "drop ", (int32_t)bti_st.dropped);
        tn_bt_line(b);
        break;
    case 2:
        if (n >= 5u) {
            mcfg.bt = (uint8_t)(p[4] != 0u);
            tn_bt_set(mcfg.bt);
            setup_write();
        }
        break;
    case 3:
        if (tbt.live)
            tn_bt_press(0);
        break;
    case 4:
        (void)ota_wire_send(end, sizeof end);
        fm1_delay_ms(300);                        /* (the answer out first) */
        bootguard_clear(&bootguard);              /* (asked for: not a failed start, so the next one keeps Bluetooth) */
        fm1_reboot();
        break;
    case 5:
        if (tbt.live)
            for (i = 0; i < bta_rows(); i++) {
                char v[14];
                tn_bt_row(i + 1u, b, v);
                str_cpy(b + str_len(b), " ", 2);
                str_cpy(b + str_len(b), v, 14);
                tn_bt_line(b);
            }
        break;
    case 6:
        if (tbt.live && n >= 5u)
            tn_bt_press(p[4] + 1u);
        break;
    case 9:
        if (tbt.live) {
            tbt.want = 0;
            bta_hangup();
        }
        break;
    default:
        break;
    }
    (void)ota_wire_send(end, sizeof end);
    return 1;
}

#else
static int tn_bt_frame(const uint8_t *p, uint32_t n) { (void)p, (void)n; return 0; }
static void tn_bt_boot(void) {}
static void tn_bt_poll(void) {}
static int tn_bt_feed(const int32_t *o, uint32_t n) { (void)o, (void)n; return 0; }
#endif /* TONITOR_BT */
