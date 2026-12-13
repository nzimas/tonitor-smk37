/* SPDX-License-Identifier: GPL-3.0-only
 * TONITOR: GLOBAL SETUP (0.51, after BIGORNA builds 46-48): the settings of the machine, not of a session, kept as a
 * record of the sessions' store (number SET_NUM). SHIFT + SAVE opens it; a track's button leaves it. Its sections --
 * MIDI, for now -- then each one's parts, then their rows: PRESETS through them, SAVE into one; on a row SAVE moves
 * the focus to its value, PRESETS changes it, SAVE sets it; SHIFT + SAVE leaves a value as it was, or goes back a
 * level (from the top, out). Each level below the top begins with BACK: SAVE on it goes back a level; a level opens
 * on the entry below it. Left, what changed is written.
 *
 *   MIDI   IN CHAN    TRACK 1 .. 6, AUTO (the chosen track)     OFF, 1 .. 16
 *          OUT CHAN   TRACK 1 .. 6                              OFF, 1 .. 16
 *          RECEIVE    NOTES, CC                                 ON / OFF
 *          SEND       NOTES, CC                                 ON / OFF
 *          PORTS      USB IN, TRS OUT (the 3.5 mm jack: MIDI OUT)  ON / OFF
 *          (the SMK-37 has no MIDI IN jack: MIDI in over USB only; what is sent goes out over USB and the jack)
 *   VELOCITY  KEYS    CURVE                                     EVEN, SOFT (light touch), HARD (firm), FIXED
 *                     LOWEST, HIGHEST (the range it maps into)  1 .. 127
 *                     FIXED (every note, the curve FIXED)       1 .. 127
 *   AUDIO     USB     OUT                                       STEREO (the mix) / TRACKS (the six, each mono):
 *                                                               the keyboard leaves the USB a moment and comes back
 *             BLUETOOTH  POWER                                  ON / OFF: the mix to a Bluetooth speaker or headphones
 *                                                               (bta.c), from the next start (its memory is taken then)
 *                        SCAN, then the devices                 SAVE: a scan (10 s); SAVE on a device connects to it
 *                                                               (pairing the first time), on the connected one lets go
 *
 * And what the settings do in the main loop: MIDI in routed by channel to the tracks (midi_take), its CCs set the
 * tracks' level, pan, macros, filter and sends; the same sent out when they change (midi_poll). */

#define SET_NUM (PRE_NUM + 2u)                   /* (the record's number: after the presets' two) */
#define SET_FORMAT 4u                            /* 4: BLUETOOTH; 3: AUDIO; 2: VELOCITY (format 1: the MIDI settings only) */
#define SET_LEN (32u + sizeof(midi_cfg_t))
#define SET_LEN1 (32u + __builtin_offsetof(midi_cfg_t, vel_curve))
#define SET_LEN2 (32u + __builtin_offsetof(midi_cfg_t, usb_aud))
#define SET_LEN3 (32u + __builtin_offsetof(midi_cfg_t, bt))
enum { SK_ONOFF, SK_CHAN, SK_VCURVE, SK_VEL, SK_USBA };   /* (a value: ON / OFF; OFF, 1 .. 16; a curve; 1 .. 127;
                                                            * STEREO / TRACKS) */
static const char *const VC_NAME[VC_N] = {"EVEN", "SOFT", "HARD", "FIXED"};   /* (short: beside CURVE on its row) */
typedef struct { const char *name; uint8_t off, kind; } set_row_t;
#define SR(n, f, k) {n, (uint8_t)__builtin_offsetof(midi_cfg_t, f), k}
static const set_row_t SET_IN[] = {SR("TRACK 1", in_ch[0], SK_CHAN), SR("TRACK 2", in_ch[1], SK_CHAN),
                                   SR("TRACK 3", in_ch[2], SK_CHAN), SR("TRACK 4", in_ch[3], SK_CHAN),
                                   SR("TRACK 5", in_ch[4], SK_CHAN), SR("TRACK 6", in_ch[5], SK_CHAN),
                                   SR("AUTO", auto_ch, SK_CHAN)};
