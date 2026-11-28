#!/usr/bin/env python3
"""uartlog.py — background UART log of the board and sending commands via a file.

Writes everything coming from the board (J1, 38400 8N1) to <dir>/uart.log.
Commands for the board go into <dir>/cmd.txt (one per line): the script
sends them and deletes the file — so no other process has to grab the
port while the log is running.

Usage:  python3 tools/uartlog.py <dir> [port]
Default port is the first /dev/cu.wchusbserial* (the Nano's CH340 in UART role).
Runs for up to 3 hours. Stop it before `make flash`: it holds the port.
"""
import glob
import os
import sys
import time

import serial

MAX_RUNTIME_S = 3 * 3600
BAUD = 38400
CMD_GAP_S = 0.15  # pause between commands: the board parses a whole line


def main():
    d = sys.argv[1]
    port = sys.argv[2] if len(sys.argv) > 2 else sorted(glob.glob('/dev/cu.wchusbserial*'))[0]
    s = serial.Serial(port, BAUD, timeout=0.05)
    log = open(os.path.join(d, 'uart.log'), 'a', buffering=1)
    cmd = os.path.join(d, 'cmd.txt')
    t0 = time.time()
    while time.time() - t0 < MAX_RUNTIME_S:
        line = s.readline()
        if line:
            log.write(line.decode(errors='replace'))
        if os.path.exists(cmd):
            with open(cmd) as f:
                text = f.read()
            os.remove(cmd)
            for c in text.splitlines():
                s.write((c + '\r').encode())
                time.sleep(CMD_GAP_S)


if __name__ == '__main__':
    main()
