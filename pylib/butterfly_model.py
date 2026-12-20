"""Two original butterfly forms. Wing outlines, venation, scales and ocelli are geometry."""
from copy import deepcopy
from math import cos, sin, pi, exp, sqrt

import numpy as np

import graft_pure
import procmesh as pm
import texfile
import texfile_accel

# EDF's diffuse multiplier is linear. These are display-space swatches.
BLACK, NIGHT, BLUE, TEAL, MIST, WHITE, PALE, WINE, RED, FIRE, YELLOW, SMOKE = range(12)
FINISH = (
    ('cuticle','10121e',1.,.46), ('indigo','152d50',1.,.42),
    ('morpho','1769b9',.94,.31), ('lagoon','3accd2',.82,.28),
    ('glass','91d8f5',.60,.23), ('ivory','f6efdb',1.,.44),
    ('moon','d1f5ff',.72,.27), ('oxblood','480e26',1.,.38),
    ('vermilion','a31629',1.,.37), ('solar','ec2841',1.,.33),
    ('pollen','ffc571',1.,.39), ('smoke','2b1a39',.82,.32),
    ('veil','f2feff',.94,.38), ('wake','c6caff',.39,.49),
    ('aether','8ecdfb',.54,.33), ('opal','bdfbff',.78,.26),
    ('haze','9388eb',.27,.5),
)

# The anterior and posterior wings have separate hinges. Coordinates
# follow the right wing margin from costa to inner edge, in metres / 2.1.
MARGINS = (
    ((9.9,6.5),(10.67,6.53),(11.04,6.09),(11.06,5.48),(10.86,4.69),
     (10.5,3.7),(9.99,2.63),(9.29,1.61),(8.54,.73),(7.54,.04),
     (6.47,-.41),(5.1,-.62),(3.7,-.58),(2.52,-.41)),
    ((7.67,1.24),(8.03,.44),(8.05,-.68),(7.81,-1.85),(7.21,-2.97),
     (6.38,-3.97),(5.42,-4.85),(4.71,-5.33),(4.24,-5.97),(4.34,-8.28),
     (3.66,-9.26),(2.69,-7.78),(1.99,-6.11),(1.66,-5.69),(1.32,-5.27),
     (.94,-4.52),(.62,-3.21)),
    ((14.62,9.99),(16.51,10.58),(16.03,9.14),(15.63,7.87),(16.01,7.4),
     (15.14,6.17),(15.0,5.23),(14.42,4.06),(14.43,3.54),(13.15,2.12),
     (11.44,.61),(9.21,-.36),(6.18,-.86),(3.48,-.67)),
    ((11.47,1.7),(12.08,.38),(11.54,-1.49),(12.18,-2.52),(10.69,-3.26),
     (10.34,-4.93),(9.11,-5.39),(9.26,-7.15),(7.48,-7.34),(7.64,-9.41),
     (6.19,-8.46),(5.27,-9.7),(3.85,-8.42),(2.79,-9.12),(1.64,-6.05),(.89,-4.79)),
    ((5.88,14.81),(6.32,13.31),(7.73,13.62),(7.65,11.98),(9.46,12.41),
     (9.53,10.88),(11.52,10.96),(10.11,8.52),(10.55,7.74),(8.14,5.45),(4.18,2.9)),
)


def joints():
    rig = [('mdl',-1,(0,0,0)),('butterfly',0,(0,0,0)),('globalSRT',0,(0,0,0)),
           ('body',2,(0,0,0)),('abd',3,(0,0,-.39)),('dust_l',3,(-.29,-.25,-1.2)),
           ('dust_r',3,(.29,-.25,-1.2)),('eclipse',3,(0,.22,.62))]
    for k,prefix in enumerate(('wing_f','wing_b','rage_f','rage_b','crown_')):
        for sign,suffix in ((-1,'l'),(1,'r')):
            pivot = (sign*.23,(.19,.09,.23,.12,.34)[k],(.95,.44,1.,.45,1.19)[k])
            index = len(rig)
            rig.append((prefix+suffix,3,pivot))
            if k<2:
                rig.append(('tip_'+prefix[-1]+suffix,index,(sign*5.,.2,pivot[2])))
    return rig


