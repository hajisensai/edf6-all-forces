//! 集成测试：确定性、场景解析与校验、变体补丁、物理 / 战斗不变量、等级与旋钮、指令。

use edf6sim::batch::{self, Opts, Players};
use edf6sim::scenario::{self, PatchKind, PatchOp, Scenario};
use edf6sim::sim::{self, RunResult};
use serde_json::{json, Value};
use std::path::PathBuf;

fn example(name: &str) -> Value {
    let p = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("examples").join(name);
    batch::load_value(&p).unwrap()
}

fn parse(v: &Value) -> Scenario {
    scenario::parse_value(v.clone()).unwrap()
}

/// 一个小场景：一队步兵对一群近战怪。
fn tiny() -> Value {
    json!({
        "version": 1,
        "name": "tiny",
        "map": { "bounds": [-100, -100, 100, 100], "points": { "a": [0, -60], "b": [0, 60] } },
        "unit_types": {
            "soldier": { "hp": 200, "speed": 4, "scaling": "mission_ally", "revives": true,
                "weapons": [{ "damage": 6, "magazine": 30, "interval": 0.1, "reload": 3, "range": 120, "spread_deg": 2 }],
                "down": { "bleedout": 30 } },
            "bug": { "hp": 150, "speed": 8, "radius": 1.2, "scaling": "enemy", "sight": 300,
                "melee": { "damage": 15, "interval": 1, "reach": 2 } }
        },
        "placements": [
            { "name": "squad", "side": "friend", "unit": "soldier", "count": 8, "at": "a" },
            { "name": "bugs", "side": "enemy", "unit": "bug", "count": 30, "at": "b", "spread": 20 }
        ],
        "victory": { "time_limit": 300 }
    })
}

fn run(v: &Value, seed: u64) -> RunResult {
    let s = parse(v);
    let c = sim::compile(&s, true).unwrap();
    sim::run_one(&c, seed)
}

#[test]
fn timed_strike_destroys_parent_and_stops_reinforcements() {
    let mut v = tiny();
    v["unit_types"]["soldier"]["weapons"][0]["range"] = json!(1);
    v["placements"][1]["count"] = json!(1);
    v["placements"][1]["spread"] = json!(0);
    v["placements"].as_array_mut().unwrap().extend([
        json!({"name":"mount","unit":"bug","side":"enemy","parent":"bugs","mounted":true,"at":[40,60]}),
        json!({"name":"gen","unit":"bug","side":"enemy","parent":"bugs","at":"b","trigger":{"time":2}})
    ]);
    v["strikes"] = json!([{"source":"soldier","time":0.2,"point":[0,60],"target":"bugs",
                           "blast":2,"damage":9999}]);
    let r = run(&v, 1);
    assert_eq!(r.support_hits, 1);
    assert_eq!(r.spawned[1].iter().sum::<u32>(), 2);
    assert_eq!(r.lost[1].iter().sum::<u32>(), 2);
    assert_eq!(r.batteries[1], 0);
}

#[test]
fn salvo_splits_after_delay_and_honors_lane() {
    let mut v = tiny();
    v["placements"][0]["count"] = json!(1);
    v["placements"][0]["prefer_group"] = json!("screen");
    v["placements"][1]["groups"] = json!(["screen"]);
    v["unit_types"]["soldier"]["weapons"] = json!([{
        "damage":1,"magazine":1,"pellets":8,"interval":0.05,"reload":100,"range":300,
        "speed":660,"blast_radius":4,"salvo":{"children":4,"delay":1.0667,"burst":32,"gap":12}
    }]);
    v["victory"]["time_limit"] = json!(0.8);
    let r = run(&v, 1);
    assert_eq!((r.launches, r.children, r.screen_locks), (8, 0, 8));
    v["victory"]["time_limit"] = json!(2);
    let r = run(&v, 1);
    assert_eq!((r.launches, r.children, r.screen_locks), (8, 32, 8));
}

