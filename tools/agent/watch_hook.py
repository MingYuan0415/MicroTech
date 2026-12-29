"""Project Codex hooks. Never start a watch or send raw device text to the model."""

from __future__ import annotations

import contextlib
import fcntl
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.agent import device_watch, watch_store as store

END = {"Stop", "Interrupt", "SessionEnd"}


def handle(event: dict, timeout: float = 110) -> dict:
    kind = event.get("hook_event_name")
    session = event.get("session_id")
    if not session or not store.base().is_dir():
        return {}
    who = store.owner(session)
    devices = [d for d, s in device_watch.states() if s.get("owner") == who]
    if kind in END:
        for device in devices:
            with contextlib.suppress(OSError, ValueError, EOFError):
                device_watch.Client(device, who).request("stop")
        return {}
    if kind not in ("SessionStart", "UserPromptSubmit", "PostToolUse"):
        return {}
    inbox = store.base() / "inbox" / who
    if not inbox.is_dir():
        return {}
    device_watch.renew(who)
    if kind == "PostToolUse":
        if not devices:
            return {}
        # One bounded asynchronous waiter across concurrently running tools.
        with store.private(inbox / ".waiter") as lock:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                return {}
            deadline = time.monotonic() + timeout
            while True:
                alerts = [e for e in store.pending(who) if not (Path(e["path"]) / "reported").exists()]
                if alerts:
                    break
                if time.monotonic() >= deadline or not any(
                        store.read_json(d / "state.json").get("running") for d in devices):
                    return {}
                time.sleep(0.4)
            for alert in alerts[:5]:
                store.private(Path(alert["path"]) / "reported").close()
    else:
        # Unacknowledged incidents survive interruptions and missed background hooks.
        alerts = store.pending(who)
    if not alerts:
        return {}
    context = "\n".join(device_watch.alert(e) for e in alerts[:5])
    if len(alerts) > 5:
        context += f"\n{len(alerts) - 5} more pending device events."
    return {"hookSpecificOutput": {"hookEventName": kind, "additionalContext": context}}


if __name__ == "__main__":
    try:
        print(json.dumps(handle(json.load(sys.stdin))))
    except (ValueError, OSError, EOFError):
        print("{}")
