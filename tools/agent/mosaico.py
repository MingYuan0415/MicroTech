"""Follow a single Mosaico across the S31 ROM and application CDC ports."""

from __future__ import annotations

import codecs
import os
import re
import sys
import time
from collections.abc import Callable, Iterable
from pathlib import Path

PRODUCT = "mosaico_reference"
TARGET = "esp32s31"
ROM = "rom"
APP = "application"
USB_VENDOR = 0x303A
ROM_PID = 0x0020
APP_PID = 0x4001


def identity(port) -> dict[str, str] | None:
    """Read the base MAC from USB descriptors without opening a serial session."""
    if port.vid != USB_VENDOR:
        return None
    if port.pid == ROM_PID and port.product == "ESP32-S31":
        mode = ROM
    elif port.pid == APP_PID and port.product == "MicroTech ESP-Mosaico":
        mode = APP
    else:
        return None
    serial = port.serial_number or ""
    if not re.fullmatch(r"(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}|[0-9a-fA-F]{12}", serial):
        return None
    digits = serial.replace(":", "").lower()
    if digits in ("0" * 12, "f" * 12):
        return None
    mac = ":".join(digits[i:i + 2] for i in range(0, 12, 2))
    return {"device": port.device, "mode": mode, "mac": mac, "chip": "ESP32-S31"}


class PortScanError(OSError):
    """A USB descriptor vanished before pyserial finished enumeration."""


def serial_ports() -> list:
    from serial.tools import list_ports
    try:
        return list_ports.comports()
    except (FileNotFoundError, TypeError, ValueError) as exc:
        # Linux SysFS reads idVendor/idProduct separately from listing the
        # devices. A detach can leave int(value, 16) with None or empty text.
        raise PortScanError("USB descriptors changed during enumeration") from exc


def _devices() -> list[dict[str, str]]:
    return [info for port in serial_ports() if (info := identity(port))]


def probe(port: str) -> dict[str, str]:
    selected = [d for d in _devices() if os.path.realpath(d["device"]) == os.path.realpath(port)]
    if len(selected) != 1:
        return {"error": "expected a Mosaico console or ESP32-S31 ROM USB port"}
    return selected[0]


def wait_for(mac: str, mode: str | None, timeout: float) -> str:
    """Allow a new OS port number while insisting on the selected eFuse MAC."""
    deadline = time.monotonic() + timeout
    denied = None
    while time.monotonic() < deadline:
        try:
            devices = _devices()
        except PortScanError:
            devices = []
        found = [d["device"] for d in devices if d["mac"] == mac and (mode is None or d["mode"] == mode)]
        if len(found) > 1:
            raise OSError(f"ambiguous USB {mode or 'Mosaico'} ports for {mac}")
        if found:
            if os.access(found[0], os.R_OK | os.W_OK):
                return found[0]
            denied = found[0]
        time.sleep(0.15)
    if denied:
        raise PermissionError(f"serial port {denied} needs read and write permission")
    raise TimeoutError(f"waiting for {mode or 'Mosaico'} USB port {mac}, check USB forwarding or BOOT mode")


def download(port: str) -> None:
    """Send the held RTS then DTR request recognized by board_usb_sequence.h."""
    import serial
    link = serial.Serial(port=None, baudrate=115200, timeout=0.2, exclusive=True)
    try:
        link.dtr = False
        link.rts = False
        link.port = port
        link.open()
        link.rts = True
        time.sleep(0.12)
        link.dtr = True
        link.rts = False
        time.sleep(0.08)
        link.dtr = False
    finally:
        link.close()


def rom_command(port: str, info: dict[str, str]) -> tuple[str, list[str]]:
    """Enter download mode once and bind the ROM session to the selected MAC."""
    if not info or info.get("mode") not in (APP, ROM) or not info.get("mac"):
        raise ValueError("expected a Mosaico console or ESP32-S31 ROM USB port")
    if info["mode"] == APP:
        download(port)
    rom = wait_for(info["mac"], ROM, 45)
    return rom, [sys.executable, "-m", "esptool", "--chip", TARGET, "--port", rom,
                 "--baud", "460800", "--before", "no-reset", "--after", "hard-reset",
                 "--no-stub"]