#[test]
fn full_screen_skips_a_wave_instead_of_delaying_it() {
    let mut v = tiny();
    v["placements"][1]["count"] = json!(1);
    v["placements"][1]["groups"] = json!(["screen"]);
    v["placements"].as_array_mut().unwrap().push(json!({
        "name":"reinforcement","side":"enemy","unit":"bug",
        "count":8,"at":"b","trigger":{"group_below":{"group":"screen","count":1}}
    }));
    assert_eq!(run(&v, 42).spawned[1].iter().sum::<u32>(), 9);
    v["placements"][2]["trigger"]["skip_if_full"] = json!(true);
    assert_eq!(run(&v, 42).spawned[1].iter().sum::<u32>(), 1);
}

#[test]
fn same_seed_same_result() {
    for v in [tiny(), example("lane_houses.json")] {
        let a = run(&v, 42);
        let b = run(&v, 42);
        assert_eq!(a, b, "同种子两次逐位相同");
    }
    let v = tiny();
    let x = run(&v, 1);
    let y = run(&v, 2);
    assert!(x != y, "不同种子应有不同的过程");
}

#[test]
fn jobs_do_not_change_results() {
    let s = parse(&example("lane_houses.json"));
    let c = sim::compile(&s, false).unwrap();
    let one = batch::run_batch(&c, 24, 7, 1);
    let four = batch::run_batch(&c, 24, 7, 4);
    assert_eq!(one, four, "线程数不影响每局结果与顺序");
}

#[test]
fn examples_parse_and_validate() {
    let dir = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("examples");
    let mut n = 0;
    let mut files: Vec<PathBuf> = std::fs::read_dir(&dir).unwrap().map(|e| e.unwrap().path()).collect();
    files.extend(std::fs::read_dir(dir.join("levels")).unwrap().map(|e| e.unwrap().path()));
    for p in files {
        if p.extension().is_some_and(|x| x == "json") {
            let v = batch::load_value(&p).unwrap();
            for (name, var) in scenario::expand_variants(&v).unwrap() {
                let s = scenario::parse_value(var).unwrap_or_else(|e| panic!("{} [{name}]: {e}", p.display()));
                sim::compile(&s, true).unwrap();
            }
            n += 1;
        }
    }
    assert!(n >= 3, "至少三个示例场景");
}

#[test]
fn structural_errors_name_the_field() {
    let mut v = tiny();
    v["unit_types"]["bug"].as_object_mut().unwrap().remove("hp");
    let e = scenario::parse_value(v).unwrap_err();
    assert!(e.contains("unit_types.bug") && e.contains("hp"), "{e}");

    let mut v = tiny();
    v["unit_types"]["soldier"]["weapons"][0]["damgae"] = json!(3);
    let e = scenario::parse_value(v).unwrap_err();
    assert!(e.contains("unit_types.soldier.weapons[0]") && e.contains("damgae"), "拼错的字段要报出来：{e}");

    let mut v = tiny();
    v["placements"][0]["side"] = json!("ally");
    let e = scenario::parse_value(v).unwrap_err();
    assert!(e.contains("placements[0].side"), "{e}");
}

#[test]
fn semantic_errors_name_the_field() {
    let mut v = tiny();
    v["placements"][1]["unit"] = json!("nope");
    v["placements"][0]["at"] = json!("missing_point");
    v["unit_types"]["soldier"]["weapons"][0]["interval"] = json!(0);
    let e = scenario::parse_value(v).unwrap_err();
    assert!(e.contains("placements[1].unit"), "{e}");
    assert!(e.contains("placements[0].at"), "{e}");
    assert!(e.contains("unit_types.soldier.weapons[0].interval"), "{e}");

    let mut v = tiny();
    v["commands"] = json!([{ "time": 5, "squad": "ghost", "order": { "kind": "move", "at": [0, 0] } }]);
    let e = scenario::parse_value(v).unwrap_err();
    assert!(e.contains("commands[0].squad"), "{e}");

    let mut v = tiny();
    v["unit_types"]["truck"] = json!({ "hp": 900, "speed": 10, "scaling": "support_vehicle", "vehicle": true,
        "weapons": [{ "damage": 50, "interval": 1, "range": 100 }] });
    let e = scenario::parse_value(v).unwrap_err();
    assert!(e.contains("unit_types.truck.scaling") && e.contains("support_damage_curve"), "{e}");
}

