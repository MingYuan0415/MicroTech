#!/usr/bin/env python3
"""Focused tests for the development-session lifecycle."""
import fcntl
import os
import tempfile
import unittest
from unittest import mock

from sim import dev


class DevSessionTests(unittest.TestCase):
    def test_pid_identity_requires_binary_and_agent_port(self):
        with mock.patch.object(dev, '_pid_argv', return_value=['/wrong/sim']):
            self.assertFalse(dev._pid_is_simulator(10))
        with mock.patch.object(dev, '_pid_argv',
                               return_value=[dev.BINARY, '--agent-port', '5003']):
            self.assertFalse(dev._pid_is_simulator(10))
        with mock.patch.object(dev, '_pid_argv',
                               return_value=[dev.BINARY, '--agent-port', '5002']):
            self.assertTrue(dev._pid_is_simulator(10))

    def test_stale_pid_file_is_removed(self):
        with mock.patch.object(dev, 'PID_FILE', '/tmp/mt-dev-stale.pid'):
            with open(dev.PID_FILE, 'w') as handle:
                handle.write('123')
            try:
                with mock.patch.object(dev, '_pid_alive', return_value=True), \
                        mock.patch.object(dev, '_pid_argv',
                                         return_value=['/usr/bin/python3']):
                    self.assertIsNone(dev.session_pid())
                self.assertFalse(os.path.exists(dev.PID_FILE))
            finally:
                try:
                    os.remove(dev.PID_FILE)
                except OSError:
                    pass

    def test_pid_identity_retries_while_exec_is_pending(self):
        pending = [[], [dev.BINARY, '--agent-port', '5002']]
        with mock.patch.object(dev, 'PID_FILE', '/tmp/mt-dev-exec.pid'):
            with open(dev.PID_FILE, 'w') as handle:
                handle.write('123')
            try:
                with mock.patch.object(dev, '_pid_alive', return_value=True), \
                        mock.patch.object(dev, '_pid_argv', side_effect=pending), \
                        mock.patch.object(dev, 'time') as fake_time:
                    self.assertEqual(dev.session_pid(), 123)
                self.assertGreater(fake_time.sleep.call_count, 0)
                self.assertTrue(os.path.exists(dev.PID_FILE))
            finally:
                try:
                    os.remove(dev.PID_FILE)
                except OSError:
                    pass

    def test_display_environment_match_and_mismatch(self):
        process_env = {
            'DISPLAY': ':0',
            'WAYLAND_DISPLAY': 'wayland-0',
            'XDG_RUNTIME_DIR': '/run/user/1000',
            'SDL_VIDEODRIVER': 'x11',
        }
        with mock.patch.dict(os.environ, process_env, clear=False):
            with mock.patch.object(dev, '_process_environment',
                                   return_value=dict(process_env)):
                self.assertTrue(dev._session_display_matches(10))
            changed = dict(process_env)
            changed['DISPLAY'] = ':1'
            with mock.patch.object(dev, '_process_environment',
                                   return_value=changed):
                self.assertFalse(dev._session_display_matches(10))

    def test_display_mismatch_stops_verified_old_session(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(dev, 'BUILD', tmp), \
                mock.patch.object(dev, 'session_pid', return_value=321), \
                mock.patch.object(dev, '_session_display_matches', return_value=False), \
                mock.patch.object(dev, 'stop_session') as stop_session, \
                mock.patch.object(dev, 'agent_ready', return_value=False), \
                mock.patch.object(dev, '_build_locked', return_value=False), \
                mock.patch.object(dev, '_acquire_allocator_lock') as allocator:
            self.assertFalse(dev.start_session())
        stop_session.assert_called_once_with()
        allocator.assert_not_called()

    def test_matching_display_reuses_ready_session(self):
        with mock.patch.object(dev, 'session_pid', return_value=321), \
                mock.patch.object(dev, '_session_display_matches', return_value=True), \
                mock.patch.object(dev, 'agent_ready', return_value=True), \
                mock.patch.object(dev, '_build_lock') as build:
            self.assertFalse(dev.start_session())
        build.assert_not_called()

    def test_start_session_builds_before_reserving_port_and_uses_default_nvs(self):
        proc = mock.Mock()
        proc.pid = 123
        with tempfile.TemporaryDirectory() as tmp:
            allocator = os.path.join(tmp, 'allocator.lock')
            build_lock = os.path.join(tmp, '.sim-ci-build.lock')

            def locked(path):
                with open(path, 'a') as handle:
                    try:
                        fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    except BlockingIOError:
                        return True
                return False

            def build():
                self.assertTrue(locked(build_lock))
                self.assertFalse(locked(allocator))
                return True

            def launch(*args, **kwargs):
                self.assertTrue(locked(build_lock))
                self.assertTrue(locked(allocator))
                return proc

            with mock.patch.object(dev, 'BUILD', tmp), \
                    mock.patch.object(dev, 'ALLOCATOR_LOCK_PATH', allocator), \
                    mock.patch.object(dev, 'session_pid', return_value=None), \
                    mock.patch.object(dev, '_port_open', return_value=False), \
                    mock.patch.object(dev, 'agent_ready', return_value=False), \
                    mock.patch.object(dev, '_build_locked', side_effect=build) as configure, \
                    mock.patch.object(dev, 'OUT_DIR',
                                      os.path.join(tmp, 'shots')), \
                    mock.patch.object(dev, 'LOG_FILE',
                                      os.path.join(tmp, 'session.log')), \
                    mock.patch.object(dev, 'PID_FILE',
                                      os.path.join(tmp, 'dev.pid')), \
                    mock.patch.object(dev.subprocess, 'Popen',
                                      side_effect=launch) as popen, \
                    mock.patch.object(dev, '_wait_socket', return_value=True), \
                    mock.patch.object(dev, '_connect'), \
                    mock.patch.object(dev, 'rpc', return_value={'ok': True}):
                self.assertTrue(dev.start_session(headless=True))
            configure.assert_called_once_with()
            self.assertFalse(locked(build_lock))
            self.assertFalse(locked(allocator))
        cmd = popen.call_args[0][0]
        self.assertEqual(cmd[cmd.index('--nvs-dir') + 1], dev.NVS_DIR)

    def test_agent_ready_rejects_non_object_reply(self):
        sock = mock.Mock()
        with mock.patch.object(dev, '_connect', return_value=sock), \
                mock.patch.object(dev, 'rpc', return_value=[]):
            self.assertFalse(dev.agent_ready())
        sock.close.assert_called_once_with()

    def test_launch_keeps_radio_disabled_product_offline(self):
        offline = {'ok': True, 'result': {'network_ready': False}}
        unsupported = {'ok': False, 'error': 'ESP_ERR_NOT_SUPPORTED'}
        failure = {'ok': False, 'error': 'ESP_ERR_INVALID_STATE'}
        for online, replies, expected_states, success in (
                (False, [offline], ['disconnected'], True),
                (True, [unsupported, offline], ['connected', 'disconnected'], True),
                (True, [failure], ['connected'], False),
                (True, [unsupported, failure], ['connected', 'disconnected'], False)):
            with self.subTest(online=online, replies=replies), tempfile.TemporaryDirectory() as tmp, \
                    mock.patch.multiple(dev, OUT_DIR=tmp, LOG_FILE=os.path.join(tmp, 'sim.log'),
                                        PID_FILE=os.path.join(tmp, 'pid'), MUSIC_BACKEND='real',
                                        LAST_NETWORK_ONLINE=True), \
                    mock.patch.object(dev, 'agent_ready', return_value=False), \
                    mock.patch.object(dev.subprocess, 'Popen', return_value=mock.Mock(pid=123)), \
                    mock.patch.object(dev, '_wait_socket', return_value=True), \
                    mock.patch.object(dev, '_connect') as connect, \
                    mock.patch.object(dev, 'rpc', side_effect=replies) as rpc, \
                    mock.patch.object(dev, '_stop_started_process') as stop:
                self.assertIs(dev._launch_session(None, True, online), success)
                self.assertEqual(rpc.call_args_list, [
                    mock.call(connect.return_value, 'sim.set_wifi', {'state': state})
                    for state in expected_states])
                self.assertEqual(stop.called, not success)
                if success:
                    self.assertFalse(dev.LAST_NETWORK_ONLINE)

    def test_wait_socket_stops_when_process_exits(self):
        proc = mock.Mock()
        proc.poll.return_value = 1
        with mock.patch.object(dev, 'agent_ready') as ready:
            self.assertFalse(dev._wait_socket(60, proc))
        ready.assert_not_called()

    def test_wait_socket_ignores_exec_pending_pid_file(self):
        proc = mock.Mock()
        proc.poll.return_value = None
        with mock.patch.object(dev, 'session_pid') as session_pid, \
                mock.patch.object(dev, 'agent_ready', return_value=True):
            self.assertTrue(dev._wait_socket(60, proc))
        session_pid.assert_not_called()

    def test_stop_session_cleans_up_after_rpc_failure(self):
        with mock.patch.object(dev, 'session_pid', return_value=123), \
                mock.patch.object(dev, '_connect', side_effect=RuntimeError('closed')), \
                mock.patch.object(dev, '_terminate_process') as terminate, \
                mock.patch.object(dev, '_clear_pid_file') as clear:
            dev.stop_session()
        terminate.assert_called_once_with(123)
        clear.assert_called_once_with()

    def test_navigation_rejects_malformed_rpc_reply(self):
        sock = mock.Mock()
        with mock.patch.object(dev, '_connect', return_value=sock), \
                mock.patch.object(dev, 'rpc', return_value=[]):
            self.assertFalse(dev._navigate('home'))
        sock.close.assert_called_once_with()

    def test_temporary_session_is_stopped_after_action_exception(self):
        sock = mock.Mock()
        with mock.patch.object(dev, 'running', return_value=False), \
                mock.patch.object(dev, 'start_session', return_value=True), \
                mock.patch.object(dev, 'session_pid', return_value=456), \
                mock.patch.object(dev, '_connect', return_value=sock), \
                mock.patch.object(dev, 'rpc', return_value={'ok': True}), \
                mock.patch.object(dev, '_pid_alive', return_value=True), \
                mock.patch.object(dev, 'stop_session') as stop_session:
            def failing_action(_sock):
                raise RuntimeError('screenshot connection closed')

            self.assertFalse(dev.do_on_session(None, failing_action))
        stop_session.assert_called_once_with()


if __name__ == '__main__':
    unittest.main()
