"""Generate the reef overlay (relative to native sea level) and an animated reference GLB."""
from __future__ import annotations

import math
from pathlib import Path

import numpy as np
from PIL import Image

import _paths  # noqa: F401
from author_mushroom_landmark import Mesh, Glb
import tide_eel as eel

COLORS = {'Basalt':(48,59,68), 'WetSand':(114,111,92), 'Shingle':(72,84,83),
          'Concrete':(100,112,115),'Salt':(174,168,152),'Oxide':(153,42,21),
          'Metal':(32,44,53),'Lantern':(255,181,64),'Glass':(31,103,121)}


def palette():
    textures = {}
    rng = np.random.default_rng(1053)
    for name,rgb in COLORS.items():
        p = rng.normal(0,.05,(256,256))
        for n in (4, 16, 64):
            layer = rng.normal(0,.09,(n,n))
            p += np.asarray(Image.fromarray(layer.astype('f')).resize((256,256)))
        if name=='Concrete':
            p[:, :3] -= .25
            p[:3, :] -= .25
        ar = ((1+p[:,:,None])*rgb).clip(0,255).astype('uint8')
        textures[name] = Image.fromarray(ar)
    return textures


def bed(x,z):
    # Submerged connecting shoals. Above the waterline the two curving
    # sandbars meet at the light station and diverge towards the basalt stacks.
    y = -1.15+.16*math.cos(x/14+z/9)+.11*math.sin(z/5)
    for side in (-1,1):
        ridge = 104-.39*abs(x)+18*math.sin(x/49)
        y += 2.85*math.exp(-((z-ridge)/14)**2-((x-side*124)/107)**4)
    return max(y, 2.15-max(0.,math.hypot(x,z-108)-40)*.15)


def shoal():
    m = Mesh()
    for x in range(-336,336,6):
        for z in range(-222,222,6):
            pts = [(a,bed(a,b),b) for a,b in ((x,z),(x,z+6),(x+6,z+6),(x+6,z))]
            mat = 'WetSand' if sum(p[1] for p in pts)>-2 else 'Shingle'
            m.patch(mat,pts,[(a/12,b/12) for a,_,b in pts],[(0,1,2),(2,3,0)])
    return m


def tower_part(m,mat,y0,y1,r0,r1,n=24,offset=(0.,0.),lean=0.):
    def ring(i,h,r,d):
        return (offset[0]+r*math.cos(math.tau*i/n)+d,h,offset[1]+r*math.sin(math.tau*i/n))
    for i in range(n):
        m.patch(mat,[ring(i,y0,r0,0),ring(i,y1,r1,lean),ring(i+1,y1,r1,lean),ring(i+1,y0,r0,0)],
                [(0,0),(0,1),(1,1),(1,0)],[(0,1,2),(2,3,0)])
    for h,r,d,flip in [(y0,r0,0,False),(y1,r1,lean,True)]:
        pts = [ring(i,h,r,d) for i in range(n)]
        m.patch(mat,pts,[(x/12,z/12) for x,_,z in pts],
                [(0,i+1,i) if flip else (0,i,i+1) for i in range(1,n-1)])


def light():
    m,c = Mesh(),Mesh()
    for args in [('Concrete',-3,3,11,9),('Salt',3,14,6,5),('Oxide',14,23,5,4.3),
                 ('Salt',23,32,4.3,3.6),('Oxide',32,39,3.6,3.3),('Metal',39,40,4,5.6),
                 ('Salt',40,41,5.6,5.6),('Metal',41,42,3.8,3.8),('Lantern',42,47,3.6,3.6),
                 ('Metal',47,48,4,4),('Oxide',48,51,4.6,.35),('Metal',51,55,.18,.12)]:
        tower_part(m,*args)
    for i in range(16):
        x,z = math.cos(i*math.pi/8), math.sin(i*math.pi/8)
        m.box('Metal',(3.65*x,44.5,3.65*z),(.22,5,.22))
        m.box('Metal',(5.25*x,41.7,5.25*z),(.13,1.4,.13))
        m.box('Metal',(8*x,3.55,8*z),(.21,1.1,.21))
    for i in range(5):
        m.box('Glass',(0,8+6*i,-5.65+.45*i),(1.35,2,.38))
    tower_part(c,'Concrete',-3,3,11,9,12)
    tower_part(c,'Salt',3,40,6,4,12)
    tower_part(c,'Metal',40,49,5.6,3,12)
    return m,c


def stack(seed):
    rng = np.random.default_rng(seed)
    m,c = Mesh(),Mesh()
    for i in range(19):
        a = math.tau*i/7.3
        d = 4*math.sqrt(i)
        p = d*math.cos(a), d*math.sin(a)
        h = (27-.93*d)*rng.uniform(.6,1.37)
        r = rng.uniform(3.6,6.2)
        tower_part(m,'Basalt',-6,h,r,r*.74,6,p,h*.19)
        tower_part(m,'Shingle',h,h+.6,r*.74,r*.64,6,(p[0]+h*.19,p[1]))
        tower_part(c,'Basalt',-6,h+.52,r,r*.72,6,p,h*.19)
    return m,c


