"""Which build of the land battleship pack this source tree works with.

The hull, its guns and the two plugins share measured positions (native/landship_layout.h). Raise REVISION with any
change to that contract, then run tools/gen_landship_layout.py: every tool and both plugins refuse a pack of another
revision. It is separate from the main installer, which neither contains nor updates the pack."""

REVISION = 1223
REBUILD = ('Rebuild and install it: build.cmd; python tools/hydrate_steel_tide.py <new dir> --motion-only; '
           'python tools/make_land_battleship.py build <land-battleship.glb> --ac8 <new dir>/ac8 --maps <old bundle> '
           '--out <empty dir>; python tools/make_land_battleship.py install <empty dir>')


class StalePack(ValueError):
    """A pack of another build."""


def require(found, where):
    if found != REVISION:
        raise StalePack(f'{where}: land battleship pack revision {found if found is not None else "none"}, '
                        f'this build needs {REVISION}. {REBUILD}')
