//! 小队「自带目标」规则（与插件 src/npc_goal_logic.h 同一套语义，方便逐条对照）。
//!
//! 每个小队有：
//! - base：自带目标（场景 squads.*.goal，可被 commands[].set_base 换掉——相当于任务脚本改派）；
//! - order：玩家指令（commands[].order），存在时**优先于一切**；cancel_order 后立即回到最新的 base；
//! - current：每约 1 秒（[`Rules::eval_interval`]）重算一次的当前目标。
//!
//! 重算顺序（[`evaluate`]）：
//! 1. 有 order → current = order。
//! 2. regroup（战损过重后撤重整）：强度 < `regroup_enter` 且比上次重整结束时又掉了 `regroup_drop` 以上 → 进入；
//!    在重整点待满 `regroup_hold` 秒且附近无敌，或强度回到 `regroup_recover` 以上 → 退出（记下退出时强度，作为下次进入的滞回基准）。
//! 3. support（支援受压友军小队）：自己压力 < `support_exit`，且 `support_radius` 内有同阵营小队压力 ≥ `support_enter`
//!    → 去支援压力最大的那个（平局取下标小的）；对方压力 < `support_exit` 或全灭、且已待满 `min_dwell` 秒 → 退出；
//!    自己压力 ≥ `support_enter` 时立即退出（先顾自己）。
//! 4. 否则按 base：follow / hold / advance（逐点推进，到点前进一格，终点转 hold）/ escort / hunt / support / regroup。
//!
//! 压力 = 小队中心 `engage_radius` 内的敌人数 / 本队可战斗人数。强度 = 本队站着的成员血量和 / 出场过的成员满血量和。
//! advance 的推进进度属于 base 本身：被 support / regroup / order 打断后回来，从打断前的那一格继续。

use crate::map::V2;

#[derive(Clone, Debug, PartialEq)]
pub enum FollowTarget {
    Squad(usize),
    /// 最近的玩家替身。
    Player,
}

#[derive(Clone, Debug, PartialEq)]
pub enum Goal {
    Follow(FollowTarget),
    Hold { point: V2, radius: f32 },
    Advance { points: Vec<V2>, arrive: f32, hold_radius: f32 },
    Escort { squad: usize, radius: f32 },
    Hunt,
    Support { squad: usize },
    Regroup { point: V2 },
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Follow,
    Hold,
    Advance,
    Escort,
    Hunt,
    Support,
    Regroup,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Source {
    Order,
    Base,
    /// 规则 3 自动触发的支援。
    AutoSupport,
    /// 规则 2 自动触发的重整。
    AutoRegroup,
}

/// 当前目标：单位据此行动。
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Current {
    pub kind: Kind,
    pub source: Source,
    /// 要去的点（hold 的守点、advance 的当前路点、follow / escort / support 的对方中心、hunt 的最近敌人）。
    pub point: V2,
    /// 到了以后在多大半径内交战 / 停留。
    pub radius: f32,
    /// 跟随 / 护送 / 支援的对象小队。
    pub squad: Option<usize>,
    /// 是否已经到达（advance 走完全程时为 true，此时按 hold 行事）。
    pub arrived: bool,
}

#[derive(Clone, Debug)]
pub struct Rules {
    pub eval_interval: f32,
    pub engage_radius: f32,
    pub regroup_enter: f32,
    pub regroup_drop: f32,
    pub regroup_recover: f32,
    pub regroup_hold: f32,
    pub support_radius: f32,
    pub support_enter: f32,
    pub support_exit: f32,
    pub min_dwell: f32,
    pub follow_radius: f32,
}

impl Default for Rules {
    fn default() -> Self {
        Rules {
            eval_interval: 1.0,
            engage_radius: 60.0,
            regroup_enter: 0.35,
            regroup_drop: 0.15,
            regroup_recover: 0.7,
            regroup_hold: 15.0,
            support_radius: 250.0,
            support_enter: 2.0,
            support_exit: 1.0,
            min_dwell: 5.0,
            follow_radius: 20.0,
        }
    }
}

/// 一个小队在本次重算时的外部情况（由模拟内核填）。
#[derive(Clone, Copy, Debug, Default)]
pub struct View {
    pub side: u8,
    pub pos: V2,
    /// 能战斗的人数（站着的）。
    pub alive: u32,
    pub strength: f32,
    pub enemies_near: u32,
    pub pressure: f32,
}

/// 重算时用到的全局信息。
pub struct Ctx<'a> {
    pub now: f32,
    pub squads: &'a [View],
    /// 离本队中心最近的敌人位置（任意距离；没有敌人为 None）。
    pub nearest_enemy: Option<V2>,
    /// 离本队中心最近的玩家替身位置。
    pub nearest_player: Option<V2>,
}

