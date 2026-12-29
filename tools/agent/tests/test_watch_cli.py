"""Offline regression tests for watch-related device CLI commands."""

from __future__ import annotations

import hashlib
import io
import json
import os
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve()
sys.path.insert(0, str(HERE.parents[1]))
sys.path.insert(0, str(HERE.parents[3]))

import mt  # noqa: E402
from tools.agent import watch_images, watch_store as ws  # noqa: E402


class WatchCliTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        patches = [
            mock.patch.dict(os.environ, {'MT_DEVICE_ROOT': str(self.root / 'dev')}),
            mock.patch.object(mt, 'LOG_ROOT', self.root / 'logs'),
            mock.patch.object(mt, 'STATS_PATH', self.root / 'stats.json'),
        ]
        for patcher in patches:
            patcher.start()
            self.addCleanup(patcher.stop)

        self.device = ws.base() / 'aabbccddeeff'
        rec = ws.Recorder(self.device, ws.owner())
        ws.write_json(self.device / 'state.json', {
            'running': False, 'owner': ws.owner(),
            'initial': '/dev/fake', 'port': '/dev/fake',
        })
        elf = self.root / 'firmware.elf'
        elf_bytes = b'\x7fELF-fake-microtech'
        elf.write_bytes(elf_bytes)
        self.elf_bytes = elf_bytes
        self.sha = hashlib.sha256(elf_bytes).hexdigest()
        self.image = watch_images.archive(self.device, elf, self.sha,
                                          {'target': 'esp32s31', 'elf_sha256': self.sha})
        rec.feed(f'boot id=0123456789abcdef reason=PANIC version=v1 elf={self.sha[:9]} partition=factory\n'.encode())
        rec.feed(f'stored coredump bytes=8 elf={self.sha[:9]} task=test pc=0x40000000\n'.encode())
        rec.close()
        self.folder = self.device / 'incidents' / '1'
        self.raw = self.folder / 'dump.raw'
        self.raw.write_bytes(b'\x08\0\0\0test')

    def run_cli(self, argv):
        args = mt.build_parser().parse_args(['device', *argv])
        out = io.StringIO()
        with redirect_stdout(out):
            rc = args.func(args)
        return rc, out.getvalue()

    def test_crash_offline_uses_saved_raw_and_archive(self):
        core = self.root / 'saved.core'
        seen = {}

        def decode(raw, elf, log, timeout, core_path):
            seen.update(raw=Path(raw), elf=Path(elf), log=Path(log))
            Path(log).write_text('decoded', encoding='utf-8')
            if core_path is not None:
                Path(core_path).write_bytes(b'decoded-core')
            return 0

        with mock.patch.dict(os.environ, {'CODEX_THREAD_ID': 'another-terminal'}), \
             mock.patch.object(mt.mosaico, 'probe', side_effect=AssertionError('probe')), \
             mock.patch.object(mt, '_device_build_meta', side_effect=AssertionError('build')), \
             mock.patch.object(mt, '_device_port', side_effect=AssertionError('port')), \
             mock.patch.object(mt, '_decode_mosaico', side_effect=decode) as decoder:
            rc, _ = self.run_cli(['crash', '--incident', '1', '--port', '/dev/fake',
                                  '--save-core', str(core)])
        self.assertEqual(rc, 0)
        self.assertEqual(decoder.call_count, 1)
        self.assertEqual(seen['raw'], self.raw)
        self.assertEqual(seen['elf'], self.image / 'microtech.elf')
        self.assertEqual(seen['elf'].read_bytes(), self.elf_bytes)
        self.assertEqual(core.read_bytes(), b'decoded-core')

    def test_crash_offline_rejects_missing_raw_or_bad_elf(self):
        with self.assertRaises(mt.UsageError):
            self.run_cli(['crash', '--incident', '1', '--save-core', str(self.raw)])
        self.assertEqual(self.raw.read_bytes(), b'\x08\0\0\0test')
        self.raw.unlink()
        with self.assertRaises(mt.UsageError):
            self.run_cli(['crash', '--incident', '1'])

        archived = self.image / 'microtech.elf'
        self.raw.write_bytes(b'\x08\0\0\0test')
        archived.write_bytes(b'corrupt')
        with self.assertRaises(mt.UsageError):
            self.run_cli(['crash', '--incident', '1'])
        archived.unlink()
        with self.assertRaises(mt.UsageError):
            self.run_cli(['crash', '--incident', '1'])

    def test_events_list_ack_and_wait_validation(self):
        rc, out = self.run_cli(['events', '--json'])
        self.assertEqual(rc, 0)
        self.assertEqual([e['id'] for e in json.loads(out)], [1])
        rc, out = self.run_cli(['events', '--ack', '1', '--json'])
        self.assertEqual(rc, 0)
        self.assertEqual(json.loads(out), {'ack': 1})
        self.assertTrue(self.raw.exists())
        _, out = self.run_cli(['events', '--json'])
        self.assertEqual(json.loads(out), [])
        with self.assertRaises(mt.UsageError):
            self.run_cli(['events', '--ack', '1', '--json'])
        with self.assertRaises(mt.UsageError):
            self.run_cli(['events', '--wait', '0'])
        with mock.patch.object(mt.time, 'monotonic', side_effect=[1.0, 3.0]):
            rc, out = self.run_cli(['events', '--wait', '1', '--json'])
        self.assertEqual((rc, json.loads(out)), (124, []))

    def test_stopped_watch_json_and_text_fallback(self):
        for flag in ([], ['--json']):
            out = io.StringIO()
            err = io.StringIO()
            with mock.patch.object(sys, 'argv', ['mt.py', 'device', 'watch', 'status', *flag]), \
                    redirect_stdout(out), redirect_stderr(err):
                self.assertEqual(mt.main(), 0)
            if flag:
                self.assertEqual(json.loads(out.getvalue()), {'running': False, 'pending': 1})
                self.assertEqual(err.getvalue(), '')
            else:
                self.assertIn('[DEVICE ALERT #1]', err.getvalue())
        self.assertEqual(json.loads(self.run_cli(['watch', 'stop', '--json'])[1]), {'running': False})

    def test_logs_replay_and_argument_validation(self):
        with mock.patch.object(mt, '_device_port', side_effect=AssertionError('port')):
            rc, out = self.run_cli(['logs', '--since', '5m', '--grep', 'boot id='])
        self.assertEqual(rc, 0)
        self.assertIn('boot id=', out)
        with self.assertRaises(mt.UsageError):
            self.run_cli(['logs', '--since', '5m', '--follow'])
        with self.assertRaises(mt.UsageError):
            self.run_cli(['logs', '--since', 'not-a-duration'])
        with self.assertRaises(mt.UsageError):
            self.run_cli(['logs', '--since', '5m', '--reset'])

    def test_replay_summary_streams_and_limits_grep_matches(self):
        log = self.root / 'large.log'
        log.write_bytes(b'important\n' * 5000 + b'\xfffinal\n')
        with mock.patch.object(Path, 'read_text', side_effect=AssertionError('whole file')):
            rc, lines = mt._watch_log_summary(log, 0, re.compile('important'))
            self.assertEqual(rc, 0)
            self.assertLessEqual(len(lines), mt.SUMMARY_MAX_LINES + 2)
            rc, lines = mt._watch_log_summary(log, 0, None)
            self.assertIn('final', lines[-1])