static const set_row_t SET_OUT[] = {SR("TRACK 1", out_ch[0], SK_CHAN), SR("TRACK 2", out_ch[1], SK_CHAN),
                                    SR("TRACK 3", out_ch[2], SK_CHAN), SR("TRACK 4", out_ch[3], SK_CHAN),
                                    SR("TRACK 5", out_ch[4], SK_CHAN), SR("TRACK 6", out_ch[5], SK_CHAN)};
static const set_row_t SET_RCV[] = {SR("NOTES", rcv_note, SK_ONOFF), SR("CC", rcv_cc, SK_ONOFF)};
static const set_row_t SET_SND[] = {SR("NOTES", send_note, SK_ONOFF), SR("CC", send_cc, SK_ONOFF)};
static const set_row_t SET_PORT[] = {SR("USB IN", usb_in, SK_ONOFF), SR("TRS OUT", trs_out, SK_ONOFF)};
static const set_row_t SET_VEL[] = {SR("CURVE", vel_curve, SK_VCURVE), SR("LOWEST", vel_lo, SK_VEL),
                                    SR("HIGHEST", vel_hi, SK_VEL), SR("FIXED", vel_fix, SK_VEL)};
static const set_row_t SET_AUD[] = {SR("OUT", usb_aud, SK_USBA)};
static const set_row_t SET_BT[] = {SR("POWER", bt, SK_ONOFF)};   /* (then SCAN and the devices: bta.c's rows) */
#define SET_NPART 8u
#define SET_PART_BT 7u
static const struct { const char *name; const set_row_t *rows; uint8_t n, sec; } SET_PART[SET_NPART] = {
    {"IN CHAN", SET_IN, NELEM(SET_IN), 0}, {"OUT CHAN", SET_OUT, NELEM(SET_OUT), 0}, {"RECEIVE", SET_RCV, NELEM(SET_RCV), 0},
    {"SEND", SET_SND, NELEM(SET_SND), 0}, {"PORTS", SET_PORT, NELEM(SET_PORT), 0}, {"KEYS", SET_VEL, NELEM(SET_VEL), 1},
    {"USB", SET_AUD, NELEM(SET_AUD), 2}, {"BLUETOOTH", SET_BT, NELEM(SET_BT), 2}};
static const char *const SET_SECTION[3] = {"MIDI", "VELOCITY", "AUDIO"};
/* the parts of section sec: how many, and the k-th's place in SET_PART */
static uint32_t set_nparts(uint32_t sec)
{
    uint32_t i, n = 0;
    for (i = 0; i < SET_NPART; i++)
        n += SET_PART[i].sec == sec;
    return n;
}
static uint32_t set_part_at(uint32_t sec, uint32_t k)
{
    uint32_t i;
    for (i = 0; i < SET_NPART; i++)
        if (SET_PART[i].sec == sec && !k--)
            return i;
    return 0;
}
/* a row's range: its lowest and highest value */
static int32_t set_lo(const set_row_t *r) { return r->kind == SK_VEL ? 1 : 0; }
static int32_t set_hi(const set_row_t *r)
{
    return r->kind == SK_ONOFF || r->kind == SK_USBA ? 1 : r->kind == SK_CHAN ? 16 : r->kind == SK_VCURVE ? VC_N - 1 : 127;
}
#define C_SET RGB(150, 200, 255)

/* BLUETOOTH's rows after its own (SCAN, the devices): bta.c's, none without it */
#ifndef TONITOR_BT
#define TONITOR_BT 0
#endif
#if TONITOR_BT
static uint32_t tn_bt_rows(void);
static void tn_bt_row(uint32_t k, char *name, char *val);
static void tn_bt_press(uint32_t k);
static int32_t tn_bt_sig(void);
static void tn_bt_set(int on);
static const char *tn_bt_status(void);
#else
static uint32_t tn_bt_rows(void) { return 0; }
static void tn_bt_row(uint32_t k, char *name, char *val) { (void)k, (void)name, (void)val; }
static void tn_bt_press(uint32_t k) { (void)k; }
static int32_t tn_bt_sig(void) { return 0; }
static void tn_bt_set(int on) { (void)on; }
static const char *tn_bt_status(void) { return ""; }
#endif
/* the rows of part p: its own, then (BLUETOOTH) the extra ones */
static uint32_t set_nrows(uint32_t p) { return SET_PART[p].n + (p == SET_PART_BT ? tn_bt_rows() : 0u); }