#[derive(Clone, Debug)]
pub struct State {
    pub base: Goal,
    /// base 为 advance 时已推进到第几个路点。
    pub base_idx: usize,
    pub order: Option<Goal>,
    pub order_idx: usize,
    pub allow_support: bool,
    pub allow_regroup: bool,
    pub rally: V2,
    pub current: Current,
    pub support_target: Option<usize>,
    pub support_since: f32,
    pub regrouping: bool,
    pub regroup_arrived_at: Option<f32>,
    /// 上次重整退出时的强度（滞回基准）；初值 1。
    pub regroup_exit_strength: f32,
    pub next_eval: f32,
    /// 进入 support / regroup 的次数（指标用）。
    pub support_count: u32,
    pub regroup_count: u32,
}

impl State {
    pub fn new(base: Goal, allow_support: bool, allow_regroup: bool, rally: V2) -> Self {
        State {
            base,
            base_idx: 0,
            order: None,
            order_idx: 0,
            allow_support,
            allow_regroup,
            rally,
            current: Current { kind: Kind::Hold, source: Source::Base, point: rally, radius: 40.0, squad: None, arrived: false },
            support_target: None,
            support_since: 0.0,
            regrouping: false,
            regroup_arrived_at: None,
            regroup_exit_strength: 1.0,
            next_eval: 0.0,
            support_count: 0,
            regroup_count: 0,
        }
    }

    /// 玩家指令：立即生效。
    pub fn set_order(&mut self, g: Goal) {
        self.order = Some(g);
        self.order_idx = 0;
        self.next_eval = f32::NEG_INFINITY;
    }

    /// 取消玩家指令：立即回到最新的自带目标。
    pub fn cancel_order(&mut self) {
        self.order = None;
        self.next_eval = f32::NEG_INFINITY;
    }

    /// 脚本换自带目标（推进进度清零）。
    pub fn set_base(&mut self, g: Goal) {
        self.base = g;
        self.base_idx = 0;
        self.next_eval = f32::NEG_INFINITY;
    }
}

fn dist(a: V2, b: V2) -> f32 {
    ((a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2)).sqrt()
}

/// 把一个目标解析成 Current；advance 的进度 idx 在这里前进。
fn resolve(goal: &Goal, idx: &mut usize, me: &View, ctx: &Ctx, source: Source, rules: &Rules) -> Current {
    let mk = |kind, point, radius, squad, arrived| Current { kind, source, point, radius, squad, arrived };
    match goal {
        Goal::Follow(FollowTarget::Squad(s)) => {
            let v = ctx.squads[*s];
            let p = if v.alive > 0 { v.pos } else { me.pos };
            mk(Kind::Follow, p, rules.follow_radius, Some(*s), false)
        }
        Goal::Follow(FollowTarget::Player) => mk(Kind::Follow, ctx.nearest_player.unwrap_or(me.pos), rules.follow_radius, None, false),
        Goal::Hold { point, radius } => mk(Kind::Hold, *point, *radius, None, false),
        Goal::Advance { points, arrive, hold_radius } => {
            while *idx < points.len() && dist(me.pos, points[*idx]) <= *arrive {
                *idx += 1;
            }
            if *idx >= points.len() {
                mk(Kind::Advance, points[points.len() - 1], *hold_radius, None, true)
            } else {
                mk(Kind::Advance, points[*idx], *arrive, None, false)
            }
        }
        Goal::Escort { squad, radius } => {
            let v = ctx.squads[*squad];
            let p = if v.alive > 0 { v.pos } else { me.pos };
            mk(Kind::Escort, p, *radius, Some(*squad), false)
        }
        Goal::Hunt => mk(Kind::Hunt, ctx.nearest_enemy.unwrap_or(me.pos), rules.engage_radius, None, false),
        Goal::Support { squad } => {
            let v = ctx.squads[*squad];
            let p = if v.alive > 0 { v.pos } else { me.pos };
            mk(Kind::Support, p, rules.engage_radius, Some(*squad), false)
        }
        Goal::Regroup { point } => mk(Kind::Regroup, *point, 15.0, None, false),
    }
}

