"""Test the factory cards without the Tina SDK, build artifacts, or a device."""
import hashlib
import importlib.util
import json
import io
import tarfile
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch


PROJECT = Path(__file__).resolve().parents[2]
CARDS = ('clock', 'calendar', 'github', 'servers', 'smart-home', 'smart-slot',
         'ai-usage', 'system', 'pc-monitor', 'music', 'weather', 'notes', 'printers')


def load_builder():
    # buildfs normally imports vendor tools and opens two external package indexes.
    spec = importlib.util.spec_from_file_location('buildfs', Path(__file__).with_name('buildfs.py'))
    builder = importlib.util.module_from_spec(spec)
    dependencies = {
        'extract': SimpleNamespace(root=PROJECT.parent, here=PROJECT, json=json,
                                   os=SimpleNamespace(environ={}), hashlib=hashlib),
        'protection': SimpleNamespace(configuration=lambda: {'version': 'test'}, verify=None),
        'elftools.elf.elffile': SimpleNamespace(ELFFile=None),
    }
    with patch.dict(sys.modules, dependencies), patch.object(Path, 'read_bytes', return_value=b'{}'):
        spec.loader.exec_module(builder)
    return builder


SPLASH = (b'\x7fELF\x01\x01' + bytes(12) + b'\x28\x00DSC_SPLASH_V2\x00--recover-dsi\x00'
          b'--supports-output-recovery\x00--recover-output\x00--supports-intermittent-recovery\x00--recover-intermittent\x00')


class FactoryCardTests(unittest.TestCase):
    def test_rejects_legacy_and_partial_panel_helpers(self):
        builder = load_builder()
        for data in [SPLASH.split(b'--supports-intermittent')[0],
                     SPLASH.split(b'--recover-intermittent')[0], SPLASH[6:]]:
            with self.assertRaises(ValueError):
                builder.check_panel_helper(data)

    def test_exact_payload_and_seed(self):
        builder = load_builder()
        builder.add_factory_cards(PROJECT)
        expected = {f'cards/{name}/{part}' for name in CARDS for part in ('manifest.json', 'card.lua')}
        self.assertFalse(any(rel.endswith('.jpg') for rel in builder.new))
        self.assertEqual(set(builder.new), {'opt/dsc/factory/' + rel for rel in expected})
        builder.seed('factory')
        index, mode = builder.new['opt/dsc/factory.files']
        self.assertEqual(mode, 0o600)
        rows = []
        for rel in sorted(expected):
            data = (PROJECT / rel).read_bytes()
            self.assertEqual(builder.new['opt/dsc/factory/' + rel], (data, 0o644))
            rows.append(f'{hashlib.md5(data).hexdigest()} 644 {rel}')
        self.assertEqual(index.decode().splitlines(), rows)

    def test_malformed_input_is_not_shipped(self):
        read = Path.read_bytes
        for path, data in [('clock/manifest.json', (PROJECT / 'cards/calendar/manifest.json').read_bytes()),
                           ('servers/card.lua', b''), ('printers/card.lua', b'x' * 131073),
                           ('music/manifest.json', b'{}')]:
            builder = load_builder()
            def replacement(file):
                return data if file == PROJECT / 'cards' / path else read(file)
            with self.subTest(path=path), patch.object(Path, 'read_bytes', replacement):
                with self.assertRaisesRegex(ValueError, path):
                    builder.add_factory_cards(PROJECT)


class FactoryReadbackTests(unittest.TestCase):
    def setUp(self):
        builder = load_builder()
        builder.add_factory_cards(PROJECT)
        builder.seed('factory')
        spec = importlib.util.spec_from_file_location('validator', Path(__file__).with_name('validate.py'))
        self.validator = importlib.util.module_from_spec(spec)
        with patch.dict(sys.modules, {'image': builder}):
            spec.loader.exec_module(self.validator)
        self.files = builder.new
        self.arm = PROJECT / 'test-arm'
        self.artifacts = {
            'bin/dsc-ssh': (b'\x7fELF\x01' + bytes(13) + b'\x28\x00/proc/net/dev', 0o755),
            'licenses/dsc-ssh.LICENSE': (b'Go\n\nnotice\ngolang.org/x/crypto\n\nnotice\ngolang.org/x/sys\n\nnotice', 0o644),
            'bin/side-screen': (b'receiver', 0o755),
            'panel/dsc-splash': (SPLASH, 0o755),
        }
        self.files.update({'opt/dsc/' + k: v for k, v in self.artifacts.items()})
        builder.seed('panel')
        self.files['opt/dsc/assets/certs/cacert.pem'] = (b'certificates', 0o644)

    def check_readback(self, files):
        stream = io.BytesIO()
        with tarfile.open(fileobj=stream, mode='w') as out:
            for path, (data, mode) in files.items():
                member = tarfile.TarInfo(path)
                member.size, member.mode = len(data), mode
                out.addfile(member, io.BytesIO(data))
        stream.seek(0)
        compiled = {self.arm / Path(k).name: data for k, (data, _) in self.artifacts.items()}
        read = Path.read_bytes
        with tarfile.open(fileobj=stream) as tf, patch.object(Path, 'read_bytes',
                lambda path: compiled[path] if path in compiled else read(path)):
            self.validator.check_factory_payload(tf, PROJECT, self.arm)

    def test_readback(self):
        self.check_readback(self.files)

    def test_readback_rejects_bad_payloads(self):
        index = self.files['opt/dsc/factory.files'][0]
        for path, data in [('factory/cards/pocket/card.lua', (b'obsolete', 0o644)),
                           ('factory/cards/music/card.lua', None),
                           ('factory/cards/music/radio-1.jpg', (b'obsolete', 0o644)),
                           ('factory/cards/system/card.lua', (b'old script', 0o644)),
                           ('factory.files', (index + index, 0o600)),
                           ('panel/dsc-splash', (SPLASH, 0o644)),
                           ('panel/dsc-splash', (b'outdated', 0o755)),
                           ('panel.files', (b'', 0o600)),
                           ('panel.files', (self.files['opt/dsc/panel.files'][0] * 2, 0o600)),
                           ('bin/dsc-ssh', (self.artifacts['bin/dsc-ssh'][0], 0o644)),
                           ('licenses/dsc-ssh.LICENSE', (b'missing notices', 0o644))]:
            files = self.files.copy()
            if data is None:
                del files['opt/dsc/' + path]
            else:
                files['opt/dsc/' + path] = data
            with self.subTest(path=path), self.assertRaises(AssertionError):
                self.check_readback(files)


if __name__ == '__main__':
    unittest.main()
