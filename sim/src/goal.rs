//! 友军小队的「自带目标」。
//!
//! **与 src/npc_goal_logic.h 对应，改一边必须改另一边。** 本文件逐条照搬那份头文件（规则表见
//! docs/plans/feature-2026-12-14-npc-goal.md）：同样的常量、同样的 Pick / Step 顺序、同样的滞回与拴绳；下面的测试照搬
//! tests/npc_goal_logic_test.cpp 的关键情形，输入输出一致。唯一的差别是坐标：C++ 用 (x, y, z) 只取 x / z，这里
//! 直接存 [x, z]；时间同为毫秒。
//!
//! 两层：基础目标（任务 / 援军 / 指挥给的：follow / hold / advance / escort / hunt，或者没有 = 自由小队）和当前目标
//! （每 K_THINK_MS 由 `step` 按规则重选，带滞回）。玩家指令（任何非 `Order::None`）压过当前目标；指令期间 `step` 照常
//! 跑（推进进度、战场判断），放手后取最新的目标，不走回头路。

pub type P = [f32; 2];

pub const K_THINK_MS: u64 = 1000;
pub const K_DWELL_MS: u64 = 5000;
pub const K_HOLD_RADIUS: f32 = 30.0;
pub const K_HUNT_RANGE: f32 = 200.0;
pub const K_ENGAGE_RANGE: f32 = 60.0;
pub const K_GROUP_RADIUS: f32 = 40.0;
pub const K_HUNT_KEEP: f32 = 1.3;
pub const K_PRESSURE_RANGE: f32 = 60.0;
pub const K_SUPPORT_ENTER: f32 = 1.0;
pub const K_SUPPORT_LEAVE: f32 = 0.4;
pub const K_SUPPORT_RANGE: f32 = 200.0;
pub const K_SUPPORT_KEEP_RANGE: f32 = 250.0;
pub const K_SUPPORT_STRENGTH: f32 = 0.6;
pub const K_REGROUP_ENTER: f32 = 0.35;
pub const K_REGROUP_LEAVE: f32 = 0.6;
pub const K_REGROUP_RANGE: f32 = 400.0;
pub const K_REGROUP_ARRIVE: f32 = 20.0;
pub const K_REGROUP_REST_MS: u64 = 15000;
pub const K_LEASH_EXTRA: f32 = 120.0;
pub const K_RETARGET_M: f32 = 20.0;
pub const K_ROUTE_MOST: usize = 8;
pub const K_GROUPS_MOST: usize = 8;
/// hold 的 param：K_HOME = 自由小队无事可做时站的地方（不是给它的点）。
pub const K_HOME: u32 = 1;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum Kind {
    #[default]
    None,
    Follow,
    Hold,
    Advance,
    Escort,
    Hunt,
    Support,
    Regroup,
}

impl Kind {
    pub fn name(self) -> &'static str {
        match self {
            Kind::None => "none",
            Kind::Follow => "follow",
            Kind::Hold => "hold",
            Kind::Advance => "advance",
            Kind::Escort => "escort",
            Kind::Hunt => "hunt",
            Kind::Support => "support",
            Kind::Regroup => "regroup",
        }
    }
}

pub fn horiz(a: P, b: P) -> f32 {
    let (x, z) = (a[0] - b[0], a[1] - b[1]);
    (x * x + z * z).sqrt()
}

#[derive(Clone, Copy, Debug, PartialEq, Default)]
pub struct Goal {
    pub kind: Kind,
    pub at: P,
    pub radius: f32,
    pub param: u32,
}

/// 基础目标。hold：at[0]；advance：按顺序的点，`next` 是正在去的那个（= n：全部到过，守最后一个）。
#[derive(Clone, Debug, PartialEq)]
pub struct Base {
    pub kind: Kind,
    pub at: Vec<P>,
    pub next: usize,
    pub radius: f32,
    pub param: u32,
}

impl Default for Base {
    fn default() -> Self {
        Base { kind: Kind::None, at: Vec::new(), next: 0, radius: K_HOLD_RADIUS, param: 0 }
    }
}

fn radius_or_default(r: f32) -> f32 {
    if r > 0.0 {
        r
    } else {
        K_HOLD_RADIUS
    }
}

