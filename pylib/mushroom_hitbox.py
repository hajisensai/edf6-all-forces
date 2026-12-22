"""Fit the climbing ant's animated damage proxies to the district mushroom."""
from __future__ import annotations

import math

import numpy as np

import gltf
import hkshape
import jet_models
import mushroom_model as model
import ragdoll_fit as rf
import sgo
import shkt_check


FILE = 'EDF6VC_MUSHROOM.SHKT'
DONOR = 'RagdollTest_ari_has_hka.shkt'
IDENTITY = (0., 0., 0., 1.)


def _geometry():
    scene, names = model._geometry(model._source_path())
    parts = {name: scene.positions[np.unique(scene.triangles[scene.mesh == i])] * model.SCALE
             for i, name in enumerate(names)}
    stem = np.vstack([parts[name] for name in ('Bulb and fluted stalk', 'Rounded underside of bulb', 'Pleated mantle')])
    height = stem[:, 1] / model.SCALE
    # Adjacent bands overlap by one ring, so a thin slice between two mesh rings stays hittable.
    groups = {
        'kosi': ('kosi', [stem[height < 2.85]]),
        'hara': ('ms_stem_low', [stem[(height > 2.50) & (height < 4.85)]]),
        'siri': ('ms_stem_high', [stem[height > 4.50]]),
        # Keep the mouth separate so its forward reach does not inflate the entire cap.
        'kao': ('ms_head', [np.vstack([parts[n] for n in ('Marked dorsal carapace',
                'Dark tissue below carapace', 'Radial underside', 'Rim bridge 0', 'Rim bridge 1')]),
                np.vstack([parts[n] for n in ('Mouth pad', 'Mouth throat', 'Mouth rim')])]),
    }
    for suffix, sign in [('l', '-1'), ('r', '1')]:
        plate = parts[suffix.upper() + ' marked jaw plate']
        z = plate[:, 2] / model.SCALE
        groups['syokaku2_' + suffix] = ('ms_cap_' + suffix,
            [plate[z < -.42], plate[(z > -.55) & (z < .55)], plate[z > .42]])
        groups['syokaku1_' + suffix] = ('ms_arm_' + suffix, [parts['Hinge ' + sign + ' 0']])
        groups['ago_' + suffix] = ('ms_eye_' + suffix, [parts['Eyestalk ' + sign],
            np.vstack([parts['Red eye ' + sign], parts['Eye socket ' + sign]])])
    return groups


def _hull(tf, points, frame):
    # Surface supports sampled around the actual mesh keep each convex under Havok's
    # one-byte hull-index limit. Preserve the silhouette in side, top and oblique views.
    directions = [(math.cos(a), y, math.sin(a)) for a in np.arange(16)*math.tau/16
                  for y in (-1., -.3, 0., .3, 1.)] + [(0., -1., 0.), (0., 1., 0.)]
    points = points[np.unique(gltf.mul(points, np.asarray(directions).T).argmax(axis=0))]
    local = gltf.mul(points - np.asarray(frame.t), np.asarray(rf.axes(frame.q)).T)
    return hkshape.write_convex(tf, hkshape.convex_data(local.tolist(), .025))


def _fit(md, source, blob):
    return fit_proxies(md, source, blob, _geometry(), ('ms_cap_', 'ms_arm_'))