/// 重算 `me` 号小队的当前目标。返回 true 表示确实重算了（到点了）。
pub fn evaluate(st: &mut State, me_idx: usize, ctx: &Ctx, rules: &Rules) -> bool {
    if ctx.now < st.next_eval {
        return false;
    }
    st.next_eval = ctx.now + rules.eval_interval;
    let me = ctx.squads[me_idx];

    // 1. 玩家指令优先
    if let Some(order) = st.order.clone() {
        let mut idx = st.order_idx;
        st.current = resolve(&order, &mut idx, &me, ctx, Source::Order, rules);
        st.order_idx = idx;
        return true;
    }

    // 2. regroup
    if st.allow_regroup {
        if st.regrouping {
            let at_rally = dist(me.pos, st.rally) <= 20.0;
            if at_rally && st.regroup_arrived_at.is_none() {
                st.regroup_arrived_at = Some(ctx.now);
            }
            let held = st.regroup_arrived_at.is_some_and(|t| ctx.now - t >= rules.regroup_hold) && me.enemies_near == 0;
            if held || me.strength >= rules.regroup_recover || me.alive == 0 {
                st.regrouping = false;
                st.regroup_exit_strength = me.strength;
            }
        } else if me.alive > 0
            && me.strength < rules.regroup_enter
            && me.strength < st.regroup_exit_strength - rules.regroup_drop
        {
            st.regrouping = true;
            st.regroup_arrived_at = None;
            st.regroup_count += 1;
            st.support_target = None;
        }
        if st.regrouping {
            let mut idx = 0;
            st.current = resolve(&Goal::Regroup { point: st.rally }, &mut idx, &me, ctx, Source::AutoRegroup, rules);
            return true;
        }
    }

    // 3. support
    if st.allow_support {
        if let Some(t) = st.support_target {
            let v = ctx.squads[t];
            let dwell = ctx.now - st.support_since >= rules.min_dwell;
            let relieved = v.alive == 0 || (v.pressure < rules.support_exit && dwell);
            if relieved || me.pressure >= rules.support_enter {
                st.support_target = None;
            }
        } else if me.pressure < rules.support_exit && me.alive > 0 {
            let mut best: Option<(f32, usize)> = None;
            for (i, v) in ctx.squads.iter().enumerate() {
                if i == me_idx || v.side != me.side || v.alive == 0 || v.pressure < rules.support_enter {
                    continue;
                }
                if dist(v.pos, me.pos) > rules.support_radius {
                    continue;
                }
                if best.is_none_or(|(bp, _)| v.pressure > bp) {
                    best = Some((v.pressure, i));
                }
            }
            if let Some((_, i)) = best {
                st.support_target = Some(i);
                st.support_since = ctx.now;
                st.support_count += 1;
            }
        }
        if let Some(t) = st.support_target {
            let mut idx = 0;
            st.current = resolve(&Goal::Support { squad: t }, &mut idx, &me, ctx, Source::AutoSupport, rules);
            return true;
        }
    }

    // 4. 自带目标
    let base = st.base.clone();
    let mut idx = st.base_idx;
    st.current = resolve(&base, &mut idx, &me, ctx, Source::Base, rules);
    st.base_idx = idx;
    true
}

