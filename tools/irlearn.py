#!/usr/bin/env python3
"""Learn a remote's button codes by reading the box's infrared register over the debug console.

usage: python3 -I tools/irlearn.py [out.json]        (run in a real terminal; it asks questions)

For each box function it asks you to press the button you want for it, then reads
register group 8 (reg 13 = flags + command with its bits reversed, reg 14 = ID bytes).
Enter = read after pressing, s = skip this function, q = stop. Progress is saved after
every button, and a second run continues with the functions still missing.

Needs the serial rig of this project: a USB-serial adapter reading the SoC's UART TX and
a CH340 RS232 cable sending into the box's RS232 socket (115200 8N1); adjust the two
/dev/serial/by-id patterns below to your adapters. The remote ID in RAM is set back to the
stock 0xC0 first, so the presses do nothing on screen (a remote already imported with
remote.txt keeps acting; learn before importing, or expect the keys to work while you press).
The result is turned into remote.txt lines like `up=00` (name = hex of "command"). Monitor commands are kept few (the firmware locks up after too many in one boot);
if the box stops answering, cycle its power and run the script again.
"""
import glob, json, os, re, select, sys, termios, time

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "remote_learned.json")
LOG = os.path.join(os.path.dirname(os.path.abspath(OUT)), "irlearn_%s.log" % time.strftime("%Y-%m-%d"))   # raw console, next to the result
# box function -> internal key code (WebRemote table 0x83cb1214 plus the stock IR table)
FUNCS = [("up", 0x0E), ("down", 0x0F), ("left", 0x10), ("right", 0x11), ("ok", 0x12),
         ("return", 0x97), ("exit", 0x99), ("menu", 0x17), ("power", 0x0D),
         ("volume_up", 0x15), ("volume_down", 0x16), ("mute", 0x14),
         ("channel_up", 0x90), ("channel_down", 0x91), ("info", 0x98), ("epg", 0x9B),
         ("play", 0x1C), ("pause", 0x1D), ("stop", 0x1B), ("rewind", 0x20), ("fast_forward", 0x1F),
         ("previous", 0x22), ("next", 0x21),
         ("red", 0x23), ("green", 0x24), ("yellow", 0x25), ("blue", 0x26),
         ("0", 0), ("1", 1), ("2", 2), ("3", 3), ("4", 4), ("5", 5), ("6", 6), ("7", 7), ("8", 8), ("9", 9),
         ("subtitle", 0x9C), ("text", 0x9A), ("tv_radio", 0x94), ("record", 0xA2), ("source", 0xA1)]

# suggested button on the user's remote (grey satellite-receiver remote, photo of 2026-12-07)
HINT = {"up": "CH up arrow", "down": "CH down arrow", "left": "VOL left arrow", "right": "VOL right arrow",
        "return": "the round-arrow button above SAT", "channel_up": "P up", "channel_down": "P down",
        "volume_up": "no own button: s, the arrows do it", "volume_down": "no own button: s",
        "previous": "|<", "next": ">|", "subtitle": "the list icon in the transport rows", "text": "the screen icon",
        "tv_radio": "TV/music button, top row", "source": "TV/SAT"}


def port(pat, mode):
    p = glob.glob("/dev/serial/by-id/" + pat)
    if not p:
        sys.exit("adapter not found: " + pat)
    fd = os.open(p[0], mode | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd)
    a[0] = a[1] = a[3] = 0
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    a[4] = a[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, a)
    return fd


rx = port("usb-1a86_USB2.0-Serial-*", os.O_RDONLY)
tx = port("usb-1a86_USB2.0-Ser_-*", os.O_WRONLY)
log = open(LOG, "ab")


def rd(t):
    out = b""
    end = time.time() + t
    while time.time() < end:
        if select.select([rx], [], [], 0.05)[0]:
            d = os.read(rx, 65536)
            out += d
            log.write(d)
            log.flush()
    return out


def cmd(s, wait):
    termios.tcflush(rx, termios.TCIFLUSH)
    for ch in (s + "\n").encode():
        os.write(tx, bytes([ch]))
        time.sleep(0.02)
    out = rd(wait).decode("latin-1")
    if "will lock the system" in out:
        sys.exit("The box reported a lock-up. Cycle its power (tools/boxpower.sh cycle 3), wait for it to boot, run again.")
    return out


def read_ir():
    """-> (reg13, reg14) or None when the monitor did not answer"""
    out = cmd("lreg 8", 1.6)
    r = dict((int(a), int(b, 16)) for a, b in re.findall(r"group 8\[(\d+)\] = ([0-9a-f]{4})", out))
    return (r[13], r[14]) if 13 in r and 14 in r else None


def rev8(x):
    return int("{:08b}".format(x & 0xFF)[::-1], 2)


done = json.load(open(OUT)) if os.path.exists(OUT) else {"id": None, "keys": {}}
print("Unlocking the monitor and restoring the stock remote ID in RAM...")
cmd("mon", 0.5); cmd("", 0.8); cmd("rw 0x80601310 0", 1.2)
cmd("rw 0x80600998 0x002b00c0", 1.2)
last = read_ir()
if last is None:
    sys.exit("No answer from the monitor. Is the box booted and are both serial adapters connected?")

for name, code in FUNCS:
    if name in done["keys"]:
        continue
    while True:
        a = input("Press the button for  %-13s%s then Enter  (s = skip, q = quit): "
                  % (name.upper(), " [%s]" % HINT[name] if name in HINT else "")).strip().lower()
        if a == "q":
            print("saved to", OUT)
            sys.exit(0)
        if a == "s":
            break
        cur = read_ir()
        if cur is None:
            print("  no answer from the box, try again")
            continue
        if not cur[0] & 0x8000:
            print("  nothing received; point at the front panel and press again")
            continue
        if cur == last:
            # same value as before: either the same button, or the latch did not update. Clear it and ask again.
            cmd("wreg 8 13 0x%x" % (cur[0] & 0x7FFF), 1.0)
            last = (cur[0] & 0x7FFF, cur[1])
            print("  same code as the previous button; the latch is cleared now, press it once more")
            continue
        last = cur
        command, ident = rev8(cur[0]), cur[1] & 0xFF
        clash = [k for k, v in done["keys"].items() if v["command"] == command]
        if clash:
            print("  that button (0x%02x) is already used for %s; pick another or press s" % (command, clash[0]))
            continue
        if done["id"] not in (None, ident):
            print("  warning: ID byte 0x%02x differs from the first button's 0x%02x" % (ident, done["id"]))
        else:
            done["id"] = ident
        done["keys"][name] = {"command": command, "box_key": code, "reg13": cur[0], "reg14": cur[1]}
        json.dump(done, open(OUT, "w"), indent=1)
        print("  %s = 0x%02x (ID 0x%02x)" % (name, command, ident))
        break
print("all done, saved to", OUT)
