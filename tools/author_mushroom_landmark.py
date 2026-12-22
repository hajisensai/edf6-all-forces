"""Author the GLB overlay for Mushroom District. Requires NumPy and Pillow only.

All dimensions are in metres. Tower is rooted at the origin. Each independent
map object has its own low-poly collision child. The stock-map builder moves
the free-standing fungi onto the surveyed ground in the player's city.
"""
from __future__ import annotations

import argparse
from collections import defaultdict
from io import BytesIO
import json
import math
from pathlib import Path
import random
import struct

import numpy as np
from PIL import Image, ImageDraw


DEST = Path(__file__).resolve().parents[1] / 'models' / 'mushroom_district' / 'district.glb'
TAU = math.tau
# The clear interior of NW_KOUSOUBLD601's circular pedestrian bridge is
# 21.5 m in radius. The 28 x 23.8 m plinth fits inside it, including corners.
TOWER_FOOTPRINT = .70


def surfaces():
    """Repeatable paint for the curtain wall, the outer veil and the two scales of fungi."""
    rng = np.random.default_rng(851)
    size = 512
    y, x = np.mgrid[:size, :size] / size
    grain = rng.normal(0, 1.8, (size, size))

    def paint(base, value):
        rgb = np.asarray(base) + (value + grain)[..., None]
        return Image.fromarray(np.uint8(np.clip(rgb, 0, 255)))

    cloud = (np.sin(TAU*(3*x+2*y)) + np.sin(TAU*(7*x-3*y+.2*np.sin(TAU*y)))
             + .6*np.sin(TAU*(11*x+8*y))) * 2.4
    fibres = x + .006*np.sin(TAU*(2*y+2*x)) + .002*np.sin(TAU*(3*y-7*x))
    flutes = (10*np.cos(TAU*12*fibres) + 5*np.cos(TAU*39*fibres)
              - 26*(.5+.5*np.cos(TAU*62*fibres))**6)
    mats = {
        'Stipe': paint((151,143,106), flutes+cloud),
        'Rose veil': paint((171,111,109), flutes*.80+cloud),
        'Gills': paint((154,139,117), cloud-22*(.5+.5*np.cos(TAU*48*fibres))**5),
        'Salmon gills': paint((191,119,95), cloud-18*(.5+.5*np.cos(TAU*42*fibres))**5),
        'Limestone': paint((198,199,192), .45*cloud),
        'Pewter': paint((99,105,105), .3*cloud),
        'Shadow': paint((49,56,54), .3*cloud),
        'Stone skirting': paint((76,72,62), cloud),
    }
    for name, base, density in [('Vermilion', (189,72,51), 158),
                                ('Claret', (118,77,96), 56),
                                ('Oyster', (157,144,111), 98)]:
        cap = paint(base, 1.7*cloud + 4*np.sin(TAU*(32*x+28*y)))
        pen = ImageDraw.Draw(cap)
        for _ in range(density):
            px, py = rng.uniform(0, size, 2)
            radius = rng.uniform(1.4, 8.) if name == 'Vermilion' else rng.uniform(1, 4)
            outline = []
            for angle in np.arange(9)*TAU/9:
                r = radius * rng.uniform(.75, 1.2)
                outline.append((px+r*math.cos(angle), py+.73*r*math.sin(angle)))
            color = (tuple(rng.integers((194,142,114), (239,194,163)).tolist())
                     if name == 'Vermilion' else tuple(min(255, c+25) for c in base))
            pen.polygon(outline, fill=color)
            pen.line(outline[:4], fill=tuple(min(255, c+21) for c in color), width=1)
        mats[name] = cap
    # Eight different bays across four floors. Inset blinds, mullions, spandrels
    # and reflected room ceilings remain visible when looking up from the plaza.
    glass = Image.new('RGB', (size, size))
    pen = ImageDraw.Draw(glass)
    for row in range(4):
        for col in range(8):
            left, top = col*64, row*128
            tone = int(rng.integers(-13, 16))
            for j in range(128):
                sky = tone + 17*math.cos(j/128*math.pi) + 3*math.sin(j*.14+col)
                pen.line((left,top+j,left+63,top+j), fill=tuple(int(v+sky) for v in (70,99,105)))
            pen.polygon([(left+2,top+9),(left+58,top+9),(left+57,top+17),(left+11,top+22)], fill=(104,125,124))
            if (row+col)%3:
                pen.line((left+13,top+16,left+42,top+13),fill=(185,195,178),width=2)
            if (row+2*col)%5 == 1:
                for j in range(23,73,4):
                    pen.line((left+2,top+j,left+59,top+j),fill=(100,113,110))
            pen.rectangle((left,top+106,left+63,top+125),fill=(56+tone,77+tone,82+tone))
            pen.line((left+1,top,left+1,top+127),fill=(42,56,59),width=3)
            pen.line((left+3,top,left+3,top+127),fill=(141,152,151))
            pen.line((left,top+102,left+63,top+102),fill=(136,149,150),width=3)
    mats['Curtain glass'] = glass
    return mats


