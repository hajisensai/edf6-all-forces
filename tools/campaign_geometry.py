"""Cache local map collision as oriented edf6sim obstacle boxes."""
import hashlib
import json
import math

import sim_export as sim
import nav_buildings
import shapely


def buildings(game, mac):
    name = mac.split('/')[-1].upper()
    files = [game.read('MAP',name),game.read('MAP',name[:-3]+'MAD')]
    digest = hashlib.sha256()
    for raw in files:
        digest.update(raw)
    path = sim.OUT/'geometry'/('v1-'+digest.hexdigest()+'.json')
    if path.exists():
        return json.loads(path.read_text())
    boxes = []
    for b in nav_buildings.extract(*files):
        for i,hull in enumerate(b.hulls):
            box = shapely.Polygon(hull).minimum_rotated_rectangle
            if box.area < 1:
                continue
            a,c,d = list(box.exterior.coords)[:3]
            boxes.append(dict(name=f'b{b.record}_{i}', center=list(box.centroid.coords[0]),
                              size=[math.dist(a,c),math.dist(c,d)], height=max(1.,float(b.height)),
                              angle_deg=math.degrees(math.atan2(c[1]-a[1],c[0]-a[0])),hp=5000))
    path.parent.mkdir(exist_ok=True,parents=True)
    path.write_text(json.dumps(boxes))
    return boxes
