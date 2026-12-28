"""Factory assembly identity; a NAND ID alone never enables charging."""
from dataclasses import dataclass


BATTERY_PATH = 'etc/dsc-storage/battery-v2'
BATTERY_TAG = b'DSC-T113S3-BATTERY-V2\n'


@dataclass(frozen=True)
class Assembly:
    battery: bool
    nand_mib: int

    @classmethod
    def from_environment(cls, env):
        tag = env.get('DSC_FACTORY_BATTERY_V2', '0')
        if tag not in ('0', '1'):
            raise ValueError('DSC_FACTORY_BATTERY_V2 must be 0 or 1')
        size = env.get('DSC_FACTORY_NAND_MIB', '256' if tag == '1' else '128')
        if size not in ('128', '256'):
            raise ValueError('DSC_FACTORY_NAND_MIB must be 128 or 256')
        return cls(tag == '1', int(size))

    def basename(self, version):
        board = 'T113S3-Battery-V2' if self.battery else 'T113S3'
        return f'DSC-{board}-{version}-SPI-NAND-{self.nand_mib}MiB'

    def check_root(self, tar):
        names = tar.getnames()
        if 'etc/dsc/battery-supply.json' in names:
            raise ValueError('factory image contains per-device charge qualification')
        if names.count(BATTERY_PATH) != int(self.battery):
            raise ValueError('factory battery marker count does not match hardware')
        if self.battery:
            entry = tar.getmember(BATTERY_PATH)
            if (not entry.isfile() or entry.mode != 0o600 or entry.uid or entry.gid
                    or entry.size != len(BATTERY_TAG) or tar.extractfile(entry).read() != BATTERY_TAG):
                raise ValueError('invalid battery marker')

    def check_nand(self, parts):
        """Check this Tina BSP's ID and geometry in both boot copies and Linux."""
        import struct
        import zlib
        if self.nand_mib != 256:
            return
        # GigaDevice C8 52, one die, 2048 blocks, 64 pages, 4 sectors/page.
        # Tina exposes the first 64 OOB bytes; do not change to the raw spare size.
        entry = bytes.fromhex('c852ffffffffffff') + struct.pack('<5I', 1, 2048, 64, 4, 64)
        boot = parts['boot.fex']
        if not boot.startswith(b'ANDROID!'):
            raise ValueError('missing Android boot header')
        size, = struct.unpack_from('<I', boot, 8)
        offset, = struct.unpack_from('<I', boot, 36)
        zimage = boot[offset:offset + size]
        decoder = zlib.decompressobj(31)
        kernel = decoder.decompress(zimage[zimage.index(b'\x1f\x8b\x08'):], 32 << 20)
        if not decoder.eof:
            raise ValueError('incomplete or oversized Linux image')
        for stage, data in [('u-boot.fex', parts['u-boot.fex']),
                            ('boot_package.fex', parts['boot_package.fex']), ('Linux', kernel)]:
            if entry not in data or b'GD5F2GQ5UE' not in data:
                raise ValueError(f'{stage} lacks the C8 52 256 MiB NAND geometry')