def line(part,points,radii,skin,n=5):
    first = len(part.tris)
    pm.tube(part,points,radii,[skin(pt) for pt in points],segs=n)
    # tube's section order is clockwise looking along the path.
    for i in range(first,len(part.tris)-n):
        a,b,c = part.tris[i]
        part.tris[i] = a,c,b


def margin(points,f):
    i = min(len(points)-2,int(f))
    t = f-i
    a,b = points[i],points[i+1]
    m = (b-points[max(0,i-1)])*.5
    n = (points[min(len(points)-1,i+2)]-a)*.5
    return a+(m+(3*(b-a)-2*m-n+(2*(a-b)+m+n)*t)*t)*t


def gossamer():
    """A radial opacity field. Keep the centre texel white for solid parts."""
    pixels = np.full((1024,1024,4),255,np.uint8)
    u,r = np.mgrid[:496,:1024].astype(np.float32)
    u /= 495
    r /= 1023
    # Aurora ribbons run along the folds. Each highlight has a translucent
    # shoulder and a much narrower pearly filament down one side.
    def glow(d,width):
        return np.exp(-(d/width)**2)
    drift = u+.058*np.sin(6*r+4*u)+.023*np.sin(15*r-11*u)
    cloud = np.sin(28*drift+3*r)+.48*np.cos(51*drift-7*r)+.25*np.sin(91*u+19*r)
    edge = np.clip((1-r+.025*cloud)/.22,0,1)**1.4
    fade = np.clip(np.minimum(u,1-u)*15,0,1)*edge
    colour = np.zeros((*r.shape,3),np.float32)
    colour[:] = [73,101,179]
    opacity = .32+.12*(1+np.sin(24*drift+2*r))
    for lane,width,tint in (
            (.10+.09*np.sin(5*r),.068,(129,192,255)),
            (.30+.14*np.sin(5.2*r-1),.082,(39,243,246)),
            (.57-.12*np.sin(6*r),.071,(147,99,255)),
            (.78+.09*np.cos(7*r),.061,(255,154,222))):
        d = drift-lane
        ribbon = glow(d,width)
        light = glow(d-.02,.009)+.42*glow(d+.029,.004)
        colour += ribbon[...,None]*(np.array(tint)-[34,47,118])+light[...,None]*[128,115,93]
        opacity += .28*ribbon+.33*light
    silk = np.sin(164*drift+8*r+2*np.sin(29*u))**10
    opacity += .13*silk
    colour += silk[...,None]*[65,48,76]
    # A broken double crescent and its trail of suspended pinlights.
    arc = .71+.089*np.cos(6.3*u-1.3)+.011*np.cos(42*u)
    rim = glow(r-arc,.005)+.43*glow(r-arc-.036,.003)
    rim *= np.maximum(0,np.sin(np.pi*u))**.6
    colour += rim[...,None]*[243,178,105]
    opacity += .8*rim
    rng = np.random.default_rng(406)
    stars = np.zeros_like(u)
    for i in range(210):
        y = rng.uniform(.055,.92)
        x = .71+.089*cos(6.3*y-1.3)+rng.normal(0,.045) if i<88 else rng.uniform(.31,.92)
        cx,cy = round(x*1023),round(y*495)
        box = np.s_[max(0,cy-24):cy+25,max(0,cx-27):cx+28]
        a,b = (r[box]-x)*1023,(u[box]-y)*495
        radius = 3.4 if i%21==0 else rng.uniform(.64,2.)
        stars[box] += glow(np.hypot(a,b),radius)+.26*glow(np.hypot(a,b),radius*3)
        if i%21==0:
            stars[box] += glow(a,1.25)*glow(b,14)+glow(a,18)*glow(b,1.1)
    colour += stars[...,None]*[365,330,258]
    opacity += stars*1.7
    pixels[:496,:,:3] = np.clip(colour,0,255)
    pixels[:496,:,3] = np.clip(255*fade*opacity,0,255)
    return pixels


