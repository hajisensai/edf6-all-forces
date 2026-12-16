"""Paint independent colour, surface relief and roughness maps on the native insect shader."""
import numpy as np

import graft_pure
import procmesh as pm
import texfile
import texfile_accel

# Two large wing panels and eight smaller chitin tiles. Slots are independent
# of the donor material IDs, which all become the native giant pillbug skin.
FORE, HIND, SHELL, BELLY, RIM, EYE, CLAW, FUR, MARK, DUST = range(10)
PALETTE = {
    'dragonfly': ('566568','4b5e61','283739','69563b','181c1d','792b20','372b22','3f4530','968064','bc9244'),
    'centipede': ('492c24','301d1b','332626','523124','84412c','ba6f2a','4d3025','251e20','98734c','cdab69'),
    'hawkmoth': ('595745','714438','403e30','776448','292522','56251e','473325','716344','ad9b78','c59c5b'),
    'emperor': ('704936','805337','482d29','6e4832','2f2322','21191b','522b21','866743','b18c59','ca8138'),
}


def tile(slot):
    if slot < 2:
        return slot*512, 0, 512
    return (slot-2)%4*256, 512+(slot-2)//4*256, 256


def paint(kind):
    rng = np.random.default_rng(156)
    maps = [np.full((1024,1024,4),255,np.uint8) for _ in range(3)]
    for slot, colour in enumerate(PALETTE[kind]):
        x,y,n = tile(slot)
        v,u = np.mgrid[:n,:n].astype(np.float32)/(n-1)
        noise = rng.normal(0.,1.,u.shape)
        grain = np.sin(42*u+5*np.sin(11*v))+np.sin(26*v+3*np.cos(17*u))
        rgb = np.empty((*u.shape,3),np.float32)
        rgb[:] = list(bytes.fromhex(colour))
        relief = grain*.22+noise*.16
        rough = 154
        if slot in (FORE,HIND):
            if kind=='dragonfly':
                cells = np.minimum(abs(np.sin(53*u+4*v)),abs(np.sin(24*v+2*np.sin(15*u))))
                rgb[cells<.12] = (34,59,58)
                rgb[(u>.74)&(u<.91)&(v<.19)] = (92,38,20)
                rgb *= (.69+.42*u)[...,None]
                relief += .5*(cells<.12)
            else:
                # Radial veins, alternating pale/dark scallops and species markings.
                band = u+.13*v+.025*np.sin(33*v)+.011*grain
                stripes = abs(np.sin(32*v+1.9*u))
                rgb *= (.84+.18*np.sin(34*band)+.08*np.sin(77*band))[...,None]
                rgb[band>1.] = (57,31,30)
                rgb[(band>.95)&(band<.98)] = (154,121,79)
                rgb[stripes<.1] *= .46
                relief += .45*(stripes<.1)
                if kind=='emperor':
                    r = np.hypot((u-.58)*1.26, v-.5) + .005*grain + .003*noise
                    for radius,c in ((.226,(50,21,22)),(.204,(158,115,65)),(.172,(111,35,19)),
                                     (.146,(19,17,28)),(.091,(44,71,69)),(.052,(14,15,24))):
                        rgb[r<radius]=c
                    rgb[(u-.55)**2+(v-.438)**2<.0012]=(167,145,105)
                else:
                    slash = v-.81+.71*u+.055*np.sin(9*u)
                    rgb[abs(slash)<.108]=(47,38,34)
                    rgb[abs(slash-.07)<.033]=(154,146,117)
                rough = 190
        elif slot==EYE:
            # Staggered ommatidia with a broad dark lower hemisphere.
            row = np.floor(v*35)
            facets = np.hypot((u*39+.5*(row%2))%1-.5,(v*35)%1-.5)
            rgb *= (1.05-.43*facets+.35*np.sin(6.28*u))[...,None]
            rgb[facets>.51] *= .56
            relief = -facets
            rough = 78
        elif slot==FUR:
            relief = np.sin(250*u+5*np.sin(9*v))*.4+noise*.32
            rgb *= (1+relief*.46)[...,None]
            rough = 208
        else:
            rgb *= (.79+.24*np.sin(np.pi*v)+.1*grain)[...,None]
            if slot==SHELL:
                rim = v+.06*np.cos(12.56*u)
                rgb[(rim>.7)&(rim<.79)] *= (1.65,1.41,1.06)
                rgb[rim>.86] *= .54
                relief += .5*(rim>.8)
        # Broken pigment and pits follow the cuticle, leaving the compound eyes glossy.
        if slot != EYE:
            mottling = np.sin(43*u+3*grain)*np.sin(64*v+5*u) + .43*np.sin(137*v+noise)
            pores = (noise > 1.74) & (mottling < .2)
            relief += .16*mottling - .42*pores
            rgb *= (1+.105*mottling-.3*pores)[...,None]
        rgb *= (1+.05*noise+.044*grain)[...,None]
        dy,dx = np.gradient(relief)
        block = np.s_[y:y+n,x:x+n,:3]
        maps[0][block] = np.clip(rgb,0,255)
        maps[1][block] = np.clip(np.stack([128-42*dx,128-42*dy,np.full_like(dx,255)],axis=2),0,255)
        maps[2][block] = (rough,0,245)
    for pixels,encode in zip(maps,(texfile_accel.dxt1_dds,texfile_accel.bc5_normal_dds,texfile_accel.dxt1_dds)):
        yield texfile.texture_pair(encode(texfile.Image(1024,1024,bytearray(pixels.tobytes()))))