def coredump_region(partition: dict[str, str]) -> tuple[int, int]:
    """Resolve the explicit IDF partition range before requesting a restart."""
    if not partition or not partition.get("offset") or not partition.get("size"):
        raise ValueError("missing coredump partition offset or size")
    offset = int(partition["offset"], 0)
    value = partition["size"].upper()
    units = {"K": 1024, "M": 1024 * 1024}
    unit = units.get(value[-1], 1)
    size = int(value[:-1] if unit != 1 else value, 0) * unit
    if offset <= 0 or size <= 0 or offset % 4096 or size % 4096 or offset + size > 16 * 1024 * 1024:
        raise ValueError("invalid coredump partition range for Mosaico NOR")
    return offset, size


def trim_coredump(path: Path, size: int) -> None:
    """Keep the IDF image, excluding erased space and any older dump's tail."""
    with path.open("r+b") as stream:
        if os.fstat(stream.fileno()).st_size != size:
            raise ValueError("incomplete coredump partition read")
        length = int.from_bytes(stream.read(4), "little")
        if length == 0xffffffff:
            raise ValueError("no coredump in flash")
        if not 4 < length <= size:
            raise ValueError(f"invalid coredump length {length} for {size}-byte partition")
        stream.truncate(length)


def request_restart(link) -> None:
    command = b"\x1bMT-RESTART\n"
    if link.write(command) != len(command):
        raise OSError("incomplete CDC restart request")


def console(port: str, *, reset: bool) -> str:
    """Restart through the runtime if requested and follow this board only."""
    info = probe(port)
    if info.get("mode") != APP:
        raise OSError("expected a running MicroTech ESP-Mosaico application CDC port")
    if not reset:
        return port
    import serial
    with serial.Serial(port, baudrate=115200, write_timeout=1, exclusive=True) as link:
        request_restart(link)
        # The old port can still be present while the power worker saves a
        # recording. Require its disappearance before accepting a new boot.
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            try:
                if not any(d["mode"] == APP and d["mac"] == info["mac"] for d in _devices()):
                    break
            except PortScanError:
                # An incomplete scan cannot confirm that the old CDC is gone.
                pass
            time.sleep(0.05)
        else:
            raise TimeoutError("application did not disconnect after the CDC restart request")
    return wait_for(info["mac"], APP, 45)


def capture(port: str, output: Path, timeout: float | None, *, boot: bool = True,
            follow: bool = False, match: Callable[[str], bool] | None = None) -> bool:
    """Read CDC directly, keeping DTR asserted and preserving the raw log."""
    import serial
    deadline = time.monotonic() + timeout if timeout is not None else None
    with serial.Serial(port, baudrate=115200, timeout=0.15, exclusive=True) as link:
        def chunks():
            while deadline is None or time.monotonic() < deadline:
                yield link.read(2048)
        return consume(chunks(), output, boot=boot, follow=follow, match=match)


def consume(chunks: Iterable[bytes], output: Path, *, boot: bool = True,
            follow: bool = False, match: Callable[[str], bool] | None = None) -> bool:
    """Use the same stream, boot and regex semantics for a live port or a watch."""
    decoder = codecs.getincrementaldecoder("utf-8")(errors="replace")
    with open(output, "wb", opener=lambda name, flags: os.open(name, flags, 0o600)) as stream:
        data = bytearray()
        ready_at = None
        for chunk in chunks:
            if chunk:
                stream.write(chunk)
                stream.flush()
                if follow:
                    sys.stdout.write(decoder.decode(chunk))
                    sys.stdout.flush()
                data.extend(chunk)
                if match is not None:
                    while b"\n" in data:
                        line, _, data = data.partition(b"\n")
                        if match(line.decode(errors="replace").rstrip("\r")):
                            return True
                if boot and (b"runtime startup failed" in data or b"runtime ready: " in data):
                    if ready_at is None:
                        ready_at = time.monotonic()
                del data[:-8192]
            if ready_at is not None and time.monotonic() - ready_at > 1.0:
                break
        if follow:
            sys.stdout.write(decoder.decode(b"", final=True))
            sys.stdout.flush()
        return match is None or bool(data and match(data.decode(errors="replace").rstrip("\r")))
