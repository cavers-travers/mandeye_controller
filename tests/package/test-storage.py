"""Exercise the Linux block topology used by the scanner without requiring root."""
import importlib.machinery
import importlib.util
from pathlib import Path
import tempfile
import unittest

script = Path(__file__).resolve().parents[2] / 'packing/mandeye-storage'
loader = importlib.machinery.SourceFileLoader('storage', str(script))
spec = importlib.util.spec_from_loader(loader.name, loader)
storage = importlib.util.module_from_spec(spec)


class Storage(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.sysfs = Path(self.tmp.name).resolve()
        self.sd = self.block('devices/platform/mmc/mmcblk0', '179:0')
        self.root = self.partition(self.sd, 'mmcblk0p2', '179:2')
        self.boot = self.partition(self.sd, 'mmcblk0p1', '179:1')
        self.usb = self.block('devices/pci/usb/block/sda', '8:0')
        self.recordings = self.partition(self.usb, 'sda1', '8:1')

    def block(self, path, number):
        block = self.sysfs / path
        (block / 'slaves').mkdir(parents=True)
        (block / 'dev').write_text(number)
        index = self.sysfs / 'dev/block'
        index.mkdir(parents=True, exist_ok=True)
        (index / number).symlink_to(block)
        return block

    def partition(self, disk, name, number):
        partition = self.block(disk / name, number)
        (partition / 'partition').touch()
        return partition

    def disks(self, device):
        return storage.disks_for_block(device, self.sysfs)

    def test_partitions_on_system_disk_share_backing(self):
        self.assertEqual(self.disks(self.root), self.disks(self.boot))
        self.assertTrue(self.disks(self.root).isdisjoint(self.disks(self.recordings)))

    def test_mapped_devices_include_all_underlying_disks(self):
        mapped = self.block('devices/virtual/block/dm-0', '254:0')
        for path in (self.root, self.recordings):
            (mapped / 'slaves' / path.name).symlink_to(path)
        self.assertEqual(self.disks(mapped), self.disks(self.root) | self.disks(self.recordings))

    def test_ram_and_loop_images_are_not_independent_disks(self):
        for device in ('zram0', 'loop0', 'ram0'):
            with self.subTest(device=device), self.assertRaises(ValueError):
                self.disks(self.block('devices/virtual/block/' + device, device))


if __name__ == '__main__':
    loader.exec_module(storage)
    unittest.main()