def wing_skin(joints, parts):
    """Insert flexible outer spans in preorder. Veins share the membrane's weights."""
    bones, remap, tips = [], {}, {}
    for i, (name, parent, pivot) in enumerate(joints):
        remap[i] = len(bones)
        bones.append((name, remap.get(parent, -1), pivot))
        if not name.startswith('wing_'):
            continue
        x, y, z = pivot
        extent = max(abs(p[0]-x) for part in parts for p, sk in zip(part.pos, part.skin)
                     if sk[0][0] == i)
        tips[i] = (len(bones), x, extent)
        bones.append((name.replace('wing_', 'tip_'), remap[i],
                      (x+np.copysign(.5*extent,x), y, z)))
    for part in parts:
        for j, (p, weights) in enumerate(zip(part.pos, part.skin)):
            i = weights[0][0]
            if i not in tips:
                part.skin[j] = [(remap[b],w) for b,w in weights]
                continue
            tip,x,width = tips[i]
            t = min(1.,max(0.,(abs(p[0]-x)/width-.37)/.49))
            t = t*t*(3.-2.*t)
            part.skin[j] = [(b,w) for b,w in ((remap[i],1.-t),(tip,t)) if w>0]
    return bones


def build(game,kind,joints,parts,scale):
    if kind != 'centipede':
        joints = wing_skin(joints, parts)
    rab = pm.rab_read(game.read('OBJECT','E514_DANGO.MRAB'))
    member = next(f for f in rab.files if f.name.lower()=='e514_dango.mdb')
    src = pm.mdb_read(member.data)
    for p in parts:
        x,y,n = tile(p.material)
        p.uv = [((x+5+u*(n-10))/1024,(y+5+v*(n-10))/1024) for u,v in p.uv]
        p.material = 0
    md = pm.build_mdb(src,joints,kind,parts,scale,atlas=True)
    for tag,pair in zip(('albedo','normal','param_r_m_occ_hr'),paint(kind)):
        ref = next(t for t in md.materials[0].textures if t.kind.lower()==tag)
        tex = md.textures[ref.texture]
        files = graft_pure.texture_members(rab,tex.filename)
        stem = 'af_'+kind+'_'+tag
        tex.name,tex.filename = stem+'_dds',stem+'.dds'
        if len(files)!=2:
            raise ValueError(f'{stem}: expected a texture pair')
        for f in files:
            lod = f.name.lower().endswith('.lod.dds')
            f.name = stem+('.lod.dds' if lod else '.dds')
            f.stored = pm.cmpl_compress(pair[int(lod)])
    data = pm.mdb_write(md)
    assert pm.mdb_write(pm.mdb_read(data))==data
    member.name = kind+'.mdb'
    member.stored = pm.cmpl_compress(data)
    pm.prune_members(rab,[member.name])
    return pm.rab_write(rab)