#[cfg(test)]
mod tests {
    use super::*;

    fn view(side: u8, pos: V2, alive: u32, strength: f32, enemies: u32) -> View {
        View { side, pos, alive, strength, enemies_near: enemies, pressure: enemies as f32 / alive.max(1) as f32 }
    }

    fn eval(st: &mut State, me: usize, now: f32, squads: &[View]) -> Current {
        st.next_eval = f32::NEG_INFINITY;
        let ctx = Ctx { now, squads, nearest_enemy: Some([500.0, 0.0]), nearest_player: None };
        evaluate(st, me, &ctx, &Rules::default());
        st.current
    }

    fn advance() -> Goal {
        Goal::Advance { points: vec![[0.0, 100.0], [0.0, 200.0]], arrive: 15.0, hold_radius: 40.0 }
    }

    #[test]
    fn order_overrides_and_cancel_returns_to_latest_base() {
        let mut st = State::new(advance(), true, true, [0.0, 0.0]);
        let squads = [view(0, [0.0, 95.0], 6, 1.0, 0)];
        let c = eval(&mut st, 0, 0.0, &squads);
        assert_eq!((c.kind, c.point), (Kind::Advance, [0.0, 200.0]), "已到第一个路点，推进到第二个");
        st.set_order(Goal::Hold { point: [50.0, 0.0], radius: 30.0 });
        let c = eval(&mut st, 0, 1.0, &squads);
        assert_eq!((c.kind, c.source), (Kind::Hold, Source::Order));
        // 指令期间脚本改了自带目标
        st.set_base(Goal::Hunt);
        let c = eval(&mut st, 0, 2.0, &squads);
        assert_eq!(c.source, Source::Order, "指令仍优先");
        st.cancel_order();
        let c = eval(&mut st, 0, 3.0, &squads);
        assert_eq!((c.kind, c.source), (Kind::Hunt, Source::Base), "回到最新的自带目标");
    }

    #[test]
    fn order_beats_regroup() {
        let mut st = State::new(advance(), true, true, [0.0, 0.0]);
        st.set_order(Goal::Hold { point: [50.0, 0.0], radius: 30.0 });
        let squads = [view(0, [0.0, 50.0], 2, 0.1, 5)];
        assert_eq!(eval(&mut st, 0, 0.0, &squads).source, Source::Order);
    }

    #[test]
    fn advance_progress_survives_interruption() {
        let mut st = State::new(advance(), true, true, [0.0, 0.0]);
        let at_first = [view(0, [0.0, 100.0], 6, 1.0, 0)];
        assert_eq!(eval(&mut st, 0, 0.0, &at_first).point, [0.0, 200.0]);
        st.set_order(Goal::Hunt);
        eval(&mut st, 0, 1.0, &[view(0, [300.0, 0.0], 6, 1.0, 0)]);
        st.cancel_order();
        let c = eval(&mut st, 0, 2.0, &[view(0, [300.0, 0.0], 6, 1.0, 0)]);
        assert_eq!(c.point, [0.0, 200.0], "从打断前的路点继续，不回第一个");
    }