def wing(parts,rig,index,side,k):
    root = np.array(rig[index][2])
    root[0] *= side
    edge = np.array(MARGINS[k])
    end = len(edge)-1
    if k>=2:
        # Uneven fractured spars. The crown fans farther on the left.
        for i in range(1,end):
            # Lengthen the spar along its ray. A transverse offset can
            # reverse the fan and fold an eyespot through the next cell.
            edge[i] += (edge[i]-root[[0,2]])*.072*sin(3.6*i+side*1.13)
        if k==4:
            edge[:,0] *= 1+.19*side
            edge[:,1] *= 1-.13*side
    dark = k>=2
    back = k in (1,3)
    size = 1.42 if dark else 1.
    def skin(pt):
        if dark:
            return [(index,1.)]
        t = min(1.,max(0.,(abs(pt[0])-3.1)/4.65))
        t = t*t*(3-2*t)
        return [(i,w) for i,w in ((index,1-t),(index+1,t)) if w>0]

    def surface(r,f,offset=0.):
        u = f/end
        x,z = margin(edge,f)
        # Shallow fluting follows the radial veins. Both surfaces share the
        # spar and flexible tip weights so their seams stay closed in flight.
        rise = sin(pi*r)
        flute = sin(pi*f)**2
        scallop = (.07 if not dark else .18)*flute*r**6
        bow = (.27 if k==4 else .36 if back else 1.12) * (1-u)**2
        dx,dz = x-root[0],z-root[2]
        length = max(.01,sqrt(dx*dx+dz*dz))
        x = root[0]+r*dx+(scallop*dx-rise*bow*dz)/length
        z = root[2]+r*dz+(scallop*dz+rise*bow*dx)/length
        arch = (.44 if back else .92)*rise
        twist = ((-.64 if back else .86)-.88*u)*r*r
        if k==4:
            twist = 1.4*r+.63*r*r
        y = root[1]+size*(arch+twist+.042*r*flute+.10*r*r*sin(f*2.31))+offset
        return side*x,y,z

    if not dark:
        # Fine, tapering streamers curve out beyond the hindwing.
        if back:
            for j in range(2):
                origin = np.array(surface(.76,(.54+.063*j)*end))
                ts = np.linspace(0,1,48)
                path = [origin+np.array([side*(.91*sin(5.15*t+.33*j)-.15*t+.88*t*t),
                        .74*sin(t*4+j),-(7.4-1.32*j)*t]) for t in ts]
                line(parts[PALE if j!=1 else TEAL],path,
                     [.009+.031*(1-t)+.034*exp(-((t-.87)/.09)**2) for t in ts],skin)
                for n in (39,46):
                    pm.ellipsoid(parts[PALE],path[n],(.068,.068,.13),skin,6,8)
        # Two drifting folds of gauze, with a trailing sheet that falls
        # behind the main sail. Both follow the live tip bones.
        for layer in range(2):
            part = parts[12+layer]
            for face in (-1,1):
                rows = []
                for j in range(49):
                    r = .018+.982*j/48
                    row = []
                    for i in range(73):
                        u = i/72
                        x,y,z = surface(r,u*end)
                        wave = sin(11*u+5*r+layer*1.43)
                        x += side*r*r*(.46*wave+.78*layer)
                        y += r*(.53*wave-.72*layer)+.006*face
                        z += r*r*(.44*sin(19*u+4*r)-layer*(2.45 if back else 1.38))
                        if back:
                            z -= 1.92*r**3*exp(-((u-.64)/.14)**2)
                        pt = x,y,z
                        row.append(part.add(pt,skin(pt),((2+1019*r)/1024,(2+491*(u if not back else 1-u))/1024)))
                    rows.append(row if side==face else row[::-1])
                pm.grid(part,rows,False)
        return

    # Thin closed membrane with a scalloped, pigmented outer border.
    # Each pigment transition follows a curved contour, independent of UVs.
    bands = ((NIGHT,BLUE,TEAL,MIST,PALE,MIST,TEAL,NIGHT,BLACK) if not dark else
             (BLACK,WINE,RED,RED,FIRE,RED,WINE,BLACK,WINE))
    if k==4:
        bands = (BLACK,WINE,SMOKE,WINE,RED,FIRE,WINE,BLACK,BLACK)
    radii = (.021,.135,.228,.35,.63,.703,.774,.832,.971,1.)
    cache = {}
    def vertex(mat,r,f,h):
        key = (mat,r,f,h)
        if key not in cache:
            pt = surface(r,f,.013*h)
            cache[key] = parts[mat].add(pt,skin(pt),(.5,.5))
        return cache[key]

    def quad(mat,vertices,flip):
        a,b,c,d = [vertex(mat,*v) for v in vertices]
        parts[mat].tris.extend(((a,c,b),(a,d,c)) if flip else ((a,b,c),(a,c,d)))

    def at(j,f):
        r = radii[j]
        if j in (0,len(radii)-1):
            return r
        return r + sin(pi*r)*(.046*sin(.5*f+.3*k)+.032*cos(f*.88)) + .017*sin(pi*f)**2

    for j,mat in enumerate(bands):
        steps = 3 if j<5 else 2
        for col in range(end*5):
            f,g = col/5,(col+1)/5
            def row(t,q):
                return at(j,q)+(at(j+1,q)-at(j,q))*t/steps
            for i in range(steps):
                a,b,c,d = row(i,f),row(i+1,f),row(i+1,g),row(i,g)
                for h in (1,-1):
                    quad(mat,[(a,f,h),(b,f,h),(c,g,h),(d,g,h)],side!=h)
                if col==0:
                    quad(mat,[(a,f,-1),(b,f,-1),(b,f,1),(a,f,1)],side<0)
                if col==end*5-1:
                    quad(mat,[(d,g,-1),(c,g,-1),(c,g,1),(d,g,1)],side>0)
            if j in (0,len(bands)-1):
                r = radii[0] if j==0 else 1.
                quad(mat,[(r,f,-1),(r,g,-1),(r,g,1),(r,f,1)],(side>0)==(j==0))

    # Splintered streamers peel away from the rigid margin.
    for i in range(1,end,3):
        start = np.array(surface(.92,i))
        direction = np.array(surface(1.,i))-start
        direction /= max(.01,np.linalg.norm(direction))
        path = [start+direction*t*(3.7+1.4*cos(i+side))+
                np.array((side*.63*sin(t*4),1.26*sin(t*3+i),-2.8*t))*t for t in np.linspace(0,1,14)]
        line(parts[WINE],path,[.23*(1-j/14)**1.45 for j in range(14)],skin)
        line(parts[FIRE],[(x,y+.08*(1-j/14),z) for j,(x,y,z) in enumerate(path)],
             [.042*(1-j/14) for j in range(14)],skin)

    # Raised veins radiate from the discal cell; forks thin toward the hem.
    for i in range(end+1):
        main = i in (0,3,7,end)
        ts = np.linspace(.025 if main else .35,1,19 if main else 13)
        def vein(t):
            bend = 0 if main else (1 if i<4 else -1)*.76*((1-t)/.65)**2
            return surface(t,min(end,max(0,i+bend)),.012)
        line(parts[BLACK if dark or main else NIGHT],[vein(t) for t in ts],
             [size*(.012+(.039 if main else .014)*(1-t)) for t in ts],skin)
    for f in (0,end):
        ts = np.linspace(.024,1.,28)
        line(parts[BLACK],[surface(t,f) for t in ts],[size*(.052-.03*t) for t in ts],skin)
    line(parts[BLACK],[surface(1,q/6) for q in range(6*end+1)],[size*.023]*(6*end+1),skin)

    # Narrow marginal lunules and relief scales follow the wing, including
    # the underside seen from the ground.
    def scale(mat,r,f,dr,df,depth,shape=0):
        count = 32 if df>1 or depth>.04 else 12
        for h in (-1,1):
            part = parts[mat]
            center = surface(r,f,h*(depth+.024))
            apex = part.add(center,skin(center),(.5,.5))
            rows = []
            for level in range(1,5 if count==32 else 3):
                radius = level/(4 if count==32 else 2)
                row = []
                for j in range(count):
                    u = radius*cos(2*pi*j/count)
                    v = radius*sin(2*pi*j/count)
                    pt = surface(r+dr*(v+shape*u*u),f+df*u,h*(depth+.024*(1-radius**2)))
                    row.append(part.add(pt,skin(pt),(.5,.5)))
                rows.append(row[::-1] if h==side else row)
            for j in range(count):
                part.tris.append((apex,rows[0][j-1],rows[0][j]))
            pm.grid(part,rows,True)
    for i in range(end):
        f = i+.5
        if k==1 and 8<=i<=11:
            continue
        if i%3!=1:
            scale(FIRE,.91,f,.047+.026*sin(pi*f/end),.106,.027,-.24)
    # Tapered striations run with the membrane instead of stacked discs.
    for i in range(2,end-1,2):
        ridge = [surface(t,i+.23*sin(t*pi),.035) for t in np.linspace(.22,.88,21)]
        line(parts[FIRE if i%4 else RED],ridge,[.008+.041*sin(pi*j/20) for j in range(21)],skin)