#[test]
fn variant_patches() {
    let v = example("lane_houses.json");
    let all = scenario::expand_variants(&v).unwrap();
    assert_eq!(all[0].0, "base");
    let houses = all.iter().find(|(n, _)| n == "two_houses").unwrap();
    let s = parse(&houses.1);
    assert_eq!(s.map.obstacles.len(), 2, "两栋房子");
    assert!(parse(&all[0].1).map.obstacles.is_empty(), "基准不受影响");

    let mut t = tiny();
    scenario::apply_patch(&mut t, &PatchOp { op: PatchKind::Scale, path: "/placements/1/count".into(), value: json!(1.5) }).unwrap();
    assert_eq!(t["placements"][1]["count"], json!(45));
    scenario::apply_patch(&mut t, &PatchOp { op: PatchKind::Replace, path: "/placements/1/unit".into(), value: json!("soldier") }).unwrap();
    assert_eq!(t["placements"][1]["unit"], json!("soldier"));
    scenario::apply_patch(&mut t, &PatchOp { op: PatchKind::Remove, path: "/placements/1".into(), value: Value::Null }).unwrap();
    assert_eq!(t["placements"].as_array().unwrap().len(), 1);
    let e = scenario::apply_patch(&mut t, &PatchOp { op: PatchKind::Replace, path: "/placements/9/unit".into(), value: json!(1) })
        .unwrap_err();
    assert!(e.contains("越界"), "{e}");
    let e = scenario::apply_patch(&mut t, &PatchOp { op: PatchKind::Replace, path: "/knobs/enemy_hp".into(), value: json!(2) })
        .unwrap_err();
    assert!(e.contains("knobs"), "{e}");

    // --set 自动补中间对象
    let mut t = tiny();
    batch::set_path(&mut t, "/knobs/enemy_hp", json!(2.0)).unwrap();
    assert_eq!(parse(&t).knobs.enemy_hp, 2.0);
}

#[test]
fn invariants_hold() {
    for v in [tiny(), example("lane_houses.json"), scenario::expand_variants(&example("lane_houses.json")).unwrap()[1].1.clone()] {
        let s = parse(&v);
        for with in [false, true] {
            let c = sim::compile(&s, with).unwrap();
            for seed in 0..3 {
                let (r, bad) = sim::run_checked(&c, seed);
                assert!(bad.is_empty(), "{}: {:?}", s.name, &bad[..bad.len().min(5)]);
                // 伤害守恒：任一类型承受的伤害不超过它出场总血量
                let mut hp_total = vec![0.0f32; c.types.len()];
                for p in &c.placements {
                    hp_total[p.ty] += c.types[p.ty].def.hp * p.mult.hp * (p.count * p.total_waves) as f32;
                }
                for (t, &taken) in r.dmg_taken.iter().enumerate() {
                    let down_bonus = c.types[t].def.down.as_ref().map_or(1.0, |d| 1.0 + d.max_downs as f32);
                    if hp_total[t] > 0.0 {
                        assert!(taken <= hp_total[t] * down_bonus * 1.001 + 1.0, "{}: 类型 {t} 承伤 {taken} 超过总血量", s.name);
                    }
                }
                assert!(r.duration <= c.time_limit + 1e-3);
                assert!(r.player_damage <= r.friend_damage + 1e-3);
            }
        }
    }
}

#[test]
fn no_friendly_fire_without_flag() {
    let r = run(&tiny(), 3);
    assert_eq!(r.friendly_fire, 0.0);
}

