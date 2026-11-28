"""Dependency ZIP pairing/integrity tests using deliberately synthetic material."""
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

root = Path(__file__).resolve().parents[2]
def load(name, path):
    spec = importlib.util.spec_from_file_location(name, root/path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module
helper = load('avc_integrity', 'tools/avc_bundle.py')
home = load('avc_home', 'tools/package-home-menu.py')
COMMIT = 'a'*40
RUNTIME = b'owned synthetic runtime'
UPSTREAM = b'owned synthetic upstream archive'
sha = lambda data: hashlib.sha256(data).hexdigest()

def fixture(change=None, corrupt=False, extra=None):
    files = {'sources/ffmpeg-8.0.1.tar.xz': UPSTREAM,
             'sources/vita2hos-'+COMMIT+'.tar': b'application source',
             'relink/argv.json': b'[]', 'relink/RELINK.py': b'# owned fixture',
             'LICENSES/FFmpeg-LGPL-2.1.txt': b'fixture notice, not license text',
             'ffmpeg-build/config.h': b'config', 'ffmpeg-build/config_components.h': b'components',
             'ffmpeg-build/ffbuild/config.mak': b'flags', 'relink/inputs/app.o': b'object fixture'}
    manifest = {'version': 1, 'runtime_commit': COMMIT, 'sdk_nsp_sha256': sha(RUNTIME),
                'ffmpeg_archive_sha256': sha(UPSTREAM), 'runtime_elf_sha256': 'b'*64,
                'files': {name: sha(data) for name, data in files.items()},
                'relink_inputs': {'inputs/app.o': sha(files['relink/inputs/app.o'])}}
    if change: change(manifest, files)
    if corrupt: files['relink/inputs/app.o'] += b'corrupt'
    files['manifest.json'] = json.dumps(manifest).encode()
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, 'w') as archive:
        for name, data in files.items(): archive.writestr(name, data)
        if extra: archive.writestr(*extra)
    return buffer.getvalue()

class BundleTests(unittest.TestCase):
    def setUp(self):
        for module in [helper, home.avc_bundle]:
            context = patch.object(module, 'FFMPEG_SHA', sha(UPSTREAM))
            context.start(); self.addCleanup(context.stop)

    def test_pairing_and_notices(self):
        manifest, notices = helper.inspect(fixture(), COMMIT, RUNTIME)
        self.assertEqual(manifest['runtime_commit'], COMMIT)
        self.assertEqual(set(notices), {'LICENSES/FFmpeg-LGPL-2.1.txt'})
        with self.assertRaises(ValueError): helper.inspect(fixture(), 'c'*40, RUNTIME)
        with self.assertRaises(ValueError): helper.inspect(fixture(), COMMIT, RUNTIME+b'changed')

    def test_corruption_missing_material_and_inventory(self):
        cases = [fixture(corrupt=True), fixture(extra=('unexpected', b'extra')),
                 fixture(change=lambda m, f: m['files'].pop('relink/RELINK.py')),
                 fixture(change=lambda m, f: m['relink_inputs'].update({'inputs/app.o': '0'*64})),
                 fixture(change=lambda m, f: m.update(ffmpeg_archive_sha256='0'*64)),
                 fixture(extra=('../outside', b'data'))]
        for raw in cases:
            with self.assertRaises(ValueError): helper.inspect(raw, COMMIT, RUNTIME)

    def test_home_packaging_requires_companion_and_preserves_bytes(self):
        raw = fixture()
        manifest = {'runtime_commit': COMMIT, 'avc_dependencies': {'sha256': sha(raw)}}
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/'smoke.zip'
            with zipfile.ZipFile(path, 'w') as archive:
                archive.writestr(helper.BUNDLE_PATH, raw)
                archive.writestr('sd/vita2hos/vita2hos.nsp', RUNTIME)
            self.assertEqual(home.bundle_avc_dependencies(path, manifest), raw)
            with self.assertRaises(ValueError): home.bundle_avc_dependencies(path, {'runtime_commit': COMMIT})
            with zipfile.ZipFile(path, 'w'): pass
            with self.assertRaises(ValueError): home.bundle_avc_dependencies(path, manifest)
            self.assertEqual(home.bundle_avc_dependencies(path, {'runtime_commit': COMMIT}), b'')

if __name__ == '__main__': unittest.main()