class Mesh:
    def __init__(self):
        self.parts = defaultdict(lambda: ([], [], []))

    def patch(self, material, points, uv, faces):
        vertices, coords, triangles = self.parts[material]
        offset = len(vertices)
        vertices.extend(points)
        coords.extend(uv)
        triangles.extend(tuple(offset+i for i in f) for f in faces)

    def box(self, material, center, dimensions, tile=(8., 12.8)):
        x, y, z = center
        a, b, c = np.array(dimensions)*.5
        for normal, right, up, w, h in [
            ((0,0,1),(1,0,0),(0,1,0),a,b), ((0,0,-1),(-1,0,0),(0,1,0),a,b),
            ((1,0,0),(0,0,-1),(0,1,0),c,b), ((-1,0,0),(0,0,1),(0,1,0),c,b),
            ((0,1,0),(1,0,0),(0,0,-1),a,c), ((0,-1,0),(1,0,0),(0,0,1),a,c),
        ]:
            face_center = np.array((x,y,z)) + np.array(normal)*np.array((a,b,c))
            points = [face_center + s*w*np.asarray(right) + t*h*np.asarray(up)
                      for s,t in [(-1,-1),(1,-1),(1,1),(-1,1)]]
            self.patch(material, points, [(0,2*h/tile[1]),(2*w/tile[0],2*h/tile[1]),
                                         (2*w/tile[0],0),(0,0)], [(0,1,2),(0,2,3)])


def tower():
    mesh, collision = Mesh(), Mesh()

    def volume(mat, x, y, z, width, height, depth):
        for target in (mesh, collision):
            target.box(mat, (x,y+height/2,z), (width,height,depth))

    # The low station block has an atrium, stone plinth and tightly spaced
    # horizontal metal louvers. Its dark vertical stair glazing cuts the bands.
    volume('Stone skirting',0,0,0,40,3.8,34)
    volume('Curtain glass',0,3.8,0,39.1,5.4,33)
    volume('Pewter',0,9.2,0,39.6,15.6,33.4)
    for y in np.arange(9.45,24.8,1.16):
        mesh.box('Shadow',(0,y,0),(39.8,.27,33.65))
        mesh.box('Limestone',(0,y+.20,0),(40,.13,33.8))
    for x in (-11.5, 11.5):
        for z in (-16.94,16.94):
            mesh.box('Shadow',(x,14.25,z),(3.5,21.1,.26))
            mesh.box('Curtain glass',(x,14.25,z*1.01),(2.7,21,.14))
    # The offset curtain-wall volumes step in twice, leaving pale shear walls
    # visible above and between them. No ordinary neighboring blocks are authored.
    volume('Limestone',0,24.8,0,14.2,80.2,14.6)
    for x,z,w,d,base,top in [(-2.,0.,24.,23.,24.8,61.6),
                             (1.,.25,22.,20.5,61.6,82.8),
                             (-1.7,-.9,19.,18.8,82.8,104.8)]:
        volume('Curtain glass',x,base,z,w,top-base,d)
        for y in np.arange(base+.10,top,3.45):
            mesh.box('Limestone',(x,y,z),(w+.26,.36,d+.26))
        mesh.box('Pewter',(x,top-.15,z),(w+.40,.32,d+.40))
        for side in (-1,1):
            for end in (-1,1):
                mesh.box('Limestone',(x+side*(w/2-.12),(base+top)/2,z+end*(d/2-.12)),
                         (.46,top-base,.46))
    for x,z,w,d,low,high in [(4.6,11.35,5.2,1.3,24.8,64.3),
                              (-5.7,-10.9,4.8,2.1,35.,86.1),
                              (11.35,-4.4,2.2,5.2,57.,83.7),
                              (-10.5,.7,2.2,5.8,82.8,102.8),
                              (2.6,8.6,3.6,1.1,82.8,104.8),
                              (7.9,4.8,1.2,3.2,84.,99.)]:
        volume('Limestone',x,low,z,w,high-low,d)
    mesh.box('Pewter',(-1.7,105.,-.9),(19.4,.28,19.2))
    volume('Shadow',-1.3,105.23,-1,12.6,2.1,10.4)
    return mesh, collision


