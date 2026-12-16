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
    'dragonfly': ('88bcc2','639ca2','296263','b99b5a','1b2430','b6341f','443028','48532c','d8aa51','ffc971'),
    'centipede': ('783326','4b2119','51232a','843926','cc5a22','ffbd42','8b341c','2c1720','df8b49','fff189'),
    'hawkmoth': ('716d43','b55439','5a5738','c99d69','332b28','822214','634529','94804c','ede2b0','ffe991'),
    'emperor': ('a1512b','c1672b','65312b','9f5934','35202a','251827','662423','cb8f50','f3cc84','ffb550'),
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
        rough = 112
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
                rgb[(band>.95)&(band<.98)] = (235,188,113)
                rgb[stripes<.1] *= .46
                relief += .45*(stripes<.1)
                if kind=='emperor':
                    r = np.hypot((u-.58)*1.26, v-.5)
                    for radius,c in ((.226,(50,21,22)),(.204,(247,185,92)),(.172,(111,35,19)),
                                     (.146,(19,17,28)),(.091,(54,113,125)),(.052,(14,15,24))):
                        rgb[r<radius]=c
                    rgb[(u-.55)**2+(v-.438)**2<.0012]=(252,232,181)
                else:
                    slash = v-.81+.71*u+.055*np.sin(9*u)
                    rgb[abs(slash)<.108]=(47,38,34)
                    rgb[abs(slash-.07)<.033]=(231,217,165)
                rough = 190
        elif slot==EYE:
            # Staggered ommatidia with a broad dark lower hemisphere.
            row = np.floor(v*35)
            facets = np.hypot((u*39+.5*(row%2))%1-.5,(v*35)%1-.5)
            rgb *= (1.05-.43*facets+.35*np.sin(6.28*u))[...,None]
            rgb[facets>.51] *= .56
            relief = -facets
            rough = 42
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
        rgb *= (1+.05*noise+.044*grain)[...,None]
        dy,dx = np.gradient(relief)
        block = np.s_[y:y+n,x:x+n,:3]
        maps[0][block] = np.clip(rgb,0,255)
        maps[1][block] = np.clip(np.stack([128-42*dx,128-42*dy,np.full_like(dx,255)],axis=2),0,255)
        maps[2][block] = (rough,0,245)
    for pixels,encode in zip(maps,(texfile_accel.dxt1_dds,texfile_accel.bc5_normal_dds,texfile_accel.dxt1_dds)):
        yield texfile.texture_pair(encode(texfile.Image(1024,1024,bytearray(pixels.tobytes()))))


def build(game,kind,joints,parts,scale):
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