#[test]
fn wall_blocks_line_of_sight() {
    // 双方都不能动，中间一堵高墙：谁也打不到谁，超时平局
    let mut v = tiny();
    v["unit_types"]["soldier"]["speed"] = json!(0);
    v["unit_types"]["bug"] = json!({ "hp": 150, "speed": 0, "scaling": "enemy",
        "weapons": [{ "damage": 6, "interval": 0.2, "range": 150 }] });
    v["map"]["obstacles"] = json!([{ "center": [0, 0], "size": [200, 4], "height": 30 }]);
    v["victory"]["time_limit"] = json!(60);
    let r = run(&v, 1);
    assert_eq!(r.first_contact, None, "没有任何交火");
    assert_eq!(r.dmg_taken.iter().sum::<f32>(), 0.0);
    assert_eq!(r.winner, scenario::Outcome::Draw);
    // 拿掉墙就打起来
    v["map"]["obstacles"] = json!([]);
    let r = run(&v, 1);
    assert!(r.first_contact.is_some());
}

#[test]
fn ground_units_path_around_walls() {
    // 一堵带缺口的墙：近战怪要绕过去才咬得到人
    let mut v = tiny();
    v["unit_types"]["soldier"]["weapons"][0]["damage"] = json!(0.5);
    v["unit_types"]["soldier"]["speed"] = json!(0);
    v["map"]["obstacles"] = json!([{ "center": [-20, 0], "size": [160, 4], "height": 30 }]);
    let s = parse(&v);
    let c = sim::compile(&s, false).unwrap();
    let (r, bad) = sim::run_checked(&c, 5);
    assert!(bad.is_empty(), "{bad:?}");
    let bug = c.types.iter().position(|t| t.name == "bug").unwrap();
    assert!(r.dmg_dealt[bug] > 0.0, "怪绕过墙咬到了人");
}

#[test]
fn enemy_hp_knob_and_level_scaling() {
    let base = tiny();
    let mut harder = tiny();
    batch::set_path(&mut harder, "/knobs/enemy_hp", json!(3.0)).unwrap();
    let s1 = parse(&base);
    let s2 = parse(&harder);
    let c1 = sim::compile(&s1, false).unwrap();
    let c2 = sim::compile(&s2, false).unwrap();
    let bug = c1.placements.iter().find(|p| p.side == scenario::Side::Enemy).unwrap();
    let bug2 = c2.placements.iter().find(|p| p.side == scenario::Side::Enemy).unwrap();
    assert!((bug2.mult.hp / bug.mult.hp - 3.0).abs() < 1e-5);
    let w1 = batch::run_batch(&c1, 40, 1, 2).iter().filter(|r| r.winner == scenario::Outcome::Friend).count();
    let w2 = batch::run_batch(&c2, 40, 1, 2).iter().filter(|r| r.winner == scenario::Outcome::Friend).count();
    assert!(w2 <= w1, "敌血 ×3 友军胜局不应变多（{w1} → {w2}）");

    // 难度 / 进度：困难末关 s = 6，敌血是普通首关（s = 1）的 6 倍
    let mut hard = tiny();
    hard["level"] = json!({ "difficulty": "hard", "progress": 1.0 });
    let c3 = sim::compile(&parse(&hard), false).unwrap();
    let e3 = c3.placements.iter().find(|p| p.side == scenario::Side::Enemy).unwrap();
    assert!((e3.mult.hp / bug.mult.hp - 6.0).abs() < 1e-4, "{}", e3.mult.hp);
    // 原版任务友军：攻击系数 = 难度行系数 × s
    let ally = c3.placements.iter().find(|p| p.side == scenario::Side::Friend).unwrap();
    assert!((ally.mult.damage - 6.0).abs() < 1e-4);
}

#[test]
fn ally_power_scaling_mode() {
    let mut v = tiny();
    batch::set_path(&mut v, "/knobs/enemy_hp_by_ally_power", json!({ "ref_power": 1.0, "base": 1.0, "coef": 0.5, "exponent": 1.0, "max": 2.0 }))
        .unwrap();
    let c = sim::compile(&parse(&v), false).unwrap();
    assert!(c.power.friend_npc > 1.0);
    assert_eq!(c.level.ally_power_hp, 2.0, "大战力被 max 夹住");
    v["knobs"]["enemy_hp_by_ally_power"]["ref_power"] = json!(c.power.friend_npc * 2.0);
    let c = sim::compile(&parse(&v), false).unwrap();
    assert!((c.level.ally_power_hp - 1.25).abs() < 1e-4, "1 + 0.5 × 0.5 = 1.25，实际 {}", c.level.ally_power_hp);
}