def author(path):
    glb = Glb(palette())
    def pair(name,meshes):
        return tuple(glb.mesh(m,name+str(i),bool(i)) for i,m in enumerate(meshes))
    floor = shoal()
    glb.instance('Reef',pair('Reef',(floor,floor)),(0,0,0),0)
    glb.instance('Beacon',pair('Beacon',light()),(-29,2,114),0)
    rocks = [pair('Stacks'+str(i),stack(86+i)) for i in range(3)]
    for i,(x,z,s) in enumerate([(-264,39,1.1),(-104,-65,.83),(-230,-146,1.8),(-188,-134,.7),
                                (106,-84,1.16),(254,-9,1.45),(265,-132,.8),(221,143,1.32),
                                (-220,128,.6),(-64,149,.67),(128,133,.9),(-8,-168,.41)]):
        glb.instance(f'Basalt_{i}',rocks[i%3],(x,0,z),i*137,[s,s,s])
    house,solid = Mesh(),Mesh()
    house.box('Concrete',(0,3,0),(15,6,9))
    house.box('Oxide',(0,6.4,0),(16,.8,10))
    house.box('Metal',(-4,2,-4.55),(2.4,4,.2))
    for i in range(3):
        house.box('Glass',(i*2.7,3.7,-4.55),(2.3,1.8,.22))
    solid.box('Concrete',(0,3.4,0),(15,6.8,9))
    glb.instance('Station',pair('Station',(house,solid)),(24,2.1,112),0)
    pier,block = Mesh(),Mesh()
    pier.box('Concrete',(0,0,0),(9,1.15,38))
    block.box('Concrete',(0,-2.45,0),(9,6,38))
    for side in (-1,1):
        pier.box('Salt',(4*side,.59,0),(.21,.04,37))
        for i in range(5):
            pier.box('Metal',(3.6*side,-2.63,-16+8*i),(.96,6.7,.96))
            pier.box('Lantern',(3.6*side,.87,-16+8*i),(.99,.18,.99))
    glb.instance('Pier',pair('Pier',(pier,block)),(0,1.62,65),0)
    glb.write(path)


def animated_eel(path):
    """Export the same authored geometry and motion as a self-contained skinned glTF."""
    from types import SimpleNamespace
    g = Glb({})
    d = g.doc
    for key in ('images', 'textures'):
        del d[key]
    d['asset']['generator'] = 'Thunder Reef'
    bones = [*eel.BONES, 'reef_jaw']
    joints = list(range(1, len(bones)+1))
    nodes = d['nodes']
    nodes.append({'name':'Reef rig', 'children':joints[:-1]})
    inverse = []
    for i, name in enumerate(bones):
        jaw = name=='reef_jaw'
        p = [0.,eel.Y-.54,.22] if jaw else [0.,eel.Y,4-i*eel.STEP]
        transform = np.eye(4)
        transform[3,:3] = -np.asarray(p)
        inverse.append(transform.ravel())
        nodes.append({'name':name,'translation':[0.,-.54,-3.78] if jaw else p})
    nodes[1]['children'] = [joints[-1]]
    d['skins'] = [{'joints':joints, 'skeleton':0,
                   'inverseBindMatrices':g.accessor(np.array(inverse,'<f4'),'MAT4',5126)}]
    d['scenes'][0]['nodes'] = [0,len(nodes)]
    nodes.append({'name':'Thunder eel','mesh':0,'skin':0})
    primitives = []
    parts = eel.geometry()
    for mat,rgb in eel.PALETTE.items():
        color = [(x/255)**2.2 for x in rgb]
        material = {'name':mat,'pbrMetallicRoughness':{'baseColorFactor':color+[1.],
                    'metallicFactor':.08,'roughnessFactor':.3}}
        if mat in ('eye','signal'):
            material['emissiveFactor'] = color
        d['materials'].append(material)
        vertices, normals, indices, ids, weights = [],[],[],[],[]
        for part in parts:
            if part.material!=mat:
                continue
            offset = len(vertices)
            indices.extend(i+offset for tri in part.tris for i in tri)
            for v in part.verts:
                vertices.append(v.pos)
                normals.append(v.normal)
                joint = [0]*4
                weight = [0.]*4
                skin = [(len(bones)-1,1.)] if part.name.startswith(('jaw','fang')) else eel.skin(v.pos[2])
                for j,(k,w) in enumerate(skin):
                    joint[j],weight[j] = k,w
                ids.append(joint)
                weights.append(weight)
        attrs = {'POSITION':g.accessor(np.array(vertices,'<f4'),'VEC3',5126,True),
                 'NORMAL':g.accessor(np.array(normals,'<f4'),'VEC3',5126),
                 'JOINTS_0':g.accessor(np.array(ids,'<u2'),'VEC4',5123),
                 'WEIGHTS_0':g.accessor(np.array(weights,'<f4'),'VEC4',5126)}
        primitives.append({'material':len(primitives),'attributes':attrs,
                           'indices':g.accessor(np.array(indices,'<u2'),'SCALAR',5123)})
    d['meshes'] = [{'primitives':primitives}]
    d['animations'] = []
    for name, source, duration in [('Swim','walk_F',2.),('Surface','gisan',2.5),('Idle','stand',4.)]:
        frames = [eel.pose(SimpleNamespace(name=source),i/60) for i in range(61)]
        time = g.accessor(np.linspace(0,duration,61,dtype='<f4')[:,None],'SCALAR',5126,True)
        samplers, channels = [],[]
        for field in frames[0]:
            trans = field.endswith('_translation')
            j = bones.index(field.removesuffix('_translation'))
            values = np.asarray([frame[field] for frame in frames],dtype='<f4')
            output = g.accessor(values,'VEC3' if trans else 'VEC4',5126)
            channels.append({'sampler':len(samplers),'target':{'node':joints[j],
                             'path':'translation' if trans else 'rotation'}})
            samplers.append({'input':time,'output':output,'interpolation':'LINEAR'})
        d['animations'].append({'name':name,'channels':channels,'samplers':samplers})
    g.write(path)


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--eel', type=Path, help='also export a skinned GLB with the three reference clips')
    args = parser.parse_args()
    if args.eel:
        animated_eel(args.eel)
    folder = Path(__file__).resolve().parents[1]/'models'/'tide_reef'
    folder.mkdir(parents=True,exist_ok=True)
    author(folder/'reef.glb')