static struct {
    uint8_t lvl;                 /* 0 the sections, 1 a section's parts, 2 a part's rows */
    uint8_t sec, part, row;      /* (part: the part entered; on its list pc, 0 BACK; row: 0 BACK, then the rows) */
    uint8_t pc;
    uint8_t edit;                /* the focus on the row's value .. */
    int16_t val;                 /* .. as it is being set */
    uint8_t dirty;               /* changed since read */
    uint8_t was;                 /* (the page was up) */
    int32_t shown;
} set;

/* ------------------------------------------------------------ store --- */
static void setup_write(void)
{
    ses_head_t *h = (ses_head_t *)ses_chunk;
    if (!ses.ok)
        return;
    memset(ses_chunk, 0, SET_LEN);
    memcpy(ses_chunk + 32u, &mcfg, sizeof mcfg);
    h->magic = SES_MAGIC;
    h->num = (uint16_t)SET_NUM;
    h->format = SET_FORMAT;
    h->len = SET_LEN;
    h->seq = ++ses.seq;
    h->body_crc = ses_crc(ses_chunk + 32u, SET_LEN - 32u, 0);
    h->head_crc = ses_crc(ses_chunk, 30u, 0);
    if (ses_write_chunk(SET_NUM, SET_LEN) == SES_OK)
        set.dirty = 0;
}
static void setup_load(void)                     /* (the start, a restore: the settings as last left, or the defaults) */
{
    static const midi_cfg_t D = MIDI_CFG0;
    midi_cfg_t c;
    ses_head_t h;
    uint32_t i, r;
    int at;
    mcfg = D;
    if (!ses.ok || (at = ses_find(SET_NUM)) < 0)
        return;
    ses_flash_read(SES_LO + ses.sect[at] * SES_SECT, &h, sizeof h);
    if (!(h.format == SET_FORMAT && h.len == SET_LEN) && !(h.format == 3u && h.len == SET_LEN3) &&
        !(h.format == 2u && h.len == SET_LEN2) && !(h.format == 1u && h.len == SET_LEN1))
        return;
    c = D;                                       /* (format 1: VELOCITY as the defaults; 1 and 2: AUDIO, STEREO; 1 .. 3:
                                                  * BLUETOOTH off, no devices) */
    ses_flash_read(SES_LO + ses.sect[at] * SES_SECT + 32u, &c, h.len - 32u);
    if (ses_crc((const uint8_t *)&c, h.len - 32u, 0) != h.body_crc)
        return;
    for (i = 0; i < SET_NPART; i++)              /* (each value in its range, or the default) */
        for (r = 0; r < SET_PART[i].n; r++) {
            const set_row_t *w = &SET_PART[i].rows[r];
            uint8_t *v = (uint8_t *)&c + w->off;
            if ((int32_t)*v < set_lo(w) || (int32_t)*v > set_hi(w))
                *v = *((const uint8_t *)&D + w->off);
        }
    mcfg = c;
    smo_on(mcfg.trs_out);
}

