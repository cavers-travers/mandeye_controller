"""Local regressions for activation's settings and failure recovery."""
import importlib.machinery
import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

loader = importlib.machinery.SourceFileLoader('activate', str(Path(__file__).resolve().parents[2] / 'packing/mandeye-activate'))
spec = importlib.util.spec_from_loader(loader.name, loader)
activate = importlib.util.module_from_spec(spec)
loader.exec_module(activate)


class Settings(unittest.TestCase):
    def test_existing_settings_and_absent_files_survive_failed_activation(self):
        with tempfile.TemporaryDirectory() as tmp:
            existing = Path(tmp) / 'unit.d/account.conf'
            existing.parent.mkdir()
            existing.write_bytes(b'owner override\n')
            existing.chmod(0o640)
            absent = Path(tmp) / 'activation-state'
            with self.assertRaises(RuntimeError):
                with activate.FileChanges() as files:
                    files.write(existing, 'new setting')
                    files.write(absent, 'helper-owned')
                    raise RuntimeError('systemd refused the change')
            self.assertEqual(existing.read_bytes(), b'owner override\n')
            self.assertEqual(existing.stat().st_mode & 0o777, 0o640)
            self.assertFalse(absent.exists())

    def test_requested_legacy_pps_reloads_only_the_standard_program(self):
        previous = {}  # Earlier versions did not record which PPS they enabled.
        inputs = {'uart': '/dev/ttyAMA1'}
        for path, want in (('/opt/mandeye/extras/slave_pps (deleted)', True),
                           ('/usr/local/sbin/private-clock', False)):
            with self.subTest(path=path), patch.object(activate, 'property_of', return_value='123'), \
                    patch.object(activate.os, 'readlink', return_value=path):
                self.assertEqual(activate.needs_pps_restart(activate.SLAVE, False, previous, inputs), want)
                self.assertFalse(activate.needs_pps_restart(activate.SLAVE, False, {activate.SLAVE: inputs}, inputs))

    def test_http_only_controller_needs_no_gpio_device_access(self):
        config = {'buttons': {'continuous': None}, 'leds': {'write': None}, 'fake_pps': [{'gpio': 2}]}
        self.assertFalse(activate.uses_controller_gpio(config))
        config['leds']['write'] = 0
        self.assertTrue(activate.uses_controller_gpio(config))
        config['leds']['write'] = None
        config['buttons']['continuous'] = {'gpio': 0, 'pull': 'up'}
        self.assertTrue(activate.uses_controller_gpio(config))

    def test_controller_starts_without_the_drive_and_cameras_wait_for_it(self):
        # The controller signals a missing drive itself; a mount requirement would keep it silent.
        text = activate.account_settings(activate.VENDOR, 'darek', '/mnt/My "USB" 100%')
        self.assertIn('Environment="MANDEYE_REPO=/mnt/My \\"USB\\" 100%%"\n', text)
        self.assertNotIn('RequiresMountsFor', text)
        camera = activate.account_settings('mandeye_picamera.service', 'darek', '/mnt/My "USB" 100%')
        self.assertIn('RequiresMountsFor="/mnt/My \\"USB\\" 100%%"\n', camera)

    def test_picamera_reads_the_selected_recording_mount(self):
        for unit in ('mandeye_picamera.service', 'mandeye_picamera_ftp.service'):
            text = activate.account_settings(unit, 'darek', '/mnt/My "USB" 100%')
            self.assertIn('User=darek\n', text)
            self.assertIn('Environment="MANDEYE_REPO=/mnt/My \\"USB\\" 100%%"\n', text)


if __name__ == '__main__':
    unittest.main()