    #[test]
    fn support_triggers_with_hysteresis() {
        let mut st = State::new(Goal::Hold { point: [0.0, 0.0], radius: 40.0 }, true, true, [0.0, 0.0]);
        // 1 号小队压力 3（≥ 2），在 200 m 内
        let squads = [view(0, [0.0, 0.0], 6, 1.0, 0), view(0, [150.0, 0.0], 4, 0.8, 12)];
        let c = eval(&mut st, 0, 0.0, &squads);
        assert_eq!((c.kind, c.squad, c.source), (Kind::Support, Some(1), Source::AutoSupport));
        // 压力降到 1.5：介于退出阈值 1 与进入阈值 2 之间 → 保持支援（滞回）
        let squads = [view(0, [100.0, 0.0], 6, 1.0, 0), view(0, [150.0, 0.0], 4, 0.8, 6)];
        assert_eq!(eval(&mut st, 0, 10.0, &squads).kind, Kind::Support);
        // 压力降到 0.5 但刚进入不到 min_dwell → 仍保持
        let mut st2 = st.clone();
        st2.support_since = 9.0;
        let calm = [view(0, [100.0, 0.0], 6, 1.0, 0), view(0, [150.0, 0.0], 4, 0.8, 2)];
        assert_eq!(eval(&mut st2, 0, 10.0, &calm).kind, Kind::Support, "未满最短停留");
        // 已满 min_dwell → 回自带目标
        assert_eq!(eval(&mut st, 0, 20.0, &calm).kind, Kind::Hold);
    }

    #[test]
    fn support_ignores_far_and_other_side() {
        let mut st = State::new(Goal::Hunt, true, true, [0.0, 0.0]);
        let squads = [view(0, [0.0, 0.0], 6, 1.0, 0), view(0, [900.0, 0.0], 2, 0.8, 12), view(1, [10.0, 0.0], 2, 1.0, 12)];
        assert_eq!(eval(&mut st, 0, 0.0, &squads).kind, Kind::Hunt);
    }

    #[test]
    fn regroup_enters_exits_and_has_hysteresis() {
        let mut st = State::new(Goal::Hunt, true, true, [0.0, 0.0]);
        let weak = [view(0, [300.0, 0.0], 2, 0.3, 4)];
        let c = eval(&mut st, 0, 0.0, &weak);
        assert_eq!((c.kind, c.source), (Kind::Regroup, Source::AutoRegroup));
        assert_eq!(st.regroup_count, 1);
        // 到重整点，附近无敌，待满 15 秒 → 退出
        let home = [view(0, [5.0, 0.0], 2, 0.3, 0)];
        assert_eq!(eval(&mut st, 0, 1.0, &home).kind, Kind::Regroup);
        assert_eq!(eval(&mut st, 0, 17.0, &home).kind, Kind::Hunt);
        assert!((st.regroup_exit_strength - 0.3).abs() < 1e-6);
        // 强度仍是 0.3（< 0.35）但没再掉 0.15 → 不再进入（不抖动）
        assert_eq!(eval(&mut st, 0, 18.0, &[view(0, [100.0, 0.0], 2, 0.25, 2)]).kind, Kind::Hunt);
        // 又掉到 0.1 → 再次进入
        assert_eq!(eval(&mut st, 0, 19.0, &[view(0, [100.0, 0.0], 1, 0.1, 2)]).kind, Kind::Regroup);
        assert_eq!(st.regroup_count, 2);
    }

    #[test]
    fn regroup_disabled_for_enemies() {
        let mut st = State::new(Goal::Hunt, false, false, [0.0, 0.0]);
        let weak = [view(1, [300.0, 0.0], 1, 0.05, 6)];
        assert_eq!(eval(&mut st, 0, 0.0, &weak).kind, Kind::Hunt);
    }

    #[test]
    fn eval_interval_respected() {
        let mut st = State::new(Goal::Hunt, true, true, [0.0, 0.0]);
        let squads = [view(0, [0.0, 0.0], 6, 1.0, 0)];
        let ctx = Ctx { now: 0.0, squads: &squads, nearest_enemy: None, nearest_player: None };
        assert!(evaluate(&mut st, 0, &ctx, &Rules::default()));
        let ctx = Ctx { now: 0.5, squads: &squads, nearest_enemy: None, nearest_player: None };
        assert!(!evaluate(&mut st, 0, &ctx, &Rules::default()));
        let ctx = Ctx { now: 1.0, squads: &squads, nearest_enemy: None, nearest_player: None };
        assert!(evaluate(&mut st, 0, &ctx, &Rules::default()));
    }
}
