"""Pack the local procedural worm's GLB into an indexed, DLL-resident mesh library."""
import json
import struct
import sys
from pathlib import Path
import numpy as np

parts = 'head_shield cutterhead petal grinder seg_armor seg_thruster seg_broken seg_reactor tail tail_gate mini_head mini_jaw mini_seg mini_fin mini_tail'.split()
materials = 'shell black_frame gold_inlay cutter_steel bronze mechanism red_light hot_core'.split()
def pack(src):
    raw = Path(src).read_bytes()
    magic, ver, length, n, tag = struct.unpack_from('<4s4I', raw)
    assert magic == b'glTF' and ver == 2 and length == len(raw) and tag == 0x4e4f534a
    g = json.loads(raw[20:20+n])
    def read(idx):
        a = g['accessors'][idx]
        b = g['bufferViews'][a['bufferView']]
        assert 'byteStride' not in b
        width = {'SCALAR':1,'VEC3':3}[a['type']]
        dtype = {5123:'<u2',5125:'<u4',5126:'<f4'}[a['componentType']]
        return np.frombuffer(raw,dtype,a['count']*width,28+n+b.get('byteOffset',0)+a.get('byteOffset',0)).reshape(-1,width)
    table, verts, inds = [], [], []
    count = offset = 0
    for name in parts:
        begin = offset
        mesh = next(m for m in g['meshes'] if m['name']==name)
        for prim in mesh['primitives']:
            pos, normal = (read(prim['attributes'][a]) for a in ('POSITION','NORMAL'))
            mat = materials.index(g['materials'][prim['material']]['name'])
            v = np.column_stack((pos,normal,np.full(len(pos),mat))).astype('<f4')
            ix = read(prim['indices']).astype('<u4')
            assert len(ix)%3==0 and ix.max()<len(v) and np.isfinite(v).all()
            verts.append(v.tobytes())
            inds.append((ix+count).tobytes())
            count += len(v)
            offset += len(ix)
        table.append(struct.pack('<II',begin,offset-begin))
    return struct.pack('<4sII',b'MW01',count,offset)+b''.join(table+verts+inds)
if __name__=='__main__':
    Path(sys.argv[2]).write_bytes(pack(sys.argv[1]))
