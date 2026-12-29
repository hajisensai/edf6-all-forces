"""Build and own the complete Mushroom District map, mission placement and enemy resources.

The map's weather and navigation, and the enemy's Berserker and ant donors, are read from the player's game.
The campaign generator publishes the mission row only after installed_signature verifies its dependencies.
"""
from __future__ import annotations

import json
from pathlib import Path
from tempfile import TemporaryDirectory

import _paths  # noqa: F401
import edf41_maps
import ledger
import map_import
import obj_model
from i18n import tr
from modfiles import sha256, sha256_file

OWNER = 'mushroom_district'
MODEL_DIR = 'mushroom_district'
RMPA = 'MISSION/EDF6/AF_MUSHROOM_DISTRICT/MISSION.RMPA'
MANIFEST = '.edf6vc_mushroom_district.json'


def build(root: str) -> dict[str, bytes]:
    import mushroom_enemy
    import mushroom_map
    import mushroom_model

    if any(obj_model.model_dir(folder) is None for folder in (MODEL_DIR, mushroom_model.SOURCE_DIR)):
        print(tr('缺少巨菇城区模型包，跳过本关。', 'Mushroom District model pack missing; skipping its mission.'))
        return {}

    with TemporaryDirectory(prefix='edf6-mushroom-map-') as tmp:
        entry = mushroom_map.build(root, tmp)
        folder = Path(tmp) / map_import.MODEL_DIR
        files = map_import.install_files(mushroom_map.NAME, entry, str(folder), edf41_maps.Archives(root).read)
        files[RMPA] = (folder / entry['mission_rmpa']).read_bytes()
    for builder in (mushroom_model.build, mushroom_enemy.build):
        extra = builder(root)
        overlap = files.keys() & extra.keys()
        if overlap:
            raise ValueError(f'duplicate Mushroom District assets: {sorted(overlap)}')
        files.update(extra)
    inventory = {ledger.key(rel): sha256(data) for rel, data in files.items()}
    files[MANIFEST] = json.dumps(inventory, sort_keys=True, separators=(',', ':')).encode()
    return files


def installed_signature(root: str, *, keep_installed_terrain: bool = False) -> str | None:
    """The verified gameplay digest, including locally built map and donor-derived assets."""
    return verify_inventory(root, OWNER, MANIFEST, 'MAP/MI_MUSHROOM_DISTRICT.MAD' if keep_installed_terrain else None)


def verify_inventory(root, owner, manifest, preserved_mad=None):
    marker = Path(root) / 'Mods' / manifest
    if not marker.is_file():
        return None
    led = ledger.Ledger(root)
    raw = marker.read_bytes()
    digest = sha256(raw)
    if led.files.get(ledger.key(manifest), {}).get('sha') != digest:
        return None
    inventory = json.loads(raw)
    owned = set(led.owned_by(owner))
    if not inventory or set(inventory) | {ledger.key(manifest)} != owned:
        return None
    changed = set()
    for rel, expected in inventory.items():
        if not isinstance(rel, str) or '\\' in rel or ':' in rel or rel.startswith('/') or '..' in rel.split('/'):
            return None
        if sha256_file(led.disk(rel)) != expected:
            changed.add(rel)
    if changed:
        # Terrain underlay can rewrite MADs after the mission is indexed. Accept its
        # output only if its own memo proves that it was built from these source hashes.
        import make_map_underlay
        import rebuild_navigation
        # Keep the source inventory as the mission identity. An altered navigation
        # sidecar also needs the final pass's matching, ledger-owned receipt.
        changed = {rel for rel in changed if not rebuild_navigation.finalized(led, rel)}
        # Refreshing the menu for a different mission does not build terrain. The
        # installed map writer's exact final MAD hash survives a change of build cache.
        if (preserved_mad and changed == {preserved_mad}
                and led.written_by(owner, preserved_mad)):
            return digest
        if changed and not changed <= make_map_underlay.underlaid_files(root, led, inventory):
            return None
    return digest


def install(root: str, files: dict[str, bytes]) -> list[str]:
    return install_inventory(root, files, OWNER, MANIFEST)


def install_inventory(root, files, owner, manifest):
    led = ledger.Ledger(root)
    blocked = [path for path in files if led.blocked(owner, path)]
    if blocked:
        raise ValueError(f'{owner} 路径已被占用：{", ".join(blocked)}')
    previous = set(led.owned_by(owner))
    written = []
    # Publish the inventory last. An interrupted install cannot expose a partially built row.
    for rel in sorted(files, key=lambda rel: (rel == manifest, rel)):
        if ledger.key(rel) in previous and sha256_file(led.disk(rel)) == sha256(files[rel]):
            continue
        written.append(led.put(owner, rel, files[rel]))
    led.release(owner, sorted(previous - {ledger.key(rel) for rel in files}))
    return written


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(led.owned_by(OWNER)), writer=True)


if __name__ == '__main__':
    raise SystemExit('Run python tools/install_mushroom_district.py --help to stage or install the mission.')
