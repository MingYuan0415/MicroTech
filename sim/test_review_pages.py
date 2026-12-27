"""Regressions for false-success cases in simulator review tooling."""
import contextlib
import hashlib
import importlib.util
import io
import json
import os
import socket
import sys
import tempfile
from pathlib import Path
import unittest
from unittest.mock import Mock, patch

from PIL import Image

SPEC = importlib.util.spec_from_file_location(
    'review_pages', Path(__file__).parent / 'tools/review_pages.py')
review = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(review)

BOX_Y, BOX_H, VH = 64, 384, 448
CHROME = (0, 0, 200)
EDGE = (9, 9, 9)
MODAL_EDGE = 8


def _content_color(row):
    return (row % 256, row // 256, 7)


class FakePageRunner:
    """Agent whose frames encode which page-content row each panel row shows.

    Row `y` of the panel carries the colour of content row
    `offset + y - BOX_Y`, and rows above the scroller carry CHROME. A stitched
    canvas is then checkable row by row without any simulator.
    """

    def __init__(self, travel, stuck=False, initial_offset=0, advance=None,
                 modal=False):
        self.travel = travel
        self.stuck = stuck
        self.offset = initial_offset
        self.advance = advance
        self.modal = modal
        self.box_y = 8 if modal else BOX_Y
        self.box_h = 392 if modal else BOX_H
        self.press_y = None
        self.frames = 0
        self.dir = tempfile.TemporaryDirectory()

    def _frame(self):
        image = Image.new('RGB', (368, VH), CHROME)
        pixels = image.load()
        for y in range(self.box_y, self.box_y + self.box_h):
            color = _content_color(self.offset + y - self.box_y)
            for x in range(4):
                pixels[x, y] = color
        if self.modal:
            # A real panel paints rounded top/bottom edges inside the frame.
            for y in list(range(self.box_y, self.box_y + MODAL_EDGE)) + \
                    list(range(self.box_y + self.box_h - MODAL_EDGE,
                               self.box_y + self.box_h)):
                for x in range(4):
                    pixels[x, y] = EDGE
        path = os.path.join(self.dir.name, 'f%d.png' % self.frames)
        self.frames += 1
        image.save(path)
        return path

    def call(self, method, params=None):
        if method == 'sim.tree':
            panel = {
                'type': 'lv_obj',
                'coords': {'x': 0, 'y': self.box_y, 'w': 368,
                           'h': self.box_h},
                'flags': {'scrollable': True, 'hidden': False},
                'scroll': {'dir': 12, 'top': self.offset,
                           'bottom': max(0, self.travel - self.offset),
                           'y': self.offset}}
            if not self.modal:
                return {'tree': panel}
            return {'tree': {
                'type': 'lv_obj',
                'coords': {'x': 0, 'y': 0, 'w': 368, 'h': VH},
                'flags': {'floating': True, 'clickable': True,
                          'hidden': False},
                'children': [panel]}}
        if method == 'sim.screenshot':
            return {'path': self._frame()}
        if method == 'sim.wait_idle':
            return {'idle': True}
        if method == 'sim.step':
            return {}
        if method == 'sim.touch':
            action = (params or {}).get('action')
            if action == 'down':
                self.press_y = params['y']
            elif action == 'up' and not self.stuck:
                step = (self.advance if self.advance is not None
                        else self.press_y - params['y'])
                # The content follows the finger, clamped like scroll_by_bounded.
                self.offset = max(0, min(self.travel, self.offset + step))
            return {}
        raise AssertionError(method)



class ReviewPagesTest(unittest.TestCase):
    def test_filter_states_preserves_order(self):
        states = [
            {'name': 'first'},
            {'name': 'second'},
            {'name': 'third'},
        ]
        spec = {'pages': [{'app': 'demo', 'states': states}]}
        selected = review._selected_pages(spec, None, ['third', 'first'])[0]['states']
        self.assertEqual([state['name'] for state in selected],
                         ['first', 'third'])

    def test_filter_states_empty_returns_all(self):
        states = [{'name': 'first'}, {'name': 'second'}]
        spec = {'pages': [{'app': 'demo', 'states': states}]}
        self.assertEqual(review._selected_pages(spec, None)[0]['states'], states)

    def test_filter_states_rejects_unknown(self):
        with self.assertRaisesRegex(ValueError, 'unknown states: missing'):
            review._selected_pages({'pages': [{'app': 'demo', 'states': [{'name': 'first'}]}]}, None, ['missing'])

    def test_default_port_allocator_returns_bindable_loopback_port(self):
        port = review._allocate_port()
        self.addCleanup(review._release_port_allocator)
        with socket.socket() as sock:
            sock.bind(('127.0.0.1', port))

    def test_launch_sim_keeps_storage_in_the_session_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / 'build'
            work = Path(tmp) / 'work'
            stale = work / 'review_nvs' / 'value'
            sentinel = build / 'review_nvs' / 'keep'
            for path in (stale, sentinel):
                path.parent.mkdir(parents=True)
                path.touch()
            with patch.object(review.subprocess, 'Popen') as popen, \
                    patch.object(review, '_port_open', return_value=True):
                popen.return_value.poll.return_value = None
                review._launch_sim(str(build), 5002, str(work), Path(tmp) / 'sim.log')
            argv = popen.call_args[0][0]
            self.assertEqual(argv[argv.index('--nvs-dir') + 1], str(stale.parent))
            self.assertEqual(argv[argv.index('--sd-dir') + 1], str(work / 'sd'))
            self.assertEqual(popen.call_args.kwargs['env']['SIM_DATA_DIR'], str(work / 'review_data'))
            self.assertFalse(stale.exists())
            self.assertTrue(sentinel.exists())

    def _fake_page(self, travel, **kwargs):
        runner = FakePageRunner(travel, **kwargs)
        self.addCleanup(runner.dir.cleanup)
        return runner

    def test_build_context_requires_matching_artifact_hash(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / 'build'
            build.mkdir()
            artifact = build / 'microtech_sim'
            artifact.write_bytes(b'binary')
            shots = Path(tmp) / 'shots'
            shots.mkdir()
            context = {
                'kind': 'sim', 'schema': 2,
                'artifact': str(artifact),
                'artifact_sha256': hashlib.sha256(b'binary').hexdigest(),
            }
            (shots / 'build-context.json').write_text(
                json.dumps(context), encoding='utf-8')
            self.assertEqual(review._load_build_context(str(shots), str(build)),
                             context)
            context['artifact_sha256'] = '0' * 64
            (shots / 'build-context.json').write_text(
                json.dumps(context), encoding='utf-8')
            self.assertIsNone(review._load_build_context(str(shots),
                                                          str(build)))

    def test_build_context_can_come_from_build_dir(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / 'build'
            build.mkdir()
            artifact = build / 'microtech_sim'
            artifact.write_bytes(b'binary')
            now = hashlib.sha256(b'binary').hexdigest()
            context = {'kind': 'sim', 'schema': 2, 'artifact': str(artifact), 'artifact_sha256': now}
            (build / 'build-context.json').write_text(
                json.dumps(context), encoding='utf-8')
            self.assertEqual(
                review._load_build_context(str(Path(tmp) / 'shots'),
                                           str(build)),
                context)
            (build / 'build-context.json').write_text(json.dumps(dict(context, schema=1)))
            self.assertIsNone(review._load_build_context(str(Path(tmp) / 'shots'), str(build)))

    def test_build_context_explicit_path_overrides_shots(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / 'build'
            build.mkdir()
            artifact = build / 'microtech_sim'
            artifact.write_bytes(b'binary')
            context = {
                'kind': 'sim', 'schema': 2,
                'artifact': str(artifact),
                'artifact_sha256': hashlib.sha256(b'binary').hexdigest(),
            }
            explicit = Path(tmp) / 'explicit.json'
            explicit.write_text(json.dumps(context), encoding='utf-8')
            self.assertEqual(
                review._load_build_context(str(Path(tmp) / 'shots'),
                                           str(build), str(explicit)),
                context)

    def test_explicit_context_can_describe_another_build(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / 'review-build'
            build.mkdir()
            (build / 'microtech_sim').write_bytes(b'review-binary')
            other = Path(tmp) / 'other-build'
            other.mkdir()
            artifact = other / 'microtech_sim'
            artifact.write_bytes(b'other-binary')
            context = {
                'kind': 'sim', 'schema': 2,
                'artifact': str(artifact),
                'artifact_sha256': hashlib.sha256(b'other-binary').hexdigest(),
            }
            explicit = Path(tmp) / 'explicit.json'
            explicit.write_text(json.dumps(context), encoding='utf-8')
            self.assertEqual(
                review._load_build_context(str(Path(tmp) / 'shots'),
                                           str(build), str(explicit)),
                context)

    def test_context_ci_error_requires_ci_driver(self):
        self.assertIsNone(review._context_ci_error({'ci': True}))
        self.assertIn('--ci', review._context_ci_error({'ci': False}))
        self.assertIn('--ci', review._context_ci_error({}))

    def test_context_process_error_checks_live_binary(self):
        process_path = '/proc/%d/exe' % os.getpid()
        if not os.path.exists(process_path):
            self.skipTest('procfs is unavailable')
        digest = review._sha256_file(process_path)
        self.assertIsNone(review._context_process_error(
            {'artifact_sha256': digest}, {'pid': os.getpid()}))
        self.assertIn('binary mismatch', review._context_process_error(
            {'artifact_sha256': '0' * 64}, {'pid': os.getpid()}))

    def test_context_process_error_fails_closed_when_binary_is_unreadable(self):
        with patch.object(review.os.path, 'exists', return_value=True), \
                patch.object(review, '_sha256_file',
                             side_effect=OSError('permission denied')):
            error = review._context_process_error(
                {'artifact_sha256': '0' * 64}, {'pid': 123})
        self.assertIn('cannot read simulator binary', error)

    def test_build_context_can_be_derived_from_build(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / 'build'
            build.mkdir()
            artifact = build / 'microtech_sim'
            artifact.write_bytes(b'binary')
            (build / 'mt_product_profile.h').write_text(
                '#define MT_PRODUCT_NAME "s3_reference"\n'
                '#define MT_PRODUCT_DEVICE_PLATFORM "esp32s3"\n'
                '#define MT_PRODUCT_DEVICE_PANEL "368x448"\n',
                encoding='utf-8')
            config = build / 'gen_inc'
            config.mkdir()
            (config / 'sdkconfig.h').write_text(
                '#define CONFIG_IDF_TARGET "esp32s3"\n', encoding='utf-8')
            context = review._runtime_identity(build)
            self.assertEqual(context['product'], 's3_reference')
            self.assertEqual(context['target'], 'esp32s3')
            self.assertEqual(context['panel'], {'width': 368, 'height': 448})
            self.assertFalse((build / 'build-context.json').exists())
            self.assertEqual(context['kind'], 'runtime')
            self.assertNotIn('git_head', context)
            self.assertEqual(context['artifact_sha256'],
                             hashlib.sha256(b'binary').hexdigest())

    def test_context_ping_checks_product_target_and_panel(self):
        context = {'product': 's3_reference', 'target': 'esp32s3',
                   'panel': {'width': 368, 'height': 448}}
        ping = {'product': 's3_reference', 'target': 'esp32-s3',
                'panel': {'width': 368, 'height': 448}}
        self.assertIsNone(review._context_ping_error(context, ping))
        self.assertIsNone(review._context_ping_error(
            dict(context, config_target='esp32p4'), dict(ping, config_target='esp32p4')))
        self.assertIn('config_target mismatch', review._context_ping_error(
            dict(context, config_target='esp32p4'), dict(ping, config_target='esp32s3')))
        self.assertIn('product', review._context_ping_error(
            context, dict(ping, product='p4_reference')))
        self.assertIn('target', review._context_ping_error(
            context, dict(ping, target='esp32p4')))
        self.assertIn('panel', review._context_ping_error(
            context, dict(ping, panel={'width': 320, 'height': 480})))

    def test_viewport_comes_from_ping(self):
        self.assertEqual(
            review._viewport_from_ping({'width': 320, 'height': 480}),
            (320, 480),
        )
        with self.assertRaises(RuntimeError):
            review._viewport_from_ping({'width': 320})
        with self.assertRaises(RuntimeError):
            review._viewport_from_ping({'width': 0, 'height': 480})

    def test_missing_live_config_target_requires_independent_identity(self):
        ping = {'product': 'p4_reference', 'target': 'esp32p4',
                'panel': {'width': 320, 'height': 480}}
        context = dict(ping, config_target='esp32s3', artifact_sha256='abc')
        self.assertIsNone(review._context_ping_error(dict(ping), ping))
        self.assertIn('no config_target', review._context_ping_error(context, ping))
        live = dict(ping, pid=123)
        with patch.object(review.os.path, 'exists', return_value=False):
            self.assertIn('no config_target', review._context_ping_error(context, live))
        with patch.object(review.os.path, 'exists', return_value=True), \
                patch.object(review, '_sha256_file', return_value='abc'):
            self.assertIsNone(review._context_ping_error(context, live))
            self.assertIn('binary mismatch', review._context_ping_error(
                dict(context, artifact_sha256='def'), live))
            self.assertIn('config_target mismatch', review._context_ping_error(
                context, dict(live, config_target='esp32p4')))

    def test_product_overrides_skip_pages_and_adjust_expectations(self):
        spec = {
            'pages': [
                {'app': 'level', 'page': 'root', 'states': [{'name': 'root'}]},
                {
                    'app': 'menu',
                    'page': 'root',
                    'states': [{'name': 'index', 'expect_visible': ['水平仪']}],
                },
            ],
            'product_overrides': {
                'p4_reference': {
                    'skip_pages': ['level/root'],
                    'states': {
                        'menu/root/index': {
                            'expect_visible_remove': ['水平仪'],
                        },
                    },
                },
            },
        }
        result = review._apply_product_overrides(spec, 'p4_reference')
        self.assertEqual(len(result['pages']), 1)
        self.assertEqual(result['pages'][0]['app'], 'menu')
        self.assertEqual(result['pages'][0]['states'][0]['expect_visible'], [])

    def test_new_product_profile_skips_unselected_apps(self):
        spec = {
            'pages': [
                {'app': 'camera', 'page': 'root', 'states': [{'name': 'idle'}]},
                {'app': 'home', 'page': 'root', 'states': [{'name': 'idle'}]},
                {'app': 'some_app', 'page': 'root', 'states': [{'name': 'idle'}]},
            ],
        }
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / 'build'
            build.mkdir()
            (build / 'mt_product_profile.h').write_text(
                '#define MT_PRODUCT_NAME "extra"\n'
                '#define MT_PRODUCT_HAS_HOME_APP 1\n'
                '#define MT_PRODUCT_HAS_SOME_APP_APP 1\n',
                encoding='utf-8')
            product, apps = review._build_profile(str(build))
            self.assertEqual((product, apps), ('extra', {'home', 'some_app'}))
            self.assertEqual(review._build_profile(str(build / 'missing')),
                             ('', None))
        result = review._apply_product_overrides(spec, product, apps)
        self.assertEqual([page['app'] for page in result['pages']],
                         ['home', 'some_app'])
        with self.assertRaises(ValueError):
            review._selected_pages(result, 'camera/root')

    def test_selection_must_include_executable_states(self):
        spec = {'pages': [{'app': 'settings', 'page': 'wifi',
                           'states': [{'name': 'idle'}]}]}
        self.assertEqual(len(review._selected_pages(spec, 'settings/wifi')), 1)
        spec['pages'][0]['states'].append({'name': 'connected', 'hardware_only': True})
        with self.assertRaisesRegex(ValueError, 'hardware required.*settings/wifi/connected'):
            review._selected_pages(spec, 'settings/wifi', ['connected'])
        states = review._selected_pages(spec, 'settings/wifi', ['connected', 'idle'])[0]['states']
        self.assertEqual([state['name'] for state in states], ['idle', 'connected'])
        with self.assertRaises(ValueError):
            review._selected_pages(spec, 'settings/wiif')
        spec['pages'][0]['states'][0]['hardware_only'] = True
        with self.assertRaises(ValueError):
            review._selected_pages(spec, None)

    def test_busy_port_is_never_silently_reused(self):
        """A second run must not attach to a sim another run is driving.

        Attaching skips per-page isolation and the fixture seed, so captures
        describe whatever the other session navigated to and the failures move
        between runs. Explicit --no-launch stays the one way to drive an
        external session.
        """
        self.assertTrue(review._session_ownership(False, False, 5002))
        self.assertFalse(review._session_ownership(True, False, 5002))
        self.assertFalse(review._session_ownership(True, True, 5002))
        with self.assertRaises(ValueError) as caught:
            review._session_ownership(False, True, 5002)
        self.assertIn('5002', str(caught.exception))
        self.assertIn('--no-launch', str(caught.exception))

    def _assert_cli_rejected(self, argv):
        stderr = io.StringIO()
        with patch.object(sys, 'argv', ['review_pages.py'] + argv), \
                contextlib.redirect_stderr(stderr), \
                self.assertRaises(SystemExit) as caught:
            review.main()
        self.assertEqual(caught.exception.code, 2)
        self.assertTrue(stderr.getvalue().strip())

    def test_jobs_cli_rejects_out_of_range(self):
        for jobs in ('0', '9'):
            with self.subTest(jobs=jobs):
                self._assert_cli_rejected(['--jobs', jobs])

    def test_jobs_cli_rejects_single_session_options(self):
        for extra in (['--port', '5002'], ['--no-launch'], ['--keep-sim'],
                      ['--data-dir', 'review-data']):
            with self.subTest(extra=extra):
                self._assert_cli_rejected(['--jobs', '2'] + extra)

    def _report(self, **overrides):
        report = {
            'checked': 2,
            'snapshots': 2,
            'hardware_only': [],
            'failures': [],
            'viewport': {'w': 368, 'h': 448},
            'build_context': {'kind': 'sim', 'schema': 2,
                              'artifact_sha256': 'a' * 64},
            'build_context_error': None,
        }
        report.update(overrides)
        return report

    def test_merge_reviews_sums_counts_and_concatenates_lists_in_order(self):
        reports = [
            self._report(checked=2, snapshots=1,
                         hardware_only=['menu/root/connected'],
                         failures=['first']),
            self._report(checked=1, snapshots=1,
                         hardware_only=['wifi/idle'],
                         failures=['second', 'third']),
        ]
        merged = review._merge_reviews(reports)
        self.assertEqual(merged['checked'], 3)
        self.assertEqual(merged['snapshots'], 2)
        self.assertEqual(merged['hardware_only'],
                         ['menu/root/connected', 'wifi/idle'])
        self.assertEqual(merged['failures'], ['first', 'second', 'third'])

    def test_merge_reviews_rejects_inconsistent_viewport(self):
        reports = [
            self._report(),
            self._report(viewport={'w': 320, 'h': 480}),
        ]
        with self.assertRaises(ValueError):
            review._merge_reviews(reports)

    def test_page_boot_failure_keeps_log_and_other_workers_evidence(self):
        def fail(args, spec, log):
            log.write_text('boot failed')
            raise RuntimeError('sim exited')

        with tempfile.TemporaryDirectory() as shots, \
                patch.object(review, '_review_session', side_effect=fail):
            failed = review._review_page(Mock(shots=shots), {'app': 'home'})
            self.assertEqual((Path(shots) / 'home__root.log').read_text(), 'boot failed')
        merged = review._merge_reviews([failed, self._report()])
        self.assertIn('home__root: driver error: sim exited', merged['failures'])
        self.assertEqual(merged['checked'], 2)
        self.assertEqual(merged['viewport'], {'w': 368, 'h': 448})

    def test_merge_reviews_rejects_inconsistent_build_context(self):
        reports = [
            self._report(),
            self._report(build_context={'kind': 'sim', 'schema': 2,
                                        'artifact_sha256': 'b' * 64}),
        ]
        with self.assertRaises(ValueError):
            review._merge_reviews(reports)

    def test_wait_idle_checks_payload(self):
        runner = Mock()
        runner.call.return_value = {'idle': False}
        with self.assertRaises(RuntimeError):
            review._wait_idle(runner)
        runner.call.return_value = {'idle': True}
        review._wait_idle(runner)

    def test_forbidden_text_detects_false_success_and_stale_rows(self):
        label = self._label('已删除', ['已删除'])
        state = {'expect_absent': ['已删除', '旧目录文件']}
        self.assertEqual(review._lint(label, {}, state, 368, 448),
                         ["unexpected text '已删除'"])
        label = self._label('删除失败', ['删除失败'])
        self.assertEqual(review._lint(label, {}, state, 368, 448), [])

    def test_scroll_requires_direction_and_sufficient_travel(self):
        button = {'type': 'lv_button', 'coords': {'x': 10, 'y': -40, 'w': 60, 'h': 30}}
        owner = {'coords': {'x': 0, 'y': 0, 'w': 368, 'h': 448},
                 'flags': {'scrollable': True}, 'children': [button]}
        self.assertTrue(review._lint(owner, {}, {}, 368, 448))
        button['coords']['y'] = 480
        owner['scroll'] = {'dir': 12, 'bottom': 100}
        self.assertFalse(review._lint(owner, {}, {}, 368, 448))
        button['coords']['x'] = 380
        self.assertTrue(review._lint(owner, {}, {}, 368, 448))
        button['coords']['x'] = 10
        owner['scroll']['bottom'] = 10
        self.assertTrue(review._lint(owner, {}, {}, 368, 448))
        owner['scroll'] = {'dir': 3, 'bottom': 100}
        self.assertTrue(review._lint(owner, {}, {}, 368, 448))
        owner['flags']['hidden'] = True
        self.assertFalse(review._lint(owner, {}, {}, 368, 448))

    def test_folded_in_content_is_still_linted(self):
        """`flags.visible` is false below the fold; the lint must not skip it."""
        label = {'type': 'lv_label',
                 'coords': {'x': 12, 'y': 420, 'w': 300, 'h': 60},
                 'flags': {'visible': False},
                 'styles': {'line_height': 24}, 'content_h': 60,
                 'lines': [{'text': '恢复出厂', 'w': 200},
                           {'text': '设置', 'w': 48}],
                 'lines_complete': True, 'text': '恢复出厂设置'}
        tree = {'type': 'lv_obj', 'coords': {'x': 0, 'y': 64, 'w': 368, 'h': 384},
                'flags': {'scrollable': True, 'visible': True},
                'scroll': {'dir': 12, 'bottom': 226, 'y': 0},
                'children': [label]}
        self.assertEqual(review._visible_labels(tree), [label])
        violations = review._lint(tree, {}, {'single_line': ['恢复出厂设置']},
                                  368, 448)
        self.assertTrue(any('wrapped single-line' in v for v in violations))

    def test_scroll_owner_prefers_page_over_nested_list(self):
        page = {'type': 'lv_obj', 'coords': {'x': 0, 'y': 64, 'w': 368, 'h': 384},
                'flags': {'scrollable': True},
                'scroll': {'dir': 12, 'bottom': 474, 'y': 0}}
        nested = {'type': 'lv_obj', 'coords': {'x': 18, 'y': 74, 'w': 332, 'h': 259},
                  'flags': {'scrollable': True},
                  'scroll': {'dir': 12, 'bottom': 245, 'y': 0}}
        page['children'] = [nested]
        owner = review._scroll_owner(page, 368, 448)
        self.assertEqual(owner[0]['w'], 368)
        self.assertEqual(owner[1], 0)
        self.assertEqual(owner[2], 474)

    def test_stitched_canvas_maps_every_row_to_its_page_content(self):
        """Pins the row mapping: canvas row R shows content row R - box.y, and
        the rows above the scroller keep the first frame's chrome."""
        for travel in (72, 226, 527):
            with self.subTest(travel=travel):
                runner = self._fake_page(travel)
                path, note = review._capture_full_page(runner, 'page', 368, VH)
                with Image.open(path) as handle:
                    image = handle.convert('RGB')
                self.assertEqual(image.size, (368, VH + travel))
                self.assertIn('page content %d px' % (BOX_H + travel), note)
                pixels = image.load()
                for y in range(BOX_Y):
                    self.assertEqual(pixels[0, y], CHROME,
                                     'row %d lost the page chrome' % y)
                for row in range(BOX_H + travel):
                    self.assertEqual(
                        pixels[0, BOX_Y + row], _content_color(row),
                        'canvas row %d must show content row %d'
                        % (BOX_Y + row, row))

    def test_very_long_page_is_stitched_beyond_old_stripe_cap(self):
        """The dynamic stripe budget must not truncate a long page at 40."""
        runner = self._fake_page(5000)
        path, note = review._capture_full_page(runner, 'page', 368, VH)
        with Image.open(path) as handle:
            self.assertEqual(handle.size, (368, VH + 5000))
        self.assertIn('page content 5384 px', note)

    def test_tail_shorter_than_one_scroll_step_stays_a_single_frame(self):
        """A tail below LVGL's drag limit is unreachable, so the faithful
        artifact is the plain frame, not a composite with a missing strip."""
        runner = self._fake_page(review.MIN_REACHABLE_TRAVEL)
        path, note = review._capture_full_page(runner, 'page', 368, VH)
        with Image.open(path) as handle:
            self.assertEqual(handle.size, (368, VH))
        self.assertIsNone(note)

    def test_modal_scrim_without_scrollable_content_stays_one_frame(self):
        """A true fixed modal has no page to stitch and remains one frame."""
        runner = self._fake_page(0, stuck=True)
        original_call = runner.call

        def modal_call(method, params=None):
            result = original_call(method, params)
            if method == 'sim.tree':
                result['tree']['children'] = [{
                    'coords': {'x': 0, 'y': 0, 'w': 368, 'h': VH},
                    'flags': {'floating': True, 'clickable': True}}]
            return result

        runner.call = modal_call
        path, note = review._capture_full_page(runner, 'modal', 368, VH)
        with Image.open(path) as image:
            self.assertEqual(image.size, (368, VH))
        self.assertIn('modal', note)

    def test_inset_modal_page_is_stitched_inside_its_surface(self):
        """The control-center panel is inset yet owns a page taller than itself.

        The screenshot must include the complete page instead of taking only the
        visible viewport. Rows above the panel are screen chrome; the panel's
        content expands in place; rows below it remain lower screen chrome.
        """
        runner = self._fake_page(296, modal=True)
        path, note = review._capture_full_page(runner, 'modal', 368, VH)
        with Image.open(path) as image:
            image = image.convert('RGB')
        panel_bottom = runner.box_y + runner.box_h
        lower_chrome = VH - panel_bottom
        self.assertEqual(image.size, (368, VH + 296))
        self.assertIn('page content %d px' % (runner.box_h + 296), note)
        pixels = image.load()
        for y in range(runner.box_y):
            self.assertEqual(pixels[0, y], CHROME)
        for row in range(MODAL_EDGE, runner.box_h + 296 - MODAL_EDGE):
            self.assertEqual(pixels[0, runner.box_y + row],
                             _content_color(row),
                             'canvas row %d must show content row %d'
                             % (runner.box_y + row, row))
        for row in list(range(0, MODAL_EDGE)) + \
                list(range(runner.box_h + 296 - MODAL_EDGE,
                           runner.box_h + 296)):
            self.assertEqual(pixels[0, runner.box_y + row], EDGE,
                             'edge band lost at content row %d' % row)
        tail = runner.box_y + runner.box_h + 296
        for y in range(tail, image.height):
            self.assertEqual(pixels[0, y], CHROME)
        self.assertEqual(image.height - tail, lower_chrome)

    def test_unscrollable_page_never_yields_a_short_canvas(self):
        """If the drag cannot advance, a truncated composite must fail loudly."""
        runner = self._fake_page(200, stuck=True)
        with self.assertRaises(RuntimeError):
            review._capture_full_page(runner, 'page', 368, VH)

    def test_page_seeded_mid_scroll_is_anchored_before_stitching(self):
        """A page that opens part-scrolled must be captured from its top, or
        every stripe lands on the wrong canvas rows."""
        runner = self._fake_page(226, initial_offset=150)
        path, _note = review._capture_full_page(runner, 'page', 368, VH)
        with Image.open(path) as handle:
            image = handle.convert('RGB')
        self.assertEqual(image.size, (368, VH + 226))
        pixels = image.load()
        for row in range(BOX_H + 226):
            self.assertEqual(pixels[0, BOX_Y + row], _content_color(row))

    def test_unreachable_page_top_falls_back_to_a_single_frame(self):
        """The fallback must hand back a usable path, not a nested tuple."""
        runner = self._fake_page(226, stuck=True, initial_offset=150)
        path, note = review._capture_full_page(runner, 'page', 368, VH)
        self.assertIsInstance(path, str)
        self.assertIn('page top not reachable', note)
        with Image.open(path) as handle:
            self.assertEqual(handle.size, (368, VH))

    def test_stripe_that_skips_rows_fails_instead_of_baking_a_hole(self):
        runner = self._fake_page(600, advance=500)
        with self.assertRaises(RuntimeError):
            review._capture_full_page(runner, 'page', 368, VH)

    def test_scroller_inside_the_viewport_is_not_stitched(self):
        """Content clipped by its own box is not screen-clipped: leave it."""
        tree = {'type': 'lv_obj',
                'coords': {'x': 18, 'y': 74, 'w': 332, 'h': 259},
                'flags': {'scrollable': True},
                'scroll': {'dir': 12, 'top': 0, 'bottom': 245, 'y': 0}}
        self.assertIsNone(review._scroll_owner(tree, 368, VH))

    # --- label display policy ------------------------------------------------

    def _label(self, text, lines, h=96, long_mode=0, line_space=0, y=80,
               content_h=None):
        return {'type': 'lv_label',
                'coords': {'x': 16, 'y': y, 'w': 336, 'h': h},
                'flags': {'hidden': False},
                'long_mode': long_mode, 'line_space': line_space,
                'styles': {'line_height': 24, 'pad_left': 0, 'pad_right': 0},
                'content_h': h if content_h is None else content_h,
                'lines_complete': True,
                'text': text,
                'lines': [{'text': line, 'w': 200} for line in lines]}

    def test_single_line_uses_rendered_lines(self):
        """A three-line label reports the line count even when the box height
        was stretched to fit, which the height heuristic alone would accept."""
        label = self._label('网络设置', ['网络设', '置'], h=72)
        tree = {'type': 'lv_obj', 'coords': {'x': 0, 'y': 64, 'w': 368, 'h': 384},
                'flags': {'scrollable': True}, 'children': [label]}
        violations = review._lint(tree, {}, {'single_line': ['网络设置']},
                                  368, VH)
        self.assertTrue(any('wrapped single-line' in v for v in violations))

    def test_wrap_clipping_uses_content_height_after_padding(self):
        label = self._label('第一行第二行', ['第一行', '第二行'], h=55,
                            line_space=5, content_h=47)
        tree = {'type': 'lv_obj', 'coords': {'x': 0, 'y': 64, 'w': 368, 'h': 384},
                'flags': {'scrollable': True}, 'children': [label]}
        violations = review._lint(tree, {}, {}, 368, VH)
        self.assertTrue(any('clipped text' in v for v in violations))
        label['content_h'] = 53
        self.assertFalse(any('clipped text' in v
                             for v in review._lint(tree, {}, {}, 368, VH)))

    def test_missing_label_geometry_and_incomplete_lines_fail_lint(self):
        label = self._label('两行文本', ['两行', '文本'])
        del label['content_h']
        tree = {'type': 'lv_obj', 'coords': {'x': 0, 'y': 64, 'w': 368, 'h': 384},
                'flags': {'scrollable': True}, 'children': [label]}
        violations = review._lint(tree, {}, {}, 368, VH)
        self.assertTrue(any('missing label content_h' in v for v in violations))
        label['content_h'] = 96
        del label['lines_complete']
        violations = review._lint(tree, {}, {}, 368, VH)
        self.assertTrue(any('incomplete rendered lines' in v for v in violations))
        label['lines_complete'] = False
        violations = review._lint(tree, {}, {}, 368, VH)
        self.assertTrue(any('incomplete rendered lines' in v for v in violations))

    def test_clipped_wrap_is_reported(self):
        lines = ['一', '二', '三', '四']
        label = self._label('一二三四', lines, h=60)
        tree = {'type': 'lv_obj', 'coords': {'x': 0, 'y': 64, 'w': 368, 'h': 384},
                'flags': {'scrollable': True}, 'children': [label]}
        violations = review._lint(tree, {}, {}, 368, VH)
        self.assertTrue(any('clipped text' in v for v in violations))
        label['coords']['h'] = 96
        label['content_h'] = 96
        self.assertFalse(any('clipped text' in v
                             for v in review._lint(tree, {}, {}, 368, VH)))

    def test_wrap_clipped_by_fixed_parent_is_reported(self):
        label = self._label('一二三四', ['一', '二', '三', '四'], h=96, y=100)
        parent = {'type': 'lv_obj', 'coords': {'x': 0, 'y': 64, 'w': 368, 'h': 60},
                  'flags': {'scrollable': False}, 'children': [label]}
        tree = {'type': 'lv_obj', 'coords': {'x': 0, 'y': 0, 'w': 368, 'h': 448},
                'flags': {'scrollable': False}, 'children': [parent]}
        violations = review._lint(tree, {}, {}, 368, VH)
        self.assertTrue(any('clipped by parent' in v for v in violations))
        parent['flags'] = {'scrollable': True}
        parent['scroll'] = {'dir': 3}
        self.assertTrue(any('clipped by parent' in v
                            for v in review._lint(tree, {}, {}, 368, VH)))
        parent['scroll'] = {'dir': 12, 'bottom': 72}
        self.assertFalse(any('clipped by parent' in v
                             for v in review._lint(tree, {}, {}, 368, VH)))

    def test_horizontal_clip_uses_both_edges_and_the_scroll_axis(self):
        label = self._label('下一页', ['下一页'], h=23, y=104)
        label['coords'].update(x=36, w=60)
        label['lines'][0]['w'] = 60
        parent = {'type': 'lv_button', 'coords': {'x': 20, 'y': 100, 'w': 72, 'h': 32},
                  'flags': {'scrollable': True}, 'scroll': {'dir': 12}, 'children': [label]}
        for x in (16, 36):
            label['coords']['x'] = x
            self.assertIn('label x', review._lint_labels(parent, {})[0])
        parent['scroll']['dir'] = 3
        self.assertIn('label x', review._lint_labels(parent, {})[0])
        parent['scroll']['right'] = 4
        self.assertFalse(review._lint_labels(parent, {}))
        label['flags']['floating'] = True
        self.assertIn('label x', review._lint_labels(parent, {})[0])
        label['flags']['floating'] = False
        parent['scroll']['dir'] = 12
        parent['flags']['overflow_visible'] = True
        self.assertFalse(review._lint_labels(parent, {}))
        parent['styles'] = {'ext_draw_size': 0}
        self.assertIn('label x', review._lint_labels(parent, {})[0])
        parent['styles']['ext_draw_size'] = 4
        self.assertFalse(review._lint_labels(parent, {}))
        parent['flags']['overflow_visible'] = False
        label['long_mode'] = 3
        label['coords'].update(x=20, w=72)
        label['lines'][0]['w'] = 128
        self.assertFalse(review._lint_labels(parent, {}))

    def test_long_label_can_be_read_in_parts_but_each_end_needs_travel(self):
        label = self._label('上\n中\n下', ['上', '中', '下'], h=96, y=80)
        parent = {'coords': {'x': 0, 'y': 100, 'w': 368, 'h': 56},
                  'flags': {'scrollable': True}, 'scroll': {'dir': 12, 'top': 20, 'bottom': 20},
                  'children': [label]}
        self.assertFalse(review._lint_labels(parent, {}))
        for key in ('top', 'bottom'):
            parent['scroll'][key] = 10
            self.assertIn('label y', review._lint_labels(parent, {})[0])
            parent['scroll'][key] = 20

    def test_row_requires_exact_labels_on_the_same_visible_action(self):
        label = {'type': 'lv_label', 'text': '蓝牙', 'flags': {'visible': True}}
        value = {'type': 'lv_label', 'text': '未绑定', 'flags': {'visible': True}}
        row = {'type': 'lv_button', 'children': [label]}
        other = {'type': 'lv_button', 'children': [value]}
        tree = {'type': 'lv_obj', 'children': [row, other]}
        state = {'expect_rows': [['蓝牙', '未绑定']]}
        self.assertTrue(review._lint_scoped_text(tree, state, 368, VH))
        row['children'].append(other['children'].pop())
        self.assertFalse(review._lint_scoped_text(tree, state, 368, VH))
        value['text'] = '未绑定设备'
        self.assertTrue(review._lint_scoped_text(tree, state, 368, VH))
        value['text'] = '未绑定'
        value['flags']['visible'] = False
        self.assertTrue(review._lint_scoped_text(tree, state, 368, VH))

    def test_modal_identity_cannot_come_from_page_or_previous_sheet(self):
        label = {'type': 'lv_label', 'text': '记录二', 'flags': {'visible': True}}
        tree = {'type': 'lv_obj', 'children': [label]}
        state = {'expect_modal': ['记录二']}
        self.assertTrue(review._lint_scoped_text(tree, state, 368, VH))
        sheet = {'type': 'lv_obj', 'flags': {'clickable': True, 'floating': True},
                 'coords': {'w': 368, 'h': VH}, 'children': [label]}
        tree['children'].append(sheet)
        self.assertFalse(review._lint_scoped_text(tree, state, 368, VH))
        tree['overlays'] = [dict(sheet, children=[dict(label, text='记录一')])]
        self.assertTrue(review._lint_scoped_text(tree, state, 368, VH))

    def test_dots_truncation_is_reported(self):
        label = self._label('a very long neigh...', ['a very long neigh...'],
                            long_mode=1)
        tree = {'type': 'lv_obj', 'coords': {'x': 0, 'y': 64, 'w': 368, 'h': 384},
                'flags': {'scrollable': True}, 'children': [label]}
        violations = review._lint(tree, {}, {}, 368, VH)
        self.assertTrue(any('truncated text' in v for v in violations))
        self.assertFalse(any(
            'truncated text' in v
            for v in review._lint(tree, {}, {'allow_truncation': ['a very long']},
                                  368, VH)))

    def test_forbidden_image_must_be_on_screen(self):
        image = {'type': 'lv_image', 'image_semantic_id': '0x5792'}
        tree = {'type': 'lv_obj', 'children': [image]}
        self.assertEqual(
            review._lint(tree, {}, {'expect_image': ['0x5792']}, 368, VH), [])
        state = {'expect_absent_image': ['0x5792']}
        violations = review._lint(tree, {}, state, 368, VH)
        self.assertTrue(any('0x5792' in v for v in violations))
        image['flags'] = {'hidden': True}
        self.assertEqual(review._lint(tree, {}, state, 368, VH), [])
        tree['children'] = []
        self.assertEqual(review._lint(tree, {}, state, 368, VH), [])

    def test_balanced_prose_flags_short_tail(self):
        label = self._label('大风预警。注意防范。', ['大风预警。', '注意防范。'],
                            line_space=5, h=53)
        tree = {'type': 'lv_obj', 'coords': {'x': 0, 'y': 64, 'w': 368, 'h': 384},
                'flags': {'scrollable': True}, 'children': [label]}
        state = {'balanced_prose': ['大风预警']}
        self.assertFalse(review._lint(tree, {}, state, 368, VH))
        label['lines'] = [{'text': '大风预警。', 'w': 200},
                          {'text': '。', 'w': 24}]
        self.assertTrue(any('orphan tail' in v
                            for v in review._lint(tree, {}, state, 368, VH)))
        label['lines'] = [{'text': '大风预警。', 'w': 200},
                          {'text': '，注意', 'w': 96}]
        self.assertTrue(any('line opens with' in v
                            for v in review._lint(tree, {}, state, 368, VH)))
