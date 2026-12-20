//! 白模地图：占据网格（障碍、高度区）、视线、直线可走、网格 A*。
//!
//! 障碍按格中心是否落在（带朝向的）方块里光栅化；同一格被多个障碍覆盖时记最高的那个。可破坏障碍被打掉后整张网格重画
//! （少见事件，不在每帧热路径上）。

use crate::scenario::BoxDef;
use std::cmp::Ordering;
use std::collections::BinaryHeap;

pub type V2 = [f32; 2];

#[derive(Clone, Debug)]
pub struct Obstacle {
    pub center: V2,
    pub half: V2,
    pub cos: f32,
    pub sin: f32,
    pub height: f32,
    pub hp: Option<f32>,
    pub alive: bool,
}

impl Obstacle {
    pub fn from_def(d: &BoxDef) -> Self {
        let a = d.angle_deg.to_radians();
        Obstacle {
            center: d.center,
            half: [d.size[0] * 0.5, d.size[1] * 0.5],
            cos: a.cos(),
            sin: a.sin(),
            height: d.height,
            hp: d.hp,
            alive: true,
        }
    }

    /// 点到方块的距离（在方块内为 0）。
    pub fn distance(&self, p: V2) -> f32 {
        let dx = p[0] - self.center[0];
        let dz = p[1] - self.center[1];
        // 转到方块自身坐标
        let lx = dx * self.cos + dz * self.sin;
        let lz = -dx * self.sin + dz * self.cos;
        let ex = (lx.abs() - self.half[0]).max(0.0);
        let ez = (lz.abs() - self.half[1]).max(0.0);
        (ex * ex + ez * ez).sqrt()
    }

    pub fn contains(&self, p: V2) -> bool {
        self.distance(p) == 0.0
    }

    fn bbox(&self) -> [f32; 4] {
        let ex = self.half[0] * self.cos.abs() + self.half[1] * self.sin.abs();
        let ez = self.half[0] * self.sin.abs() + self.half[1] * self.cos.abs();
        [self.center[0] - ex, self.center[1] - ez, self.center[0] + ex, self.center[1] + ez]
    }
}

pub const NO_OBSTACLE: u16 = u16::MAX;

pub struct Grid {
    pub origin: V2,
    pub cell: f32,
    pub w: usize,
    pub h: usize,
    pub bounds: [f32; 4],
    /// 每格的障碍下标（NO_OBSTACLE = 空地）。
    pub occ: Vec<u16>,
    /// 每格的地面高度（高度区）。
    pub ground: Vec<f32>,
    pub obstacles: Vec<Obstacle>,
    heights: Vec<Obstacle>,
    // A* 草稿（复用，不在热路径分配）
    g: Vec<f32>,
    parent: Vec<u32>,
    stamp: Vec<u32>,
    closed: Vec<u32>,
    epoch: u32,
    heap: BinaryHeap<Node>,
    /// 网格版本：障碍被打掉时 +1，单位据此作废缓存路径。
    pub version: u32,
    /// 有没有任何格子被障碍占着；没有时视线 / 直线可走直接成立，不逐格走。
    any_occ: bool,
    components: Vec<u32>,
    main_component: u32,
}

#[derive(Clone, Copy, PartialEq)]
struct Node {
    f: f32,
    idx: u32,
}
impl Eq for Node {}
impl Ord for Node {
    fn cmp(&self, o: &Self) -> Ordering {
        // 小顶堆：f 小的优先，平局按下标小的优先（确定性）
        o.f.partial_cmp(&self.f).unwrap_or(Ordering::Equal).then_with(|| o.idx.cmp(&self.idx))
    }
}
impl PartialOrd for Node {
    fn partial_cmp(&self, o: &Self) -> Option<Ordering> {
        Some(self.cmp(o))
    }
}

/// A* 的节点上限：超过就放弃（单位直线前进），避免极端地图卡住一局。
const ASTAR_BUDGET: usize = 400_000;

