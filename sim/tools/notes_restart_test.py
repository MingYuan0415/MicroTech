#!/usr/bin/env python3
"""Verify notes text, to-do and pinned state survive a simulator restart.

Runs the headless simulator twice with the same NVS, SD and SIM_DATA_DIR
directories. The first process creates a Chinese note through the real UI,
converts it to a to-do and pins it; the second process checks the list and
action-sheet state loaded from the same data root.
"""
import argparse
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(TOOLS_DIR))
sys.path.insert(0, TOOLS_DIR)
from run_scenarios import Runner  # noqa: E402

TIMEOUT_S = 30.0


def _free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


def _wait_port(port, proc, log_path):
    deadline = time.monotonic() + TIMEOUT_S
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise RuntimeError('simulator exited during launch: %s' % log_path)
        try:
            with socket.create_connection(('127.0.0.1', port), timeout=0.5):
                return
        except OSError:
            time.sleep(0.1)
    raise RuntimeError('simulator agent did not start on port %d' % port)


def _launch(build, port, data_dir, nvs_dir, sd_dir, shots):
    os.makedirs(shots, exist_ok=True)
    log_path = os.path.join(shots, 'sim.log')
    environment = dict(os.environ)
    environment['SIM_DATA_DIR'] = data_dir
    log = open(log_path, 'ab')
    command = [
        os.path.join(build, 'microtech_sim'),
        '--headless', '--ci', '--setup-complete',
        '--res-dir', os.path.join(build, 'sim_res_fs'),
        '--nvs-dir', nvs_dir,
        '--sd-dir', sd_dir,
        '--out-dir', shots,
        '--agent-port', str(port),
    ]
    proc = subprocess.Popen(command, cwd=ROOT, env=environment,
                            stdout=log, stderr=subprocess.STDOUT)
    try:
        _wait_port(port, proc, log_path)
    except Exception:
        proc.kill()
        proc.wait(timeout=5)
        log.close()
        raise
    return proc, log


def _stop(proc, log, runner):
    try:
        runner.call('sim.exit')
    except Exception:
        pass
    runner.close()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait(timeout=5)
    log.close()


def _texts(runner):
    tree = runner.call('sim.tree', {'include_layers': False})['tree']
    result = []

    def walk(node):
        text = node.get('text')
        flags = node.get('flags') or {}
        if text is not None and flags.get('visible', True):
            result.append(text)
        for child in node.get('children', []) + node.get('overlays', []):
            walk(child)

    walk(tree)
    return result


def _assert_visible(runner, expected, context):
    texts = _texts(runner)
    for text in expected:
        assert any(text in item for item in texts), \
            '%s: missing %r in %r' % (context, text, texts)


def _run(runner, steps):
    for step in steps:
        runner._step(step)


def _create_note_and_flags(build, data_dir, nvs_dir, sd_dir, shots):
    port = _free_port()
    proc, log = _launch(build, port, data_dir, nvs_dir, sd_dir, shots)
    runner = Runner('127.0.0.1', port, shots)
    runner.data_dir = data_dir
    try:
        runner.connect()
        _run(runner, [
            {'cmd': 'navigate', 'app': 'notes', 'page': 'root'},
            {'cmd': 'step', 'ms': 660},
            {'cmd': 'sleep_ms', 'ms': 150},
            {'cmd': 'step', 'ms': 330},
            {'cmd': 'tap_image', 'semantic': '0x5786'},
            {'cmd': 'step', 'ms': 660},
            {'cmd': 'touch_pct', 'action': 'down', 'x_pct': 50, 'y_pct': 40},
            {'cmd': 'step', 'ms': 66},
            {'cmd': 'touch_pct', 'action': 'up', 'x_pct': 50, 'y_pct': 40},
            {'cmd': 'step', 'ms': 660},
            {'cmd': 'tap_text', 'text': '2'},
            {'cmd': 'step', 'ms': 330},
            {'cmd': 'tap_text', 'text': '\uf8a2', 'include_header': True},
            {'cmd': 'step', 'ms': 990},
            {'cmd': 'sleep_ms', 'ms': 150},
            {'cmd': 'step', 'ms': 330},
            {'cmd': 'tap_text', 'text': '\uf00c'},
            {'cmd': 'step', 'ms': 330},
            {'cmd': 'drag', 'x0': 2, 'y0': 240, 'x1': 180, 'y1': 240,
             'steps': 8, 'hold_steps': 1, 'settle_ms': 660},
            {'cmd': 'step', 'ms': 660},
            {'cmd': 'step', 'ms': 1320},
            {'cmd': 'tap_image', 'semantic': '0x5790', 'index': 0},
            {'cmd': 'step', 'ms': 330},
            {'cmd': 'tap_text', 'text': '设为待办'},
            {'cmd': 'step', 'ms': 660},
            {'cmd': 'sleep_ms', 'ms': 150},
            {'cmd': 'step', 'ms': 330},
            {'cmd': 'tap_image', 'semantic': '0x5790', 'index': 0},
            {'cmd': 'step', 'ms': 330},
            {'cmd': 'tap_text', 'text': '置顶'},
            {'cmd': 'step', 'ms': 660},
            {'cmd': 'sleep_ms', 'ms': 150},
            {'cmd': 'step', 'ms': 330},
        ])
        _assert_visible(runner, ['1 条', '啊'], 'first session')
        assert os.path.isfile(os.path.join(data_dir, 'apps', 'notes',
                                           '00000001'))
    finally:
        _stop(proc, log, runner)


def _verify_after_restart(build, data_dir, nvs_dir, sd_dir, shots):
    port = _free_port()
    proc, log = _launch(build, port, data_dir, nvs_dir, sd_dir, shots)
    runner = Runner('127.0.0.1', port, shots)
    runner.data_dir = data_dir
    try:
        runner.connect()
        _run(runner, [
            {'cmd': 'navigate', 'app': 'notes', 'page': 'root'},
            {'cmd': 'step', 'ms': 660},
            {'cmd': 'sleep_ms', 'ms': 150},
            {'cmd': 'step', 'ms': 330},
        ])
        _assert_visible(runner, ['1 条', '啊'], 'after restart')
        _run(runner, [
            {'cmd': 'tap_image', 'semantic': '0x5790', 'index': 0},
            {'cmd': 'step', 'ms': 330},
        ])
        _assert_visible(runner, ['取消置顶', '转为笔记'], 'persisted flags')
    finally:
        _stop(proc, log, runner)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--build', default='build/sim',
                        help='simulator build directory')
    parser.add_argument('--keep', action='store_true',
                        help='keep the temporary NVS, SD and data directories')
    args = parser.parse_args()
    build = os.path.abspath(args.build)
    if not os.path.isfile(os.path.join(build, 'microtech_sim')):
        parser.error('missing simulator binary under %s' % build)
    root = tempfile.mkdtemp(prefix='mt-notes-restart-')
    try:
        data_dir = os.path.join(root, 'data')
        nvs_dir = os.path.join(root, 'nvs')
        sd_dir = os.path.join(root, 'sd')
        os.makedirs(data_dir, exist_ok=True)
        _create_note_and_flags(build, data_dir, nvs_dir, sd_dir,
                               os.path.join(root, 'shots1'))
        _verify_after_restart(build, data_dir, nvs_dir, sd_dir,
                              os.path.join(root, 'shots2'))
    finally:
        if args.keep:
            print('kept:', root)
        else:
            shutil.rmtree(root, ignore_errors=True)
    print('notes restart persistence passed')


if __name__ == '__main__':
    main()