def anatomy(parts):
    materials = parts
    parts = list(materials)
    parts[BLACK],parts[NIGHT],parts[TEAL],parts[BLUE] = (materials[i] for i in (14,16,15,15))
    def attach(i):
        return lambda pt: [(i,1.)]
    thorax,tail,crest = attach(3),attach(4),attach(7)
    def orb(mat,center,radii,bind=thorax):
        pm.ellipsoid(parts[mat],center,radii,bind,12,18)
    orb(BLACK,(0,0,.63),(.55,.6,1.21))
    orb(NIGHT,(0,.1,1.84),(.52,.45,.5))
    for i in range(10):
        z = -.37-.494*i
        r = .18+.24*sin(.58+.275*i)
        orb(BLACK,(0,-.019*i,z),(r,.93*r,.45),tail)
        orb(NIGHT,(0,.26*r-.019*i,z+.033),(.93*r,.78*r,.39),tail)
        for sign in (-1,1):
            orb(TEAL,(sign*.54*r,.79*r-.019*i,z+.08),(.093*r,.13*r,.097),tail)
    for sign in (-1,1):
        orb(BLACK,(sign*.411,.16,1.96),(.226,.342,.347))
        orb(BLUE,(sign*.45,.315,2.11),(.119,.131,.142))
        ts = np.linspace(0,1,33)
        feeler = [(sign*(.22+2.46*t**1.41),.39+.79*sin(t*2.21),2.01+3.73*sin(t*1.47)) for t in ts]
        line(parts[BLACK],feeler,[.036+.033*exp(-((t-.94)/.074)**2) for t in ts],thorax,7)
        orb(WHITE,feeler[-1],(.057,.053,.073))
        for i in range(3):
            z = 1.34-i*.61
            leg = [(sign*.24,-.21,z),(sign*.81,-.64,z+.33-.45*i),
                   (sign*1.14,-1.27,z+.65-.87*i),(sign*1.37,-1.72,z+.89-1.22*i),
                   (sign*1.26,-1.83,z+.94-1.26*i)]
            line(parts[BLACK],leg,[.088,.065,.042,.021,.009],thorax,7)
            orb(NIGHT,leg[1],(.081,.079,.09))
        # Paired rows of short setae curve back over the thorax.
        for j in range(12):
            for i in range(9):
                a = .11+.134*i+.026*sin(4*j)
                z = 1.62-.153*j
                r = sqrt(max(.04,1-((z-.63)/1.21)**2))
                x,y = sign*.53*r*sin(a),.59*r*cos(a)
                line(parts[(NIGHT,BLACK,TEAL,NIGHT)[(i+2*j)%4]],
                     [(x,y,z),(1.11*x,1.16*y,z-.15),(1.24*x,1.16*y,z-.38-.058*cos(j+i))],
                     [.056,.051,.004],thorax,5)

    # A coiled proboscis, visible below the head.
    ts = np.linspace(0,1,39)
    spiral = [(0,-.44+(.355-.28*t)*cos(t*11),2.29+(.355-.28*t)*sin(t*11)) for t in ts]
    line(parts[BLACK],spiral,[.047-.03*t for t in ts],thorax)
    # A luminous spindle under a translucent thorax. The outer film and
    # inner light follow the same joints through the wing fold.
    orb(TEAL,(0,0,.59),(.21,.24,1.48))
    for sign in (-1,1):
        path = [(sign*.38*sin(pi*t),.41*sin(pi*t),1.87-2.56*t) for t in ts]
        line(parts[TEAL],path,[.016+.045*sin(pi*t) for t in ts],thorax)
    parts = materials
    # Folded back spines close the visual gap between the three sets of wings.
    orb(WINE,(0,.33,.64),(.86,.59,.91),crest)
    for i in range(16):
        a = i*pi/8
        path = [((.48+t*.97)*cos(a+.42*t),.67+.73*t-.37*t*t,
                 .62+(.48+t*.97)*sin(a+.42*t)) for t in np.linspace(0,1,9)]
        line(parts[BLACK if i%2 else RED],path,[.16,.16,.15,.13,.104,.08,.06,.039,.008],crest,7)
    # A recessed throat between two sets of curved chitin ribs.
    orb(RED,(0,-.53,.63),(.5,.46,1.26),crest)
    for side in (-1,1):
        for j in range(5):
            z = 1.89-.56*j
            radius = .64+.35*sin(pi*j/4)
            path = [(side*radius*(1-.82*t*t),-.18-1.02*t,z-.61*t*t)
                    for t in np.linspace(0,1,13)]
            line(parts[WINE],path,[.23*(1-t)+.018 for t in np.linspace(0,1,13)],crest,8)
            line(parts[FIRE],[(x,y-.09,z+.075) for x,y,z in path],
                 [.038*(1-t)+.007 for t in np.linspace(0,1,13)],crest,6)