impl Grid {
    pub fn new(bounds: [f32; 4], cell: f32, obstacles: &[BoxDef], heights: &[BoxDef]) -> Self {
        let w = (((bounds[2] - bounds[0]) / cell).ceil() as usize).max(1);
        let h = (((bounds[3] - bounds[1]) / cell).ceil() as usize).max(1);
        let n = w * h;
        let mut g = Grid {
            origin: [bounds[0], bounds[1]],
            cell,
            w,
            h,
            bounds,
            occ: vec![NO_OBSTACLE; n],
            ground: vec![0.0; n],
            obstacles: obstacles.iter().map(Obstacle::from_def).collect(),
            heights: heights.iter().map(Obstacle::from_def).collect(),
            g: Vec::new(),
            parent: Vec::new(),
            stamp: Vec::new(),
            closed: Vec::new(),
            epoch: 0,
            heap: BinaryHeap::new(),
            version: 0,
            components: Vec::new(),
            main_component: 0,
            any_occ: false,
        };
        g.rasterize();
        g
    }

    /// 每局的可变副本：占据格、地面、障碍血量；A* 草稿按需再分配。
    pub fn clone_for_run(&self) -> Grid {
        Grid {
            origin: self.origin,
            cell: self.cell,
            w: self.w,
            h: self.h,
            bounds: self.bounds,
            occ: self.occ.clone(),
            ground: self.ground.clone(),
            obstacles: self.obstacles.clone(),
            heights: self.heights.clone(),
            g: Vec::new(),
            parent: Vec::new(),
            stamp: Vec::new(),
            closed: Vec::new(),
            epoch: 0,
            heap: BinaryHeap::new(),
            version: self.version,
            components: Vec::new(),
            main_component: 0,
            any_occ: self.any_occ,
        }
    }

    fn rasterize(&mut self) {
        self.components.clear();
        self.occ.fill(NO_OBSTACLE);
        self.ground.fill(0.0);
        for zone in 0..self.heights.len() {
            let z = self.heights[zone].clone();
            self.for_cells(&z, |grid, i| grid.ground[i] = grid.ground[i].max(z.height));
        }
        for oi in 0..self.obstacles.len() {
            let o = self.obstacles[oi].clone();
            if !o.alive {
                continue;
            }
            self.for_cells(&o, |grid, i| {
                let cur = grid.occ[i];
                if cur == NO_OBSTACLE || grid.obstacles[cur as usize].height < o.height {
                    grid.occ[i] = oi as u16;
                }
            });
        }
        self.any_occ = self.occ.iter().any(|&o| o != NO_OBSTACLE);
        self.version = self.version.wrapping_add(1);
    }

    fn for_cells(&mut self, b: &Obstacle, mut f: impl FnMut(&mut Grid, usize)) {
        let bb = b.bbox();
        let (x0, z0) = self.cell_of([bb[0], bb[1]]);
        let (x1, z1) = self.cell_of([bb[2], bb[3]]);
        for cz in z0..=z1 {
            for cx in x0..=x1 {
                if b.contains(self.center(cx, cz)) {
                    let i = cz * self.w + cx;
                    f(self, i);
                }
            }
        }
    }

    pub fn cell_of(&self, p: V2) -> (usize, usize) {
        let cx = ((p[0] - self.origin[0]) / self.cell).floor();
        let cz = ((p[1] - self.origin[1]) / self.cell).floor();
        (cx.clamp(0.0, (self.w - 1) as f32) as usize, cz.clamp(0.0, (self.h - 1) as f32) as usize)
    }

    pub fn index(&self, p: V2) -> usize {
        let (x, z) = self.cell_of(p);
        z * self.w + x
    }

    pub fn center(&self, cx: usize, cz: usize) -> V2 {
        [self.origin[0] + (cx as f32 + 0.5) * self.cell, self.origin[1] + (cz as f32 + 0.5) * self.cell]
    }

