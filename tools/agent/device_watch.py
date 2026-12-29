"""Session-owned Mosaico CDC reader. Only the reader opens an idle console.

The command socket carries short control messages. Clients tail the journal
from a committed cursor, so a slow grep or a stopped terminal cannot stall USB.
An exclusive operation keeps its socket open until the caller releases the
port. EOF (including a killed client) returns the port to the reader.
"""

from __future__ import annotations

import contextlib
import json
import os
import re
import select
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

from tools.agent import mosaico
from tools.agent import watch_store as store
from tools.agent.watch_wsl import Reattacher

LEASE_SECONDS = 1800
RESET_DETACH_SECONDS = 10
RESET_RETURN_SECONDS = 45
CONTROL = "watch.sock"


def alert(event: dict) -> str:
    """Keep serial text, task names and arbitrary paths out of hook instructions."""
    def field(value, pattern=r"[a-f0-9]{1,64}"):
        return value if isinstance(value, str) and re.fullmatch(pattern, value) else "unknown"

    key = field(event.get("device"), r"[a-f0-9]{12}")
    number = int(event["id"])
    reason = field(event.get("reason"), r"[A-Z0-9_]{1,32}")
    op = field(event.get("operation"), r"idle|reset|flash|crash")
    previous, boot = event.get("previous", {}), event.get("boot", {})
    return (f"[DEVICE ALERT #{number}] ESP-Mosaico {reason}, operation={op}, "
            f"boot={field(previous.get('id'))}->{field(boot.get('id'))}, "
            f"elf={field((boot or previous).get('elf'))}\n"
            f"  .cache/agent/devices/{key}/incidents/{number}/incident.json")


def _address(device: Path):
    # Linux abstract namespace for a checkout longer than sun_path.
    path = str(device / CONTROL)
    if len(os.fsencode(path)) < 108:
        return path
    return f"\0mt-{os.getuid()}-{store.owner(path)}"


def _send(sock, data):
    sock.sendall(json.dumps(data, separators=(",", ":")).encode() + b"\n")


def _receive(sock):
    with sock.makefile("rb") as reader:
        line = reader.readline(65536)
    if not line:
        raise EOFError("watch connection closed")
    data = json.loads(line)
    if not isinstance(data, dict):
        raise ValueError("invalid watch message")
    return data


def _reply(sock):
    response = _receive(sock)
    if response.get("error") and "running" not in response:
        raise OSError(response["error"])
    return response


def states():
    for path in store.base().glob("*/state.json"):
        if store.DEVICE_KEY.fullmatch(path.parent.name):
            state = store.read_json(path)
            if state.get("running"):
                pid = state.get("pid")
                if isinstance(pid, int) and pid > 0:
                    try:
                        os.kill(pid, 0)
                    except ProcessLookupError:
                        continue  # SIGKILL or host reboot left a stale state file.
                yield path.parent, state


def renew(who: str) -> bool:
    active = False
    for device, state in states():
        if state.get("owner") == who:
            with contextlib.suppress(FileNotFoundError):
                os.utime(device / "lease")
                active = True
    return active


@contextlib.contextmanager
def command_lease(who: str):
    """Keep the watch alive through long builds and event waits."""
    done = threading.Event()

    def heartbeat():
        with contextlib.suppress(OSError):
            while not done.wait(LEASE_SECONDS / 3):
                if not renew(who):
                    return

    with contextlib.suppress(OSError):
        if renew(who):
            threading.Thread(target=heartbeat, daemon=True).start()
    try:
        yield
    finally:
        done.set()