/* ------------------------------------------------------------ page --- */
static uint8_t *set_ptr(const set_row_t *r) { return (uint8_t *)&mcfg + r->off; }
static void set_text(const set_row_t *r, int32_t v, char *b)
{
    if (r->kind == SK_USBA)
        str_cpy(b, v ? "TRACKS" : "STEREO", 8);
    else if (r->kind == SK_ONOFF)
        str_cpy(b, v ? "ON" : "OFF", 4);
    else if (r->kind == SK_VCURVE)
        str_cpy(b, VC_NAME[v < VC_N ? v : 0], 8);
    else if (r->kind == SK_VEL)
        fmt_int(b, v);
    else if (!v)
        str_cpy(b, "OFF", 4);
    else
        fmt_int(b, v);
}
static void setup_open(void)
{
    ui.set_page = 1;
    set.lvl = 0;
    set.edit = 0;
    ui.rv_page = ui.ses_page = ui.snap_page = ui.sc_page = ui.env_page = ui.bb_page = ui.bl_page = ui.pre_page = ui.mod_page = 0;
    ui.force = 1;
}
/* SAVE (SHIFT: back) on the page */
static void setup_press(int sh)
{
    ui.force = 1;
    if (sh) {
        if (set.edit)
            set.edit = 0;                        /* (the value as it was) */
        else if (set.lvl)
            set.lvl--;
        else
            ui.set_page = 0;
        return;
    }
    if (set.lvl == 0u) {
        set.lvl = 1;
        set.pc = 1;
    } else if (set.lvl == 1u && !set.pc)         /* (BACK) */
        set.lvl = 0;
    else if (set.lvl == 1u) {
        set.lvl = 2;
        set.part = (uint8_t)set_part_at(set.sec, set.pc - 1u);
        set.row = 1;
        set.edit = 0;
    } else if (!set.edit && !set.row)            /* (BACK) */
        set.lvl = 1;
    else if (!set.edit && set.row > SET_PART[set.part].n)
        tn_bt_press(set.row - 1u - SET_PART[set.part].n);   /* (BLUETOOTH's SCAN or a device) */
    else if (!set.edit) {
        set.edit = 1;
        set.val = *set_ptr(&SET_PART[set.part].rows[set.row - 1u]);
    } else {
        uint8_t *p = set_ptr(&SET_PART[set.part].rows[set.row - 1u]);
        set.edit = 0;
        if (*p != (uint8_t)set.val) {
            if (p == &mcfg.send_note && !set.val)
                ev_post(EV_MIDI_OFF, 0, 0, 0);   /* (the notes sent on: off, before nothing is sent) */
            *p = (uint8_t)set.val;
            set.dirty = 1;
            if (p == &mcfg.trs_out)
                smo_on(mcfg.trs_out);            /* (ON: the jack tried again) */
            if (p == &mcfg.bt) {
                tn_bt_set(mcfg.bt);              /* (OFF: let go at once; ON: from the next start) */
                setup_write();
            }
        }
    }
}
static void setup_preset(int32_t s)
{
    if (set.lvl == 0u)
        set.sec = (uint8_t)clampi((int32_t)set.sec + s, 0, (int32_t)NELEM(SET_SECTION) - 1);
    else if (set.lvl == 1u)
        set.pc = (uint8_t)clampi((int32_t)set.pc + s, 0, (int32_t)set_nparts(set.sec));
    else if (!set.edit)
        set.row = (uint8_t)clampi((int32_t)set.row + s, 0, (int32_t)set_nrows(set.part));
    else
        set.val = (int16_t)clampi(set.val + s, set_lo(&SET_PART[set.part].rows[set.row - 1u]),
                                  set_hi(&SET_PART[set.part].rows[set.row - 1u]));
}
/* each pass: the page left (a track's button, SHIFT + SAVE), what changed written */
static void setup_poll(void)
{
#if defined(FELUCCA_UAC) && FELUCCA_UAC
    if (usb.up && (mcfg.usb_aud ? UAC_NMAX : 2u) != uac_nch)
        usb_reconnect(mcfg.usb_aud ? UAC_NMAX : 2u);   /* (AUDIO changed, or restored: the new device, at once) */
#endif
    if (ui.set_page)
        set.was = 1;
    else if (set.was) {
        set.was = 0;
        set.edit = 0;
        if (set.dirty)
            setup_write();
    }
}
static void set_title(const char *t)
{
    cv_begin(240, 55, C_BLACK);
    cv_text_fit((50 - (int32_t)FONT_S.h) / 2, &FONT_S, t, C_SET);
    cv_rect(0, 52, 240, 3, C_SET);
    cv_blit(0, 0);
}
/* row r of five: a name, and a value at the right (the value being set in a white field) */
static void set_line(uint32_t r, const char *name, const char *val, int chosen, int focus)
{
    int32_t y = (37 - (int32_t)FONT_S.h) / 2;
    cv_begin(240, 37, chosen && !focus ? C_WHITE : C_BLACK);
    if (focus) {                                 /* (the white field as wide as the value needs) */
        int32_t x = val && val[0] ? 232 - text_w(&FONT_S, val) - 8 : 160;
        x = x < 160 ? x : 160;
        cv_rect(x, 1, 240 - x, 35, C_WHITE);
    }
    if (name)
        cv_text(8, y, &FONT_S, name, chosen && !focus ? C_BLACK : C_WHITE);
    if (val && val[0])
        cv_text(232 - text_w(&FONT_S, val), y, &FONT_S, val, chosen || focus ? C_BLACK : C_SET);
    cv_rect(0, 36, 240, 1, RGB(50, 50, 50));
    cv_blit(0, 55 + 37 * r);
}
static void setup_draw(void)
{
    uint32_t n, sel, top, r;
    int32_t key = set.lvl * 1000000 + set.sec * 100000 + set.part * 10000 + set.pc * 1000 + set.row * 100 +
                  set.edit * 50 + set.val + (set.lvl == 2u && set.part == SET_PART_BT ? tn_bt_sig() * 7 : 0);
    char t[28];
    if (!ui.force && key == set.shown)
        return;
    set.shown = key;
    if (set.lvl == 0u) {
        set_title("GLOBAL SETUP");
        n = NELEM(SET_SECTION);
        sel = set.sec;
    } else if (set.lvl == 1u) {
        set_title(SET_SECTION[set.sec]);
        n = set_nparts(set.sec) + 1u;            /* (BACK, then the section's parts) */
        sel = set.pc;
    } else {
        str_cpy(t, SET_SECTION[SET_PART[set.part].sec], sizeof t);
        str_cpy(t + str_len(t), " ", 2);
        str_cpy(t + str_len(t), SET_PART[set.part].name, sizeof t - str_len(t));
        if (set.part == SET_PART_BT)
            str_cpy(t, "AUDIO BT", sizeof t);    /* ("AUDIO BLUETOOTH" is too long for the title) */
        if (set.part == SET_PART_BT && tn_bt_status()[0]) {
            str_cpy(t, "BT ", sizeof t);         /* (BLUETOOTH's page: what the link does, in the title) */
            str_cpy(t + 3, tn_bt_status(), sizeof t - 3u);
        }
        set_title(t);
        if (set.row > set_nrows(set.part))
            set.row = (uint8_t)set_nrows(set.part);   /* (BLUETOOTH's list shorter now) */
        n = set_nrows(set.part) + 1u;            /* (BACK, then the rows) */
        sel = set.row;
    }
    top = n <= 5u || sel < 2u ? 0u : sel > n - 3u ? n - 5u : sel - 2u;
    for (r = 0; r < 5u; r++) {
        uint32_t i = top + r;
        char v[14], nm[20];
        if (i >= n) {
            set_line(r, 0, 0, 0, 0);
            continue;
        }
        if (set.lvl == 0u)
            set_line(r, SET_SECTION[i], 0, i == sel, 0);
        else if (!i)
            set_line(r, "BACK", 0, i == sel, 0);
        else if (set.lvl == 1u)
            set_line(r, SET_PART[set_part_at(set.sec, i - 1u)].name, 0, i == sel, 0);
        else if (i > SET_PART[set.part].n) {
            tn_bt_row(i - 1u - SET_PART[set.part].n, nm, v);
            set_line(r, nm, v, i == sel, 0);
        } else {
            const set_row_t *w = &SET_PART[set.part].rows[i - 1u];
            set_text(w, set.edit && i == sel ? set.val : *set_ptr(w), v);
            set_line(r, w->name, v, i == sel, set.edit && i == sel);
        }
    }
}