def geometry():
    rig = joints()
    meshes = []
    for side in (-1,1):
        parts = [pm.Part(i) for i in range(len(FINISH))]
        if side==1:
            anatomy(parts)
        for k,prefix in enumerate(('wing_f','wing_b','rage_f','rage_b','crown_')):
            name = prefix+('l' if side<0 else 'r')
            joint = next(i for i,b in enumerate(rig) if b[0]==name)
            wing(parts,rig,joint,side,k)
        meshes.extend(part for part in parts if part.tris)
    return rig,meshes


def build(game):
    rig,meshes = geometry()
    materials = [p.material for p in meshes]
    for part in meshes:
        part.material = 0
    rab = pm.rab_read(game.read('OBJECT','E514_DANGO.MRAB'))
    member = next(f for f in rab.files if f.name.lower()=='e514_dango.mdb')
    md = pm.build_mdb(pm.mdb_read(member.data),rig,'butterfly',meshes,2.1,atlas=True)
    glass = pm.rab_read(game.read('OBJECT','V613_BIKE.MRAB'))
    bike = pm.mdb_read(next(f for f in glass.files if f.name.lower()=='v613_bike.mdb').data)
    silk = next(m for m in bike.materials if bike.name_of(m.name)=='v613_bikeGlassmat')
    base = md.materials[0]
    for slot in silk.textures:
        slot.texture = next(t.texture for t in base.textures if t.kind==slot.kind)
    md.materials.clear()
    for index,(label,colour,alpha,rough) in enumerate(FINISH):
        mat = deepcopy(silk if alpha<1 else base)
        mat.index,mat.name = index,len(md.names)
        md.names.append('prism_'+label)
        for param in mat.params:
            if param.name=='diffuse':
                param.value[:3] = [.5*(v/255.)**2.2 for v in bytes.fromhex(colour)]
                if alpha<1:
                    param.value[3] = alpha
            elif param.name=='roughness':
                param.value[0] = rough
            elif param.name.startswith('translucent_fall_off_'):
                param.value[0] = 0. if param.name.endswith('scale') else 1.
        md.materials.append(mat)
    for mesh,index in zip(md.objects[0].meshes,materials):
        mesh.material = index
    # The wing membranes use the alpha field. Solid geometry samples white.
    for tag,colour in [('normal',(128,128,255,255)),('param_r_m_occ_hr',(144,24,255,255)),
                       ('albedo',(255,255,255,255))]:
        tex = md.textures[next(t.texture for t in base.textures if t.kind==tag)]
        files = graft_pure.texture_members(rab,tex.filename)
        stem = 'af_prism_'+tag
        tex.name,tex.filename = stem+'_dds',stem+'.dds'
        encode = texfile_accel.bc5_normal_dds if tag=='normal' else texfile_accel.dxt1_dds
        if tag=='albedo':
            data = texfile_accel.dxt5_dds(texfile.Image(1024,1024,bytearray(gossamer().tobytes())))
        else:
            data = encode(texfile.Image(256,256,bytearray(colour)*65536))
        pair = texfile.texture_pair(data)
        for f in files:
            lod = f.name.lower().endswith('.lod.dds')
            f.name = stem+('.lod.dds' if lod else '.dds')
            f.stored = pm.cmpl_compress(pair[int(lod)])
    data = pm.mdb_write(md)
    assert pm.mdb_write(pm.mdb_read(data))==data
    member.name = 'butterfly.mdb'
    member.stored = pm.cmpl_compress(data)
    pm.prune_members(rab,[member.name])
    return pm.rab_write(rab)
