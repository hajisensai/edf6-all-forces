"""Four independently skinned wing panels, feathered feelers and two ventral scale brushes."""
import math

import insect_skin as skin
from procmesh import Part, ellipsoid, grid, tube


def joints(kind):
    return [('mdl',-1,(0,0,0)), (kind,0,(0,0,0)), ('globalSRT',0,(0,0,0)),
            ('body',2,(0,0,0)), ('wing_fl',3,(-.74,.59,1.34)), ('wing_fr',3,(.74,.59,1.34)),
            ('wing_bl',3,(-.69,.53,.16)), ('wing_br',3,(.69,.53,.16)),
            ('abd',3,(0,0,-.5)), ('dust_l',3,(-.74,-.88,-1.14)), ('dust_r',3,(.74,-.88,-1.14))]


def wing(parts, root, bone, side, hind, heavy):
    membrane = parts[skin.HIND if hind else skin.FORE]
    edge = parts[skin.RIM]
    sk = [(bone,1.)]
    span = (6.6 if heavy else 4.2) if hind else (8.6 if heavy else 7.9)
    def point(u,v,offset=0.):
        if hind:
            lead = .26-1.86*u
            width = (5.75 if heavy else 3.05)*(.28+.72*math.sin(math.pi*u)**.58)
            width *= math.sqrt(1-u**7)
        else:
            lead = 2.64+(.98 if heavy else .24)*math.sin(math.pi*u)-(1.08 if heavy else 3.9)*u*u
            width = (4.65 if heavy else 2.68)*(.42+.58*math.sin(math.pi*u)**.73)
            width *= math.sqrt(1-u**9)
        fringe = .095*math.sin(55*u)*v**6
        return (root[0]+side*u*span, root[1]+.26*math.sin(math.pi*v)-.34*u*u+offset,
                lead-v*width+fringe)
    for face in (-1,1):
        rows=[]
        for i in range(48):
            u=i/48
            row=[membrane.add(point(u,j/20,face*.037*(1-u)),sk,(u,j/20)) for j in range(21)]
            rows.append(row if side==face else row[::-1])
        grid(membrane,rows,False)
        tip=membrane.add(point(1.,.5),sk,(1.,.5))
        for a,b in zip(rows[-1],rows[-1][1:]):
            membrane.tris.append((a,tip,b))
    for v in (0.,1.):
        path=[point(i/48,v) for i in range(49)]
        tube(edge,path,[(.085 if v==0 else .047)*(1-.76*i/48) for i in range(49)],[sk]*49,segs=6)
    for j in range(1,8):
        path=[point((.17+j*.094)*i/14,.3+.7*(i/14)**2,.04) for i in range(15)]
        tube(edge,path,[.037-.0019*i for i in range(15)],[sk]*15,segs=5)


def parts(kind):
    heavy=kind=='emperor'
    bones=joints(kind)
    p=[Part(i) for i in range(10)]
    body,abd=[(3,1.)],[(8,1.)]
    ellipsoid(p[skin.FUR],(0,.06,.95),(1.44 if heavy else 1.15,1.17,2.03),body,18,26)
    ellipsoid(p[skin.SHELL],(0,.09,2.77),(1.04,.89,.88),body)
    for i in range(8):
        r=(1.23 if heavy else .89)*(1-.74*(i/7)**2)
        z=-.55-i*.61
        ellipsoid(p[skin.BELLY],(0,0,z),(r,r*.91,.8),abd,9,18)
        tube(p[skin.RIM],[(0,0,z-.13),(0,0,z-.27)],[r*1.013,r*.98],[abd]*2,segs=18,squash=.91,cap=False)
    for side in (-1,1):
        for hind in (False,True):
            bone=(6 if hind else 4)+int(side>0)
            wing(p,bones[bone][2],bone,side,hind,heavy)
        ellipsoid(p[skin.EYE],(.8*side,.14,3.07),(.49,.59,.53),body,14,18)
        for i in range(3):
            z=2.16-i*.89
            tube(p[skin.CLAW],[(side*.53,-.57,z),(side*1.36,-1.04,z+.36),
                 (side*(1.42+.32*i),-1.73,z-.61),(side*1.25,-1.88,z-1.21)],
                 [.16,.14,.082,.016],[body]*4,segs=8)
        def antenna(u):
            return (side*(.39+1.7*u),.66+1.19*math.sin(u*2.12),3.06+2.46*u)
        tube(p[skin.RIM],[antenna(i/18) for i in range(19)],[.096-.004*i for i in range(19)],[body]*19,segs=7)
        for i in range(2,18):
            x,y,z=antenna(i/18)
            length=(.6 if heavy else .19)*math.sin(math.pi*i/18)
            for sign in (-1,1):
                tube(p[skin.MARK],[(x,y,z),(x+side*sign*length,y+.1,z-.29*sign*length)],
                     [.042,.007],[body]*2,segs=4)
        # Collar tufts, and paired scale brushes under the wing roots.
        for i in range(13):
            a=i*.23
            x,y=side*.95*math.sin(a),.96*math.cos(a)
            tube(p[skin.FUR],[(x,y,2.45),(1.42*x,1.31*y,1.65),(1.58*x,1.45*y,1.21-.13*(i%3))],
                 [.21,.16,.018],[body]*3,segs=6)
        ellipsoid(p[skin.DUST],bones[9+int(side>0)][2],(.43,.43,.43),[(9+int(side>0),1.)],8,12)
    return [part for part in p if part.pos]


def build(game,kind):
    return skin.build(game,kind,joints(kind),parts(kind),3.54 if kind=='emperor' else 1.87)
