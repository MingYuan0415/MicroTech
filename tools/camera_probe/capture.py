"""Capture a P4 sample using USB serial control and one LAN connection."""

import argparse
from array import array
from binascii import crc32
from datetime import datetime
from io import BytesIO
from ipaddress import IPv4Address
from pathlib import Path
import re
import secrets
import socket
import struct
import subprocess
import sys
import time

from PIL import Image
import serial


HEADER = struct.Struct("<4s9I")
LIMIT = 5 * 1024 * 1024
ACTIONS = ("open", "stats", "trace", "isp", "snap", "shot", "get1", "uart", "close")


def parse_action(text):
    """Validate one complete console action, including any decimal settings."""
    if text in ACTIONS:
        return text
    if re.fullmatch(r"ae [0-9]{1,3}", text) and 20 <= int(text[3:]) <= 100:
        return text
    if re.fullmatch(r"isp [0-9]{3,4} [0-9]{3,4} [0-9]{2,3} [0-9]{2,3}", text):
        red, blue, contrast, saturation = map(int, text.split()[1:])
        if (700 <= red <= 1500 and 700 <= blue <= 1500
                and 80 <= contrast <= 160 and 64 <= saturation <= 160):
            return text
    raise argparse.ArgumentTypeError(f"invalid camera action {text!r}")