def fungus(height, cap_radius, lean, variant, cap_material, giant=False, low=False):
    """One bent fruiting body, its stalk, veil, lamellae and pileus continuously joined."""
    mesh = Mesh()
    phase = variant*.83
    # Coarse rings on the hit shape give the trunk and the top of the cap a
    # continuous shootable/walkable surface without the folds in the render mesh.
    segments = 12 if low else (80 if giant else 64)
    stem = (.070 if giant else .063)*height
    cap_y = .925 if giant else .88
    rings = [
        (0., 0.), (.003,stem*2.05), (.028,stem*1.62), (.13,stem*1.23),
        (.36,stem*.83), (.49,stem*.80), (.505,stem*.90), (.55,stem*.86),
        (.70,stem*.85), (.79,stem*.91), (cap_y-.065,stem*1.23),
        (cap_y-.039,cap_radius*.51), (cap_y-.016,cap_radius*.83),
        (cap_y,cap_radius*.98), (cap_y+.015,cap_radius),
        (cap_y+.038,cap_radius*.96), (1-(1-cap_y)*.28,cap_radius*.70),
        (.991,cap_radius*.34), (1.,0.),
    ]
    def ring_point(index, j):
        t,r = rings[index]
        ang = TAU*j/segments
        if index <= 10:
            basal = (1-min(t/.24,1))**2
            flute = (.055+.19*basal)*math.cos(7*ang+phase+t*3)
            radius = r*(1+flute+.03*math.sin(13*ang+t*3))
            wrinkle = (.012*height*(.7+.3*math.sin(3*ang))*(math.cos(11*ang+phase)*.5+.5)
                       if index == 6 and not giant else 0)
        else:
            radius = r*(1+.023*math.sin(3*ang+phase)+.012*math.sin(7*ang+.4))
            wrinkle = -.009*height*(radius/cap_radius)*math.sin(2*ang+.4)
        # A wall colony emerges outwards at its root and grows upright near its head.
        cx = lean*(1-math.exp(-2.4*t))/(1-math.exp(-2.4))
        cz = .022*height*math.sin(t*math.pi+phase)*t
        root_tilt = 1.34*math.exp(-8*t) if lean/height>.28 else 0.
        # Crowded shoots lean their caps toward different gaps in the crown.
        # At street level that exposes alternately the spotted cuticle and the gills.
        tilt = (.075 if giant else .12+.16*(lean/height>.28)) if index>=10 else .038
        return (cx+radius*math.cos(ang)*math.cos(root_tilt),
                height*t-wrinkle-tilt*radius*math.cos(ang+phase)-radius*math.cos(ang)*math.sin(root_tilt),
                cz+radius*.97*math.sin(ang))

    def band(first,last,material,polar=False):
        points,coords,faces = [],[],[]
        for row in range(first,last+1):
            for j in range(segments+1):
                ang = TAU*j/segments
                p = ring_point(row,j)
                points.append(p)
                if polar:
                    coords.append((.5+.48*rings[row][1]/cap_radius*math.cos(ang),
                                   .5+.48*rings[row][1]/cap_radius*math.sin(ang)))
                else:
                    coords.append((j/segments,(rings[last][0]-rings[row][0]) /
                                   max(.001,rings[last][0]-rings[first][0])))
        for row in range(last-first):
            for j in range(segments):
                a = row*(segments+1)+j
                b = a+segments+1
                if first+row != 0:
                    faces.append((a,b,a+1))
                if first+row+1 != len(rings)-1:
                    faces.append((a+1,b,b+1))
        mesh.patch(material,points,coords,faces)

    band(0,6,'Stipe')
    band(6,10,'Stipe' if giant else 'Rose veil')
    gills = 'Gills' if giant else 'Salmon gills'
    lip = 13 if giant else 12
    band(10,lip,gills)
    band(lip,len(rings)-1,cap_material,True)
    # Actual lamellae descend along the funnel underneath a giant, catching
    # light at grazing angles. Unequal lengths break up the perfect wheel shape.
    if not low:
        n = 64 if giant else 32
        for j in range(n):
            idx = j*segments/n
            offset = .011*height*(1+.20*math.sin(j+phase))
            tip = np.asarray(ring_point(9 if j%2==0 else 10,idx))
            middle = np.asarray(ring_point(11,idx))
            edge = np.asarray(ring_point(lip,idx))
            ridge = middle - (0,offset,0)
            wing = .0045*cap_radius*np.array([-math.sin(TAU*j/n),0,math.cos(TAU*j/n)])
            mesh.patch(gills,[tip,middle+wing,edge,ridge,middle-wing],
                       [(0,1),(.5,.55),(1,0),(.5,.6),(.5,.55)],
                       [(0,1,3),(1,2,3),(0,3,4),(3,2,4)])
    return mesh


