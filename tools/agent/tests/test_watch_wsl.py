import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from tools.agent import device_watch, mosaico, watch_store as store
from tools.agent.watch_wsl import Reattacher, udev_rules

MAC = "aa:bb:cc:dd:ee:ff"
SERIAL = "AABBCCDDEEFF"


def row(**kw):
    base = {
        "InstanceId": f"USB\\VID_303A&PID_4001\\{SERIAL}",
        "BusId": "1-4",
        "PersistedGuid": "{1234}",
        "ClientIPAddress": "",
    }
    base.update(kw)
    return base


def completed(payload, rc=0):
    return mock.Mock(returncode=rc, stdout=json.dumps(payload))


class SerialAccessTests(unittest.TestCase):
    def test_permissions_are_bound_to_one_user_and_both_board_serials(self):
        rules = udev_rules(MAC, 1234).splitlines()
        self.assertEqual(len(rules), 2)
        for line, pid, serial in zip(rules, ("4001", "0020"), (MAC.replace(":", ""), MAC)):
            self.assertIn('SUBSYSTEM=="tty"', line)
            self.assertIn('ATTRS{idVendor}=="303a"', line)
            self.assertIn(f'ATTRS{{idProduct}}=="{pid}"', line)
            self.assertIn(f'ATTRS{{serial}}==i"{serial}"', line)
            self.assertTrue(line.endswith('OWNER:="1234", MODE:="0600"'))
        for mac, uid in ((MAC, 0), ("invalid", 1234)):
            with self.assertRaises(ValueError):
                udev_rules(mac, uid)


class RestorePortTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        env = mock.patch.dict(os.environ, {"WSL_DISTRO_NAME": "Ubuntu", "MT_DEVICE_ROOT": directory.name})
        env.start()
        self.addCleanup(env.stop)
        self.port = str(Path(directory.name) / "old-tty")
        self.record(MAC)

    def record(self, mac):
        path = store.directory(store.base() / mac.replace(":", ""))
        store.write_json(path / "state.json", {"running": False, "mac": mac, "port": self.port})

    def test_missing_tty_reattaches_one_previous_mac_and_checks_new_port(self):
        replacement = {"mac": MAC, "device": "/dev/ttyACM7", "mode": mosaico.ROM}
        with mock.patch.object(mosaico, "_devices", side_effect=[[], [], [replacement], [replacement]]), \
                mock.patch.object(os, "access", return_value=True), \
                mock.patch.object(device_watch, "Reattacher") as bridge:
            bridge.return_value.poll.return_value = "attach-attempted"
            self.assertEqual(device_watch._start_port(self.port), replacement)
            bridge.assert_called_once_with(MAC)

    def test_ambiguous_history_or_occupied_path_never_attaches(self):
        with mock.patch.object(mosaico, "_devices", return_value=[]), \
                mock.patch.object(device_watch, "Reattacher") as bridge:
            Path(self.port).touch()
            self.assertIn("error", device_watch._start_port(self.port))
            Path(self.port).unlink()
            self.record("00:11:22:33:44:55")
            self.assertIn("error", device_watch._start_port(self.port))
            bridge.assert_not_called()

    def test_port_reuse_during_attach_cannot_select_a_different_mac(self):
        with mock.patch.object(mosaico, "probe", side_effect=[{}, {"mac": "00:11:22:33:44:55"}]), \
                mock.patch.object(mosaico, "_devices", return_value=[]), \
                mock.patch.object(mosaico, "wait_for", return_value="/dev/ttyACM4"), \
                mock.patch.object(device_watch, "Reattacher") as bridge:
            bridge.return_value.poll.return_value = "attach-attempted"
            with self.assertRaisesRegex(OSError, "identity changed"):
                device_watch._start_port(self.port)


class ReattacherTests(unittest.TestCase):
    def setUp(self):
        env = mock.patch.dict("os.environ", {"WSL_DISTRO_NAME": "Ubuntu"}, clear=True)
        env.start()
        self.addCleanup(env.stop)
        which = mock.patch("shutil.which", return_value="/mnt/c/usbipd.exe")
        which.start()
        self.addCleanup(which.stop)
        self.mono = mock.patch("time.monotonic", return_value=100.0)
        self.clock = self.mono.start()
        self.addCleanup(self.mono.stop)

    def test_gating(self):
        r = Reattacher(MAC)
        with mock.patch("sys.platform", "win32"):
            self.assertIsNone(r.poll())
        with mock.patch.dict("os.environ", {}, clear=True):
            with mock.patch("subprocess.run") as run:
                self.assertIsNone(r.poll())
                run.assert_not_called()
        with mock.patch("shutil.which", return_value=None):
            self.assertIsNone(r.poll())

    def test_positive_reattach_and_rates(self):
        r = Reattacher(MAC)
        with mock.patch("subprocess.run") as run:
            run.side_effect = [completed({"Devices": [row()]}), completed({})]
            self.assertEqual(r.poll(), "attach-attempted")
            attach_cmd = run.call_args_list[1].args[0]
            self.assertEqual(
                attach_cmd[1:],
                ["attach", "--wsl", "Ubuntu", "--busid", "1-4"],
            )
            self.assertEqual(run.call_args_list[0].kwargs["timeout"], 6)
            self.assertEqual(run.call_args_list[1].kwargs["timeout"], 10)

            # State rate limited (<1s)
            self.assertIsNone(r.poll())
            self.assertEqual(run.call_count, 2)

            # State allowed after 1s, attach limited (<3s)
            self.clock.return_value = 101.0
            run.side_effect = [completed({"Devices": [row()]})]
            self.assertIsNone(r.poll())
            self.assertEqual(run.call_count, 3)

            # Attach allowed after 3s
            self.clock.return_value = 103.0
            run.side_effect = [completed({"Devices": [row()]}), completed({})]
            self.assertEqual(r.poll(), "attach-attempted")

    def test_rom_among_other_boards(self):
        rom = row(InstanceId=f"USB\\VID_303A&PID_0020\\{MAC}", BusId="2-7")
        other = row(InstanceId="USB\\VID_303A&PID_4001\\001122334455")
        with mock.patch("subprocess.run") as run:
            run.side_effect = [completed({"Devices": [other, rom]}), completed({})]
            self.assertEqual(Reattacher(MAC).poll(), "attach-attempted")
            self.assertEqual(run.call_args.args[0][-1], "2-7")

    def test_filters_and_failures(self):
        r = Reattacher(MAC)
        cases = [
            ([row(BusId=None)], None),  # stale null BusId ignored
            ([row(ClientIPAddress="172.16.0.1")], None),  # attached elsewhere
            ([row(PersistedGuid="")], "unshared"),
            ([row(), row(BusId="2-1")], "ambiguous"),
        ]
        with mock.patch("subprocess.run") as run:
            other = row(InstanceId="USB\\VID_303A&PID_0020\\001122334455")
            run.return_value = completed({"Devices": [other]})
            self.assertIsNone(r.poll())

            for devices, expected in cases:
                self.clock.return_value += 10
                run.reset_mock()
                run.return_value = completed({"Devices": devices})
                self.assertEqual(r.poll(), expected, devices)

            # Malformed JSON / missing Devices / timeout never escape
            for out in [mock.Mock(returncode=0, stdout="not json"),
                        completed({}),
                        completed({"Devices": "bad"})]:
                self.clock.return_value += 10
                run.return_value = out
                self.assertEqual(r.poll(), "error")
            run.side_effect = TimeoutError("boom")
            self.clock.return_value += 10
            self.assertEqual(r.poll(), "error")


if __name__ == "__main__":
    unittest.main()