/* ------------------------------------------------------------ MIDI --- */
/* the CCs a track answers to, and sends: its level, pan, the four macros (EDIT's, on its engine's sound), the filter,
 * the reverb and delay sends */
#define MCC_N 13u
static const uint8_t MIDI_CC[MCC_N] = {7, 10, 16, 17, 18, 19, 74, 91, 92, 20, 21, 22, 23};   /* (macros 5 .. 8: 20 .. 23, last) */
#define MCC_MAC(i) ((i) < 6u ? (i) - 2u : (i) - 9u + 4u)   /* (the macro of CC index i: 2 .. 5, 9 .. 12) */
static uint8_t mcc_last[NLAYER][MCC_N];          /* (each one's value as last sent or received: no echo) */
static uint32_t mcc_val(uint32_t t, uint32_t i)  /* track t's parameter i as a CC value, 0 .. 127 */
{
    int32_t v;
    if (i == 0u)
        v = ui.level[t] * 127 / LEVEL_MAX;
    else if (i == 1u)
        v = 64 + ui.pan[t] * 63 / PAN_MAX;
    else if (i < 6u || i >= 9u)
        v = 64 + ui.mac[t][ui.engine[t]][MCC_MAC(i)] * 63 / MAC_MAX;
    else if (i == 6u)
        v = 64 + ui.flt[t] * 63 / FLT_MAX;
    else
        v = (i == 7u ? ui.send[t] : ui.dsend[t]) * 127 / 100;
    return (uint32_t)clampi(v, 0, 127);
}
static void mcc_set(uint32_t t, uint32_t cc, uint32_t v)
{
    uint32_t i;
    int32_t c = (int32_t)v - 64;
    for (i = 0; i < MCC_N && MIDI_CC[i] != cc; i++)
        ;
    if (i == MCC_N)
        return;
    if (i == 0u)
        ui.level[t] = (int8_t)((v * LEVEL_MAX + 63u) / 127u);
    else if (i == 1u)
        ui.pan[t] = (int8_t)clampi(c * PAN_MAX / 63, -PAN_MAX, PAN_MAX);
    else if (i < 6u || i >= 9u) {
        ui.mac[t][ui.engine[t]][MCC_MAC(i)] = (int8_t)clampi(c * MAC_MAX / 63, -MAC_MAX, MAC_MAX);
        mac_apply(t);
    } else if (i == 6u)
        ui.flt[t] = (int8_t)clampi(c * FLT_MAX / 63, -FLT_MAX, FLT_MAX);
    else if (i == 7u)
        ui.send[t] = (int8_t)((v * 100u + 63u) / 127u);
    else
        ui.dsend[t] = (int8_t)((v * 100u + 63u) / 127u);
    level_pan_apply(t);
    mcc_last[t][i] = (uint8_t)mcc_val(t, i);      /* (as it now reads: not sent back) */
    if (t == ui.sel)
        ui.force = 1;
}
/* the MIDI in: by port, then by channel to the tracks (each its IN channel; AUTO's to the chosen one) */
static void midi_take(void)
{
    while (mi_r != mi_w) {
        uint32_t pkt = midi_in_q[mi_r % MQ], cin = pkt & 15u, trs = (pkt >> 4) & 15u;
        uint32_t ch = ((pkt >> 8) & 15u) + 1u, d1 = (pkt >> 16) & 0x7Fu, d2 = (pkt >> 24) & 0x7Fu, m = 0, t;
        RING_PUBLISH();
        mi_r++;
        if (trs || !mcfg.usb_in)                 /* (USB only: the SMK-37 has no MIDI IN jack) */
            continue;
        if (mcfg.auto_ch == ch)
            m |= 1u << ui.sel;
        for (t = 0; t < NLAYER; t++)
            if (mcfg.in_ch[t] == ch)
                m |= 1u << t;
        if (cin == 9u && d2) {
            if (!mcfg.rcv_note || !m)
                continue;
            for (t = 0; t < NLAYER; t++)
                if (ui.midi_mask[d1] >> t & 1u)
                    note_release(t, d1);
            ui.midi_mask[d1] = (uint8_t)m;
            press_vel = (uint8_t)(d2 < 127u ? d2 : 0u);
            for (t = 0; t < NLAYER; t++)
                if (m >> t & 1u)
                    note_press(t, d1);
            press_vel = 0;
        } else if (cin == 8u || cin == 9u) {
            for (t = 0; t < NLAYER; t++)
                if (ui.midi_mask[d1] >> t & 1u)
                    note_release(t, d1);
            ui.midi_mask[d1] = 0;
        } else if (cin == 0xBu && mcfg.rcv_cc)
            for (t = 0; t < NLAYER; t++)
                if (m >> t & 1u)
                    mcc_set(t, d1, d2);
    }
}
/* each pass: what changed on the tracks (from the knobs, a session, MIDI) sent as CCs on their OUT channels, a few
 * at a time */
static void midi_poll(void)
{
    uint32_t t, i, n = 0;
    if (!mcfg.send_cc)
        return;
    for (t = 0; t < NLAYER; t++)
        for (i = 0; i < MCC_N; i++) {
            uint32_t v = mcc_val(t, i), ch = mcfg.out_ch[t];
            if (v == mcc_last[t][i])
                continue;
            if (!ch || n >= 8u)
                continue;
            mcc_last[t][i] = (uint8_t)v;
            midi_main_send(0x0Bu | (0xB0u | (ch - 1u)) << 8 | (uint32_t)MIDI_CC[i] << 16 | v << 24);
            n++;
        }
}