class Glb:
    def __init__(self, palette=None):
        self.data = bytearray()
        self.doc = {'asset':{'version':'2.0','generator':Path(__file__).name},
                    'scene':0,'scenes':[{'nodes':[]}], 'nodes':[], 'meshes':[], 'materials':[],
                    'textures':[], 'images':[], 'accessors':[], 'bufferViews':[]}
        self.materials = {}
        for name,image in (surfaces() if palette is None else palette).items():
            raw = BytesIO()
            image.save(raw,format='PNG')
            index = len(self.materials)
            self.materials[name] = index
            self.doc['images'].append({'bufferView':self.view(raw.getvalue()),'mimeType':'image/png'})
            self.doc['textures'].append({'source':index})
            self.doc['materials'].append({'name':name,'pbrMetallicRoughness':{
                'baseColorTexture':{'index':index},'metallicFactor':0.,'roughnessFactor':.80}})

    def view(self, raw):
        self.data.extend(b'\0'*(-len(self.data)%4))
        self.doc['bufferViews'].append({'buffer':0,'byteOffset':len(self.data),'byteLength':len(raw)})
        self.data.extend(raw)
        return len(self.doc['bufferViews'])-1

    def accessor(self, arr, kind, component, bounds=False):
        desc = {'bufferView':self.view(arr.tobytes()),'count':len(arr),'type':kind,'componentType':component}
        if bounds:
            desc.update(min=arr.min(axis=0).tolist(),max=arr.max(axis=0).tolist())
        self.doc['accessors'].append(desc)
        return len(self.doc['accessors'])-1

    def mesh(self, model, name, collision=False):
        primitives = []
        for mat,(vertices,coords,triangles) in model.parts.items():
            p = np.asarray(vertices,dtype='<f4')
            t = np.asarray(triangles,dtype='<u2')
            attrs = {'POSITION':self.accessor(p,'VEC3',5126,True)}
            # Scene-level import retains authored normals only when every
            # primitive supplies them, including collision-only primitives.
            normals = np.zeros_like(p)
            cross = np.cross(p[t[:,1]]-p[t[:,0]],p[t[:,2]]-p[t[:,0]])
            for col in t.T:
                np.add.at(normals,col,cross)
            length = np.linalg.norm(normals,axis=1)
            normals[length<1e-8] = (0,1,0)
            normals /= np.maximum(np.linalg.norm(normals,axis=1)[:,None],1e-8)
            attrs['NORMAL'] = self.accessor(normals,'VEC3',5126)
            if not collision:
                attrs['TEXCOORD_0'] = self.accessor(np.asarray(coords,'<f4'),'VEC2',5126)
            primitives.append({'attributes':attrs,'indices':self.accessor(t.ravel(),'SCALAR',5123),
                               'material':self.materials[mat]})
        self.doc['meshes'].append({'name':name,'primitives':primitives})
        return len(self.doc['meshes'])-1

    def instance(self, name, meshes, pos, yaw, scale=None):
        angle = math.radians(yaw)/2
        index = len(self.doc['nodes'])
        self.doc['scenes'][0]['nodes'].append(index)
        self.doc['nodes'].extend([{'name':name,'mesh':meshes[0],'translation':list(pos),
                                   'rotation':[0,math.sin(angle),0,math.cos(angle)],'children':[index+1]},
                                  {'name':'COL_'+name,'mesh':meshes[1]}])
        if scale:
            self.doc['nodes'][index]['scale'] = scale

    def write(self, path):
        self.data.extend(b'\0'*(-len(self.data)%4))
        self.doc['buffers'] = [{'byteLength':len(self.data)}]
        meta = json.dumps(self.doc,separators=(',',':')).encode()
        meta += b' '*(-len(meta)%4)
        path.write_bytes(struct.pack('<4sIIII',b'glTF',2,28+len(meta)+len(self.data),len(meta),0x4e4f534a)
                         + meta + struct.pack('<I4s',len(self.data),b'BIN\0') + self.data)