pub fn follow_base() -> Base {
    Base { kind: Kind::Follow, ..Base::default() }
}
pub fn hold_base(at: P, radius: f32) -> Base {
    Base { kind: Kind::Hold, at: vec![at], radius: radius_or_default(radius), ..Base::default() }
}
/// 沿 `at` 推进（最多 K_ROUTE_MOST 个点；没有点 = 空基础目标）。
pub fn advance_base(at: &[P], radius: f32) -> Base {
    if at.is_empty() {
        return Base::default();
    }
    Base { kind: Kind::Advance, at: at[..at.len().min(K_ROUTE_MOST)].to_vec(), radius: radius_or_default(radius), ..Base::default() }
}
pub fn escort_base(radius: f32) -> Base {
    Base { kind: Kind::Escort, radius: radius_or_default(radius), ..Base::default() }
}
pub fn hunt_base() -> Base {
    Base { kind: Kind::Hunt, ..Base::default() }
}
pub fn base_valid(b: &Base) -> bool {
    if matches!(b.kind, Kind::Support | Kind::Regroup) || b.at.len() > K_ROUTE_MOST || b.next > b.at.len() || b.radius.is_nan() || b.radius <= 0.0 || !b.radius.is_finite() {
        return false;
    }
    if matches!(b.kind, Kind::Hold | Kind::Advance) && b.at.is_empty() {
        return false;
    }
    b.at.iter().all(|p| p.iter().all(|f| f.is_finite() && f.abs() <= 1.0e6))
}

