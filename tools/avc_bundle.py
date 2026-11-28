"""Read/bind an AVC dependency ZIP without extracting archive paths."""
import hashlib
import io
import json
import zipfile

FFMPEG_SHA = '05ee0b03119b45c0bdb4df654b96802e909e0a752f72e4fe3794f487229e5a41'
BUNDLE_PATH = 'dependencies/avc-dependencies.zip'


def inspect(raw, commit, sdk_nsp):
    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
        entries = archive.infolist()
        names = [entry.orig_filename for entry in entries]
        if len(names) != len(set(names)):
            raise ValueError('Duplicate AVC dependency archive entry')
        for name in names:
            if (any(part in ('', '.', '..') or ':' in part for part in name.split('/')) or
                    '\\' in name or any(ord(char) < 32 for char in name)):
                raise ValueError('Unsafe AVC dependency archive path')
        manifest = json.loads(archive.read('manifest.json'))
        if (manifest.get('version') != 1 or manifest.get('runtime_commit') != commit or
                manifest.get('sdk_nsp_sha256') != hashlib.sha256(sdk_nsp).hexdigest() or
                manifest.get('ffmpeg_archive_sha256') != FFMPEG_SHA):
            raise ValueError('AVC dependency bundle does not match runtime/source')
        if set(names) != set(manifest['files']) | {'manifest.json'}:
            raise ValueError('AVC dependency file inventory mismatch')
        required = {'sources/ffmpeg-8.0.1.tar.xz', 'sources/vita2hos-'+commit+'.tar',
                    'relink/argv.json', 'relink/RELINK.py', 'LICENSES/FFmpeg-LGPL-2.1.txt',
                    'ffmpeg-build/config.h', 'ffmpeg-build/config_components.h', 'ffmpeg-build/ffbuild/config.mak'}
        if not required.issubset(manifest['files']):
            raise ValueError('Incomplete AVC source/relink material')
        if manifest['files'].get('sources/ffmpeg-8.0.1.tar.xz') != FFMPEG_SHA:
            raise ValueError('Missing pinned FFmpeg source archive')
        for name, expected in manifest.get('relink_inputs', {}).items():
            if manifest['files'].get('relink/'+name) != expected:
                raise ValueError('Relink inventory mismatch')
        for name, expected in manifest['files'].items():
            if hashlib.sha256(archive.read(name)).hexdigest() != expected:
                raise ValueError('AVC dependency file hash mismatch: '+name)
        notices = {name: archive.read(name) for name in names if name.startswith('LICENSES/')}
        if not notices or not manifest.get('relink_inputs'):
            raise ValueError('Missing AVC notices/relink inputs')
        return manifest, notices