    pub fn clamp(&self, p: V2) -> V2 {
        [p[0].clamp(self.bounds[0], self.bounds[2]), p[1].clamp(self.bounds[1], self.bounds[3])]
    }

    pub fn blocked(&self, p: V2) -> bool {
        self.any_occ && self.occ[self.index(p)] != NO_OBSTACLE
    }

    pub fn ground_at(&self, p: V2) -> f32 {
        self.ground[self.index(p)]
    }

    /// 打障碍：返回是否因此被摧毁。
    pub fn damage_obstacle(&mut self, oi: usize, amount: f32) -> bool {
        let o = &mut self.obstacles[oi];
        if !o.alive {
            return false;
        }
        let Some(hp) = o.hp.as_mut() else { return false };
        *hp -= amount;
        if *hp <= 0.0 {
            o.alive = false;
            self.rasterize();
            return true;
        }
        false
    }

    /// 沿线段走过的格（DDA），对每格调用 f，f 返回 false 时停止并返回 false。
    fn walk(&self, a: V2, b: V2, mut f: impl FnMut(usize, f32) -> bool) -> bool {
        let (mut cx, mut cz) = self.cell_of(a);
        let (ex, ez) = self.cell_of(b);
        let dx = b[0] - a[0];
        let dz = b[1] - a[1];
        let len = (dx * dx + dz * dz).sqrt();
        if len < 1e-6 {
            return f(cz * self.w + cx, 0.0);
        }
        let step_x: i64 = if dx > 0.0 { 1 } else { -1 };
        let step_z: i64 = if dz > 0.0 { 1 } else { -1 };
        let cell = self.cell;
        let next_bx = self.origin[0] + (cx as f32 + if dx > 0.0 { 1.0 } else { 0.0 }) * cell;
        let next_bz = self.origin[1] + (cz as f32 + if dz > 0.0 { 1.0 } else { 0.0 }) * cell;
        let mut t_max_x = if dx.abs() < 1e-9 { f32::INFINITY } else { (next_bx - a[0]) / dx };
        let mut t_max_z = if dz.abs() < 1e-9 { f32::INFINITY } else { (next_bz - a[1]) / dz };
        let t_dx = if dx.abs() < 1e-9 { f32::INFINITY } else { cell / dx.abs() };
        let t_dz = if dz.abs() < 1e-9 { f32::INFINITY } else { cell / dz.abs() };
        let max_steps = self.w + self.h + 2;
        let mut t = 0.0f32;
        for _ in 0..max_steps {
            if !f(cz * self.w + cx, t) {
                return false;
            }
            if cx == ex && cz == ez {
                return true;
            }
            if t_max_x < t_max_z {
                t = t_max_x;
                t_max_x += t_dx;
                let n = cx as i64 + step_x;
                if n < 0 || n >= self.w as i64 {
                    return true;
                }
                cx = n as usize;
            } else {
                t = t_max_z;
                t_max_z += t_dz;
                let n = cz as i64 + step_z;
                if n < 0 || n >= self.h as i64 {
                    return true;
                }
                cz = n as usize;
            }
            if t > 1.0 {
                return true;
            }
        }
        true
    }

    /// 视线：a、b 的眼高（绝对高度）。障碍顶高于视线在该格的高度就挡住；起点、终点所在格不算。
    pub fn los(&self, a: V2, a_eye: f32, b: V2, b_eye: f32) -> bool {
        if !self.any_occ {
            return true;
        }
        let ia = self.index(a);
        let ib = self.index(b);
        self.walk(a, b, |i, t| {
            if i == ia || i == ib {
                return true;
            }
            let o = self.occ[i];
            if o == NO_OBSTACLE {
                return true;
            }
            let top = self.ground[i] + self.obstacles[o as usize].height;
            let y = a_eye + (b_eye - a_eye) * t.clamp(0.0, 1.0);
            top <= y
        })
    }

