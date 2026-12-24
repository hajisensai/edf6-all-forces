//! The exact stock-call exceptions of online_gate_guard (native_bridge_code) never exempt new authority decisions.
use crate::{online_gate_guard::{native_bridge_code, DECISION_RVAS}, repo::{Repo, Res}};

pub const READS: &[&str] = &[
    "src/enemy_control_command_actions.cpp",
    "src/enemy_control_deiroi_net.cpp",
    "src/enemy_control_target.cpp",
    "src/enemy_control_walking_guns.cpp",
    "src/enemy_control_weapon_aim.cpp",
];

pub fn run(r: &Repo) -> Res {
    for name in READS {
        let code = &r.src(name)?.code;
        let clean = native_bridge_code(name, code).to_uppercase();
        r.expect(!DECISION_RVAS.iter().any(|rva| clean.contains(rva)), format!("{name}: a decision outside the exempt sites"));
        for rva in DECISION_RVAS {
            let bad = format!("{code}\nbool BadAuthority(){{ return NativeCall(image+{})(nullptr); }}\n", rva.replace("0X", "0x"));
            r.expect(native_bridge_code(name, &bad).to_uppercase().contains(rva), format!("{name}: a new decision by {rva} goes unseen"));
        }
    }
    // The call's surrounding contract is part of its exemption.
    for (name, was, changed) in [
        ("src/enemy_control_deiroi_net.cpp", "NativeActionRole(root,&authority)", "UnboundRole(root,&authority)"),
        ("src/enemy_control_target.cpp", "network[14]", "network[15]"),
        ("src/enemy_control_weapon_aim.cpp", "constexpr unsigned at=0x443A93;", "constexpr unsigned at=0x443A94;"),
    ] {
        let code = &r.src(name)?.code;
        r.expect(code.contains(was), format!("{name}: {was} is gone"));
        r.expect(native_bridge_code(name, &code.replace(was, changed)).to_uppercase().contains("0X7748F0"), format!("{name}: exempt without {was}"));
    }
    Ok(())
}