class Client:
    def __init__(self, device: Path, who: str):
        self.device = device
        self.who = who

    def _connect(self):
        sock = socket.socket(socket.AF_UNIX)
        try:
            sock.settimeout(3.0)
            sock.connect(_address(self.device))
            return sock
        except BaseException:
            sock.close()
            raise

    def request(self, action: str = "status") -> dict:
        with self._connect() as sock:
            if action == "reset":
                sock.settimeout(RESET_DETACH_SECONDS + RESET_RETURN_SECONDS + 3)
            _send(sock, {"action": action, "owner": self.who})
            return _reply(sock)

    @contextlib.contextmanager
    def claim(self, name: str):
        """Return the current port, then replace the cursor upon release."""
        with self._connect() as sock:
            _send(sock, {"action": "claim", "name": name, "owner": self.who})
            handle = _reply(sock)
            # On exception the socket closes without promising a planned boot.
            yield handle
            _send(sock, {"action": "resume"})
            handle.update(_reply(sock))

    def chunks(self, cursor: dict, seconds: float | None):
        session = self.device / "sessions" / cursor["session"]
        index, offset = cursor["index"], cursor["offset"]
        deadline = None if seconds is None else time.monotonic() + seconds
        check = time.monotonic()
        while True:
            with store.segment(session, index).open("rb") as raw:
                raw.seek(offset)
                while deadline is None or time.monotonic() < deadline:
                    data = raw.read(8192)
                    if data:
                        yield data
                        continue
                    if store.segment(session, index + 1).exists():
                        # The writer closes a segment before creating its successor.
                        if raw.tell() < os.fstat(raw.fileno()).st_size:
                            continue
                        index += 1
                        offset = 0
                        break
                    if time.monotonic() >= check:
                        status = self.request()
                        if status["session"] != cursor["session"]:
                            raise OSError("watch session changed")
                        check = time.monotonic() + 2
                    time.sleep(0.05)
                    yield b""  # Let boot verification finish even on a quiet console.
                else:
                    return


def find(port: str | None = None, *, who: str | None = None) -> Client | None:
    """Never silently fall through to direct access for an active reservation."""
    who = who or store.owner()
    candidates = list(states())
    if not candidates:
        return None
    if port:
        info = mosaico.probe(port)
        if info.get("mac"):
            selected = [(d, s) for d, s in candidates if s["mac"] == info["mac"]]
            if not selected and any(port in (s["port"], s["initial"]) for _, s in candidates):
                raise ValueError(f"{port} now belongs to another Mosaico, check device status --json")
            candidates = selected
        elif os.path.exists(port):
            # A different target can now occupy the old tty number.
            return None
        else:
            candidates = [(d, s) for d, s in candidates if port in (s["port"], s["initial"])]
    else:
        owned = [pair for pair in candidates if pair[1]["owner"] == who]
        candidates = owned or candidates
    if len(candidates) > 1:
        raise ValueError("multiple watches, select a board with --port")
    if not candidates:
        return None
    device, _ = candidates[0]
    client = Client(device, who)
    try:
        status = client.request()
    except (ConnectionRefusedError, FileNotFoundError) as exc:
        raise OSError("watch unavailable, restart with device watch start --port <port>") from exc
    if status["owner"] != who:
        raise ValueError("a different session already watches this board")
    return client


def _start_port(port: str) -> dict:
    """An idle WSL board may have returned to Windows since the last stop."""
    info = mosaico.probe(port)
    if info.get("mac") or os.path.exists(port) or not os.getenv("WSL_DISTRO_NAME"):
        return info
    known = []
    for path in store.base().glob("*/state.json"):
        state = store.read_json(path)
        mac = state.get("mac", "")
        if (isinstance(mac, str) and store.DEVICE_KEY.fullmatch(path.parent.name)
                and mac.replace(":", "") == path.parent.name
                and port in (state.get("port"), state.get("initial"))):
            known.append(mac)
    if len(known) != 1:
        return info
    mac, = known
    if not any(d["mac"] == mac for d in mosaico._devices()):
        result = Reattacher(mac).poll()
        if result != "attach-attempted":
            raise OSError(f"WSL cannot reattach the recorded board ({result or 'not available'}), check usbipd")
    info = mosaico.probe(mosaico.wait_for(mac, None, 15))
    if info.get("mac") != mac:
        raise OSError("USB identity changed during WSL reattachment")
    return info


def start(port: str, who: str) -> dict:
    if not os.path.exists(port):
        current = find(port, who=who)
        if current:
            return current.request()
    info = _start_port(port)
    if not info.get("mac"):
        raise ValueError(info["error"])
    device = store.directory(store.directory(store.base()) / info["mac"].replace(":", ""))
    client = Client(device, who)
    try:
        status = client.request()
    except (ConnectionRefusedError, FileNotFoundError):
        pass
    else:
        if status["owner"] != who:
            raise ValueError("a different session already watches this board")
        return status
    with store.private(device / "service.log") as log:
        child = subprocess.Popen(
            [sys.executable, "-m", "tools.agent.device_watch", info["mac"], port, who],
            cwd=store.ROOT, start_new_session=True, stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=log, env={**os.environ, "MT_DEVICE_ROOT": str(store.base())},
        )
    with child.stdout:
        if not select.select([child.stdout], [], [], 8)[0]:
            child.terminate()
            raise TimeoutError("watch startup timed out")
        result = child.stdout.readline().decode(errors="replace").strip()
    if result != "ready":
        child.wait(timeout=3)
        raise OSError(result or f"watch failed, inspect {device / 'service.log'}")
    return client.request()


