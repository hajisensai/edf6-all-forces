"""Cockpit fits for the plugin's own vehicles, by the stem of the model their generator makes (tools/make_<x>.py
build() -> cockpits.graft_files: OBJECT/<STEM>.MRAB). Generated models need no DIGESTS: their geometry is this repo's.

The plugin's aircraft inherited the V506's seat locator (操縦席１ at (0, 1.45, 1.1): no eye in any of them), so each
cockpit's eye was found in its own model where its canopy, cockpit bump or bridge is (tmp/stations/STATIONS.md for
the bones; the room round each eye measured on the generated model as tools/cockpit_fit.py --probe measures a stock
one, quoted per row as metres left, right, up, down, ahead, back), and checked with
`tools/cockpit_preview.py <STEM> --generator <tool>` (the seat's view, the vehicle from outside).

The requested gunship's and the transport helicopter's models are the stock ones they fly, under names of
their own (tools/make_jets.py): EDF6VC_GUNSHIP the stock BOMBER401's geometry as it is, its mesh
skinned (pylib/jet_models.py STOCK_COPIES: the stock is rigid, and a cockpit measures its room against skinned meshes),
EDF6VC_HELI_TRANSPORT the stock VEHICLE410_HELI archive byte for byte (its digest the 410's: make_jets
heli_transport_model).
"""
from __future__ import annotations

import cockpit_kits_plugin as plugin_kits
from cockpit_fits_air import FITS as _AIR
from cockpit_fits_ground import FITS as _GROUND
from cockpit_fits_mech import FITS as _MECH
from cockpits import Fit
import xm_units
import xm_walker

Vec3 = tuple[float, float, float]


def _hold(bone: str, first: Vec3, seats: range) -> tuple[Fit, ...]:
    """Passengers on the C-130J hold's two troop-seat runs (cockpit_kits_plugin HOLD, at HOLD_SCALE): the first
    (`first`, facing across: yaw 90, toward +x) draws the hold (plane_hold); the others are eyes in it where its seats
    are at that scale: on his run beside him (HOLD_ALONG, toward the tail: -z), on the far run (HOLD_ACROSS ahead of
    him, facing back across: yaw -90) at HOLD_FAR_ALONG, in seat order."""
    x, y, z = first
    k = plugin_kits.HOLD_SCALE
    spots = ([(first, 90.0)] + [((x, y, z - a * k), 90.0) for a in plugin_kits.HOLD_ALONG]
             + [((x + plugin_kits.HOLD_ACROSS * k, y, z - a * k), -90.0) for a in plugin_kits.HOLD_FAR_ALONG])
    return _seated(bone, spots, seats, 'plane_hold')


def _heli_cabin(bone: str, first: Vec3, seats: range) -> tuple[Fit, ...]:
    """Passengers in the UH-60M cabin (cockpit_kits_plugin CABIN, at CABIN_SCALE): the first (`first`, in the
    forward-facing row: yaw 0) draws the cabin (heli_cabin); the others are eyes in its seats at that scale
    (CABIN_SEATS: left, ahead of the first one's eye at full size, their facing), in seat order."""
    x, y, z = first
    k = plugin_kits.CABIN_SCALE
    spots = [(first, 0.0)] + [((x + left * k, y, z + ahead * k), yaw) for left, ahead, yaw in plugin_kits.CABIN_SEATS]
    return _seated(bone, spots, seats, 'heli_cabin')


def _seated(bone: str, spots: list[tuple[Vec3, float]], seats: range, kit: str) -> tuple[Fit, ...]:
    """The first of `spots` (eye, yaw) draws `kit`, the rest are passengers' eyes in it, one per seat."""
    if len(spots) < len(seats):
        raise ValueError(f'{len(spots)} passenger places for seats {seats}')
    return tuple(Fit(seat, bone, (round(eye[0], 4), round(eye[1], 4), round(eye[2], 4)),
                     kit if n == 0 else 'passenger', yaw)
                 for n, (seat, (eye, yaw)) in enumerate(zip(seats, spots)))


