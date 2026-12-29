from __future__ import annotations

import fcntl
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from tools.agent import device_watch, watch_store as store, watch_hook


class WatchHookTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name) / "devices"
        self.root.mkdir()
        env = mock.patch.dict(os.environ, {"MT_DEVICE_ROOT": str(self.root)})
        env.start()
        self.addCleanup(env.stop)

        self.session = "synthetic-session"
        self.who = store.owner(self.session)
        self.device = self.root / ("a" * 12)
        self._make_device(self.device, self.who)
        self.recorder = store.Recorder(self.device, self.who)
        self.addCleanup(self.recorder.close)
        self.recorder.boot = {"id": "abc123", "version": "SECRET_VERSION_9", "elf": "deadbeef"}
        self.recorder.feed(b"Guru Meditation Error RAW_SERIAL_TEXT task=secret_task\n")

    def _make_device(self, path: Path, owner: str, running: bool = True) -> Path:
        path.mkdir(parents=True, exist_ok=True)
        store.write_json(path / "state.json", {"running": running, "owner": owner})
        (path / "lease").write_text("")
        return path

    def _post(self, **extra):
        return watch_hook.handle({"hook_event_name": "PostToolUse", "session_id": self.session, **extra}, timeout=0)

    def test_async_post_once_redelivery_and_ack(self):
        out = self._post()
        specific = out["hookSpecificOutput"]
        self.assertEqual(specific["hookEventName"], "PostToolUse")
        context = specific["additionalContext"]
        self.assertIn("[DEVICE ALERT #1]", context)
        self.assertIn("GURU_MEDITATION", context)
        for secret in ("RAW_SERIAL_TEXT", "secret_task", "SECRET_VERSION_9"):
            self.assertNotIn(secret, context)

        # The reported marker suppresses later PostToolUse alerts for the same ID.
        self.assertEqual(self._post(), {})
        self.assertEqual(watch_hook.handle(
            {"hook_event_name": "SessionStart", "session_id": self.session})["hookSpecificOutput"]["hookEventName"],
            "SessionStart")

        with mock.patch.object(device_watch, "Client") as client:
            self.assertEqual(watch_hook.handle(
                {"hook_event_name": "Stop", "session_id": self.session}), {})
            client.assert_called_once_with(self.device, self.who)

        for kind in ("SessionStart", "UserPromptSubmit"):
            redelivered = watch_hook.handle({"hook_event_name": kind, "session_id": self.session})
            self.assertIn("[DEVICE ALERT #1]", redelivered["hookSpecificOutput"]["additionalContext"])

        event = store.pending(self.who)[0]
        store.acknowledge(self.who, event)
        self.assertEqual(store.pending(self.who), [])
        for kind in ("SessionStart", "UserPromptSubmit", "PostToolUse"):
            self.assertEqual(watch_hook.handle(
                {"hook_event_name": kind, "session_id": self.session}, timeout=0), {})

    def test_distinct_sessions_are_isolated(self):
        other_session = "other-session"
        other_who = store.owner(other_session)
        self._make_device(self.root / ("b" * 12), other_who)
        store.directory(store.base() / "inbox" / other_who)
        self.assertEqual(self._post()["hookSpecificOutput"]["hookEventName"], "PostToolUse")
        self.assertEqual(watch_hook.handle(
            {"hook_event_name": "PostToolUse", "session_id": other_session}, timeout=0), {})
        self.assertEqual(watch_hook.handle(
            {"hook_event_name": "SessionStart", "session_id": other_session}), {})

    def test_missing_or_off_inputs_are_silent_without_writes(self):
        def snapshot(root: Path):
            return sorted((str(p.relative_to(root)), p.read_bytes() if p.is_file() else None)
                          for p in root.rglob("*"))

        self._make_device(self.root / ("c" * 12), self.who, running=False)
        before = snapshot(self.root)
        for event in (
            {"hook_event_name": "PostToolUse"},
            {"hook_event_name": "PostToolUse", "session_id": ""},
            {"hook_event_name": "Unknown", "session_id": self.session},
        ):
            self.assertEqual(watch_hook.handle(event, timeout=0), {})

        self.assertEqual(watch_hook.handle(
            {"hook_event_name": "PostToolUse", "session_id": store.owner("stopped-off")}, timeout=0), {})
        # Disable our only owned running device: PostToolUse has nothing to wait on.
        store.write_json(self.device / "state.json", {"running": False, "owner": self.who})
        self.assertEqual(self._post(), {})
        store.write_json(self.device / "state.json", {"running": True, "owner": self.who})
        self.assertEqual(before, snapshot(self.root))

        missing_root = self.root / "absent"
        with mock.patch.dict(os.environ, {"MT_DEVICE_ROOT": str(missing_root)}):
            self.assertEqual(self._post(), {})
        self.assertFalse(missing_root.exists())

    def test_end_hooks_stop_only_owned_running_watches(self):
        self._make_device(self.root / ("b" * 12), store.owner("other"))
        self._make_device(self.root / ("c" * 12), self.who, running=False)
        with mock.patch.object(device_watch, "Client") as client:
            for kind in ("Stop", "SessionEnd", "Interrupt"):
                client.reset_mock()
                self.assertEqual(watch_hook.handle(
                    {"hook_event_name": kind, "session_id": self.session}), {})
                self.assertEqual(client.call_count, 1)
                client.assert_called_once_with(self.device, self.who)
                client.return_value.request.assert_called_once_with("stop")

    def test_concurrent_waiter_lock_prevents_output(self):
        inbox = store.base() / "inbox" / self.who
        with store.private(inbox / ".waiter") as held:
            fcntl.flock(held, fcntl.LOCK_EX)
            self.assertEqual(self._post(), {})
        reported = list(self.device.glob("incidents/*/reported"))
        self.assertEqual(reported, [])


if __name__ == "__main__":
    unittest.main()
