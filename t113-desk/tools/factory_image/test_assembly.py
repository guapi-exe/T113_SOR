"""No vendor SDK or flash hardware required. Run with python -B test_assembly.py."""
import gzip
import io
import struct
import tarfile
import unittest
from assembly import Assembly, BATTERY_PATH, BATTERY_TAG


class AssemblyTests(unittest.TestCase):
    def test_sku(self):
        self.assertEqual(Assembly.from_environment({}).basename('1'), 'DSC-T113S3-1-SPI-NAND-128MiB')
        self.assertEqual(Assembly.from_environment({'DSC_FACTORY_BATTERY_V2': '1'}), Assembly(True, 256))
        self.assertEqual(Assembly.from_environment({'DSC_FACTORY_NAND_MIB': '256'}), Assembly(False, 256))
        self.assertEqual(Assembly.from_environment({'DSC_FACTORY_BATTERY_V2': '1',
                                                    'DSC_FACTORY_NAND_MIB': '128'}), Assembly(True, 128))
        for env in [{'DSC_FACTORY_BATTERY_V2': 'yes'}, {'DSC_FACTORY_NAND_MIB': '256MB'}]:
            with self.assertRaises(ValueError):
                Assembly.from_environment(env)

    def test_factory_files(self):
        def root(items):
            archive = io.BytesIO()
            with tarfile.open(fileobj=archive, mode='w') as out:
                for path, data, mode in items:
                    m = tarfile.TarInfo(path)
                    m.size, m.mode = len(data), mode
                    out.addfile(m, io.BytesIO(data))
            archive.seek(0)
            return tarfile.open(fileobj=archive)

        ok = (BATTERY_PATH, BATTERY_TAG, 0o600)
        with root([]) as tf:
            Assembly(False, 256).check_root(tf)
            with self.assertRaises(ValueError):
                Assembly(True, 256).check_root(tf)
        with root([ok]) as tf:
            Assembly(True, 256).check_root(tf)
            with self.assertRaises(ValueError):
                Assembly(False, 256).check_root(tf)
        for entries in [[ok, ok], [(BATTERY_PATH, b'other', 0o600)],
                        [(BATTERY_PATH, BATTERY_TAG, 0o644)],
                        [ok, ('etc/dsc/battery-supply.json', b'{}', 0o600)]]:
            with root(entries) as tf, self.assertRaises(ValueError):
                Assembly(True, 256).check_root(tf)

    def test_all_boot_stages_must_match(self):
        def boot(data):
            payload = gzip.compress(data)
            return b'ANDROID!' + struct.pack('<I24xI', len(payload), 2048) + bytes(2008) + payload

        data = b'GD5F2GQ5UE\0' + bytes.fromhex('c852ffffffffffff') + struct.pack('<5I', 1, 2048, 64, 4, 64)
        wrong = data.replace(struct.pack('<I', 2048), struct.pack('<I', 1024))
        parts = {'u-boot.fex': data, 'boot_package.fex': data, 'boot.fex': boot(data)}
        sku = Assembly(True, 256)
        sku.check_nand(parts)
        for stage in parts:
            broken = dict(parts)
            broken[stage] = boot(wrong) if stage == 'boot.fex' else wrong
            with self.assertRaises(ValueError):
                sku.check_nand(broken)


if __name__ == '__main__':
    unittest.main()
