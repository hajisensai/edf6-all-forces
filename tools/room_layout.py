"""Takes back the room's and the HQ's layouts older versions installed (owner `roomui` in the ledger).

Until 2027-01-01 the stock menus of both screens could be shown, and two files under <game>/Mods/UI
(LYT_HUIONLINEROOM.SGO, LYT_HUIHQMAIN.SGO) added a native 整备 button to them; before 2026-11-24 a texture and a dialog box
(EDF6VC_WHITE.DDS, EDF6VC_LOADOUTBOX.SGO) went with the menu of that time. 整备 (src/armory.h) is the picture of both screens
now and reads no layout: an install and an uninstall both release whatever the ledger records as this owner's (deleted
while it is what we wrote, kept when someone changed it since; a file nobody recorded, or another mod's, is not touched).

  python tools/room_layout.py [game dir]
"""
from __future__ import annotations

import sys

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import ledger  # noqa: E402
import rootcpk  # noqa: E402
from i18n import tr  # noqa: E402

OWNER = 'roomui'   # pylib/ledger.py OWNERS


def remove(root: str) -> tuple[list[str], list[str]]:
    """(deleted, kept: changed by someone else since)."""
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=False)


def main(argv: list[str]) -> int:
    deleted, kept = remove(argv[0] if argv else rootcpk.DEFAULT_GAME)
    for path in deleted:
        print(tr('删除', 'Deleted'), path)
    for path in kept:
        print(tr('保留（已被别人改过）', 'Kept (changed by someone else)'), path)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
