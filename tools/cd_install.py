"""Stage an English Red Alert 2 retail CD installation from the user's media."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import urllib.request

from cd_patch import apply_patch

PATCH_MIRRORS = (
    'https://files.bachsau.com/Archives/Westwood/redalert2/update/RA21006EN.EXE',
    'https://ftp.idtech.space/westwood/redalert2/update/RA21006EN.EXE',
)
PATCH_SHA256 = '9b66734863c12f7634c44ef9a401a136d897010eed10f3aafe28d5a424e48156'
RA2_STAMP = 0x3B1EBBED
CD_MARKER = '.recomp-cd.json'
DISC_FILES = {
    1: ('maps01.mix', 'movies01.mix', 'multi.mix', 'theme.mix', 'wdt.mix', 'Ra1.dsk'),
    2: ('maps02.mix', 'movies02.mix', 'Ra2.dsk'),
}
REQUIRED = ('game.exe', 'language.mix', 'ra2.mix',
            *(name for files in DISC_FILES.values() for name in files if name.endswith('.mix')))


def find_7zip():
    candidates = [shutil.which(name) for name in ('7z', '7zz', '7z.exe')]
    for variable in ('ProgramFiles', 'ProgramW6432', 'ProgramFiles(x86)'):
        if directory := os.environ.get(variable):
            candidates.append(Path(directory) / '7-Zip' / '7z.exe')
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return str(candidate)
    raise ValueError('Install 7-Zip (7z or 7zz), then run setup again.')


def named_child(directory, filename):
    return next((child for child in directory.iterdir()
                 if child.name.casefold() == filename.casefold()), directory / filename)


def require_file(directory, name):
    path = named_child(directory, name)
    if not path.is_file():
        raise ValueError(f'Missing {name} in {directory}.')
    return path


def image_to_iso(image, output):
    # The retail MDFs use raw CD sectors with or without subchannel bytes.
    size = image.stat().st_size
    with image.open('rb') as source:
        for stride, start in ((2048, 0), (2448, 16), (2352, 16)):
            source.seek(stride * 16 + start)
            if source.read(7) == b'\x01CD001\x01' and size % stride == 0:
                break
        else:
            raise ValueError(f'{image} is not a complete supported CD image.')
        if stride == 2048:
            return image
        source.seek(0)
        with output.open('wb') as target:
            for block in iter(lambda: source.read(stride * 4096), b''):
                target.write(b''.join(block[offset + start:offset + start + 2048]
                                      for offset in range(0, len(block), stride)))
    return output


def media_directory(value, scratch, seven_zip, members=()):
    # D: alone is relative to that drive's working directory on Windows.
    if os.name == 'nt' and len(value) == 2 and value[1] == ':':
        value += '\\'
    media = Path(value).resolve(strict=True)
    if media.is_dir():
        return media
    suffix = media.suffix.casefold()
    if suffix == '.mds':
        media = require_file(media.parent, media.with_suffix('.mdf').name)
    elif suffix not in ('.iso', '.mdf'):
        raise ValueError(f'Unsupported media: {media}. Use a CD folder, ISO, MDF or MDS.')
    scratch.mkdir()
    converted = scratch / 'data.iso'
    image = image_to_iso(media, converted)
    unpacked = scratch / 'disc'
    # Extract the CD assets and install folder through 7-Zip on either host.
    try:
        subprocess.run([seven_zip, 'x', '-y', '-ssc-', '-bso0', '-bsp0', f'-o{unpacked}', str(image), *members],
                       check=True)
    finally:
        if image == converted:
            converted.unlink(missing_ok=True)
    return unpacked


def disc_number(directory):
    markers = [side for side in (1, 2) if named_child(directory, f'Ra{side}.dsk').is_file()]
    if len(markers) != 1:
        raise ValueError(f'{directory} is not an Allied or Soviet Red Alert 2 CD root.')
    return markers[0]


def copy_game_files(allied, soviet, output, seven_zip):
    install = named_child(allied, 'INSTALL')
    if not install.is_dir():
        raise ValueError('The Allied CD is missing its INSTALL directory.')
    cabinet = require_file(install, 'Game1.CAB')
    output.mkdir()
    for item in install.iterdir():
        if item.suffix.casefold() == '.cab':
            continue
        if item.is_dir():
            shutil.copytree(item, output / item.name)
        else:
            shutil.copy2(item, output / item.name)
    subprocess.run([seven_zip, 'x', '-y', '-bso0', '-bsp0', f'-o{output}', str(cabinet)],
                   check=True)
    for side, disc in ((1, allied), (2, soviet)):
        for name in DISC_FILES[side]:
            shutil.copy2(require_file(disc, name), output / name)
    for path in output.rglob('*'):
        # A mounted disc can mark even the copied executables read-only.
        path.chmod(path.stat().st_mode | stat.S_IWUSR)


def executable_stamp(path):
    with path.open('rb') as executable:
        header = executable.read(64)
        if len(header) != 64 or header[:2] != b'MZ':
            raise ValueError(f'{path} is not a Windows executable.')
        executable.seek(struct.unpack_from('<I', header, 60)[0])
        pe = executable.read(12)
    if len(pe) != 12 or pe[:4] != b'PE\0\0':
        raise ValueError(f'{path} has an invalid PE header.')
    return struct.unpack_from('<I', pe, 8)[0]


def check_install(directory):
    for name in REQUIRED:
        require_file(directory, name)
    if executable_stamp(require_file(directory, 'game.exe')) != RA2_STAMP:
        raise ValueError('The CD copy did not update to the supported Red Alert 2 1.006 build.')


def get_official_patch(local_patch):
    if local_patch:
        data = Path(local_patch).read_bytes()
        if hashlib.sha256(data).hexdigest() != PATCH_SHA256:
            raise ValueError('The selected patch differs from the verified English Westwood update.')
        return data

    print('Downloading the official English Westwood 1.006 update...', flush=True)
    for url in PATCH_MIRRORS:
        try:
            with urllib.request.urlopen(url, timeout=30) as response:
                data = response.read(4 * 1024 * 1024)
        except OSError as error:
            print(f'Could not download from {url}: {error}', flush=True)
            continue
        if hashlib.sha256(data).hexdigest() == PATCH_SHA256:
            return data
        print(f'The update from {url} did not match the verified English patch.', flush=True)
    raise ValueError('The update could not be downloaded and verified. Choose a local RA21006EN.EXE and try again.')


def read_discs(cd1, cd2, scratch, seven_zip, members=()):
    discs = {}
    for index, value in enumerate((cd1, cd2), start=1):
        print(f'Reading {value}...', flush=True)
        disc = media_directory(value, scratch / f'disc{index}', seven_zip, members)
        side = disc_number(disc)
        if side in discs:
            raise ValueError('Choose both the Allied and Soviet CDs (one of each).')
        discs[side] = disc
    return discs


def write_marker(path):
    path.write_text(json.dumps({'game': 'ra2', 'version': '1.006'}) + '\n', encoding='utf-8')


def import_disc_data(cd1, cd2, destination):
    # Keep the existing executable and game data. For an older Recomp build,
    # publish the same marker as a complete CD install only after verification.
    destination = destination.resolve(strict=True)
    if not destination.is_dir():
        raise ValueError('The selected Recomp installation has no game folder.')
    for name in ('game.exe', 'language.mix', 'ra2.mix'):
        if require_file(destination, name).stat().st_size == 0:
            raise ValueError(f'The existing game is missing valid {name}.')
    if executable_stamp(require_file(destination, 'game.exe')) != RA2_STAMP:
        raise ValueError('This installation must already use the supported Red Alert 2 1.006 executable.')
    seven_zip = find_7zip()
    with tempfile.TemporaryDirectory(prefix='.ra2-cd-', dir=destination.parent) as temp:
        scratch = Path(temp)
        members = tuple(name for files in DISC_FILES.values() for name in files)
        discs = read_discs(cd1, cd2, scratch, seven_zip, members)
        files = {}
        for side, names in DISC_FILES.items():
            for name in names:
                source = require_file(discs[side], name)
                target = named_child(destination, name)
                if source.stat().st_size == 0:
                    raise ValueError(f'The selected disc has an empty {name}.')
                if target.exists() or target.is_symlink():
                    if target.is_symlink() or not target.is_file() or target.stat().st_size == 0:
                        raise ValueError(f'Cannot use the existing {name}.')
                    if name.endswith('.dsk') and target.read_bytes() != source.read_bytes():
                        raise ValueError(f'The existing {name} differs from the selected disc.')
                else:
                    files[target] = source
        marker = destination / CD_MARKER
        if marker.is_symlink() or (marker.exists() and not marker.is_file()):
            raise ValueError('The CD marker is linked outside the installation.')
        created = []
        try:
            for target, source in files.items():
                if source.is_relative_to(scratch):
                    try:
                        # Both directories sit beside the selected game. Reuse
                        # the extracted file without another copy of large movies.
                        source.chmod(source.stat().st_mode | stat.S_IWUSR)
                        os.link(source, target)
                    except FileExistsError:
                        raise
                    except OSError:
                        pass  # Filesystems without hard links can still import.
                    else:
                        created.append(target)
                        continue
                with target.open('xb') as output:
                    created.append(target)
                    with source.open('rb') as image:
                        shutil.copyfileobj(image, output, length=1024 * 1024)
            check_install(destination)
            if not marker.exists():
                staged_marker = scratch / CD_MARKER
                write_marker(staged_marker)
                staged_marker.rename(marker)
        except (OSError, ValueError):
            for target in created:
                target.unlink(missing_ok=True)
            raise
    print(f'Red Alert 2 CD data ready at {destination}.', flush=True)


def prepare(cd1, cd2, destination, local_patch):
    # Reuse completed installs and leave any pre-existing manual install alone.
    if destination.exists() or destination.is_symlink():
        if not (destination / CD_MARKER).is_file():
            raise ValueError(f'{destination} already exists. Use a fresh Recomp folder for CD setup.')
        check_install(destination)
        print(f'Using the prepared Red Alert 2 CD install at {destination}.', flush=True)
        return
    seven_zip = find_7zip()
    with tempfile.TemporaryDirectory(prefix='.ra2-cd-', dir=destination.parent) as temp:
        scratch = Path(temp)
        discs = read_discs(cd1, cd2, scratch, seven_zip)
        staged = scratch / 'game'
        copy_game_files(discs[1], discs[2], staged, seven_zip)
        # RTPatch searches beside the installation for old files. Remove any
        # extracted duplicate executables before letting it scan the staging area.
        for extracted in (scratch / 'disc1', scratch / 'disc2'):
            if extracted.is_dir():
                shutil.rmtree(extracted)
        game = require_file(staged, 'game.exe')
        if executable_stamp(game) != RA2_STAMP:
            print('Applying the English 1.006 patch...', flush=True)
            apply_patch(staged, scratch, get_official_patch(local_patch))
            for name in ('EB1.mmx', 'EB2.mmx', 'EB3.mmx', 'EB4.mmx', 'EB5.mmx',
                         'amazon.mmx', 'invasion.mmx', 'launcher.txt', 'patch.doc'):
                added = scratch / name
                if added.is_file() and not (staged / name).exists():
                    added.rename(staged / name)
        check_install(staged)
        write_marker(staged / CD_MARKER)
        staged.rename(destination)
    print(f'Red Alert 2 CD files prepared at {destination}.', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cd1', required=True, help='first mounted disc or image')
    parser.add_argument('--cd2', required=True, help='second mounted disc or image')
    parser.add_argument('--add-media', action='store_true', help='import media into an existing installation')
    parser.add_argument('--patch', help='local official English RA21006EN.EXE')
    parser.add_argument('--output', type=Path, required=True, help='destination game directory')
    args = parser.parse_args()
    try:
        # Keep the destination itself unresolved so an existing symlink is detected.
        destination = args.output.parent.resolve(strict=True) / args.output.name
        if args.add_media:
            import_disc_data(args.cd1, args.cd2, destination)
        else:
            prepare(args.cd1, args.cd2, destination, args.patch)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f'CD setup failed: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
