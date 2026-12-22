"""Write native/landship_layout.h from the supplied land battleship GLB (private, so CI cannot run this)."""
from __future__ import annotations

import argparse
from pathlib import Path

import _paths  # noqa: F401
import gltf
import landship_layout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('glb', type=Path)
    parser.add_argument('--check', action='store_true', help='only compare the header with the model')
    args = parser.parse_args()
    layout = landship_layout.measure(gltf.read(str(args.glb)))
    if args.check:
        landship_layout.require_header(layout)
        return
    landship_layout.HEADER.write_text(landship_layout.header(layout), encoding='utf-8', newline='\n')
    print(f'Wrote {landship_layout.HEADER}')


if __name__ == '__main__':
    main()
