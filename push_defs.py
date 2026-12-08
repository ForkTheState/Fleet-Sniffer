#!/usr/bin/env python3
"""Upload a FleetSniffer definitions file to connected device(s) over USB serial."""

import argparse
import re
import sys
import time
import zlib

import serial
import serial.tools.list_ports

ESPRESSIF_VID = 0x303A
SECTION_RE = re.compile(r"^\s*\[(ssids|ble|ouis|ignore)\]\s*$", re.MULTILINE)
MAX_DEFS_BYTES = 16384


def find_ports():
    """Automatically find connected USB serial device ports (preferring Espressif VID)."""
    comports = list(serial.tools.list_ports.comports())
    espressif = sorted(p.device for p in comports if p.vid == ESPRESSIF_VID)
    if espressif:
        return espressif
    usb_ports = sorted(p.device for p in comports if p.vid is not None)
    return usb_ports


def load_payload(path):
    """Read, normalize line endings, and validate a definitions file."""
    with open(path, "rb") as f:
        raw = f.read()
    text = raw.decode("utf-8", errors="strict").replace("\r\n", "\n").replace("\r", "\n")
    if not text.endswith("\n"):
        text += "\n"
    if not SECTION_RE.search(text):
        raise ValueError(f"{path}: missing [ssids], [ble], [ouis], or [ignore] section header")
    data = text.encode("utf-8")
    if len(data) == 0 or len(data) > MAX_DEFS_BYTES:
        raise ValueError(f"{path}: size {len(data)} bytes must be between 1 and {MAX_DEFS_BYTES}")
    return data


def open_port(port):
    """Open serial port without intentionally toggling DTR/RTS."""
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = 115200
    ser.timeout = 0.2
    ser.write_timeout = 2.0
    ser.dtr = False
    ser.rts = False
    ser.open()
    return ser


def wait_for_ready(ser, header, timeout_s=6.0):
    """Send DEFS_LOAD header and wait for READY, retrying in case the device is booting."""
    deadline = time.monotonic() + timeout_s
    next_send = 0.0
    ser.reset_input_buffer()
    while time.monotonic() < deadline:
        now = time.monotonic()
        if now >= next_send:
            ser.write(header)
            ser.flush()
            next_send = now + 0.5
        line = ser.readline()
        if line:
            text = line.decode("utf-8", errors="replace").strip()
            if text == "READY":
                return True
            if text.startswith("ERR "):
                raise RuntimeError(text)
    return False


def upload_to_port(port, data):
    """Upload definitions bytes to a single device and return its response line."""
    crc = zlib.crc32(data) & 0xFFFFFFFF
    header = f"DEFS_LOAD {len(data)} {crc:08x}\n".encode("ascii")

    with open_port(port) as ser:
        if not wait_for_ready(ser, header):
            raise TimeoutError(f"{port}: timed out waiting for READY")

        ser.write(b">>>\n")
        ser.flush()
        # Pace writes to 64-byte chunks to avoid overflowing the USB-Serial-JTAG RX FIFO.
        for offset in range(0, len(data), 64):
            ser.write(data[offset:offset + 64])
            ser.flush()
            time.sleep(0.005)

        deadline = time.monotonic() + 6.0
        while time.monotonic() < deadline:
            line = ser.readline()
            if line:
                text = line.decode("utf-8", errors="replace").strip()
                if text.startswith("OK "):
                    return text
                if text.startswith("ERR "):
                    raise RuntimeError(text)
        raise TimeoutError(f"{port}: timed out waiting for save confirmation")


def main():
    parser = argparse.ArgumentParser(description="Push a definitions file to connected FleetSniffer device(s) over USB serial.")
    parser.add_argument("file", help="Path to definitions file")
    args = parser.parse_args()

    try:
        data = load_payload(args.file)
    except Exception as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1

    ports = find_ports()
    if not ports:
        print("Error: no USB serial devices found", file=sys.stderr)
        return 1

    print(f"Using {args.file} ({len(data)} bytes)")
    failures = 0
    for port in ports:
        try:
            resp = upload_to_port(port, data)
            print(f"[{port}] {resp}")
        except Exception as exc:
            print(f"[{port}] FAILED: {exc}", file=sys.stderr)
            failures += 1

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
