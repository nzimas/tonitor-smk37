/* SPDX-License-Identifier: GPL-3.0-only
 * TONITOR -- a firmware for the M-VAVE SMK-37 Pro for acousmatic and electroacoustic music (ported from the
 * FM-1 version, Tonitor 0.53).
 * One compilation unit (the HAL is header-only); the order matters.
 *
 * Built on Felucca (Leo Kuroshita, Hügelton Instruments) and SLOOP (isod89), GPL-3.0: the HAL, the boot,
 * the USB stack, the update entry and loader, the rescue mode; the SMK-37 board layer from Felucca's and SLOOP's
 * smk37 branches (M. Geisler, genkigenki). FM is msfa (Google, Pascal Gauthier,
 * Apache-2.0) in Felucca's integer port. ANIMA is a fixed-point port of Vascular's anima. */
#include <stdint.h>
#ifndef TONITOR_ID
#define TONITOR_ID "SMK-37 Pro_732"    /* the package identity (tools/build.py sets it) */
#endif
#ifndef TONITOR_VERSION
#define TONITOR_VERSION "BUILD 44"
#endif
#define FELUCCA_ID TONITOR_ID
#ifndef TELEMETRY
#define TELEMETRY 0              /* 1: the audio's timing reported over USB-MIDI SysEx (a diagnostic build) */
#endif
#define FELUCCA_OTA 1            /* the update entry (the installer), and the rescue mode */
#define FELUCCA_OTA_DRYRUN 0
#define FELUCCA_CDC 0
#define FELUCCA_UAC 1            /* USB audio out to the host: the master, stereo, 16-bit, 44.1 kHz (0.52, as BIGORNA's build
                                  * 49; usb.c) */
#define UAC_NBLK 8u              /* (USB audio's block: the mix L R, then tracks 1 .. 6 mono -- layers.c usb_trk) */
#define UAC_NMAX 6u              /* (.. sent: the mix, or the six tracks -- GLOBAL SETUP's AUDIO; usb.c) */
#define FELUCCA_UAC_48K 0        /* (no 48 kHz: the resampler costs ~7 % of the CPU, and 44.1 is what is rendered) */
#define HALF_FRAMES 256u         /* an I2S half buffer: 5.8 ms (main.c renders it; usb.c's audio ring is sized on it) */
#define FM1_CORE1 1              /* CPU1 renders half the voices and the effects (hal/fm1_multicore.h; after BIGORNA
                                  * build 32 and Melodee 1.4.5) */

#include "fm1_time.h"
#include "fm1_sys.h"
#include "fm1_power.h"
#include "fm1_irq.h"
#include "fm1_core1_bar.h"
#include "fm1_multicore.h"
#include "fm1_guard.h"
#include "smk_input.h"            /* keys, buttons, knobs, pads, faders, wheels; the battery; K1 as MASTER */
#include "fm1_timer.h"
#include "fm1_audio.h"
#include "fm1_lcd_hw.h"
#include "tonitor_tables.h"

#define NELEM(a) (sizeof(a) / sizeof((a)[0]))
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")   /* a slot's store before the index's */
static volatile uint32_t fm1_ms;                           /* milliseconds since boot (TIMER5) */
#include "bootguard.h"
bootguard_t bootguard __attribute__((section(".noinit")));

#include "libc.c"
#include "lcd.c"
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
#include "smk_uart_tx.h"         /* the TRS jack: MIDI OUT (UART1 TX, PC7) */
#include "smk_midi_out.h"         /* .. the same stream as USB MIDI out (usb.c midi_out_event) */
#include "usb.c"
#include "reverb.c"
#include "layers.c"
#include "ui.c"
#include "gest.c"
#include "snaps.c"
#include "sessions.c"
#include "setup.c"
#include "backup.c"
#include "bta.c"               /* Bluetooth audio (TONITOR_BT) */
#include "main.c"