#[test]
fn player_order_overrides_goal_in_scenario() {
    // 小队自带目标守 a；20 秒时玩家下令推进到 c，60 秒取消回到守点
    let mut v = tiny();
    v["map"]["points"]["c"] = json!([60, -60]);
    v["placements"] = json!([{ "name": "squad", "side": "friend", "unit": "soldier", "count": 4, "at": "a" }]);
    v["squads"] = json!({ "squad": { "goal": { "kind": "hold", "point": "a", "radius": 30 } } });
    v["commands"] = json!([
        { "time": 20, "squad": "squad", "order": { "kind": "move", "at": "c" } },
        { "time": 60, "squad": "squad", "cancel_order": true }
    ]);
    v["victory"] = json!({ "time_limit": 100, "friend": [{ "kind": "hold", "point": "c", "radius": 15, "seconds": 3 }], "enemy": [] });
    let s = parse(&v);
    let c = sim::compile(&s, false).unwrap();
    let r = sim::run_one(&c, 1);
    let t = r.objectives[0].expect("小队按玩家指令到了 c 点");
    assert!(t > 20.0 && t < 60.0, "到达时刻 {t}");
}

#[test]
fn run_scenario_both_modes() {
    let v = example("lane_houses.json");
    let o = Opts { runs: 8, seed: 3, jobs: 2, players: Players::Auto };
    let sums = batch::run_scenario(&v, "base", &o).unwrap();
    assert_eq!(sums.len(), 2, "有玩家替身时无玩家 / 有玩家各跑一组");
    assert_eq!(sums[0].mode, "no_player");
    assert!(!sums[0].metrics.contains_key("player_damage_share"));
    assert!(sums[1].metrics.contains_key("player_damage_share"));
    assert!(sums[0].intent.is_some());
}

#[test]
fn placeholder_share_counted() {
    let mut v = tiny();
    v["unit_types"]["bug"]["placeholder"] = json!(true);
    v["placements"][1]["repeat"] = json!({ "interval": 10, "times": 1 });
    let c = sim::compile(&parse(&v), false).unwrap();
    assert_eq!((c.power.placeholder_units, c.power.placed_units), (60, 68), "30 只 × 2 波占位，8 个友军不是");
    assert!(c.power.placeholder_share() > sim::PLACEHOLDER_WARN);
    let c = sim::compile(&parse(&tiny()), false).unwrap();
    assert_eq!(c.power.placeholder_share(), 0.0);
}

#[test]
fn by_level_errors_name_the_field() {
    let mut v = tiny();
    v["unit_types"]["bug"]["melee"]["by_level"] = json!({ "pellets": { "k": [1] }, "damage": { "k": [] } });
    let e = scenario::parse_value(v).and_then(|s| s.validate()).unwrap_err();
    assert!(e.contains("unit_types.bug.melee.by_level.pellets"), "{e}");
    assert!(e.contains("unit_types.bug.melee.by_level.damage.k"), "{e}");
}

#[test]
fn sweep_closes_on_distant_contacts_without_shooting_beyond_sight() {
    let mut v = tiny();
    v["placements"].as_array_mut().unwrap().remove(0);
    v["placements"][0]["count"] = json!(1);
    v["placements"][0]["spread"] = json!(0);
    v["unit_types"]["bug"]["speed"] = json!(0);
    v["unit_types"]["soldier"]["scaling"] = json!("player");
    v["unit_types"]["soldier"]["sight"] = json!(40);
    v["players"] = json!([{"name":"p","unit":"soldier","at":"a","policy":"hold"}]);
    assert!(run(&v, 1).first_contact.is_none());
    v["players"][0]["policy"] = json!("sweep");
    assert!(run(&v, 1).first_contact.unwrap() >= 19.9);
}

