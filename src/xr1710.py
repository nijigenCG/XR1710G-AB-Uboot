"""RX-only XR1710G lab console. Never transmits, stores or prints raw UART."""
import argparse
import glob
import os
import re
import select
import termios
import time
import tty

PORTS = ("/dev/cu.usbserial*", "/dev/cu.usbmodem*", "/dev/cu.SLAB_USBtoUART*",
         "/dev/cu.wchusbserial*", "/dev/ttyUSB*", "/dev/ttyACM*")


def classify(data):
    data = re.sub(rb"\x1b\[[0-9;?]*[a-zA-Z]", b"", data).replace(b"\r", b"\n")
    stages = []
    for raw in data.splitlines():
        line = raw.strip()
        if line.startswith(b"U-Boot 2026.07-xr-ab-t5 "):
            stages.append("trial-secondary")
        elif line.startswith(b"U-Boot "):
            if re.match(rb"U-Boot 2026\.07-00760-gab7fd65100f1( |$)", line):
                stages.append("community-version")
            elif re.match(rb"U-Boot 2014\.04-rc1( |$)", line) and b"AXON" in line:
                stages.append("factory-version")
            else:
                stages.append("unknown-version")
        elif line == b"U-Boot>" and stages and stages[-1] == "community-version":
            stages.append("secondary-prompt")
        elif line.startswith((b"XR1710G R0 | RAM diagnostics", b"XR1710G R1 | RAM diagnostics")):
            stages.append("ram-diagnostic")
        elif line in (b"XR1710G M1 | RAM maintenance", b"XR1710G M2 | RAM maintenance"):
            stages.append("ram-maintenance")
        elif b"Machine model: Gemtek XR1710G" in line:
            stages.append("linux-board")
        elif b"Kernel panic - not syncing" in line:
            stages.append("kernel-panic")
    return stages or ["unknown"]


def capture(fd, seconds):
    saved = termios.tcgetattr(fd)
    data = bytearray()
    try:
        tty.setraw(fd, termios.TCSANOW)
        opts = termios.tcgetattr(fd)
        opts[4] = opts[5] = termios.B115200
        opts[2] |= termios.CLOCAL | termios.CREAD
        opts[2] &= ~getattr(termios, "CRTSCTS", 0)
        termios.tcsetattr(fd, termios.TCSANOW, opts)
        end = time.monotonic() + seconds
        while time.monotonic() < end and len(data) < 1048576:
            if not select.select([fd], [], [], max(0, end-time.monotonic()))[0]:
                break
            block = os.read(fd, 4096)
            if not block:
                break
            data.extend(block)
    finally:
        termios.tcsetattr(fd, termios.TCSANOW, saved)
    return classify(bytes(data))


def ports():
    return sorted({p for pat in PORTS for p in glob.glob(pat)})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="cmd", required=True)
    sub.add_parser("ports")
    sub.add_parser("replay").add_argument("log")
    listen = sub.add_parser("listen", help="isolated RX and GND only, no TX/DTR/RTS/VCC")
    listen.add_argument("port")
    listen.add_argument("--seconds", default=30, type=int, choices=range(1, 181), metavar="1..180")
    args = parser.parse_args()
    if args.cmd == "ports":
        for p in ports():
            print(p)
        return
    if args.cmd == "replay":
        with open(args.log, "rb") as f:
            events = classify(f.read(1048576))
    else:
        if args.port not in ports():
            parser.error("use a port reported by ports")
        fd = os.open(args.port, os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK | os.O_NOFOLLOW)
        try:
            events = capture(fd, args.seconds)
        finally:
            os.close(fd)
    print("RX only | " + " -> ".join(events))


if __name__ == "__main__":
    main()
