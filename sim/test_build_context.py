"""Build-context manifest tests."""
import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

SPEC = importlib.util.spec_from_file_location(
    'build_context', Path(__file__).parent / 'tools/build_context.py')
build_context = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(build_context)


class BuildContextTest(unittest.TestCase):
    def test_collect_records_product_panel_and_artifact_hash(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / 'build'
            build.mkdir()
            (build / 'mt_product_profile.h').write_text(
                '#define MT_PRODUCT_NAME "p4_reference"\n'
                '#define MT_PRODUCT_DESIGN_TARGET "panel_320x480_touch_30hz"\n'
                '#define MT_PRODUCT_DEVICE_PLATFORM "ESP32-P4"\n'
                '#define MT_PRODUCT_DEVICE_PANEL "320 x 480 IPS"\n',
                encoding='utf-8',
            )
            config = build / 'gen_inc/sdkconfig.h'
            config.parent.mkdir()
            config.write_text(
                '#define CONFIG_IDF_TARGET "esp32p4"\n',
                encoding='utf-8',
            )
            artifact = build / 'microtech_sim'
            artifact.write_bytes(b'fake-binary')
            context = build_context.collect(build, artifact, 'sim')
            self.assertEqual(context['schema'], 2)
            self.assertEqual(context['kind'], 'sim')
            self.assertEqual(context['target'], 'esp32p4')
            self.assertEqual(context['product'], 'p4_reference')
            self.assertEqual(context['design_target'], 'panel_320x480_touch_30hz')
            self.assertEqual(context['panel'], {'width': 320, 'height': 480})
            self.assertEqual(
                context['artifact_sha256'],
                hashlib.sha256(b'fake-binary').hexdigest(),
            )
            self.assertEqual(
                context['config_sha256'],
                hashlib.sha256(config.read_bytes()).hexdigest(),
            )
            self.assertEqual(context['artifact_size'], len(b'fake-binary'))

    def test_collect_rejects_missing_artifact(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp)
            with self.assertRaises(FileNotFoundError):
                build_context.collect(build, build / 'missing.bin', 'sim')

    def test_reuse_copies_original_bytes_and_rejects_drift(self):
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            artifact = build / 'microtech_sim'
            artifact.write_bytes(b'binary')
            artifact.chmod(0o700)
            (build / 'sim_res_fs').mkdir()
            config = build / 'gen_inc/sdkconfig.h'
            config.parent.mkdir()
            config.write_bytes(b'config')
            (build / 'CMakeCache.txt').write_text('SIM_PRODUCT:STRING=s3_reference\n')
            original = json.dumps({'schema': 2, 'kind': 'sim', 'product': 's3_reference', 'git_head': 'old',
                                   'artifact': str(artifact), 'artifact_sha256': build_context._sha256(artifact),
                                   'config_sha256': build_context._sha256(config)}, indent=3).encode()
            manifest = build / 'build-context.json'
            manifest.write_bytes(original)
            copy = build / 'evidence.json'
            with mock.patch.object(build_context, '_git_state', side_effect=AssertionError('restamped')):
                build_context.copy_sim_context(build, 's3_reference', copy)
                self.assertEqual(copy.read_bytes(), original)
                with self.assertRaisesRegex(ValueError, 'configured for'):
                    build_context.copy_sim_context(build, 'p4_reference', copy)
                for path in (artifact, config):
                    previous = path.read_bytes()
                    path.write_bytes(b'changed')
                    with self.assertRaisesRegex(ValueError, 'does not match'):
                        build_context.copy_sim_context(build, 's3_reference', copy)
                    path.write_bytes(previous)
            self.assertEqual(manifest.read_bytes(), original)
            legacy = dict(json.loads(original), schema=1)
            manifest.write_text(json.dumps(legacy))
            with self.assertRaisesRegex(ValueError, 'build-time'):
                build_context.copy_sim_context(build, 's3_reference', copy)
            self.assertEqual(copy.read_bytes(), original)
            self.assertEqual(json.loads(manifest.read_text()), legacy)


if __name__ == '__main__':
    unittest.main()