    /// 地面单位沿直线能否走到（途中没有障碍格）。
    pub fn walkable(&self, a: V2, b: V2) -> bool {
        if !self.any_occ {
            return true;
        }
        let ia = self.index(a);
        self.walk(a, b, |i, _| i == ia || self.occ[i] == NO_OBSTACLE)
    }

    /// 离 p 最近的空地格中心（p 本身是空地就原样返回）。
    pub fn nearest_free(&self, p: V2) -> V2 {
        if !self.blocked(p) {
            return p;
        }
        let (cx, cz) = self.cell_of(p);
        let max_r = self.w.max(self.h);
        for r in 1..max_r {
            let mut best: Option<(f32, V2)> = None;
            let r = r as i64;
            for dz in -r..=r {
                for dx in -r..=r {
                    if dx.abs() != r && dz.abs() != r {
                        continue;
                    }
                    let x = cx as i64 + dx;
                    let z = cz as i64 + dz;
                    if x < 0 || z < 0 || x >= self.w as i64 || z >= self.h as i64 {
                        continue;
                    }
                    let i = z as usize * self.w + x as usize;
                    if self.occ[i] == NO_OBSTACLE {
                        let c = self.center(x as usize, z as usize);
                        let d = (c[0] - p[0]).powi(2) + (c[1] - p[1]).powi(2);
                        if best.is_none_or(|(bd, _)| d < bd) {
                            best = Some((d, c));
                        }
                    }
                }
            }
            if let Some((_, c)) = best {
                return c;
            }
        }
        p
    }

    // A diagonal step requires both adjacent cardinal cells to be free. Four-way
    // components therefore give exactly the same reachability as this A*.
    fn connected(&mut self, start: usize, end: usize) -> bool {
        if self.components.is_empty() {
            let n = self.occ.len();
            self.components.resize(n, 0);
            let mut stack = Vec::new();
            let mut largest = 0;
            for root in 0..n {
                if self.components[root] != 0 || self.occ[root] != NO_OBSTACLE {
                    continue;
                }
                let id = root as u32 + 1;
                self.components[root] = id;
                stack.push(root);
                let mut size = 0;
                while let Some(i) = stack.pop() {
                    size += 1;
                    let x = i % self.w;
                    for j in [if x > 0 { i - 1 } else { i }, if x + 1 < self.w { i + 1 } else { i },
                              i.wrapping_sub(self.w), i + self.w] {
                        if j < n && self.components[j] == 0 && self.occ[j] == NO_OBSTACLE {
                            self.components[j] = id;
                            stack.push(j);
                        }
                    }
                }
                if size > largest { largest = size; self.main_component = id; }
            }
        }
        self.components[start] == self.components[end]
    }

    /// On projected building maps, a small sealed pocket can result from rounding
    /// walls onto cells. Only adjust initial placement within the given tolerance.
    pub fn spawn_site(&mut self, at: V2, tolerance: f32) -> V2 {
        let free = self.nearest_free(at);
        if tolerance <= 0.0 || !self.any_occ { return free; }
        let i = self.index(free);
        self.connected(i, i);
        let main = self.main_component;
        if self.components[i] == main { return free; }
        let (x,z) = self.cell_of(at);
        let radius = (tolerance / self.cell).ceil() as usize;
        let mut best = free;
        let mut limit = tolerance * tolerance;
        for j in z.saturating_sub(radius)..=(z+radius).min(self.h-1) {
            for k in x.saturating_sub(radius)..=(x+radius).min(self.w-1) {
                if self.components[j*self.w+k] != main { continue; }
                let q = self.center(k,j);
                let d = (q[0]-at[0]).powi(2)+(q[1]-at[1]).powi(2);
                if d < limit { limit = d; best = q; }
            }
        }
        best
    }

