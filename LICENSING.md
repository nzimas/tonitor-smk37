# Tonitor licensing

The Tonitor **firmware** is free software, licensed under the GNU General Public License, version 3 only
(`GPL-3.0-only`, full text in `LICENSE`). If you distribute it, or firmware built from it, give your
recipients its complete corresponding source under the same licence.

The **website, logo and documentation** written for Tonitor are under the MIT licence
(`LICENSES/MIT.txt`): see the table below for exactly which files.

It is a work based on **Felucca** (Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton
Instruments) and **SLOOP** (isod89), both GPL-3.0-only. Files taken from them keep their copyright
headers; changes are noted in each file.

| What | Licence | Where |
| --- | --- | --- |
| Tonitor's own code: `firmware/src/{tonitor,anima,fm,gran,reverb,layers,ui,balls,bricks,delay,sessions,backup,gfx,main}.c`, `dsp.h`, `tools/{build,gen_tables,gen_font,sdk_from_package}.py`, `tests/`, the scripts | GPL-3.0-only | |
| From **Melodee** 1.4.5 (Copyright (C) 2026 Kerem Kilic (Ellic Studio), keremimo/melodee), as adapted in BIGORNA (Nuno Zimas): the dual-core start, hold and fault handling, its job mailbox and the stock supply setup -- `firmware/hal/{fm1_multicore,fm1_core1_stop,fm1_core1_bar,fm1_power}.h`, `firmware/src/audio_worker.h`, the CPU1 parts of `firmware/hal/{fm1_irq,fm1_sys}.h`, `fm1_vec.S` and `crt0.S` | GPL-3.0-only | <https://github.com/keremimo/melodee> |
| The browser installer, a port of `tools/fm1_install.py` (Felucca / SLOOP) to JavaScript | GPL-3.0-only | `docs/js/fm1ota.js` |
| The backup page's scripts | GPL-3.0-only | `docs/js/backup.js`, `docs/js/fm1backup.js` |
| The firmware package the installer writes, built from this tree (with the JieLi SDK files below) | GPL-3.0-only | `docs/firmware/tonitor.fwsc` |
| The website, the logo, the documentation's text | MIT | `docs/` (except the rows above), `site/`, `README.md`, `CHANGELOG.md`, `LICENSES/MIT.txt` |
| From Felucca / SLOOP: `firmware/hal/`, `firmware/loader/`, `firmware/crt0.S`, `firmware/app.ld`, `firmware/src/{usb,ota,recovery,lcd,libc}.c`, `bootguard.h`, `tools/{fm1pkg_make,lz4blk,fm1_install}.py`, `tools/get_toolchain.sh`, parts of `tools/build.py` and `tools/gen_tables.py` | GPL-3.0-only | |
| msfa (Google Inc., Pascal Gauthier), from Dexed, ported to integer C by Leo Kuroshita for Felucca; for TONITOR the modulation buses moved to the stack | Apache-2.0 | `firmware/src/fm6_core.c`, `LICENSES/Apache-2.0-msfa.txt` |
| The ANIMA engine: a fixed-point port of the anima opcode (`AnimaCore.h`, `AnimaDesign.h`) of Vascular, Copyright (C) Nuno Zimas, contributed by its author to this firmware | GPL-3.0-only (in this firmware) | `firmware/src/anima.c`, `tools/gen_tables.py` |
| The BAYAREA engine: a fixed-point port of the bayarea opcode of Vascular, Copyright (C) Nuno Zimas, contributed by its author to this firmware | GPL-3.0-only (in this firmware) | `firmware/src/bayarea.c` |
| The OBRADOR engine: Tonitor's own code, written with OberVave (zvenson/obervave, an Oberheim-style firmware for the FM-1) as its frame of reference -- its voice's structure followed, no code copied | GPL-3.0-only (OberVave's, as the firmware's) | `firmware/src/obrador.c`, <https://github.com/zvenson/obervave> |
| The HIVE engine: a fixed-point port of the SWARMER machine of DigiRust, Copyright (C) Nuno Zimas, contributed by its author to this firmware | GPL-3.0-only (in this firmware) | `firmware/src/hive.c` |
| CALIGULA follows the architecture of LIRA-8 (Copyright (C) Miguel Moreno), a Pure Data emulation of SOMA's LYRA-8; rebuilt in fixed-point C, no Pd code copied | BSD 3-clause (LIRA-8's) | `firmware/src/cal.c`, `LICENSES/BSD-LIRA-8.txt` |
| RUSSOLO re-makes the techniques of Noisferatu (Copyright (C) Robert Heel, rob-scape/noisferatu) in fixed-point C for the FM-1 | GPL-3.0 (Noisferatu's, as the firmware's) | `firmware/src/russolo.c` |
| DRUID: a fixed-point port of the resonators of Mutable Instruments Rings (Copyright 2015 Emilie Gillet, pichenettes/eurorack, `rings/dsp`), in this GPL-3.0 firmware | MIT (Rings') | `firmware/src/druid.c`, `LICENSES/MIT-rings.txt` |
| Terminus Bold 8x16 (the screen's fallback font) | SIL OFL 1.1 | `assets/fonts/ter-u16b.bdf`, `assets/fonts/Terminus-LICENSE.txt` |
| Atkinson Hyperlegible Bold (the screen's type) | SIL OFL 1.1 | `assets/fonts/AtkinsonHyperlegible-Bold.ttf`, `assets/fonts/AtkinsonHyperlegible-OFL.txt` |
| Bluetooth audio's stack, by Henri David from **Optimist** (w0ts/optimist), as **fm1-base** (Charles Vestal, charlesvestal/fm1-base) packages it: the BR/EDR inquiry, page, Secure Simple Pairing, E0, L2CAP, AVDTP, AVRCP, AFH, SDP, SHA-256, SAFER+ -- `firmware/src/bt/br/*.c`, `*.h` (but those below), `firmware/src/bt/ble/{ble_vm.c,ble_vm.h,ble_util.h,ble.h,ble_cfg.h,rf_share.h}`; the radio drivers from felucca-bsp (hugelton/felucca-bsp) -- `firmware/hal/{fm1_ble,fm1_ble_rf,fm1_bredr}.h`. A few attributes added for Tonitor (`BT_CRAM`: the stack's state in the cache's RAM) | GPL-3.0-only OR MPL-2.0 (taken here under GPL-3.0-only) | <https://github.com/w0ts/optimist>, <https://github.com/charlesvestal/fm1-base>, `LICENSES/MPL-2.0.txt` |
| The cache's ways as RAM (Henri David, from Optimist, via felucca-bsp) and the radio's register names (felucca-bsp) -- `firmware/hal/{fm1_cache_ram,fm1_rf_regs}.h` | MPL-2.0 | `LICENSES/MPL-2.0.txt` |
| Tonitor's glue for Bluetooth audio: `firmware/src/bta.c`, `tools/bt_probe.py` | MPL-2.0 | `LICENSES/MPL-2.0.txt` |
| The radio's calibration at every start (Charles Vestal, felucca-bsp, after JieLi's AC79 SDK `wl_rf_common.a`) and the radio's start-up tables -- `firmware/hal/{fm1_rf_cal,ble_rf_tables}.h` | Apache-2.0 | `LICENSES/Apache-2.0.txt` |
| AOSP's SBC encoder (Broadcom Corporation) -- `firmware/src/bt/br/sbc/` | Apache-2.0 | `LICENSES/Apache-2.0.txt` |
| micro-ecc (Kenneth MacKay): the P-192 key exchange of the pairing -- `firmware/src/bt/br/{uECC.c,uECC.h,uECC_vli.h,types.h,*.inc}` | BSD 2-clause | `LICENSES/BSD-2-Clause-micro-ecc.txt` |
| JieLi AC79 SDK: `uboot.boot`, `cfg_tool.bin`, `eq_cfg_hw.bin` are read from your SDK checkout at build time and placed in the package; no SDK file is in this tree | Apache-2.0 | <https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK> |