def author(path):
    glb = Glb()
    rng = random.Random(61)
    visual, collision = tower()
    glb.instance('Tower',(glb.mesh(visual,'Station tower'),glb.mesh(collision,'Tower hull',True)),
                 (0,0,0),0,[TOWER_FOOTPRINT,1,TOWER_FOOTPRINT])
    species = {}

    def place(name, shape, pos, yaw):
        if shape not in species:
            species[shape] = (glb.mesh(fungus(*shape),'Fruiting body'),
                              glb.mesh(fungus(*shape,low=True),'Fungus hull',True))
        glb.instance(name,species[shape],pos,yaw)

    # Attach directly to the exterior plane of the occupied story. Every group
    # has different ages, vacant floors between groups, and a few crown shoots.
    wall_shapes = [(9.,3.1,4.8,0,'Vermilion'),(12.3,3.5,5.6,1,'Vermilion'),
                   (8.3,2.55,4.0,2,'Vermilion'),(15.1,4.1,6.4,3,'Vermilion')]
    index = 0
    for side in range(4):
        for y in [3.,16.,36.,41.,56.,70.,74.,86.,90.,96.,100.]:
            base = y + rng.uniform(-1,1)
            cx,cz,w,d = ((0,0,40,34) if y<24.8 else (-2,0,24,23) if y<61.6
                         else (1,.25,22,20.5) if y<82.8 else (-1.7,-.9,19,18.8))
            along = rng.uniform(-.39,.39)
            if side == 0:
                pos,yaw = (cx+w/2-.18,base,cz+along*d),0
            elif side == 1:
                pos,yaw = (cx+along*w,base,cz+d/2-.18),-90
            elif side == 2:
                pos,yaw = (cx-w/2+.18,base,cz+along*d),180
            else:
                pos,yaw = (cx+along*w,base,cz-d/2+.18),90
            x,y,z = pos
            place(f'TowerGrowth_{index:02}',rng.choice(wall_shapes),
                  (x*TOWER_FOOTPRINT,y,z*TOWER_FOOTPRINT),yaw+rng.uniform(-18,18))
            index += 1
    for i,(x,z) in enumerate([(-6,-3),(7,4),(3,-6),(-5,6)]):
        roof = 107.33 if -7.6<=x<=5. and -6.2<=z<=4.2 else 105.1
        place(f'TowerGrowth_{index+i:02}',wall_shapes[i],
              (x*TOWER_FOOTPRINT,roof,z*TOWER_FOOTPRINT),i*91+22)
    small = [(5.7,2.1,.55,1,'Vermilion'),(8.2,2.68,.78,3,'Vermilion'),
             (3.7,1.57,.24,2,'Vermilion'),(10.2,3.0,.88,4,'Vermilion')]
    for i,(x,z) in enumerate([(-37,-26),(-40,-22),(31,-35),(38,-30),(-55,26),(-52,21),
                              (43,44),(47,42),(-67,-55),(-60,-58),(66,-46),(70,-50),
                              (71,7),(-73,6),(-44,67),(26,72),(50,64),(-16,-67)]):
        place(f'Colony_{i:02}',small[i%len(small)],(x,0,z),rng.randrange(360))
    for i,(x,z,h,r,lean,color) in enumerate([(-95,87,100,35,9,'Oyster'),
                                             (82,127,114,42,17,'Claret'),
                                             (155,25,73,30,6,'Oyster'),
                                             (-144,-26,69,27,13,'Claret')]):
        place(f'GiantCanopy_{i:02}',(h,r,lean,i,color,True),(x,0,z),rng.randrange(360))
    glb.write(path)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out',type=Path,default=DEST)
    author(parser.parse_args().out)
