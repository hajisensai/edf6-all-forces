//! The plugins read the keyboard, the foreground window and the pad only through common/edf/input_source.h (the user,
//! 2026-10-14: "桌面键盘漏进后台"): a direct GetAsyncKeyState / GetForegroundWindow / XInputGetState call in a plugin's
//! source reads the desktop's real input, which a background host (tests/autopilot) can no longer keep out. Comments and
//! the string a module's export is looked up by do not count.
use crate::{re, repo::{Repo, Res, SOURCES}, srcscan::{not_after, qualified, Src}};

pub const READS: &[&str] = &["src/*", "autoturret/src/*", "common/*"];

fn direct(line: &str) -> Option<String> {
    let calls = not_after(re!(r"(?:GetAsyncKeyState|GetForegroundWindow|XInputGetState)\s*\("), line, |c| qualified(c) || c == '"');
    calls.first().map(|m| m.as_str().trim_end_matches('(').trim_end().to_string())
}

pub fn run(r: &Repo) -> Res {
    for folder in ["src", "autoturret/src", "common"] {
        for rel in r.list(folder, SOURCES, true)? {
            if rel == "common/edf/input_source.h" {
                continue;
            }
            for (i, line) in r.src(&rel)?.mask.lines().enumerate() {
                if let Some(name) = direct(line) {
                    r.expect(false, format!("{rel}:{}: {name} (use edf::AsyncKey / edf::ForegroundWindow / edf::PadSource)", i + 1));
                }
            }
            r.expect(true, "");
        }
    }
    let probe = Src::new("x = GetAsyncKeyState(1); // GetForegroundWindow()\n\"XInputGetState(\";").mask;
    let (call, rest) = probe.split_once(';').unwrap();
    r.need(direct(call).is_some() && direct(rest).is_none(), "the scan itself: a call must be found, a comment or a string must not")
}