    /// 网格 A*（8 邻接，不切角），结果经拉直写进 out（不含起点，含终点）。找不到返回 false（out 清空）。
    pub fn find_path(&mut self, from: V2, to: V2, out: &mut Vec<V2>) -> bool {
        out.clear();
        let to = self.nearest_free(to);
        let from_free = self.nearest_free(from);
        let s = self.index(from_free);
        let goal = self.index(to);
        if s == goal {
            out.push(to);
            return true;
        }
        let n = self.w * self.h;
        if self.any_occ && !self.connected(s, goal) {
            return false;
        }
        if self.g.len() != n {
            self.g = vec![0.0; n];
            self.parent = vec![0; n];
            self.stamp = vec![0; n];
            self.closed = vec![0; n];
            self.epoch = 0;
        }
        self.epoch = self.epoch.wrapping_add(1);
        if self.epoch == 0 {
            self.stamp.fill(0);
            self.closed.fill(0);
            self.epoch = 1;
        }
        let ep = self.epoch;
        self.heap.clear();
        let w = self.w as i64;
        let h = self.h as i64;
        let (gx, gz) = ((goal % self.w) as f32, (goal / self.w) as f32);
        let heur = |i: usize| {
            let x = (i % w as usize) as f32;
            let z = (i / w as usize) as f32;
            let dx = (x - gx).abs();
            let dz = (z - gz).abs();
            dx.max(dz) + (std::f32::consts::SQRT_2 - 1.0) * dx.min(dz)
        };
        self.g[s] = 0.0;
        self.stamp[s] = ep;
        self.parent[s] = s as u32;
        self.heap.push(Node { f: heur(s), idx: s as u32 });
        let mut found = false;
        let mut expanded = 0usize;
        while let Some(Node { idx, .. }) = self.heap.pop() {
            let i = idx as usize;
            if self.closed[i] == ep {
                continue;
            }
            self.closed[i] = ep;
            if i == goal {
                found = true;
                break;
            }
            expanded += 1;
            if expanded > ASTAR_BUDGET {
                break;
            }
            let x = (i % self.w) as i64;
            let z = (i / self.w) as i64;
            for (dx, dz) in [(1i64, 0i64), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)] {
                let nx = x + dx;
                let nz = z + dz;
                if nx < 0 || nz < 0 || nx >= w || nz >= h {
                    continue;
                }
                let n = (nz * w + nx) as usize;
                if self.occ[n] != NO_OBSTACLE || self.closed[n] == ep {
                    continue;
                }
                let cost = if dx != 0 && dz != 0 {
                    // 不切角
                    if self.occ[(z * w + nx) as usize] != NO_OBSTACLE || self.occ[(nz * w + x) as usize] != NO_OBSTACLE {
                        continue;
                    }
                    std::f32::consts::SQRT_2
                } else {
                    1.0
                };
                let ng = self.g[i] + cost;
                if self.stamp[n] != ep || ng < self.g[n] {
                    self.stamp[n] = ep;
                    self.g[n] = ng;
                    self.parent[n] = i as u32;
                    self.heap.push(Node { f: ng + heur(n), idx: n as u32 });
                }
            }
        }
        if !found {
            return false;
        }
        // 回溯（倒序写入后翻转）
        let mut i = goal;
        while i != s {
            let (cx, cz) = (i % self.w, i / self.w);
            out.push(self.center(cx, cz));
            i = self.parent[i] as usize;
        }
        out.reverse();
        // Preserve the centres at both ends. An off-centre endpoint can cut a
        // blocked corner even when the A* centre-to-centre step is clear.
        out.insert(0, self.center(s % self.w, s / self.w));
        out.push(to);
        // 拉直：从当前点能直线走到的最远路点
        let mut write = 0usize;
        let mut cur = from;
        let mut k = 0usize;
        while k < out.len() {
            let mut far = k;
            let mut j = out.len() - 1;
            while j > k {
                if self.walkable(cur, out[j]) {
                    far = j;
                    break;
                }
                j -= 1;
            }
            out[write] = out[far];
            cur = out[far];
            write += 1;
            k = far + 1;
        }
        out.truncate(write);
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn wall() -> Vec<BoxDef> {
        // x = 0 处一道南北向的墙，z ∈ [-40, 40]
        vec![BoxDef { name: "wall".into(), center: [0.0, 0.0], size: [4.0, 80.0], angle_deg: 0.0, height: 10.0, hp: Some(100.0) }]
    }

