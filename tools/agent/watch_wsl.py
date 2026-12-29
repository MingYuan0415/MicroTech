"""Reattach ESP-Mosaico USB device inside WSL via usbipd.exe."""

import json
import os
import re
import shutil
import subprocess
import sys
import time

_INSTANCE_RE = re.compile(
    r"^USB\\VID_303A&PID_(?:4001|0020)\\([0-9a-f]{12}|(?:[0-9a-f]{2}:){5}[0-9a-f]{2})$",
    re.IGNORECASE,
)
_BUS_RE = re.compile(r"^\d+-\d+$")


def udev_rules(mac: str, uid: int) -> str:
    """Render local udev rules only. Installation is a separate administrator action."""
    if not re.fullmatch(r"(?:[a-f0-9]{2}:){5}[a-f0-9]{2}", mac) or uid <= 0:
        raise ValueError("expected a Mosaico MAC and a non-root uid")
    return "".join(
        f'SUBSYSTEM=="tty", KERNEL=="ttyACM[0-9]*", ATTRS{{idVendor}}=="303a", '
        f'ATTRS{{idProduct}}=="{pid}", ATTRS{{serial}}==i"{serial}", '
        f'OWNER:="{uid}", MODE:="0600"\n'
        for pid, serial in (("4001", mac.replace(":", "")), ("0020", mac))
    )


class Reattacher:
    def __init__(self, mac: str):
        self._mac_hex = mac.lower().replace(":", "")
        self._last_state = float("-inf")
        self._last_attach = float("-inf")

    def poll(self) -> str | None:
        if not sys.platform.startswith("linux"):
            return None
        distro = os.environ.get("WSL_DISTRO_NAME")
        if not distro:
            return None
        exe = shutil.which("usbipd.exe")
        if not exe:
            return None

        now = time.monotonic()
        if now - self._last_state < 1.0:
            return None
        self._last_state = now

        try:
            proc = subprocess.run(
                [exe, "state"], timeout=6, capture_output=True, text=True
            )
            if proc.returncode != 0:
                return "error"
            data = json.loads(proc.stdout)
            devices = data["Devices"]
            if not isinstance(devices, list):
                return "error"
        except (OSError, ValueError, TypeError, KeyError, subprocess.SubprocessError):
            return "error"

        candidates = []
        for row in devices:
            if not isinstance(row, dict):
                continue
            m = _INSTANCE_RE.fullmatch(str(row.get("InstanceId") or ""))
            bus = row.get("BusId")
            if not m or not isinstance(bus, str) or not _BUS_RE.fullmatch(bus):
                continue
            if m.group(1).replace(":", "").lower() != self._mac_hex:
                continue
            candidates.append(row)

        if not candidates:
            return None
        if len(candidates) != 1:
            return "ambiguous"

        row = candidates[0]
        if "ClientIPAddress" not in row or row["ClientIPAddress"]:
            return None
        if not row.get("PersistedGuid"):
            return "unshared"

        if now - self._last_attach < 3.0:
            return None
        self._last_attach = now
        try:
            proc = subprocess.run(
                [exe, "attach", "--wsl", distro, "--busid", row["BusId"]],
                timeout=10,
                capture_output=True,
                text=True,
            )
            return "attach-attempted" if proc.returncode == 0 else "error"
        except (OSError, ValueError, subprocess.SubprocessError):
            return "error"