def receive(ip, port, token, windows):
    if windows:
        # The Windows hotspot interface may be inaccessible via WSL's NAT.
        script = """
$ErrorActionPreference='Stop'
$client = New-Object System.Net.Sockets.TcpClient
try {
    $client.ReceiveTimeout = 12000
    $client.Connect('ADDRESS', PORT)
    $stream = $client.GetStream()
    $key = [Text.Encoding]::ASCII.GetBytes([Console]::ReadLine())
    $stream.Write($key, 0, $key.Length)
    $out = [Console]::OpenStandardOutput()
    $buf = New-Object byte[] 32768
    $total = 0
    while (($n = $stream.Read($buf, 0, $buf.Length)) -gt 0) {
        $total += $n
        if ($total -gt 5242880) { throw 'oversized response' }
        $out.Write($buf, 0, $n)
    }
    $out.Flush()
} finally { $client.Dispose() }
""".replace("ADDRESS", str(IPv4Address(ip))).replace("PORT", str(int(port)))
        return subprocess.run(
            ["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script],
            input=token + b"\n", stdout=subprocess.PIPE, timeout=40, check=True
        ).stdout
    with socket.create_connection((ip, port), timeout=10) as sock:
        sock.sendall(token)
        data = bytearray()
        while len(data) <= LIMIT:
            part = sock.recv(32768)
            if not part:
                return data
            data.extend(part)
        raise ValueError("oversized response")


def unpack(data):
    if len(data) < HEADER.size:
        raise ValueError("missing sample header")
    magic, sequence, *meta = HEADER.unpack_from(data)
    if magic != b"CAM1" or meta[::2][:3] != [2457600, 307200, 307200]:
        raise ValueError("unexpected sample format")
    if len(data) != HEADER.size + sum(meta[::2]) or len(data) > LIMIT:
        raise ValueError("unexpected sample length")
    offset = HEADER.size
    records = []
    for size, checksum in zip(meta[::2], meta[1::2]):
        payload = data[offset:offset + size]
        if crc32(payload) != checksum:
            raise ValueError(f"CRC mismatch in record {len(records)}")
        records.append(bytes(payload))
        offset += size
    return sequence, records


def rgb565(data, size, swap=False):
    words = array("H", data)
    if (sys.byteorder == "big") != swap:
        words.byteswap()
    rgb = bytearray(3 * len(words))
    for index, word in enumerate(words):
        r, g, b = word >> 11, (word >> 5) & 63, word & 31
        rgb[3 * index] = (r << 3) | (r >> 2)
        rgb[3 * index + 1] = (g << 2) | (g >> 4)
        rgb[3 * index + 2] = (b << 3) | (b >> 2)
    return Image.frombytes("RGB", size, bytes(rgb))


def save(data, directory, expect_photo):
    sequence, (isp, preview, screen, photo) = unpack(data)
    directory.mkdir(mode=0o700, parents=True, exist_ok=False)
    (directory / "sample.cam").write_bytes(data)
    # Compare central rows without the overlaid camera controls.
    start, end = 100 * 640, 320 * 640
    def matches(panel):
        return sum(a == b for a, b in zip(panel[start:end], preview[start:end]))
    swapped = array("H", screen)
    swapped.byteswap()
    native, reverse = matches(screen), matches(swapped.tobytes())
    print(f"{directory} seq={sequence} CRC OK panel byte matches "
          f"native={native}/{end-start} swapped={reverse}/{end-start}")
    rgb565(isp, (1280, 960)).save(directory / "isp.png")
    view = rgb565(preview, (320, 480))
    view.save(directory / "preview.png")
    rgb565(screen, (320, 480), reverse > native).save(directory / "panel.png")
    if photo:
        (directory / "sd.png").write_bytes(photo)
        with Image.open(BytesIO(photo)) as image:
            same = image.size == view.size and image.convert("RGB").tobytes() == view.tobytes()
            print(f"SD {image.size} {len(photo)} bytes, matches preview={same}")
    elif expect_photo:
        raise RuntimeError("missing SD readback")


def serial_lines(tty):
    """Read in batches so UART data does not overrun USB/IP during a dump."""
    pending = b""
    while True:
        chunk = tty.read(min(8192, tty.in_waiting or 1))
        if not chunk:
            yield ""
            continue
        *lines, pending = (pending + chunk).split(b"\n")
        if len(pending) > 8192:
            raise ValueError("oversized serial line")
        for line in lines:
            yield line.decode("ascii", errors="replace").strip()


def command(tty, name, args):
    token = secrets.token_hex(16).encode()
    action = name.encode()
    download = name in ("snap", "shot", "get1")
    if download:
        action += b" " + token
    data = None
    preview = bytearray()
    checksum = None
    tty.write(b"\ncam " + action + b"\n")
    deadline = time.monotonic() + 22
    for line in serial_lines(tty):
        if time.monotonic() >= deadline:
            raise TimeoutError("no reply from camera console")
        if name == "uart":
            header = re.search(r"CAM_UART seq=\d+ crc=([0-9a-f]{8})", line)
            if header:
                checksum = int(header[1], 16)
                deadline = time.monotonic() + 120
            chunk = re.search(r"CAM_DATA ([0-9a-f]{6}) ([0-9a-f]{256})", line)
            if chunk:
                if int(chunk[1], 16) != len(preview) or len(preview) >= 307200:
                    raise ValueError("unexpected serial offset")
                preview.extend(bytes.fromhex(chunk[2]))
        if "board_camera: isp wb=" in line:
            print(line, flush=True)
        if "camera_probe:" not in line:
            continue
        print(line, flush=True)
        ready = re.search(r"CAM_READY ([0-9.]+) (\d+)", line)
        if download and data is None and ready:
            ip, port = IPv4Address(ready[1]), int(ready[2])
            if not ip.is_private or port != 39371:
                raise ValueError("unexpected listener")
            data = receive(str(ip), port, token, args.windows)
            deadline = time.monotonic() + 5
        if "CAM_DONE fail" in line:
            raise RuntimeError("device command failed")
        if "CAM_DONE ok" in line:
            break
    if download:
        save(data or b"", args.output, name == "shot")
    elif name == "uart":
        if len(preview) != 307200 or crc32(preview) != checksum:
            raise ValueError("incomplete or corrupt serial preview")
        args.output.mkdir(parents=True, mode=0o700, exist_ok=False)
        rgb565(preview, (320, 480)).save(args.output / "preview.png")
        print(f"{args.output} serial CRC OK")


def run(args):
    outputs = sum(action in ("snap", "shot", "get1", "uart") for action in args.actions)
    if outputs and (outputs > 1 or args.output.exists()):
        raise ValueError("select a single download and a new output directory")
    with serial.Serial(None, 115200, timeout=0.4, write_timeout=2, exclusive=True) as tty:
        tty.dtr = tty.rts = False
        tty.port = args.port
        tty.open()
        tty.reset_input_buffer()
        # Opening a CH343 under USB/IP can pulse reset. Let the boot and
        # station association finish before the first command.
        time.sleep(args.settle)
        tty.reset_input_buffer()
        for name in args.actions:
            print(name, flush=True)
            command(tty, name, args)
            if name == "open":
                time.sleep(3)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--settle", type=float, default=8)
    parser.add_argument("actions", nargs="+", type=parse_action, help=(
        f"{', '.join(ACTIONS)}, 'ae TARGET', 'isp RED BLUE CONTRAST SATURATION'. "
        "shot saves one new PNG to SD"))
    parser.add_argument("--port", default="/dev/ttyACM0")
    parser.add_argument("--windows", action="store_true", help="use Windows hotspot via WSL")
    parser.add_argument("--output", type=Path, default=Path(".cache/camera") /
                        datetime.now().strftime("%Y%m%d-%H%M%S"))
    run(parser.parse_args())
