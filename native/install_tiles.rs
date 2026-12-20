mod install_assets;
mod install_files;

type Point = [f64; 3];
type Triangle = [Point; 3];

struct Mesh<'a> {
    points: &'a [Triangle],
    centers: &'a [Point],
    values: &'a [u16],
    quads: bool,
    vertices: &'a mut [Point],
    primitives: &'a mut [[i64; 4]],
    materials: &'a mut [u16],
    sizes: &'a mut [[usize; 2]],
    nv: usize,
    np: usize,
    count: usize,
}

impl Mesh<'_> {
    fn tile(&mut self, ids: &mut [usize]) {
        if ids.len() <= if self.quads { 254 } else { 127 } {
            let mut live = Vec::with_capacity(ids.len());
            let mut vertices = Vec::with_capacity(ids.len() * 3);
            for &i in ids.iter() {
                let [a, b, c] = self.points[i];
                if a != b && b != c && a != c {
                    vertices.extend([a, b, c]);
                    live.push(i);
                }
            }
            if live.is_empty() {
                return;
            }
            vertices.sort_by(|a, b| a.partial_cmp(b).unwrap());
            vertices.dedup();
            if vertices.len() <= 256 {
                let triangles: Vec<_> = live
                    .iter()
                    .map(|&i| {
                        let idx = self.points[i].map(|p| {
                            vertices
                                .binary_search_by(|v| v.partial_cmp(&p).unwrap())
                                .unwrap()
                        });
                        (idx, self.values[i])
                    })
                    .collect();
                let prims = if self.quads {
                    pair(&triangles)
                } else {
                    triangles
                        .into_iter()
                        .map(|([a, b, c], v)| ([a, b, c, c], v))
                        .collect()
                };
                if prims.len() <= 127 {
                    self.sizes[self.count] = [vertices.len(), prims.len()];
                    self.count += 1;
                    self.vertices[self.nv..self.nv + vertices.len()].copy_from_slice(&vertices);
                    self.nv += vertices.len();
                    for (p, v) in prims {
                        self.primitives[self.np] = p.map(|i| i as i64);
                        self.materials[self.np] = v;
                        self.np += 1;
                    }
                    return;
                }
            }
        }
        let mut axis = 0;
        let mut span = -1.;
        for k in 0..3 {
            let (mut lo, mut hi) = (f64::INFINITY, f64::NEG_INFINITY);
            for &i in ids.iter() {
                let x = self.centers[i][k];
                lo = lo.min(x);
                hi = hi.max(x);
            }
            if hi - lo > span {
                span = hi - lo;
                axis = k;
            }
        }
        ids.sort_by(|&i, &j| {
            self.centers[i][axis]
                .partial_cmp(&self.centers[j][axis])
                .unwrap()
        });
        let (left, right) = ids.split_at_mut(ids.len() / 2);
        self.tile(left);
        self.tile(right);
    }
}

// Caller supplies disjoint, aligned contiguous arrays. Each triangle contributes
// at most 3 vertices, one primitive, one material and one tile descriptor.
#[no_mangle]
pub unsafe extern "C" fn edf_tiles_v1(
    n: usize,
    points: *const Triangle,
    centers: *const Point,
    values: *const u16,
    quads: bool,
    vertices: *mut Point,
    primitives: *mut [i64; 4],
    materials: *mut u16,
    sizes: *mut [usize; 2],
) -> isize {
    use std::slice::{from_raw_parts as input, from_raw_parts_mut as output};
    std::panic::catch_unwind(|| {
        let mut mesh = Mesh {
            points: input(points, n),
            centers: input(centers, n),
            values: input(values, n),
            quads,
            vertices: output(vertices, n * 3),
            primitives: output(primitives, n),
            materials: output(materials, n),
            sizes: output(sizes, n),
            nv: 0,
            np: 0,
            count: 0,
        };
        mesh.tile(&mut (0..n).collect::<Vec<_>>());
        mesh.count as isize
    })
    .unwrap_or(-1)
}

// At most 254 triangles and 256 vertices. Pack (index+1, opposite, from, to)
// into four bytes. Zero means empty. Later triangles own duplicate edges.
fn pair(t: &[([usize; 3], u16)]) -> Vec<([usize; 4], u16)> {
    const MASK: usize = 2047;
    let mut map = [0u32; 2048];
    let slot = |k: u32| (k.wrapping_mul(40503) >> 5) as usize & MASK;
    let mut put = |u: usize, v: usize, i: usize, w: usize| {
        let k = ((u as u32) << 8) | (v as u32);
        let val = (((i + 1) as u32) << 24) | ((w as u32) << 16) | k;
        let mut s = slot(k);
        loop {
            let e = map[s];
            if e == 0 || (e & 0xFFFF) == k {
                map[s] = val;
                break;
            }
            s = (s + 1) & MASK;
        }
    };
    for (i, &([p, q, r], _)) in t.iter().enumerate() {
        put(p, q, i, r);
        put(q, r, i, p);
        put(r, p, i, q);
    }
    let mut used = [false; 256];
    let mut out = Vec::with_capacity(t.len());
    'next: for (i, &([p, q, r], m)) in t.iter().enumerate() {
        if used[i] {
            continue;
        }
        used[i] = true;
        for (a, b, c) in [(p, q, r), (q, r, p), (r, p, q)] {
            let k = ((a as u32) << 8) | (c as u32);
            let mut s = slot(k);
            loop {
                let e = map[s];
                if e == 0 {
                    break;
                }
                if (e & 0xFFFF) == k {
                    let j = ((e >> 24) - 1) as usize;
                    let d = ((e >> 16) & 0xFF) as usize;
                    if !used[j] && t[j].1 == m && d != b {
                        used[j] = true;
                        out.push(([a, b, c, d], m));
                        continue 'next;
                    }
                    break;
                }
                s = (s + 1) & MASK;
            }
        }
        out.push(([p, q, r, r], m));
    }
    out
}