/// 另一支友军小队。`follows`：它跟着某个玩家（招募来的小队：那个玩家管它，只有拴绳够得着它的锚定小队才去帮）。
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Friend {
    pub key: u32,
    pub at: P,
    pub pressure: f32,
    pub follows: bool,
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Group {
    pub at: P,
    pub weight: f32,
    pub nearest: f32,
}

/// 友军的压力：K_PRESSURE_RANGE 内敌人权重 / 存活人数（大型敌人算 3），5 s 内有人受伤 +0.5。
pub fn pressure(enemy_weight: f32, alive: i32, hurt_lately: bool) -> f32 {
    enemy_weight / (if alive > 0 { alive } else { 1 }) as f32 + if hurt_lately { 0.5 } else { 0.0 }
}

/// 把小队周围的威胁按顺序归成敌群（见 C++ Groups）。返回敌群数。
pub fn groups(pos: &[P], weight: &[f32], me: P, out: &mut Vec<Group>, most: usize) -> usize {
    out.clear();
    let most = most.min(K_GROUPS_MOST);
    for (i, &p) in pos.iter().enumerate() {
        let w = if weight[i] > 0.0 { weight[i] } else { 1.0 };
        let mut k: Option<usize> = None;
        let mut best = 0.0f32;
        for (j, g) in out.iter().enumerate() {
            let d = horiz(g.at, p);
            if d <= K_GROUP_RADIUS {
                k = Some(j);
                break;
            }
            if out.len() >= most && (k.is_none() || d < best) {
                k = Some(j);
                best = d;
            }
        }
        let d = horiz(me, p);
        match k {
            None => {
                if out.len() >= most {
                    continue;
                }
                out.push(Group { at: p, weight: w, nearest: d });
            }
            Some(k) => {
                let e = &mut out[k];
                let t = e.weight + w;
                for (ec, pc) in e.at.iter_mut().zip(p) {
                    *ec = (*ec * e.weight + pc * w) / t;
                }
                e.weight = t;
                if d < e.nearest {
                    e.nearest = d;
                }
            }
        }
    }
    out.len()
}

pub fn engaged(g: &[Group]) -> bool {
    g.iter().any(|g| g.nearest <= K_ENGAGE_RANGE)
}

pub fn enemy_near(g: &[Group], at: P, r: f32) -> bool {
    g.iter().any(|g| horiz(g.at, at) <= r)
}

pub struct Context<'a> {
    pub leash: f32,
    pub ms: u64,
    pub at: P,
    pub power: f32,
    pub engaged: bool,
    pub friends: &'a [Friend],
    pub groups: &'a [Group],
    pub escort_alive: bool,
    pub escort_at: P,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct State {
    pub base: Base,
    pub current: Goal,
    pub since: u64,
    pub thought: u64,
    pub rest_since: u64,
    pub reference: f32,
    pub regrouping: bool,
    pub home_set: bool,
    pub home: P,
    pub support_key: u32,
}

pub fn set_base(s: &mut State, b: Base) {
    s.base = b;
    s.current = Goal::default();
    s.since = 0;
    s.thought = 0;
    s.regrouping = false;
    s.rest_since = 0;
    s.support_key = 0;
    s.home_set = false;
}

pub fn strength(s: &State, power: f32) -> f32 {
    if s.reference > 0.0 {
        power / s.reference
    } else {
        1.0
    }
}
pub fn due(s: &State, ms: u64) -> bool {
    s.thought == 0 || ms - s.thought >= K_THINK_MS
}
pub fn dynamic(k: Kind) -> bool {
    matches!(k, Kind::Hunt | Kind::Support)
}
/// 基础目标是否允许战场自选（support / regroup）：不是 follow（玩家自己的小队跟着玩家），也不是 escort。
pub fn free(base: Kind) -> bool {
    base != Kind::Follow && base != Kind::Escort
}

/// 锚点与拴绳：hold 的点、advance 正在去的点（全部到过取最后一个）；活动半径 = 基础半径 + leash。
/// follow / escort / hunt / none 没有锚点。
pub fn anchor(b: &Base, c: &Context) -> Option<(P, f32)> {
    let at = match b.kind {
        Kind::Hold if !b.at.is_empty() => b.at[0],
        Kind::Advance if !b.at.is_empty() => b.at[if b.next < b.at.len() { b.next } else { b.at.len() - 1 }],
        _ => return None,
    };
    let leash = if c.leash > 0.0 && c.leash.is_finite() { c.leash } else { 0.0 };
    Some((at, b.radius + leash))
}

/// 基础目标的进度（见 C++ Progress）。
pub fn progress(s: &mut State, c: &Context) {
    let cur = s.current;
    let b = &mut s.base;
    if b.kind == Kind::Advance {
        while b.next < b.at.len() {
            let p = b.at[b.next];
            let reached = horiz(c.at, p) <= b.radius && !enemy_near(c.groups, p, b.radius);
            let passed = b.next + 1 < b.at.len() && horiz(c.at, b.at[b.next + 1]) < horiz(p, b.at[b.next + 1]);
            if !reached && !passed {
                break;
            }
            b.next += 1;
        }
    } else if b.kind == Kind::Escort && !c.escort_alive {
        let last = if cur.kind == Kind::Escort { cur.at } else { c.at };
        let r = b.radius;
        *b = hold_base(last, r);
    }
}

pub fn regroup_point(s: &State, c: &Context) -> P {
    let mut best: Option<usize> = None;
    let mut best_d = K_REGROUP_RANGE;
    for (i, f) in c.friends.iter().enumerate() {
        if f.pressure >= K_SUPPORT_LEAVE {
            continue;
        }
        let d = horiz(c.at, f.at);
        if d <= best_d {
            best = Some(i);
            best_d = d;
        }
    }
    if let Some(i) = best {
        return c.friends[i].at;
    }
    let b = &s.base;
    match b.kind {
        Kind::Hold => return b.at[0],
        Kind::Advance => return b.at[if b.next > 0 { b.next - 1 } else { 0 }],
        Kind::Escort if c.escort_alive => return c.escort_at,
        _ => {}
    }
    if s.home_set {
        s.home
    } else {
        c.at
    }
}

/// 规则要的目标（纯函数；state 只读它的滞回），顺序同 C++ Pick。
pub fn pick(s: &State, c: &Context) -> Goal {
    let b = &s.base;
    let mut g = Goal::default();
    if b.kind == Kind::Follow {
        g.kind = Kind::Follow;
        return g;
    }
    if s.regrouping {
        g.kind = Kind::Regroup;
        g.at = regroup_point(s, c);
        g.radius = K_REGROUP_ARRIVE;
        return g;
    }
    let anc = anchor(b, c);
    let may = |f: &Friend| match anc {
        Some((a, reach)) => horiz(a, f.at) <= reach,
        None => !f.follows,
    };
    let out_of_leash = anc.is_some_and(|(a, reach)| horiz(c.at, a) > reach);
    if free(b.kind) && strength(s, c.power) >= K_SUPPORT_STRENGTH && !out_of_leash {
        let mut pk: Option<usize> = None;
        if s.current.kind == Kind::Support {
            for (i, f) in c.friends.iter().enumerate() {
                if f.key == s.support_key && f.pressure >= K_SUPPORT_LEAVE && horiz(c.at, f.at) <= K_SUPPORT_KEEP_RANGE && may(f) {
                    pk = Some(i);
                    break;
                }
            }
        }
        if pk.is_none() && !c.engaged {
            let (mut best_p, mut best_d) = (0.0f32, 0.0f32);
            for (i, f) in c.friends.iter().enumerate() {
                let d = horiz(c.at, f.at);
                if f.pressure < K_SUPPORT_ENTER || d > K_SUPPORT_RANGE || !may(f) {
                    continue;
                }
                if pk.is_none() || f.pressure > best_p || (f.pressure == best_p && d < best_d) {
                    pk = Some(i);
                    best_p = f.pressure;
                    best_d = d;
                }
            }
        }
        if let Some(i) = pk {
            return Goal { kind: Kind::Support, at: c.friends[i].at, radius: K_HOLD_RADIUS, param: c.friends[i].key };
        }
    }
    match b.kind {
        Kind::Hold => return Goal { kind: Kind::Hold, at: b.at[0], radius: b.radius, param: 0 },
        Kind::Advance => {
            return if b.next < b.at.len() {
                Goal { kind: Kind::Advance, at: b.at[b.next], radius: b.radius, param: 0 }
            } else {
                Goal { kind: Kind::Hold, at: b.at[b.at.len() - 1], radius: b.radius, param: 0 }
            };
        }
        Kind::Escort if c.escort_alive => return Goal { kind: Kind::Escort, at: c.escort_at, radius: b.radius, param: 0 },
        _ => {}
    }
    let mut pk: Option<usize> = None;
    let mut best = K_HUNT_RANGE;
    for (i, gr) in c.groups.iter().enumerate() {
        if gr.nearest <= best {
            pk = Some(i);
            best = gr.nearest;
        }
    }
    if pk.is_some() && s.current.kind == Kind::Hunt {
        for (i, gr) in c.groups.iter().enumerate() {
            if horiz(gr.at, s.current.at) <= K_GROUP_RADIUS && gr.nearest <= best * K_HUNT_KEEP && gr.nearest <= K_HUNT_RANGE {
                pk = Some(i);
                break;
            }
        }
    }
    if let Some(i) = pk {
        return Goal { kind: Kind::Hunt, at: c.groups[i].at, radius: K_GROUP_RADIUS, param: 0 };
    }
    Goal { kind: Kind::Hold, at: if s.home_set { s.home } else { c.at }, radius: K_HOLD_RADIUS, param: K_HOME }
}

pub fn changed(a: &Goal, b: &Goal) -> bool {
    a.kind != b.kind || a.param != b.param || horiz(a.at, b.at) >= K_RETARGET_M
}

/// 一次思考（到点才做事）。当前目标变了返回 true。见 C++ Step。
pub fn step(s: &mut State, c: &Context) -> bool {
    if !due(s, c.ms) {
        return false;
    }
    s.thought = c.ms;
    if s.reference <= 0.0 || c.power > s.reference {
        s.reference = c.power;
    }
    if !free(s.base.kind) {
        s.regrouping = false;
    } else if !s.regrouping && strength(s, c.power) < K_REGROUP_ENTER {
        s.regrouping = true;
        s.rest_since = 0;
    }
    progress(s, c);
    let mut want = pick(s, c);
    if s.regrouping {
        if strength(s, c.power) >= K_REGROUP_LEAVE {
            s.regrouping = false;
        } else if !c.engaged && horiz(c.at, want.at) <= K_REGROUP_ARRIVE {
            if s.rest_since == 0 {
                s.rest_since = c.ms;
            } else if c.ms - s.rest_since >= K_REGROUP_REST_MS {
                s.regrouping = false;
                s.reference = c.power;
            }
        } else {
            s.rest_since = 0;
        }
        if !s.regrouping {
            s.rest_since = 0;
            want = pick(s, c);
        }
    }
    let was = s.current;
    let leashed = anchor(&s.base, c).is_some_and(|(a, reach)| horiz(c.at, a) > reach);
    if was.kind != Kind::None
        && want.kind != was.kind
        && want.kind != Kind::Regroup
        && was.kind != Kind::Regroup
        && !leashed
        && (dynamic(want.kind) || dynamic(was.kind))
        && c.ms - s.since < K_DWELL_MS
    {
        return false;
    }
    if want.kind == Kind::Hold && want.param == K_HOME && !(was.kind == Kind::Hold && was.param == K_HOME && s.home_set) {
        s.home = c.at;
        s.home_set = true;
        want.at = c.at;
    }
    if want.kind != was.kind {
        s.since = c.ms;
    }
    if want.kind == Kind::Support {
        s.support_key = want.param;
    }
    if was.kind != Kind::None && !changed(&was, &want) {
        return false;
    }
    s.current = want;
    true
}

/// mapcmd::Order 的对应：none = 单位默认（招募小队跟着玩家）；guard = 守点；attack_move = 边打边走；move = 只走。
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum Order {
    #[default]
    None,
    Move,
    Guard,
    AttackMove,
}

#[derive(Clone, Copy, Debug, PartialEq, Default)]
pub struct Command {
    pub order: Order,
    pub at: P,
}

pub fn command_of(g: &Goal) -> Command {
    let order = match g.kind {
        Kind::Hold | Kind::Escort => Order::Guard,
        Kind::Advance | Kind::Hunt | Kind::Support => Order::AttackMove,
        Kind::Regroup => Order::Move,
        Kind::None | Kind::Follow => return Command::default(),
    };
    Command { order, at: g.at }
}
pub fn player_drives(player: &Command) -> bool {
    player.order != Order::None
}
pub fn effective(player: &Command, goal: &Goal) -> Command {
    if player_drives(player) {
        *player
    } else {
        command_of(goal)
    }
}

// 照搬 tests/npc_goal_logic_test.cpp（坐标 (x, 0, z) → [x, z]）。
#[cfg(test)]
mod tests {
    use super::*;

    struct World {
        ms: u64,
        at: P,
        power: f32,
        friends: Vec<Friend>,
        groups: Vec<Group>,
        escort_alive: bool,
        escort_at: P,
        leash: f32,
    }

    impl World {
        fn new() -> Self {
            World { ms: 1000, at: [0.0, 0.0], power: 400.0, friends: vec![], groups: vec![], escort_alive: false, escort_at: [0.0, 0.0], leash: K_LEASH_EXTRA }
        }
        fn ctx(&self) -> Context<'_> {
            Context {
                leash: self.leash,
                ms: self.ms,
                at: self.at,
                power: self.power,
                engaged: engaged(&self.groups),
                friends: &self.friends,
                groups: &self.groups,
                escort_alive: self.escort_alive,
                escort_at: self.escort_at,
            }
        }
        fn enemy(&mut self, x: f32, z: f32) {
            self.enemy_w(x, z, 4.0);
        }
        fn enemy_w(&mut self, x: f32, z: f32, weight: f32) {
            let at = [x, z];
            self.groups.push(Group { at, weight, nearest: horiz(self.at, at) });
        }
        fn refresh(&mut self) {
            for g in &mut self.groups {
                g.nearest = horiz(self.at, g.at);
            }
        }
        fn friend(key: u32, x: f32, p: f32) -> Friend {
            Friend { key, at: [x, 0.0], pressure: p, follows: false }
        }
    }

    fn st(s: &mut State, w: &mut World) -> bool {
        w.ms += K_THINK_MS;
        step(s, &w.ctx())
    }
    fn st_dt(s: &mut State, w: &mut World, dt: u64) -> bool {
        w.ms += dt;
        step(s, &w.ctx())
    }
    fn none() -> Command {
        Command::default()
    }
    fn with_base(b: Base) -> State {
        let mut s = State::default();
        set_base(&mut s, b);
        s
    }

    #[test]
    fn player_first() {
        let mut s = with_base(hold_base([100.0, 0.0], 0.0));
        let mut w = World::new();
        assert!(st(&mut s, &mut w), "the first think picks a goal");
        assert!(s.current.kind == Kind::Hold && s.current.at[0] == 100.0);
        let mv = Command { order: Order::Move, at: [-50.0, 10.0] };
        assert!(!player_drives(&none()) && player_drives(&mv));
        let e = effective(&mv, &s.current);
        assert!(e.order == Order::Move && e.at == [-50.0, 10.0], "the player's order goes over the goal");
        let g = effective(&none(), &s.current);
        assert!(g.order == Order::Guard && g.at[0] == 100.0, "released: the goal's hold as a guard");
        let mut k = Goal { at: [1.0, 0.0], ..Goal::default() };
        for (kind, order) in [
            (Kind::Follow, Order::None),
            (Kind::None, Order::None),
            (Kind::Advance, Order::AttackMove),
            (Kind::Hunt, Order::AttackMove),
            (Kind::Support, Order::AttackMove),
            (Kind::Regroup, Order::Move),
            (Kind::Escort, Order::Guard),
        ] {
            k.kind = kind;
            assert_eq!(command_of(&k).order, order, "{kind:?}");
        }
        assert!(!step(&mut s, &w.ctx()), "no think before K_THINK_MS");
    }

    #[test]
    fn follow_unchanged() {
        let mut s = with_base(follow_base());
        let mut w = World::new();
        w.enemy_w(30.0, 0.0, 10.0);
        w.friends.push(World::friend(7, 50.0, 5.0));
        w.power = 50.0;
        st(&mut s, &mut w);
        w.power = 10.0;
        for _ in 0..5 {
            st(&mut s, &mut w);
        }
        assert!(s.current.kind == Kind::Follow && !s.regrouping);
        assert_eq!(effective(&none(), &s.current).order, Order::None);
    }

    #[test]
    fn advance_in_order() {
        let mut s = with_base(advance_base(&[[100.0, 0.0], [200.0, 0.0], [300.0, 0.0]], 15.0));
        let mut w = World::new();
        st(&mut s, &mut w);
        assert!(s.current.kind == Kind::Advance && s.current.at[0] == 100.0);
        w.at[0] = 95.0;
        w.enemy(100.0, 5.0);
        st(&mut s, &mut w);
        assert!(s.base.next == 0 && s.current.at[0] == 100.0, "enemy on the point: not done");
        w.groups.clear();
        st(&mut s, &mut w);
        assert!(s.base.next == 1 && s.current.kind == Kind::Advance && s.current.at[0] == 200.0);
        w.at[0] = 290.0;
        st(&mut s, &mut w);
        assert!(s.base.next == 3 && s.current.kind == Kind::Hold && s.current.at[0] == 300.0);
    }

    #[test]
    fn progress_under_order_release_takes_newest() {
        let mut s = with_base(advance_base(&[[100.0, 0.0], [200.0, 0.0], [300.0, 0.0]], 15.0));
        let mut w = World::new();
        st(&mut s, &mut w);
        let order = Command { order: Order::Move, at: [250.0, 40.0] };
        for x in [60.0f32, 140.0, 210.0, 250.0] {
            w.at = [x, if x > 200.0 { 40.0 } else { 0.0 }];
            st(&mut s, &mut w);
            assert_eq!(effective(&order, &s.current).order, Order::Move);
        }
        assert_eq!(s.base.next, 2, "points gone by under the order are done");
        let e = effective(&none(), &s.current);
        assert!(e.order == Order::AttackMove && e.at[0] == 300.0, "released: on to the newest point");
    }

    #[test]
    fn support_and_hysteresis() {
        let mut s = with_base(hold_base([0.0, 0.0], 0.0));
        let mut w = World::new();
        st(&mut s, &mut w);
        assert_eq!(s.current.kind, Kind::Hold);
        w.friends.push(World::friend(11, 150.0, 0.9));
        st_dt(&mut s, &mut w, K_DWELL_MS);
        assert_eq!(s.current.kind, Kind::Hold, "under enter: no support");
        w.friends[0].pressure = 1.5;
        st(&mut s, &mut w);
        assert!(s.current.kind == Kind::Support && s.current.at[0] == 150.0 && s.current.param == 11);
        assert_eq!(effective(&none(), &s.current).order, Order::AttackMove);
        w.friends[0].pressure = 0.6;
        st_dt(&mut s, &mut w, K_DWELL_MS);
        assert_eq!(s.current.kind, Kind::Support, "between leave and enter: kept");
        w.enemy(20.0, 0.0);
        st(&mut s, &mut w);
        assert_eq!(s.current.kind, Kind::Support, "engaged while supporting: kept");
        w.groups.clear();
        w.friends[0].pressure = 0.3;
        st_dt(&mut s, &mut w, 1000);
        assert_eq!(s.current.kind, Kind::Hold, "under leave: back");
        w.friends[0].pressure = 2.0;
        st_dt(&mut s, &mut w, 1000);
        assert_eq!(s.current.kind, Kind::Hold, "within the dwell: waits");
        st_dt(&mut s, &mut w, K_DWELL_MS);
        assert_eq!(s.current.kind, Kind::Support, "after the dwell: support");

        let mut t = with_base(hold_base([0.0, 0.0], 0.0));
        let mut v = World::new();
        v.friends.push(World::friend(3, 100.0, 3.0));
        v.enemy(30.0, 0.0);
        st(&mut t, &mut v);
        assert_eq!(t.current.kind, Kind::Hold, "engaged itself: no support begun");

        let mut u = with_base(hold_base([0.0, 0.0], 0.0));
        let mut x = World::new();
        x.friends.push(World::friend(3, K_SUPPORT_RANGE + 10.0, 3.0));
        st(&mut u, &mut x);
        assert_eq!(u.current.kind, Kind::Hold, "beyond K_SUPPORT_RANGE");

        let mut f = with_base(follow_base());
        let mut y = World::new();
        y.friends.push(World::friend(3, 50.0, 3.0));
        st(&mut f, &mut y);
        assert_eq!(f.current.kind, Kind::Follow);
    }

    #[test]
    fn regroup_and_hysteresis() {
        let mut s = with_base(hold_base([0.0, 0.0], 0.0));
        let mut w = World::new();
        w.at[0] = 80.0;
        w.friends.push(World::friend(5, -100.0, 0.1));
        st(&mut s, &mut w);
        assert!(s.current.kind == Kind::Hold && s.reference == 400.0);
        w.power = 150.0;
        st(&mut s, &mut w);
        assert_eq!(s.current.kind, Kind::Hold);
        w.power = 130.0;
        st(&mut s, &mut w);
        assert!(s.current.kind == Kind::Regroup && s.current.at[0] == -100.0);
        assert_eq!(effective(&none(), &s.current).order, Order::Move);
        w.power = 200.0;
        st(&mut s, &mut w);
        assert_eq!(s.current.kind, Kind::Regroup);
        w.friends.push(World::friend(9, 60.0, 3.0));
        st(&mut s, &mut w);
        assert_eq!(s.current.kind, Kind::Regroup, "regrouping: no support");
        w.friends.truncate(1);
        w.at[0] = -95.0;
        st(&mut s, &mut w);
        assert!(s.regrouping && s.rest_since != 0);
        st_dt(&mut s, &mut w, K_REGROUP_REST_MS);
        assert!(!s.regrouping && s.reference == 200.0 && s.current.kind == Kind::Hold && s.current.at[0] == 0.0);

        let mut t = with_base(hold_base([0.0, 0.0], 0.0));
        let mut v = World::new();
        v.power = 100.0;
        st(&mut t, &mut v);
        v.power = 30.0;
        st(&mut t, &mut v);
        assert_eq!(t.current.kind, Kind::Regroup);
        v.power = 70.0;
        st(&mut t, &mut v);
        assert!(t.current.kind == Kind::Hold && !t.regrouping);

        let mut u = with_base(hold_base([500.0, 0.0], 0.0));
        let mut x = World::new();
        x.power = 100.0;
        st(&mut u, &mut x);
        x.power = 10.0;
        st(&mut u, &mut x);
        assert!(u.current.kind == Kind::Regroup && u.current.at[0] == 500.0);
    }

    #[test]
    fn hunt_and_idle() {
        let mut s = State::default();
        let mut w = World::new();
        w.at[0] = 10.0;
        st(&mut s, &mut w);
        assert!(s.current.kind == Kind::Hold && s.current.param == K_HOME && s.home_set && s.home[0] == 10.0);
        assert_eq!(effective(&none(), &s.current).order, Order::Guard);
        w.enemy(150.0, 0.0);
        w.enemy(-120.0, 0.0);
        st_dt(&mut s, &mut w, K_DWELL_MS);
        assert!(s.current.kind == Kind::Hunt && s.current.at[0] == -120.0, "free squad hunts within K_HUNT_RANGE");
        w.at[0] = 15.0;
        w.groups[0].at[0] = 140.0;
        w.refresh();
        st(&mut s, &mut w);
        assert_eq!(s.current.at[0], -120.0, "kept within K_HUNT_KEEP");
        w.groups[1].at[0] = -130.0;
        w.refresh();
        assert!(!st(&mut s, &mut w) && s.current.at[0] == -120.0, "moved under K_RETARGET_M");
        w.groups[1].at[0] = -145.0;
        w.refresh();
        assert!(st(&mut s, &mut w) && s.current.at[0] == -145.0);
        w.groups.clear();
        w.at[0] = -140.0;
        st_dt(&mut s, &mut w, K_DWELL_MS);
        assert!(s.current.kind == Kind::Hold && s.current.param == K_HOME && s.home[0] == -140.0);
        let mut t = State::default();
        let mut v = World::new();
        v.enemy(K_HUNT_RANGE + 50.0, 0.0);
        st(&mut t, &mut v);
        assert_eq!(t.current.kind, Kind::Hold, "beyond K_HUNT_RANGE: not hunted");
    }

    #[test]
    fn escort_and_base() {
        let mut s = with_base(escort_base(0.0));
        let mut w = World::new();
        w.escort_alive = true;
        w.escort_at = [40.0, 0.0];
        st(&mut s, &mut w);
        assert!(s.current.kind == Kind::Escort && s.current.at[0] == 40.0);
        w.escort_at[0] = 55.0;
        assert!(!st(&mut s, &mut w));
        w.escort_at[0] = 70.0;
        assert!(st(&mut s, &mut w) && s.current.at[0] == 70.0);
        w.friends.push(World::friend(1, 20.0, 5.0));
        st(&mut s, &mut w);
        assert_eq!(s.current.kind, Kind::Escort);
        w.friends.clear();
        w.escort_alive = false;
        st(&mut s, &mut w);
        assert!(s.base.kind == Kind::Hold && s.current.kind == Kind::Hold && s.current.at[0] == 70.0);
        let mut b = hold_base([1.0, 3.0], 0.0);
        assert!(base_valid(&b));
        b.kind = Kind::Support;
        assert!(!base_valid(&b));
        let a = Base { kind: Kind::Advance, ..Base::default() };
        assert!(!base_valid(&a));
        assert!(base_valid(&Base::default()) && base_valid(&follow_base()) && base_valid(&hunt_base()));
    }

    #[test]
    fn group_summary() {
        let pos = [[100.0, 0.0], [110.0, 10.0], [-80.0, 0.0], [105.0, -5.0], [-90.0, 5.0]];
        let weight = [1.0, 3.0, 1.0, 1.0, 1.0];
        let mut g = Vec::new();
        assert_eq!(groups(&pos, &weight, [0.0, 0.0], &mut g, K_GROUPS_MOST), 2);
        assert!(g[0].weight == 5.0 && g[0].nearest == 100.0);
        assert!(g[1].weight == 2.0 && g[1].nearest == 80.0);
        assert!(!engaged(&g));
        let mut h = Vec::new();
        assert!(groups(&[[30.0, 0.0]], &[1.0], [0.0, 0.0], &mut h, 1) == 1 && engaged(&h));
        assert!(pressure(6.0, 3, false) == 2.0 && pressure(0.0, 0, true) == 0.5);
    }

    #[test]
    fn leash_chain_never_past_reach() {
        // 一串受压友军，每个都在小队当前位置再往外 140 m：重算 40 次也不越出活动半径。
        let origin = [0.0, 0.0];
        let reach = K_HOLD_RADIUS + K_LEASH_EXTRA;
        let mut s = with_base(hold_base(origin, 0.0));
        let mut w = World::new();
        st_dt(&mut s, &mut w, K_DWELL_MS);
        let mut worst = 0.0f32;
        for i in 0..40 {
            w.friends = vec![Friend { key: 100 + i, at: [w.at[0] + 140.0, 0.0], pressure: 3.0, follows: false }];
            st_dt(&mut s, &mut w, K_DWELL_MS);
            assert!(horiz(s.current.at, origin) <= reach, "re-pick {i}: goal inside the reach");
            w.at = s.current.at;
            worst = worst.max(horiz(w.at, origin));
        }
        assert!(worst <= reach && worst > 0.0);
    }

    #[test]
    fn leash_two_holds_help_each_other_without_drifting() {
        let origin = [0.0, 0.0];
        let b0 = [250.0, 0.0];
        let reach = K_HOLD_RADIUS + K_LEASH_EXTRA;
        let mut a = with_base(hold_base(origin, 0.0));
        let mut b = with_base(hold_base(b0, 0.0));
        let mut wa = World::new();
        let mut wb = World::new();
        wb.at = b0;
        st_dt(&mut a, &mut wa, K_DWELL_MS);
        st_dt(&mut b, &mut wb, K_DWELL_MS);
        for i in 0..60 {
            let a_pressed = (i / 7) % 2 == 0;
            wa.friends = vec![Friend { key: 2, at: wb.at, pressure: if a_pressed { 0.0 } else { 3.0 }, follows: false }];
            wb.friends = vec![Friend { key: 1, at: wa.at, pressure: if a_pressed { 3.0 } else { 0.0 }, follows: false }];
            st(&mut a, &mut wa);
            st(&mut b, &mut wb);
            for c in 0..2 {
                wa.at[c] = (wa.at[c] + a.current.at[c]) * 0.5;
                wb.at[c] = (wb.at[c] + b.current.at[c]) * 0.5;
            }
            assert!(horiz(a.current.at, origin) <= reach && horiz(b.current.at, b0) <= reach);
            assert!(horiz(wa.at, origin) <= reach && horiz(wb.at, b0) <= reach);
        }
    }

    #[test]
    fn leash_out_of_reach_goes_back_at_once() {
        let reach = K_HOLD_RADIUS + K_LEASH_EXTRA;
        let mut s = with_base(hold_base([0.0, 0.0], 0.0));
        let mut w = World::new();
        st_dt(&mut s, &mut w, K_DWELL_MS);
        w.friends.push(World::friend(5, 100.0, 3.0));
        st_dt(&mut s, &mut w, K_DWELL_MS);
        assert_eq!(s.current.kind, Kind::Support);
        w.at[0] = reach + 30.0;
        w.friends[0].at[0] = reach + 40.0;
        st(&mut s, &mut w);
        assert!(s.current.kind == Kind::Hold && s.current.at[0] == 0.0, "out of its reach: back at once (no dwell)");

        let mut s = with_base(hold_base([0.0, 0.0], 0.0));
        let mut w = World::new();
        w.leash = 0.0;
        st_dt(&mut s, &mut w, K_DWELL_MS);
        w.friends.push(World::friend(5, 100.0, 3.0));
        st_dt(&mut s, &mut w, K_DWELL_MS);
        assert_eq!(s.current.kind, Kind::Hold, "leash 0: past the hold radius not helped");
    }

    #[test]
    fn leash_advance_anchor_and_recruited() {
        let mut s = with_base(advance_base(&[[400.0, 0.0], [800.0, 0.0]], 15.0));
        let mut w = World::new();
        st_dt(&mut s, &mut w, K_DWELL_MS);
        w.friends.push(World::friend(5, 100.0, 3.0));
        st_dt(&mut s, &mut w, K_DWELL_MS);
        assert_eq!(s.current.kind, Kind::Advance, "a friend 300 m short of the point: not helped");
        w.at[0] = 380.0;
        w.friends[0].at[0] = 450.0;
        st_dt(&mut s, &mut w, K_DWELL_MS);
        assert_eq!(s.current.kind, Kind::Support);

        let reach = K_HOLD_RADIUS + K_LEASH_EXTRA;
        let recruited = Friend { key: 5, at: [100.0, 0.0], pressure: 3.0, follows: true };
        let mut f = State::default();
        let mut w = World::new();
        st_dt(&mut f, &mut w, K_DWELL_MS);
        w.friends.push(recruited);
        st_dt(&mut f, &mut w, K_DWELL_MS);
        assert!(f.current.kind == Kind::Hold && f.current.param == K_HOME, "a free squad leaves a recruited squad alone");
        let mut h = with_base(hold_base([0.0, 0.0], 0.0));
        let mut v = World::new();
        st_dt(&mut h, &mut v, K_DWELL_MS);
        v.friends.push(recruited);
        st_dt(&mut h, &mut v, K_DWELL_MS);
        assert_eq!(h.current.kind, Kind::Support, "a hold helps a recruited squad inside its reach");
        let mut g = with_base(hold_base([0.0, 0.0], 0.0));
        let mut x = World::new();
        st_dt(&mut g, &mut x, K_DWELL_MS);
        let mut r = recruited;
        r.at[0] = reach + 20.0;
        x.friends.push(r);
        x.at[0] = 60.0;
        st_dt(&mut g, &mut x, K_DWELL_MS);
        assert_eq!(g.current.kind, Kind::Hold, "...not one past it");
    }
}
