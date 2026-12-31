"""Resolve the comparison tools and verify the packaged Linux binaries."""

import hashlib
import os
from pathlib import Path
import platform
import shutil
import sys


BIN = Path(__file__).resolve().parent / 'bin'
BUNDLE = BIN / 'linux-x86_64'
NAMES = ('aigtocnf', 'MiniSat', 'CaDiCaL', 'Kissat')
MINISAT_LIB = 'libminisat.so.2'
BASELINE = BUNDLE / 'cirsat-baseline'
BASELINE_LABEL = 'pre-blocker-20261119-constant-false-fix'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def executable(path):
    found = shutil.which(os.path.expanduser(str(path)))
    if not found:
        raise ValueError('Missing executable: ' + str(path))
    return Path(found).resolve()


def native_bundle():
    return sys.platform == 'linux' and platform.machine().lower() in ('x86_64', 'amd64')


def verify(files):
    with (BIN / 'SHA256SUMS').open() as stream:
        sums = {name: digest for digest, name in (line.split() for line in stream if line.strip())}
    for path in files:
        if not path.is_file() or path.is_symlink():
            raise ValueError('Missing bundled file: ' + str(path))
        if sha(path) != sums.get(str(path.relative_to(BIN))):
            raise ValueError('Bundled file checksum mismatch: ' + str(path))


def resolve(config, system=False, explicit_config=False):
    """An explicitly supplied INI can replace individual bundled tools."""
    use_bundle = native_bundle() and not system
    tools = {}
    for name in NAMES:
        configured = config.get('tools', name, fallback='')
        if use_bundle and not (explicit_config and configured):
            tools[name] = BUNDLE / name.lower()
        else:
            tools[name] = executable(configured or name.lower())
    packaged = [path for path in tools.values() if path.parent == BUNDLE]
    if tools['MiniSat'] == BUNDLE / 'minisat':
        packaged.append(BUNDLE / MINISAT_LIB)
    if packaged:
        verify(packaged)
    for path in tools.values():
        if not os.access(str(path), os.X_OK):
            raise ValueError('Missing execute permission: ' + str(path))
    return tools


def environment(program):
    """Only the packaged MiniSat process needs the private shared library."""
    if program != BUNDLE / 'minisat':
        return None
    env = os.environ.copy()
    old = env.get('LD_LIBRARY_PATH')
    env['LD_LIBRARY_PATH'] = str(BUNDLE) + (os.pathsep + old if old else '')
    return env
