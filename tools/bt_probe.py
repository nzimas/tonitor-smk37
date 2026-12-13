# SPDX-License-Identifier: MPL-2.0
# Tonitor: Bluetooth audio's check from a computer (firmware/src/bta.c tn_bt_frame), over USB-MIDI SysEx:
#   .venv/bin/python tools/bt_probe.py status | power on|off | restart | scan | list | connect N | hangup
# status: the setting, whether this start runs Bluetooth (and if not, why), the cache RAM, the link's state, the radio's
# calibration; scan: a 10 s inquiry, then the devices; list: the devices (remembered first); connect N: row N of list.
import re, sys, time
import mido

CMD = {"status": 1, "power": 2, "scan": 3, "restart": 4, "list": 5, "connect": 6, "hangup": 9}


def port_names():
    i = [n for n in mido.get_input_names() if re.search(r"smk|tonitor", n, re.I)]
    o = [n for n in mido.get_output_names() if re.search(r"smk|tonitor", n, re.I)]
    return (i[0], o[0]) if i and o else (None, None)


def ask(inp, out, cmd, arg=None, wait=3.0):
    data = [0x7D, 0x4C, 0x41, CMD[cmd]] + ([arg & 0x7F] if arg is not None else [])
    for m in inp.iter_pending():
        pass
    out.send(mido.Message("sysex", data=data))
    lines, t0 = [], time.time()
    while time.time() - t0 < wait:
        for m in inp.iter_pending():
            if m.type != "sysex" or list(m.data[:3]) != [0x7D, 0x4C, 0x41]:
                continue
            if m.data[3] == 0x11:
                return lines
            if m.data[3] == 0x10:
                lines.append(bytes(m.data[4:]).decode("ascii", "replace"))
        time.sleep(0.01)
    return lines + ["(no end mark: timed out)"]


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in CMD:
        sys.exit(__doc__ or "usage: bt_probe.py status|scan|list|connect N|hangup")
    i, o = port_names()
    if not i:
        sys.exit(f"no SMK-37 port among {mido.get_input_names()}")
    with mido.open_input(i) as inp, mido.open_output(o) as out:
        time.sleep(0.3)
        cmd = sys.argv[1]
        arg = int(sys.argv[2]) if cmd == "connect" else (sys.argv[2] == "on") if cmd == "power" else None
        for line in ask(inp, out, cmd, arg):
            print(line)
        if cmd == "scan":
            print("scanning 11 s ...", flush=True)
            time.sleep(11)
            for line in ask(inp, out, "list"):
                print(line)


if __name__ == "__main__":
    main()
