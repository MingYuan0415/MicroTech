"""Simulator dispatch and reuse tests; no real simulator build is required."""

from __future__ import annotations

import os
import io
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.agent import mt


class SimBuildGateTest(unittest.TestCase):
    def test_run_ci_help_exposes_fast_flags(self):
        result = subprocess.run(
            ["sh", str(ROOT / "sim/ci/run_ci.sh"), "--help"],
            cwd=ROOT,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout)
        for flag in ("--no-build", "--jobs", "--keep-going"):
            self.assertIn(flag, result.stdout)

    def test_run_ci_rejects_unknown_flag(self):
        result = subprocess.run(
            ["sh", str(ROOT / "sim/ci/run_ci.sh"), "--not-a-flag"],
            cwd=ROOT,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )
        self.assertNotEqual(result.returncode, 0, result.stdout)

    def test_run_ci_no_build_rejects_product_mismatch(self):
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            (build / "microtech_sim").touch(mode=0o700)
            (build / "sim_res_fs").mkdir()
            (build / "CMakeCache.txt").write_text("SIM_PRODUCT:STRING=s3_reference\n")
            result = subprocess.run(
                ["sh", str(ROOT / "sim/ci/run_ci.sh"), temp, "--no-build", "--log-dir",
                 str(build / "logs"), "--scenario", "smoke_pages"], cwd=ROOT,
                env={**os.environ, "SIM_PRODUCT": "p4_reference"}, text=True,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        self.assertEqual(result.returncode, 2, result.stdout)
        self.assertIn("configured for", result.stdout)

    def test_explicit_gate_builds_six_configurations(self):
        with tempfile.TemporaryDirectory() as temp, mock.patch.object(mt, 'ROOT', Path(temp)), \
                mock.patch.object(mt, '_require_sim_env'), mock.patch.object(mt, 'LOG_ROOT', Path(temp)):
            def record(spec, *args, **kwargs):
                build = Path(temp) / spec.directory
                build.mkdir(parents=True)
                (build / 'build-context.json').write_text('{}')
                return 0, 0.0
            with mock.patch.object(mt, '_build_sim_configuration', side_effect=record) as build:
                self.assertEqual(mt._build_sim_gate(False, 1)[0], 0)
            self.assertEqual([call.args[0].name for call in build.call_args_list],
                             ['mosaico-fake', 'mosaico-real', 's3-fake', 's3-real', 'p4-fake', 'minimal-fake'])

    def test_scenario_dispatch_builds_once_then_reuses(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            build = root / 'build/sim'
            for directory in ('sim/ci/scenarios', 'sim/tools', 'build/config', 'bin',
                              'build/sim/sim_res_fs', 'build/sim/gen_inc'):
                (root / directory).mkdir(parents=True, exist_ok=True)
            for tool in ('sim/ci/run_ci.sh', 'sim/tools/build_context.py'):
                shutil.copyfile(ROOT / tool, root / tool)
            (root / 'sim/ci/scenarios/fixture.json').write_text('{}')
            (root / 'sim/ci/check_lv_conf.py').touch()
            (root / 'sim/ci/run_scenario.sh').write_text('echo "fixture.json PASS"\n')
            (root / 'build/config/sdkconfig.h').touch()
            (root / 'version.txt').write_text('fixture')
            (build / 'microtech_sim').touch(mode=0o700)
            (build / 'gen_inc/sdkconfig.h').touch()
            (build / 'CMakeCache.txt').write_text('SIM_PRODUCT:STRING=s3_reference\n')
            (build / 'mt_product_profile.h').write_text('#define MT_PRODUCT_NAME "s3_reference"\n'
                                                       '#define MT_PRODUCT_DEVICE_PANEL "1x1"\n')
            cmake = root / 'bin/cmake'
            cmake.write_text('#!/bin/sh\necho "$*" >> "$IDF_PATH/cmake.calls"\n')
            cmake.chmod(0o700)
            env = {'IDF_PATH': temp, 'SIM_PRODUCT': 's3_reference', 'PATH': f"{cmake.parent}:{os.environ['PATH']}"}
            with mock.patch.dict(os.environ, env), mock.patch.object(mt, 'ROOT', root), \
                    mock.patch.object(mt, 'LOG_ROOT', root / 'logs'), mock.patch.object(mt, 'STATS_PATH', root / 'stats'):
                for flags in ([], ['--no-build']):
                    if flags:
                        fixture = root / 'sim/ci/scenarios/fixture.json'
                        product_dir = fixture.parent / 's3_reference'
                        product_dir.mkdir()
                        fixture.rename(product_dir / fixture.name)
                    args = mt.build_parser().parse_args(['sim', '--scenario', 'fixture', *flags])
                    self.assertEqual(mt._cmd_sim(args), 0)
                    calls = (root / 'cmake.calls').read_text().splitlines()
                    self.assertEqual(sum(call.startswith('-S ') for call in calls), 1)
                    self.assertEqual(sum(call.startswith('--build ') for call in calls), 1)

    def test_ui_builds_only_selected_product_and_rejects_invalid_evidence(self):
        with tempfile.TemporaryDirectory() as temp, mock.patch.object(mt, 'ROOT', Path(temp)), \
                mock.patch.object(mt, 'LOG_ROOT', Path(temp)), mock.patch.object(mt, 'STATS_PATH', Path(temp) / 'stats'), \
                mock.patch.object(mt, '_build_sim_gate', side_effect=AssertionError('unexpected matrix')), \
                mock.patch.object(mt, '_build_sim', return_value=(0, [], None, 0)) as build, \
                mock.patch.object(mt.build_context, 'copy_sim_context') as copy, \
                mock.patch.object(mt.importlib.util, 'find_spec', return_value=True):
            binary = Path(temp) / 'build/sim/microtech_sim'
            binary.parent.mkdir(parents=True)
            binary.touch()
            (binary.parent.parent / 'mt_product_profile.h').write_text('#define MT_PRODUCT_NAME "p4_reference"\n')
            for index, report in enumerate([{'checked': 1, 'snapshots': 1, 'failures': [], 'hardware_only': ['wifi']},
                                            {'checked': 2, 'snapshots': 0, 'failures': []},
                                            {'checked': 1, 'snapshots': 2, 'failures': []},
                                            {'checked': 0, 'snapshots': 0, 'failures': []}, [], None, 'invalid']):
                def review(cmd, log, timeout):
                    if report is not None:
                        Path(cmd[cmd.index('--report') + 1]).write_text(
                            '{' if report == 'invalid' else json.dumps(report))
                    log.touch()
                    return 0, 0, 0
                args = mt.build_parser().parse_args(['ui', '--pages', 'settings/wifi'] + (['--no-build'] if index else []))
                with mock.patch.object(mt, '_run', side_effect=review), mock.patch('sys.stdout', new_callable=io.StringIO) as output:
                    self.assertEqual(mt._cmd_ui(args), int(index != 0))
                if isinstance(report, dict) and report['checked'] != report['snapshots']:
                    self.assertIn(f"{report['checked']} states, {report['snapshots']} snapshots", output.getvalue())
                self.assertEqual(copy.call_args.args[1], 'p4_reference')
            self.assertEqual(build.call_count, 1)


if __name__ == "__main__":
    unittest.main()