#[test]
fn player_can_rescue_another_command_squad() {
    let mut v = tiny();
    v["victory"]["time_limit"] = json!(8);
    v["unit_types"]["fragile"] = json!({"hp":1,"speed":0,"scaling":"player","passive":true,"down":{"bleedout":15}});
    v["unit_types"]["medic"] = json!({"hp":5000,"speed":6,"scaling":"player","melee":{"damage":1,"interval":1,"reach":1},"revives":true});
    v["unit_types"]["bug"] = json!({"hp":200,"speed":0,"scaling":"enemy","sight":300,
        "weapons":[{"damage":50,"magazine":5,"interval":0.2,"reload":10,"range":200,"spread_deg":0,"speed":900}]});
    v["players"] = json!([{"name":"a1","unit":"fragile","at":[0,0]},{"name":"a2","unit":"medic","at":[0,-2]}]);
    v["placements"] = json!([{"name":"gun","unit":"bug","side":"enemy","at":"b","spread":0}]);
    assert!(run(&v, 1).revives > 0);
    v["unit_types"]["medic"]["revives"] = json!(false);
    assert_eq!(run(&v, 1).revives,0);
}

#[test]
fn sweep_reengages_after_disengaging_and_support_takes_over() {
    let mut v = tiny();
    v["placements"] = json!([{"name":"nest","unit":"bug","side":"enemy","at":"b","spread":0}]);
    v["unit_types"]["bug"] = json!({"hp":5,"speed":0,"scaling":"enemy","passive":true});
    v["unit_types"]["soldier"]["scaling"] = json!("player");
    v["unit_types"]["soldier"]["sight"] = json!(35);
    v["players"] = json!([{"name":"scout","unit":"soldier","at":"a","policy":"sweep","retreat_hp":1.0}]);
    assert!(run(&v,1).first_contact.is_some());
    v["unit_types"]["ambush"] = json!({"hp":1,"speed":0,"scaling":"enemy","sight":10,
        "weapons":[{"damage":5000,"magazine":1,"interval":0.1,"reload":60,"range":10,"speed":500}]});
    v["placements"].as_array_mut().unwrap().push(json!({"name":"ambush","unit":"ambush","side":"enemy","at":[0,-55],"spread":0}));
    v["unit_types"]["soldier"]["sight"] = json!(15);
    v["unit_types"]["scout"] = json!({"hp":1,"speed":0,"scaling":"player","passive":true});
    v["players"][0]["unit"] = json!("scout");
    v["players"].as_array_mut().unwrap().push(json!({"name":"rear","unit":"soldier","at":[0,-75],"policy":"follow_main"}));
    assert_eq!(run(&v,1).winner,scenario::Outcome::Friend);
}

#[test]
fn campaign_clearance_respects_hold_and_original_window() {
    let mut v = tiny();
    v["map"]["bounds"] = json!([-500,-500,500,500]);
    v["map"]["points"]["b"] = json!([0,300]);
    v["unit_types"]["bug"] = json!({"hp":5,"speed":0,"scaling":"enemy","passive":true});
    v["placements"][1]["count"] = json!(1);
    v["victory"]["time_limit"] = json!(40);
    v["sim"] = json!({"campaign_clearance":true});
    let short = run(&v,1);
    assert!(short.over_window && short.unresolved);
    v["sim"]["followup_seconds"] = json!(150);
    let long = run(&v,1);
    assert!(long.over_window && !long.unresolved && long.duration > 40.);
    assert_eq!(long.winner,scenario::Outcome::Friend);
    v["squads"] = json!({"squad":{"goal":{"kind":"hold","point":"a","radius":20}}});
    assert!(run(&v,1).unresolved);
}

#[test]
fn campaign_does_not_wait_for_impossible_reinforcement() {
    let mut v = tiny();
    v["sim"] = json!({"campaign_clearance":true});
    v["placements"][1]["groups"] = json!(["alive"]);
    v["placements"][0]["trigger"] = json!({"time":10,"group_below":{"group":"alive","count":1}});
    let blocked = run(&v,1);
    assert!(!blocked.unresolved && blocked.winner == scenario::Outcome::Enemy);
    v["placements"][0]["trigger"] = json!({"time":10});
    assert!(run(&v,1).duration >= 10.);
}
