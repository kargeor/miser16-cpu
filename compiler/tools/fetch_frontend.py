#!/usr/bin/env python3
"""Build compiler/fe from pinned widcc sources. Optionally supply a local source tarball."""

import argparse
import hashlib
import os
from pathlib import Path
import sys
import tarfile
from urllib.request import urlopen

from widcc_port import adapt


REV = '3d8385c5841ed32a17f7d6b846ebcf7d1d958404'
URL = f'https://codeload.github.com/fuhsnn/widcc/tar.gz/{REV}'
DEST = Path(__file__).resolve().parents[1] / 'fe'

# Check each input before applying line edits. Archive metadata and compression can vary.
SHA256 = {
    'LICENSE':      'a68d1f4904f44e23e3be177cec44113d4c07e16ac398a1a7c305bfd53b024d36',
    'hashmap.c':    '55bc6c9881a2198512191ba23b1b44655946f7d3e7b8be74d43ee0ac45f06c27',
    'parse.c':      'b59543ddddda3e9f8e8394f7fa373b18be0060fe3ffb46eb36a5aeb0f7ea27c2',
    'preprocess.c': 'dabd58f45e671dc1fe7fc7ae645627c6d93f42e695121b21f928e544d24c31ba',
    'strings.c':    'cba04ae9be2135fe659dbdd250331ab5cf94addfe003c031f17d32514c67af0c',
    'tokenize.c':   'c877694bc3168c81aaecc3871f27f64411e0f31dcf5905fa85f12a1482350cbf',
    'type.c':       '85724b9d78b5f89c0b8eb5f7d7884837c429a0940ee4fce66fcda6f89b495cfe',
    'unicode.c':    'c8544ccf75cf8d9e20bae376f46d37f35f4d059c4930d676c9f2030a4a899659',
    'widcc.h':      '583a3acc2c15ec1f84fe081712e3d9dcc550e183e43185d847d5817937c18b56',
}


# Check generated files on subsequent offline builds too. Files that the
# port leaves unchanged, including the license, keep their upstream digests.
GENERATED = {
    **SHA256,
    'parse.c':      'd4eeaee724e78ce2cc591e6487835fa9b59b54bc5b52a4a6bb0f3eeb84b30331',
    'preprocess.c': '685f40cfb2ede111faf8884e4b6d3d6c8bad4fa24f37bbba27cfc740db20d60c',
    'tokenize.c':   '7b04135a9a021cb392595a20a0cc1fbc1d667365e08a6d87c2f320a4e496d33c',
    'type.c':       'a74192ebcd77ef68b52c2177e7421ad994b2f0d5eb76e7203e8eb2c9a75f38b3',
    'widcc.h':      '26f543168b35433946043a83ec3f5d4c224b7fd0a78b12003cebe62c53c791e2',
}


def fetch(archive):
    print(f'Reading {archive or URL}', flush=True)
    stream = archive.open('rb') if archive else urlopen(URL, timeout=60)
    files = {}
    with stream, tarfile.open(fileobj=stream, mode='r|gz') as tar:
        for member in tar:
            name = member.name.partition('/')[2]
            if name not in SHA256 or not member.isfile():
                continue
            if name in files or member.size > 1024 * 1024:
                sys.exit(f'Unexpected widcc archive entry: {name}')
            data = tar.extractfile(member).read()
            if hashlib.sha256(data).hexdigest() != SHA256[name]:
                sys.exit(f'Unexpected widcc source for {name}. Expected revision {REV}.')
            files[name] = data
    missing = SHA256.keys() - files.keys()
    if missing:
        sys.exit('Missing widcc files: ' + ', '.join(sorted(missing)))
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path, nargs='?', default=os.environ.get('WIDCC_ARCHIVE'),
                        help=f'local copy of {URL} (also settable with WIDCC_ARCHIVE)')
    args = parser.parse_args()
    paths = {name: DEST / ('LICENSE-widcc' if name == 'LICENSE' else name) for name in SHA256}
    missing = []
    for name, path in paths.items():
        if not path.exists():
            missing.append(name)
        elif not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != GENERATED[name]:
            sys.exit(f'Unexpected contents in {path}. Move fe/ aside and run make again to rebuild the front end.')
    if not missing:
        return
    try:
        sources = fetch(args.archive)
    except (OSError, tarfile.TarError) as exc:
        sys.exit(f'Could not load widcc: {exc}\nTo use a local copy run python3 tools/fetch_frontend.py /path/to/widcc.tar.gz')
    result = {name: adapt(name, sources[name]) for name in paths}
    for name, data in result.items():
        if hashlib.sha256(data).hexdigest() != GENERATED[name]:
            sys.exit(f'Unexpected output from widcc_port.py for {name}. Check the port and pinned hashes.')
    DEST.mkdir(exist_ok=True)
    for name in missing:
        with paths[name].open('xb') as out:
            out.write(result[name])


if __name__ == '__main__':
    main()