    #[test]
    fn los_blocked_by_wall_and_open_over_it() {
        let g = Grid::new([-100.0, -100.0, 100.0, 100.0], 2.0, &wall(), &[]);
        assert!(!g.los([-20.0, 0.0], 1.5, [20.0, 0.0], 1.5));
        assert!(g.los([-20.0, 0.0], 30.0, [20.0, 0.0], 30.0), "高过墙顶的视线不被挡");
        assert!(g.los([-20.0, 60.0], 1.5, [20.0, 60.0], 1.5), "墙外侧");
    }

    #[test]
    fn path_goes_around_wall() {
        let mut g = Grid::new([-100.0, -100.0, 100.0, 100.0], 2.0, &wall(), &[]);
        let mut p = Vec::new();
        assert!(g.find_path([-20.0, 0.0], [20.0, 0.0], &mut p));
        assert!(!p.is_empty());
        let mut cur = [-20.0f32, 0.0];
        for q in &p {
            assert!(g.walkable(cur, *q), "拉直后的每段都可直走");
            cur = *q;
        }
        assert!(p.iter().any(|q| q[1].abs() >= 40.0), "绕过了墙端");
    }

    #[test]
    fn destroyed_obstacle_clears_cells() {
        let mut g = Grid::new([-100.0, -100.0, 100.0, 100.0], 2.0, &wall(), &[]);
        assert!(g.blocked([0.0, 0.0]));
        assert!(!g.damage_obstacle(0, 50.0));
        assert!(g.damage_obstacle(0, 60.0));
        assert!(!g.blocked([0.0, 0.0]));
        assert!(g.los([-20.0, 0.0], 1.5, [20.0, 0.0], 1.5));
    }

    #[test]
    fn disconnected_regions_reconnect_after_destruction() {
        let mut g = Grid::new([-30.0, -30.0, 30.0, 30.0], 2.0, &wall(), &[]);
        let mut path = Vec::new();
        assert!(!g.find_path([-20.0, 0.0], [20.0, 0.0], &mut path));
        assert!(g.damage_obstacle(0, 110.0));
        assert!(g.find_path([-20.0, 0.0], [20.0, 0.0], &mut path));
    }

    #[test]
    fn pocket_adjustment_is_opt_in_and_bounded() {
        let mut barrier = wall();
        barrier[0].center = [-8., 0.];
        let mut g = Grid::new([-16.,-16.,16.,16.], 2., &barrier, &[]);
        let p = [-13.,1.];
        assert_eq!(g.spawn_site(p, 0.), p);
        assert_eq!(g.spawn_site(p, 4.), p);
        let adjusted = g.spawn_site(p, 10.);
        assert!(!g.blocked(adjusted) && adjusted[0] > -8. && adjusted[0]-p[0] <= 10.);
    }

    #[test]
    fn off_centre_endpoints_never_cut_a_wall() {
        let mut g = Grid::new([-100.,-100.,100.,100.], 2., &wall(), &[]);
        let mut path = vec![];
        for p in [[-2.01,38.1],[-2.01,39.99],[-2.9,39.]] {
            assert!(g.find_path(p,[2.01,39.99],&mut path));
            let mut at = p;
            for &next in &path {
                assert!(g.walkable(at,next));
                at = next;
            }
            assert_eq!(at,[2.01,39.99]);
        }
    }

    #[test]
    fn rotated_box_contains() {
        let d = BoxDef { name: String::new(), center: [0.0, 0.0], size: [20.0, 2.0], angle_deg: 90.0, height: 5.0, hp: None };
        let o = Obstacle::from_def(&d);
        assert!(o.contains([0.0, 9.0]));
        assert!(!o.contains([9.0, 0.0]));
    }
}