class Watch:
    def __init__(self, mac: str, port: str, who: str):
        self.device = store.base() / mac.replace(":", "")
        self.mac = mac
        self.initial = self.port = port
        self.who = who
        self.link = None
        self.borrower = None
        self.resetter = None
        self.reset_deadline = 0.0
        self.mode = "disconnected"
        self.error = ""
        self.stop = False
        self.reconnect = threading.Event()
        self.next_probe = 0.0
        self.usb_status = None

    def _forward(self):
        bridge = Reattacher(self.mac)
        while not self.stop:
            if self.reconnect.wait(0.5):
                try:
                    if not self.stop and not any(d["mac"] == self.mac for d in mosaico._devices()):
                        result = bridge.poll()
                        if result:
                            self.usb_status = result
                except OSError:
                    self.usb_status = "error"
                time.sleep(0.25)

    def _state(self):
        r = self.recorder
        return {"running": not self.stop or self.borrower is not None,
                "owner": self.who, "pid": os.getpid(),
                "session": r.session.name, "mac": self.mac, "initial": self.initial,
                "port": self.port, "mode": self.mode, "operation": r.operation,
                "boot": r.boot, "dump": r.dump, "dump_status": r.dump_status,
                "error": self.error, "usb": self.usb_status,
                "index": r.index, "offset": r.offset}

    def _publish(self):
        store.write_json(self.device / "state.json", self._state())

    def _close(self):
        if self.link is not None:
            with contextlib.suppress(OSError):
                self.link.close()
            self.link = None
        self.reconnect.set()

    def _open(self):
        import serial
        found = [d for d in mosaico._devices() if d["mac"] == self.mac]
        if len(found) != 1:
            raise OSError("ambiguous USB identity" if found else "waiting for selected board")
        info = found[0]
        self.port = info["device"]
        if not os.access(self.port, os.R_OK | os.W_OK):
            raise PermissionError(f"{self.port} needs read/write access, check dialout or udev")
        if info["mode"] == mosaico.APP and not self.borrower:
            # Read the bytes already queued by the kernel. Waiting to fill a
            # larger block can lose the last short message on a USB disconnect.
            self.link = serial.Serial(self.port, baudrate=115200, timeout=0, write_timeout=1,
                                      exclusive=True)
            if mosaico.probe(self.port) != info:
                self._close()
                raise OSError("USB identity changed on open")
        if self.mode != info["mode"] or self.error:
            self.recorder.connected()
            self.recorder.note("connected", port=self.port, mode=info["mode"])
        self.mode = info["mode"]
        self.usb_status = None
        self.error = ""
        self.reconnect.clear()
        if self.resetter and self.link:
            self._end_reset()

    def _end_reset(self, error: str = ""):
        """Give the caller a cursor *before* the first read on the new CDC."""
        self.recorder.finish(not error)
        with self.resetter as conn, contextlib.suppress(OSError):
            _send(conn, {"error": error} if error else self._state())
        self.resetter = None
        self._publish()

    def _resume(self, expected):
        self.recorder.finish(expected)
        self.next_probe = 0.0
        self.borrower.close()
        self.borrower = None
        self._publish()

    def _handle(self, conn):
        conn.settimeout(0.5)
        try:
            # Long checkout paths use an abstract socket without filesystem modes.
            peer = conn.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, struct.calcsize("3i"))
            if struct.unpack("3i", peer)[1] != os.getuid():
                return
            request = _receive(conn)
            action = request.get("action")
            owned = request.get("owner") == self.who
            if owned:
                os.utime(self.device / "lease")
            if action == "status":
                _send(conn, self._state())
            elif not owned:
                _send(conn, {"error": "watch belongs to a different session"})
            elif action == "stop":
                self.stop = True
                _send(conn, {"stopping": True, "operation": self.recorder.operation})
            elif action == "reset" or (action == "claim" and request.get("name") in ("flash", "crash")):
                if self.borrower or self.resetter or self.stop:
                    raise OSError("device operation already in progress")
                if self.mode not in (mosaico.APP, mosaico.ROM):
                    raise OSError(self.error or "device disconnected")
                info = mosaico.probe(self.port)
                if info.get("mac") != self.mac or info.get("mode") != self.mode:
                    raise OSError("device changed before operation")
                if action == "reset":
                    if self.link is None:
                        raise OSError("software restart requires an application CDC port")
                    # Keep DTR asserted and keep recording while the power
                    # worker shuts down. Never hand this restart to a second reader.
                    mosaico.request_restart(self.link)
                    self.recorder.begin("reset")
                    self.resetter = conn
                    self.reset_deadline = time.monotonic() + RESET_DETACH_SECONDS
                else:
                    self.recorder.begin(request["name"])
                    self._close()
                    self.borrower = conn
                    self.next_probe = 0.0
                    _send(conn, self._state())
                self._publish()
            else:
                _send(conn, {"error": "invalid watch action"})
        except (EOFError, ValueError, OSError) as exc:
            with contextlib.suppress(OSError):
                _send(conn, {"error": str(exc)})
        finally:
            if conn is not self.borrower and conn is not self.resetter:
                conn.close()

    def _read(self):
        try:
            data = self.link.read(4096)
        except OSError as exc:
            self._close()
            if self.resetter:
                self.reset_deadline = time.monotonic() + RESET_RETURN_SECONDS
            self.recorder.disconnected()
            self.mode = "disconnected"
            self.error = str(exc)
            self._publish()
            return
        if data:
            self.recorder.feed(data)

    def _loop(self, listener):
        lease = self.device / "lease"
        next_lease = 0
        while not self.stop or self.borrower is not None:
            now = time.monotonic()
            if now >= next_lease:
                next_lease = now + 1
                if time.time() - lease.stat().st_mtime > LEASE_SECONDS:
                    self.recorder.note("expired")
                    self.stop = True
                    if self.borrower is None:
                        break
            if self.resetter and now >= self.reset_deadline:
                self._end_reset("application did not disconnect after the CDC restart request"
                                if self.link else "application CDC did not return after restart")
            # Observe descriptors even during a ROM operation. The borrower
            # alone can open the port, and loss of USB is still detectable.
            if self.link is None and now >= self.next_probe:
                previous = (self.mode, self.port, self.error)
                self.next_probe = now + 0.25
                try:
                    self._open()
                except OSError as exc:
                    self._close()
                    if self.mode != "disconnected":
                        self.recorder.disconnected()
                    self.mode = "disconnected"
                    self.error = str(exc)
                if previous != (self.mode, self.port, self.error):
                    self._publish()

            self.recorder.tick()
            readers = [listener]
            if self.borrower:
                readers.append(self.borrower)
            elif self.link:
                readers.append(self.link)
            ready = select.select(readers, [], [], 0.15)[0]
            if self.link in ready:
                self._read()
            if self.borrower in ready:
                resume = False
                try:
                    resume = _receive(self.borrower).get("action") == "resume"
                    if resume:
                        _send(self.borrower, self._state())
                except (OSError, EOFError, ValueError):
                    pass
                self._resume(resume)
            if listener in ready:
                self._handle(listener.accept()[0])

    def serve(self, ready):
        # The private socket is also protected by a device lease across worktrees.
        with socket.socket(socket.AF_UNIX) as lease, socket.socket(socket.AF_UNIX) as listener:
            lease.bind(f"\0mt-mosaico-{os.getuid()}-{self.mac}")
            path = self.device / CONTROL
            path.unlink(missing_ok=True)
            listener.bind(_address(self.device))
            listener.listen(8)
            store.private(self.device / "lease").close()
            os.utime(self.device / "lease")
            self.recorder = store.Recorder(self.device, self.who)
            try:
                self._open()
                self._publish()
                threading.Thread(target=self._forward, daemon=True).start()
                ready()
                self._loop(listener)
            finally:
                self.stop = True
                if self.resetter:
                    self._end_reset("watch stopped during reset")
                self._close()
                self.recorder.close()
                self._publish()
                path.unlink(missing_ok=True)


def main():
    os.umask(0o077)
    watch = Watch(*sys.argv[1:])

    def terminate(*_):
        watch.stop = True

    signal.signal(signal.SIGTERM, terminate)
    signal.signal(signal.SIGINT, terminate)
    try:
        watch.serve(lambda: print("ready", flush=True))
    except (OSError, ValueError, ImportError) as error:
        print(error, file=sys.stderr)
        with contextlib.suppress(BrokenPipeError):
            print(error, flush=True)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
