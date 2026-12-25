"""The hi-res heights' ground (docs/notes/streamworld-data.md section 3.4). Copernicus DEM GLO-30 is a radar SURFACE model: a pixel over a
town or a wood is the roofs or the tree tops. The game stands real buildings on this height, so the bumps they made in it
have to go first. ground() is a progressive morphological filter (after Zhang et al. 2003) on the 32 m nodes:

  opening with discs of RADII nodes, growing: what a disc cannot fit under and stands more than STEP_M plus the terrain's own
  rise over the disc above the opening is not ground and drops to it;
  the terrain's rise is the steepest slope within REACH nodes on a broader opening (REACH past that opening's own disc, which
  flattens a ridge's top), so a ridge or a cone is its own neighbourhood's slope and stays; where that slope is past STEEP nothing is cut at all (a mountain wood keeps its canopy: it is as good as even
  there, and its buildings are few);
  what was cut, and flat land, is then smoothed over about 50 m (the radar's own noise is about 1-2 m).

What it cannot do: in a dense town no 30 m pixel sees the street, so the whole quarter stays some metres above the real ground
(measured against PLATEAU's building ground heights at Sakae: about 4 m, evenly). That is a level, not a bump: buildings and ground
share it.

Developer side only (tools/worldmap_hires.py ground); the installer copies the finished pack.
"""
from __future__ import annotations

import numpy as np
import scipy.ndimage as ni

import hires_format as hf

RADII = (1, 2, 3, 4, 6)   # nodes: things up to 13 nodes (about 400 m) across
BROAD = 8                 # nodes: the opening the terrain's own slope is read from
REACH = BROAD + 2         # nodes round one its terrain's slope is the steepest of
STEP_M = 1.0
STEEP = 0.20              # rise / run
FLAT = 0.12
SMOOTH = 1.5              # nodes, sigma
BARE_SITES = frozenset({'ergchebbi'})   # sand sea: no roof, no tree; its dunes are the ground


def _disc(r: int) -> np.ndarray:
    y, x = np.mgrid[-r:r + 1, -r:r + 1]
    return np.hypot(x, y) <= r + 0.3


def slope(h: np.ndarray) -> np.ndarray:
    gy, gx = np.gradient(ni.gaussian_filter(h, 2.0, mode='nearest'), float(hf.CELL_M))
    return np.hypot(gx, gy)


def ground(h: np.ndarray) -> np.ndarray:
    """Surface heights (metres, node grid) -> ground heights. Never above the surface by more than the smoothing's share."""
    h = np.asarray(h, dtype=np.float64)
    base = ni.median_filter(h, 3, mode='nearest')      # a lone low node would pull the openings down
    g = base
    # the terrain's own slope: under everything BROAD nodes can span, so a tower's flanks are not taken for a hill's
    terrain = slope(ni.grey_opening(base, footprint=_disc(BROAD), mode='nearest'))
    near = ni.maximum_filter(terrain, footprint=_disc(REACH), mode='nearest')
    for r in RADII:
        opened = ni.grey_opening(g, footprint=_disc(r), mode='nearest')
        g = np.where((near < STEEP) & (g - opened > STEP_M + near * r * hf.CELL_M), opened, g)
    cut = ni.gaussian_filter((base - g > 0).astype(np.float64), 1.0, mode='nearest')
    level = ni.maximum_filter(slope(g), footprint=_disc(1), mode='nearest')   # a crest's own node is level too: ask round it
    w = np.maximum(np.clip(1.0 - level / FLAT, 0.0, 1.0), np.clip(cut, 0.0, 1.0))
    # untouched steep land keeps the source's own nodes (no median): ridges and valley floors stay sharp
    return np.where(base - g > 0, g, h) * (1.0 - w) + ni.gaussian_filter(g, SMOOTH, mode='nearest') * w