# The stock BOMBER401 (the requested gunship's hull, jet_models.STOCK_COPIES: its own frame, the belly 0.127 m over the
# origin): the flight deck in the cockpit bump, the pilot in the left seat (room 4.16, 5.16, 0.64, 2.67, 2.87, 4.35: the
# hull is a hall; under the bump's low roof the deck is scaled down). (Its hold carried the paratroop plane's passengers
# until that plane became the model pack's C-130, 2026-11-10.)
_B401_DECK = (0.5, 3.03, 4.0)
_C130_DECK = (0.6, 3.0, 10.0)
_C130_HOLD = (-0.9, 2.2, 3.0)
# The 410's cabin (the transport helicopter's): the first passenger in the forward-facing row right of the middle, the
# box the hull closes round him 0.98 m left, 0.68 right, 0.73 up, 0.83 down, 1.98 ahead, 0.83 behind (its cabin doors
# stand open behind that); the UH-60M's cabin at CABIN_SCALE fits it (its walls 0.92 / 0.63 m out, its floor 0.73 m
# down, the cockpit 1.9 m ahead), its rearmost row cut off.
_410_CABIN = (-0.15, 1.9, 0.3)

FITS: dict[str, tuple[Fit, ...]] = {
    'EDF6VC_SEDAN': (Fit(0, 'body', (-.35, 1.19, .12), 'sedan_cab'),),
    # The aura trucks (tools/make_aura_vehicles.py): the stock kei truck's model, its seats as the stock truck's.
    **{stem: _GROUND['V512_KEITRUCK'] for stem in ('EDF6VC_AURA_CMD', 'EDF6VC_AURA_REP', 'EDF6VC_AURA_AMO')},
    # The player's and the NPC interceptors and the enemy fighter (BOMBER501's mesh at 0.65): the front seat of the
    # painted tandem canopy (room 0.77, 0.77, 0.35, 0.77, 3.15, 14.46). Every fighter sits in War Thunder's F-16A
    # Block 15 cockpit (cockpit_kits_plugin jet_f16; the user, 2026-10-14: "座舱和模型干脆直接也搬战雷的吧").
    'EDF6VC_INTERCEPTOR': (Fit(0, 'bomber501', (0.0, 1.8, 6.8), 'jet_f16'),),
    # The fighter and the strike jet (BOMBER501 at full size): the same seat scaled (room 1.19, 1.19, 0.54, 1.18,
    # 4.84, 22.25).
    'EDF6VC_JET': (Fit(0, 'bomber501', (0.0, 2.77, 10.46), 'jet_f16'),),
    # The multirole (BOMBER401 at 0.5): the cockpit bump over the wing's leading edge (room 2.18, 2.18, 0.32, 1.32,
    # 1.94, 1.71; lower, the nose gear's struts stand over the panel). The bump is narrow: seen along the diagonals the
    # box round the eye is closed only 0.23 m either side and 0.18 m up, so it takes the narrow cockpit (scaled to it).
    # x 2 mm off the centre plane: a point exactly on it is seen through the seam of the hull's two halves.
    'EDF6VC_MULTIROLE': (Fit(0, 'bomber401', (0.002, 2.0, 1.6), 'jet_f16_narrow'),),
    # The Primer fighter: low in the body under its red canopy (room 2.06, 2.07, 0.43, 1.97, 3.76, 4.39; in the canopy
    # itself its floor is 0.04 m under the eye). Its canopy's frame is the model's own: seen from the seat it arches
    # overhead and its rim crosses the view a little over the horizon.
    'EDF6VC_PRIMER_FIGHTER': (Fit(0, 'body', (0.0, 2.2, 0.4), 'jet_f16'),),
    # The drones (blast / doll / airstrike): nobody aboard; the seat sees the nose camera's monitor.
    'EDF6VC_DRONE': (Fit(0, 'body', (0.0, 1.3, 2.4), 'remote_display'),),
    # The air carrier (V508 at 1.6): a flight deck in the nose, the pilot left (room 2.23, 2.24, 1.83, 2.81, 2.30,
    # 56.75 at the centre line).
    'EDF6VC_CARRIER': (Fit(0, 'body', (0.5, 9.0, 26.0), 'plane_deck'),),
    # The submarine carrier (EV603_MARINE): the bridge high in the tower's front (room 10.6, 10.6, 7.6, 54.5, 6.6, 61.9:
    # the tower is hollow; the deck takes what it wants).
    'EDF6VC_SUB': (Fit(0, 'body', (0.5, 332.0, -192.0), 'plane_deck'),),
    # The Katyusha: the V607 truck's cab (the same room as the stock truck's: 1.97, 0.77, 1.13, 0.68, 0.94, 1.21); its
    # driver fires the launcher, its read-outs on the cab's screens.
    'EDF6VC_KATYUSHA': (Fit(0, 'body', (-0.6, 2.05, 3.0), 'truck_cab'),),
    # The sidecar: the Freed bike's rider (the bike's own crouched eye; the stock dashboard stays). It has no second
    # seat: the sidecar carries no crew.
    'EDF6VC_SIDECAR': (Fit(0, 'body', (0.0, 1.586, -0.069), 'bike_rider'),),
    # The twin-gun artillery: the gunner in the turret between the two guns, high under its roof (room after the
    # station came in off the roof 0.74, 0.75, 0.23, 1.27, 1.52, 0.58): lower, at the guns' height, their breeches'
    # angular backs filled the sight; from up here the view runs ahead between them.
    'EDF6VC_ARTILLERY': (Fit(0, 'cannon_main', (0.0, 2.65, -0.3), 'tank_gunner'),),
    # The Vehicler's own tracked models use the same remote display as other V603 conversions.
    'EDF6VC_ZW_HSTVL': (Fit(0, 'cannon_main', (-0.45, 2.60, 1.0), 'remote_display'),),
    'EDF6VC_ZW_M247': (Fit(0, 'cannon_main', (-0.80, 3.40, 0.0), 'remote_display'),),
    'EDF6VC_ZW_MBT70': (Fit(0, 'cannon_main', (-0.80, 3.00, 1.0), 'remote_display'),),
    # The BMPT (tools/make_bmpt.py; its War Thunder model, pylib/wt_tracked.py, models/wt_bmpt; the Kepler's class: one
    # seat, its driver lays the guns): the Terminator's weapon module is unmanned, its crew in the hull see it through
    # the gunner's sight. The seat sees that sight's picture (remote_display), the eye at the gunner sight's window on
    # the weapon module's left (model.json part cannon_main.wt_optic_glass_c, x 0.34..0.55, y 1.96..2.16, its face at
    # z -0.04), brought out past the front edge of the sight's hood (its walls at x 0.30..0.35 / 0.55..0.60 reach
    # z 0.15; from inside it they framed the view), on the turret's yaw bone, the twin 30 mm guns (x +-0.17, y 2.47) up
    # on its right. Measured with tools/cockpit_preview.py on the War Thunder geometry (2026-10-24); the procedural
    # fallback model (models/wt_bmpt missing) is not what this eye was fitted to.
    'EDF6VC_BMPT': (Fit(0, 'cannon_main', (0.445, 2.06, 0.17), 'remote_display'),),
    # The M163 (tools/make_vulcan.py; its War Thunder model, models/wt_m163): its operator sits in the open-topped
    # turret's well behind the M61 (the model's seat right below the eye, the gun's receiver ahead of it topping out at
    # y 2.76, the turret structure on the left from x 0.3 and the range radar on the right at x -0.8..-1.4), his head
    # above the receiver, the barrels straight ahead, the radar's housing on his right. Measured as the BMPT's.
    'EDF6VC_VULCAN': (Fit(0, 'cannon_main', (0.05, 2.95, -0.65), 'open_rider'),),
    # The quad Vulcan (pylib/quadvulcan_model.py): the M163's turret and seat, its four guns in a block round the one
    # gun's axis (their tops y 2.62, under this eye): the M163's operator's eye.
    'EDF6VC_QUADVULCAN': (Fit(0, 'cannon_main', (0.05, 2.95, -0.65), 'open_rider'),),
    # The fixed emplacements (pylib/emplacement_model.py: the Dreadnought's turrets, no crew space in them): the gunner
    # sees a camera's picture (remote_display) on the turret, over its guns and behind their trunnions (the spec's
    # 'eye', tests/test_emplacement.py holds these to it). Every remote_display eye here is where its gun's aim line
    # stays clear of the model over the whole elevation range (tests/gun_camera_sweep_guard.py): on the turret where the
    # guns rise ahead of it, on the gun's pitch hinge where they would swing through it (the Patriot, the TOS-1).
    'EDF6VC_EMP_MID': (Fit(0, 'cannon_main', (0.0, 9.07, -0.113), 'remote_display'),),
    'EDF6VC_EMP_SHORT': (Fit(0, 'cannon_main', (0.0, 8.173, -1.534), 'remote_display'),),
    'EDF6VC_EMP_LONG': (Fit(0, 'cannon_main', (0.0, 8.854, -3.728), 'remote_display'),),
    # The Phalanx: the camera on top of the radome (its top y 6.0, x -0.41..0.41), clear of it looking up at the sky.
    'EDF6VC_CIWS_PHALANX': (Fit(0, 'cannon_main', (0.0, 6.35, 0.3), 'remote_display'),),
    'EDF6VC_FLAK88': (Fit(0, 'cannon_main', (-0.222, 5.661, -4.502), 'remote_display'),),
    'EDF6VC_GDF005': (Fit(0, 'cannon_main', (0.0, 4.336, -0.326), 'remote_display'),),
    'EDF6VC_LASER': (Fit(0, 'cannon_main', (0.0, 5.3, -2.119), 'remote_display'),),
    'EDF6VC_RAILGUN': (Fit(0, 'cannon_main', (0.0, 6.6, -3.889), 'remote_display'),),
    # The Patriot (models/emp_patriot): a camera over the canister pack's back end (its top y 5.48 there, the pack's
    # trunnion at z -4.3 below), looking along the pack; beside it the pack filled half the view (2026-10-24 preview).
    # On the pack's pitch hinge (cannon_l), not the turret: the pack pivots at its foot behind the eye, so on the turret
    # the raised pack swung through the eye from 26 deg up (pylib/cockpit_sweep.py; tests/gun_camera_sweep_guard.py).
    'EDF6VC_PATRIOT': (Fit(0, 'cannon_l', (0.0, 5.9, -4.0), 'remote_display'),),
    # The 2S6 (tools/make_tunguska.py; its War Thunder model, models/wt_tunguska): the gunner's sight's picture
    # (remote_display), the eye at the front of its sight head on the turret roof (node optic_turret_05: x 0.17..0.64,
    # y 2.99..3.55, its face at z 0.83), the guns down on both sides, the tracking radar ahead.
    'EDF6VC_TUNGUSKA': (Fit(0, 'cannon_main', (0.40, 3.30, 0.90), 'remote_display'),),
    # The PzH 2000 and the Sturmtiger (their War Thunder models): the gunner's sight's picture over the gun, on what
    # lays it: the PzH's turret roof ahead of its hatches (the roof y 3.15, its front z -0.2), the Sturmtiger's
    # casemate roof over its ball mount (the roof y 2.81, the face z 1.2; the mount turns +-10 deg with this eye).
    'EDF6VC_PZH2000': (Fit(0, 'cannon_main', (0.55, 3.35, -0.45), 'remote_display'),),
    'EDF6VC_STURMTIGER': (Fit(0, 'cannon_main', (0.30, 3.00, 0.95), 'remote_display'),),
    # The Apocalypse (models/wt_apocalypse): the sight's picture from its turret roof's front over the twin guns (the
    # roof y 3.4 there, the guns' axis y 2.76 below and ahead, the missile pods either side).
    'EDF6VC_APOCALYPSE': (Fit(0, 'cannon_main', (0.0, 3.75, 2.6), 'remote_display'),),
    # The TOS-1 (models/wt_tos1): a camera over the launcher pack's back end (its top y 3.08, its trunnion at z -2.70),
    # looking along the pack; beside it the pack's flank filled a third of the view (2026-10-24 preview). On the pack's
    # pitch hinge (cannon_l) so it rises with the pack and that view holds at every elevation: on the turret (cannon_main)
    # the eye stayed put while the pack, pivoting at its foot 1.9 m under and 0.3 m behind the eye, swung up through it
    # from 31 deg (the user, 2026-10-27: 「抬炮管以后看不见前面了」; pylib/cockpit_sweep.py, tests/gun_camera_sweep_guard.py).
    'EDF6VC_TOS1': (Fit(0, 'cannon_l', (0.0, 3.5, -2.4), 'remote_display'),),
    # The drill tank: from inside its turret the drill and its mount fill every view ahead (the imported model is
    # modelled inside; a tank_gunner station's sight looked at the mount's back wall from every place tried), so its
    # one seat sees a camera's monitor (remote_display): the camera on the turret's right flank beside the drill,
    # looking ahead past it (the drill at the view's left edge).
    'EDF6VC_DRILL': (Fit(0, 'cannon_main', (-1.9, 2.6, 1.5), 'remote_display'),),
    # The Sazabi: the user's model is modelled inside (armour plates, joints, the head's cables overlap through the
    # chest), so from any eye in its chest or head the plates' inner faces fill the view (a mech pod at (0, 16.6, 0.5)
    # in the chest looked into the collar's armour). Its pilot sees the monoeye camera's picture instead, as a
    # Gundam's panoramic monitor does (remote_display): the camera before the head's face, looking ahead over the
    # chest.
    'EDF6VC_SAZABI': (Fit(0, 'sz_head', (0.0, 20.4, 2.4), 'remote_display'),),
    # The gunship's pilot and side gunner (its guns are the plugin's shells leaving from beside the airframe: his seat
    # sees the gun camera's monitor, on the left flank).
    'EDF6VC_GUNSHIP': (
        Fit(0, 'bomber401', _B401_DECK, 'plane_deck_gun'),
        Fit(1, 'bomber401', (2.6, 1.73, 1.0), 'remote_display', 90.0),
    ),
    # The support's AC-130 and C-130 (pylib/c130_model.py: the model pack's, FlightGear's C-130 stood on its belly, centred;
    # +x its left, the nose +z 14.8). Read off the model's hull (2026-11-10): the windscreen's glass z 12.2-13.6, y 2.2-4.0;
    # the hold's skin x -2.05 .. 2.05, y 0.0 .. 4.7. The pilot in the left seat (room 1.38, 2.58, 1.57, 2.62, 3.1 left,
    # right, up, down, ahead: an eye nearer the windscreen showed the deck's panel through the nose); the gunner on the left
    # flank between the 25 mm gatlings (z 6.6-8.2) and the 40 mm (z -2.2 .. -1.8), facing out (yaw 90) on the gun camera's
    # monitor; the passengers on the hold's right-hand troop seats looking across (room 3.31 left, 1.51 right, 2.34 up,
    # 1.85 down). Their look in the game is to be confirmed (docs/feature-support-jet-models.md §6).
    'EDF6VC_C130_GUNSHIP': (
        Fit(0, 'c130_hull', _C130_DECK, 'plane_deck_gun'),
        Fit(1, 'c130_hull', (1.5, 2.4, 3.0), 'remote_display', 90.0),
    ),
    'EDF6VC_C130_TRANSPORT': (Fit(0, 'c130_hull', _C130_DECK, 'plane_deck'),) + _hold('c130_hull', _C130_HOLD, range(1, 13)),
    # The support's air carriers (pylib/helicarrier_model.py: the model pack's Helicarrier, 80 m, stood on its lowest point;
    # +x its left, the bow +z 40). The pilot on the island's bridge (the island off the deck's starboard edge, read off the
    # hull 2026-11-10: x -6.1 .. -2.8, z -21.7 .. -13.0, its top y 16.4; room 1.0, 1.95, 1.89, 2.72, 2.99, 2.03 left, right,
    # up, down, ahead, back: cockpits.clearance; the island's front is open higher up). The C-130J's flight deck
    # (plane_deck) still crossed the island's slanted walls after every shrink: he commands from the monitor (the drones'
    # and the gunship gunner's remote_display), as the carrier's drones are what fights.
    'EDF6VC_HELICARRIER': (Fit(0, 'hc_hull', (-4.0, 12.5, -19.0), 'remote_display'),),
    # The support's real jets (pylib/real_jet_model.py: the model pack's A-10, J-20, MiG-31, J-16, standing on their
    # lowest point, centred; +x their left, the nose +z): the pilot under the model's own canopy, in the fighters'
    # cockpit (jet_f16: the native canopy and cabin round the eye are the shell cockpit_shell hides from the seat; the
    # opaque canopy is one-sided, facing out). Read off the hulls (tools/prep_real_jets.py, its canopy floors out;
    # 2026-12-11; room left, right, up, down, ahead, back: cockpits.clearance): the A-10's bubble (glass top y 2.79 at
    # z 4.75-5.0; the windscreen's foot z 5.8; an empty tub; room 0.39, 0.39, 0.34, 1.82, 1.08, 1.53); the J-20's
    # canopy (top y 2.65 at z 6.0-6.25; its native seat's back z 5.5-5.6, the panel z 6.95; 0.45, 0.45, 0.27, 0.74, 1.0,
    # 0.4); the MiG-31's front seat (its canopy top y 2.99 at z 4-4.75, the windscreen from z 5.2; the front seat's back
    # z 4.25-4.45, the rear seat's 2.6-2.8; 0.44, 0.44, 0.28, 0.81, 0.93, 0.41); the J-16's front seat (its glass tube's
    # top y 2.6 there, the windscreen from z 6.6, the front seat's back z 5.75-6.1, the rear seat's 4.0-4.3; the tube's
    # centre x 0.02; 0.35, 0.35, 0.32, 0.46, 0.75, 0.21). make_real_jets.check holds the canopy round each eye hidden from
    # the seat.
    'EDF6VC_REALJET_A10': (Fit(0, 'rj_hull', (0.002, 2.45, 4.75), 'jet_f16_narrow'),),
    'EDF6VC_REALJET_J20': (Fit(0, 'rj_hull', (0.002, 2.38, 6.05), 'jet_f16'),),
    'EDF6VC_REALJET_MIG31': (Fit(0, 'rj_hull', (0.002, 2.7, 4.85), 'jet_f16'),),
    'EDF6VC_REALJET_J16': (Fit(0, 'rj_hull', (0.022, 2.25, 6.2), 'jet_f16'),),
    # The transport helicopter (410 with ten passengers): the stock 410's pilot and pod guns (pylib/cockpit_fits_air.py
    # VEHICLE410_HELI, the same model) and its cabin's passengers in the UH-60M's troop seats.
    'EDF6VC_HELI_TRANSPORT': _AIR['VEHICLE410_HELI'] + _heli_cabin('body', _410_CABIN, range(3, 13)),
}
# The X-Morph units (pylib/xm_units.py eye(), eye_bone): the gunner's sight camera over the gun (remote_display), as
# the War Thunder tanks'; on the gun's pitch hinge where the raised gun would cross it on the turret (2026-10-27: the
# medium tanks from 45-47 deg, the shield generator's eye inside its gun at rest; tests/gun_camera_sweep_guard.py).
FITS.update({f'EDF6VC_{u.key.upper()}': (Fit(0, u.eye_bone, xm_units.eye(u), 'remote_display'),)
             for u in xm_units.v603()})
# ... and a car's (xm_units car): its driver's eye in its cab kit (xm_units.Unit.cab), as the Katyusha's truck cab.
FITS.update({f'EDF6VC_{u.key.upper()}': (Fit(0, 'body', u.eye, u.cab),) for u in xm_units.v512()})
# The X-Morph walkers (pylib/xm_walker.py): the host's skeleton and seats, so the host model's cockpits (the Begaruta's
# enclosed station, the Proteus's gunners' remote displays) on the same bones. The heavy mech's turret is not the
# Proteus's neck pod (its enclosed kit crosses the X-Morph turret): its pilot's sight over the turret's front slope
# (the turret's front at x 0 reaches z 2.8 at y 14, behind z 0 above y 15; its roof y 17.4).
FITS.update({f'EDF6VC_{key.upper()}': _MECH[host] for key, host in xm_walker.COCKPITS.items()})
FITS['EDF6VC_XM_LARGE_MECH'] = ((Fit(0, 'neck', (0.0, 15.6, 1.0), 'remote_display'),)
                                + tuple(f for f in _MECH['V614_PROTEUS_MK2'] if f.seat))
DIGESTS: dict[str, str] = {}
