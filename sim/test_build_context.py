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
            self.assertEqual(context['config_target'], 'esp32p4')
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
            config.write_text('#define CONFIG_IDF_TARGET "esp32s3"\n')
            (build / 'config').mkdir()
            (build / 'config/sdkconfig.h').write_text('#define CONFIG_IDF_TARGET "esp32p4"\n')
            mixed = build_context.collect(build, artifact, 'sim')
            self.assertEqual((mixed['target'], mixed['config_target']), ('esp32p4', 'esp32s3'))

    def test_collect_records_mosaico_product_panel(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / 'build'
            build.mkdir()
            (build / 'mt_product_profile.h').write_text(
                '#define MT_PRODUCT_NAME "mosaico_reference"\n'
                '#define MT_PRODUCT_DESIGN_TARGET "panel_480x480_touch_30hz"\n'
                '#define MT_PRODUCT_DEVICE_PLATFORM "ESP32-S31"\n'
                '#define MT_PRODUCT_DEVICE_PANEL "480 x 480 AMOLED"\n',
                encoding='utf-8',
            )
            config = build / 'gen_inc/sdkconfig.h'
            config.parent.mkdir()
            config.write_text(
                '#define CONFIG_IDF_TARGET "esp32s31"\n',
                encoding='utf-8',
            )
            artifact = build / 'microtech_sim'
            artifact.write_bytes(b'fake-mosaico-binary')
            context = build_context.collect(build, artifact, 'sim')
            self.assertEqual(context['schema'], 2)
            self.assertEqual(context['kind'], 'sim')
            self.assertEqual(context['target'], 'esp32s31')
            self.assertEqual(context['config_target'], 'esp32s31')
            self.assertEqual(context['product'], 'mosaico_reference')
            self.assertEqual(context['design_target'], 'panel_480x480_touch_30hz')
            self.assertEqual(context['panel'], {'width': 480, 'height': 480})
            self.assertEqual(
                context['artifact_sha256'],
                hashlib.sha256(b'fake-mosaico-binary').hexdigest(),
            )
            self.assertEqual(
                context['config_sha256'],
                hashlib.sha256(config.read_bytes()).hexdigest(),
            )
            self.assertEqual(context['artifact_size'], len(b'fake-mosaico-binary'))

    def test_flash_inventory_tracks_each_image_and_missing_evidence(self):
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            manifest = build / 'flasher_args.json'
            manifest.write_text(json.dumps({'flash_files': {
                '0x420000': 'res.bin', '0x20000': 'app.bin', '0x8000': 'partitions.bin',
                '0x0': 'bootloader.bin'}}))
            for name in ('bootloader.bin', 'partitions.bin', 'app.bin', 'res.bin'):
                (build / name).write_bytes(name.encode())
            first = build_context._flash_inventory(build, 'esp32s3')
            self.assertTrue(first['complete'])
            self.assertNotIn('expected_esp_hosted_version', first)
            self.assertEqual([image['offset'] for image in first['images']],
                             [0, 0x8000, 0x20000, 0x420000])
            for image in first['images']:
                data = image['path'].encode()
                self.assertEqual(image['size'], len(data))
                self.assertEqual(image['sha256'], hashlib.sha256(data).hexdigest())
            (build / 'res.bin').write_bytes(b'new resource')
            changed = build_context._flash_inventory(build, 'esp32s3')
            self.assertEqual(first['images'][:-1], changed['images'][:-1])
            self.assertNotEqual(first['images'][-1]['sha256'], changed['images'][-1]['sha256'])
            (build / 'res.bin').unlink()
            missing = build_context._flash_inventory(build, 'esp32s3')
            self.assertFalse(missing['complete'])
            self.assertIn('res.bin', missing['issues'][0])
            self.assertNotIn('sha256', missing['images'][-1])
            manifest.unlink()
            missing = build_context._flash_inventory(build, 'esp32s3')
            self.assertFalse(missing['complete'])
            self.assertIn('flasher_args.json', missing['issues'][0])

    def test_p4_records_expected_hosted_version_from_lock_only(self):
        with tempfile.TemporaryDirectory() as temp, mock.patch.object(build_context, 'ROOT', Path(temp)):
            build = Path(temp)
            (build / 'app.bin').touch()
            (build / 'flasher_args.json').write_text('{"flash_files":{"0x0":"app.bin"}}')
            lock = build / 'dependencies.lock.esp32p4'
            lock.write_text('dependencies:\n  espressif/esp_hosted:\n    version: 4.2.1\n')
            inventory = build_context._flash_inventory(build, 'esp32p4')
            self.assertTrue(inventory['complete'])
            self.assertEqual(inventory['expected_esp_hosted_version'], '4.2.1')
            lock.unlink()
            missing = build_context._flash_inventory(build, 'esp32p4')
            self.assertFalse(missing['complete'])
            self.assertIsNone(missing['expected_esp_hosted_version'])

    def test_collect_rejects_missing_artifact(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp)
            with self.assertRaises(FileNotFoundError):
                build_context.collect(build, build / 'missing.bin', 'sim')

    def test_runtime_uses_firmware_config_without_build_provenance(self):
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            (build / 'mt_product_profile.h').write_text(
                '#define MT_PRODUCT_NAME "p4_reference"\n'
                '#define MT_PRODUCT_DEVICE_PANEL "320x480"\n')
            firmware = build / 'microtech.bin'
            firmware.write_bytes(b'firmware')
            config = build / 'config/sdkconfig.h'
            config.parent.mkdir()
            config.write_text('#define CONFIG_IDF_TARGET "esp32p4"\n')
            context = build_context.collect(build, firmware, 'runtime')
            self.assertEqual(context['config_target'], 'esp32p4')
            self.assertNotIn('git_head', context)
            sim = build / 'microtech_sim'
            sim.write_bytes(b'simulator')
            with self.assertRaises(FileNotFoundError):
                build_context.collect(build, sim, 'sim')
            mirror = build / 'gen_inc/sdkconfig.h'
            mirror.parent.mkdir()
            mirror.write_text('#define CONFIG_IDF_TARGET "esp32s3"\n')
            self.assertEqual(build_context.collect(build, sim, 'runtime')['config_target'], 'esp32s3')
            self.assertEqual(build_context.collect(build, firmware, 'runtime')['config_sha256'],
                             hashlib.sha256(config.read_bytes()).hexdigest())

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
