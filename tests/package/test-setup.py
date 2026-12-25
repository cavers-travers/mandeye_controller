"""Local regressions for the guided setup's file changes and detection."""
import importlib.machinery
import importlib.util
from pathlib import Path
import unittest

loader = importlib.machinery.SourceFileLoader('setup', str(Path(__file__).resolve().parents[2] / 'packing/mandeye-setup'))
spec = importlib.util.spec_from_loader(loader.name, loader)
setup = importlib.util.module_from_spec(spec)
loader.exec_module(setup)


class Board(unittest.TestCase):
    def test_models(self):
        self.assertEqual(setup.board_of('Raspberry Pi 5 Model B Rev 1.0'), 'pi5')
        self.assertEqual(setup.board_of('Raspberry Pi 4 Model B Rev 1.5'), 'pi4')
        self.assertEqual(setup.board_of('Raspberry Pi 400 Rev 1.0'), 'pi4')
        self.assertIsNone(setup.board_of('Raspberry Pi Compute Module 4 Rev 1.0'))
        self.assertIsNone(setup.board_of('Raspberry Pi Compute Module 5 Rev 1.0'))
        self.assertIsNone(setup.board_of('Raspberry Pi 3 Model B Plus Rev 1.3'))


class BootConfig(unittest.TestCase):
    def test_overlay_added_once_in_all_section(self):
        text = 'dtparam=audio=on\n[cm5]\ndtoverlay=dwc2,dr_mode=host\n'
        new = setup.with_overlays(text, ['uart1-pi5'])
        self.assertTrue(new.startswith(text))
        self.assertTrue(new.endswith('[all]\ndtoverlay=uart1-pi5\n'))
        self.assertEqual(setup.with_overlays(new, ['uart1-pi5']), new)

    def test_commented_overlay_does_not_count(self):
        new = setup.with_overlays('#dtoverlay=uart1-pi5', ['uart1-pi5'])
        self.assertIn('\ndtoverlay=uart1-pi5\n', new)


class Drive(unittest.TestCase):
    tree = {'blockdevices': [
        {'name': 'mmcblk0', 'path': '/dev/mmcblk0', 'tran': None, 'children': [
            {'name': 'mmcblk0p2', 'path': '/dev/mmcblk0p2', 'fstype': 'ext4', 'mountpoints': ['/']}]},
        {'name': 'sda', 'path': '/dev/sda', 'tran': 'usb', 'fstype': None, 'children': [
            {'name': 'sda1', 'path': '/dev/sda1', 'fstype': 'exfat', 'uuid': '1234-ABCD', 'label': 'REC',
             'size': 64000000000, 'mountpoints': ['/media/mandeye/REC']}]},
        {'name': 'sdb', 'path': '/dev/sdb', 'tran': 'usb', 'fstype': 'vfat', 'uuid': 'AAAA-BBBB', 'children': None},
        {'name': 'sdc', 'path': '/dev/sdc', 'tran': 'usb', 'children': [
            {'name': 'sdc1', 'path': '/dev/sdc1', 'fstype': 'vfat', 'mountpoints': ['/boot/firmware']},
            {'name': 'sdc2', 'path': '/dev/sdc2', 'fstype': 'ext4', 'mountpoints': [None]}]},
    ]}

    def test_usb_filesystems_without_the_system_disk(self):
        self.assertEqual([d['path'] for d in setup.usb_partitions(self.tree)], ['/dev/sda1', '/dev/sdb'])

    def test_fstab_line(self):
        sda1 = self.tree['blockdevices'][1]['children'][0]
        self.assertEqual(setup.fstab_line(sda1, 1000, 1000),
                         'UUID=1234-ABCD /media/usb exfat defaults,nofail,uid=1000,gid=1000,umask=0022 0 0')
        ext4 = {'uuid': 'u', 'fstype': 'ext4'}
        self.assertEqual(setup.fstab_line(ext4, 1000, 1000), 'UUID=u /media/usb ext4 defaults,nofail 0 0')

    def test_fstab_replaces_only_the_recording_entry(self):
        text = ('proc /proc proc defaults 0 0\n'
                'UUID=old /media/usb/ exfat defaults,nofail 0 0\n'
                '#UUID=x /media/usb exfat defaults 0 0\n')
        new = setup.with_drive(text, 'UUID=new /media/usb exfat defaults,nofail 0 0')
        self.assertIn('proc /proc proc defaults 0 0\n', new)
        self.assertIn('#UUID=x /media/usb exfat defaults 0 0\n', new)
        self.assertNotIn('UUID=old', new)
        self.assertTrue(new.endswith('UUID=new /media/usb exfat defaults,nofail 0 0\n'))
        again = setup.with_drive(new, 'UUID=new /media/usb exfat defaults,nofail 0 0')
        self.assertEqual(again, new)

    def test_udev_rule_names_the_drive_and_mount(self):
        rule = setup.udev_rule('1234-ABCD')
        self.assertIn('ENV{ID_FS_UUID}=="1234-ABCD"', rule)
        self.assertIn('ENV{SYSTEMD_WANTS}+="media-usb.mount"', rule)


class Network(unittest.TestCase):
    def test_wifi_on_the_same_network_keeps_the_internet(self):
        settings = dict(zip(*[iter(setup.lidar_connection_settings())] * 2))
        self.assertEqual(settings['ipv4.addresses'], '192.168.1.5/24')
        self.assertEqual(settings['ipv4.never-default'], 'yes')
        self.assertGreater(int(settings['ipv4.route-metric']), 600)  # Wi-Fi uses 600
        self.assertEqual(settings['ipv4.routes'], '192.168.1.0/24 table=100')
        self.assertEqual(settings['ipv4.routing-rules'], 'priority 100 from 192.168.1.5 table 100')


class Status(unittest.TestCase):
    def test_lidar_serials(self):
        two = {'lidar': {'multi': {'LivoxLidarInfo': [{'sn': 'A'}, {'sn': 'B'}]}, 'LivoxLidarInfo': {'sn': 'A'}}}
        self.assertEqual(setup.lidar_serials(two), ['A', 'B'])
        self.assertEqual(setup.lidar_serials({'lidar': {'LivoxLidarInfo': {'sn': 'null'}}}), [])
        self.assertEqual(setup.lidar_serials({'lidar': None}), [])


if __name__ == '__main__':
    unittest.main()