def fit_proxies(md, source, blob, geometry, shared_filter):
    """Refit GiantAnt proxy shapes, pivots, reference pose and both animation maps."""
    skeleton = rf.Shkt(source)
    tf = skeleton.physics.tf
    version, bindings = sgo.read(blob)
    bones = rf.bone_frames(md)
    head_filter = skeleton.bodies[skeleton.index['RagDollProxys.kao']].src.filter_info
    head_group = (head_filter >> 5) & 31
    changed = {}
    for proxy, (name, groups) in geometry.items():
        key = 'RagDollProxys.' + proxy
        index = skeleton.index[key]
        skeleton.set_position(index, bones[name][0])
        body = skeleton.bodies[index]
        children = [(IDENTITY, (0., 0., 0.), _hull(tf, points, body.frame)) for points in groups]
        body.src.set_shape(hkshape.write_compound(tf, children, keep=body.src.shape))
        body.src.value['massDistribution'].set_target(None)
        if name.startswith(shared_filter):
            # Folded plates touch the central shell and their telescoping hinges.
            # Give the assembly one internal no-collide subgroup, keeping the
            # actor's group and external hit layers (and all leg filters) intact.
            info = (body.src.filter_info & ~(0x3ff << 5)) | head_group << 5 | head_group << 10
            body.src.value['collisionFilterInfo'].set_int(info)
        changed[key] = name

    # Preserve each body orientation and mass, and move the pivots with the mesh.
    for joint in skeleton.joints:
        child, parent = skeleton.bodies[joint.child], skeleton.bodies[joint.parent]
        if child.name not in changed:
            continue
        skeleton.set_pivot(joint, 'A', (0., 0., 0.))
        skeleton.set_pivot(joint, 'B', rf.rot(rf.conj(parent.frame.q), rf.sub(child.frame.t, parent.frame.t)))
    for i, parent in enumerate(skeleton.parents):
        child = skeleton.bodies[skeleton.bone_body[i]]
        if parent >= 0 and child.name in changed:
            frame = skeleton.bodies[skeleton.bone_body[parent]].frame
            skeleton.set_ref_t(i, rf.rot(rf.conj(frame.q), rf.sub(child.frame.t, frame.t)))

    for key, reverse in [('ragdoll_from_animation', False), ('animation_from_ragdoll', True)]:
        for link in rf.links(bindings, key):
            proxy = link.src if reverse else link.dst
            old_bone = link.dst if reverse else link.src
            # kosi also carries globalSRT with a non-zero offset. Only its primary link is replaced.
            if proxy not in changed or proxy != 'RagDollProxys.' + old_bone:
                continue
            name = changed[proxy]
            bone_q = rf._bone_q(bones[name][1])
            proxy_q = skeleton.bodies[skeleton.index[proxy]].frame.q
            q = rf.qmul(rf.conj(bone_q), proxy_q)
            link.entry[0][1 if reverse else 0] = name
            link.entry[1] = [0., 0., 0.]
            link.entry[2] = list(rf.conj(q) if reverse else q)
    shkt, bound = skeleton.bytes(), sgo.write_depth_first(version, bindings)
    problems = rf.problems(md, shkt, bound)
    if problems:
        raise ValueError('GiantAnt ragdoll: ' + ', '.join(problems))
    return shkt, bound


def enlarge(md, source, blob, factor):
    """The fitted ragdoll grown about the actor's origin: bodies, hulls, joint pivots, reference pose and the bindings'
    offsets. Masses stay the donor's."""
    def grown(v):
        return tuple(x*factor for x in v)

    skeleton = rf.Shkt(source)
    tf = skeleton.physics.tf
    for i, body in enumerate(skeleton.bodies):
        skeleton.set_position(i, grown(body.frame.t))
        children = []
        for rotation, offset, _, shape in hkshape.instances(body.src.shape):
            radius, _, _ = hkshape.convex_hull(shape)
            hull = hkshape.read_hull(shape)
            hull.vertices[:] = [grown(v) for v in hull.vertices]
            hull.planes[:] = [(*plane[:3], plane[3]*factor) for plane in hull.planes]
            radius *= factor
            data = hkshape.ConvexData(hull, radius, hkshape.PENETRATION_FACTOR*(hull.min_width()+2*radius),
                                      hkshape.from_hull(hull, radius))
            children.append((rotation, grown(offset), hkshape.write_convex(tf, data, keep=shape)))
        body.src.set_shape(hkshape.write_compound(tf, children, keep=body.src.shape))
        body.src.value['massDistribution'].set_target(None)
    for joint in skeleton.joints:
        for side in 'AB':
            skeleton.set_pivot(joint, side, grown(skeleton.pivot(joint, side)))
    for i in range(len(skeleton.ref)):
        skeleton.set_ref_t(i, grown(skeleton.ref_t(i)))
    version, bindings = sgo.read(blob)
    for key in ('ragdoll_from_animation', 'animation_from_ragdoll'):
        for link in rf.links(bindings, key):
            link.entry[1] = list(grown(link.off.t))
    shkt, bound = skeleton.bytes(), sgo.write_depth_first(version, bindings)
    problems = rf.problems(jet_models.scale_mdb(md, factor), shkt, bound) + shkt_check.problems(shkt)
    if problems:
        raise ValueError('giant mushroom ragdoll: ' + ', '.join(problems))
    return shkt, bound


def ragdoll(game, blob):
    """(the giant mushroom's Havok ragdoll, its binding), fitted from the ant's own and its binding `blob`."""
    md = model.skeleton(game)
    return enlarge(md, *_fit(md, game.read('OBJECT', DONOR), blob), model.GIANT)
