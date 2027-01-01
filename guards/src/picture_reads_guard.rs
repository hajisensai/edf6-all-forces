//! The pending list is an inventory of current unsplit reads, never a
//! licence to run the presentation thread. A repeated statement, another
//! reader, or an obsolete entry fails. Copied inputs get no exceptions.
use crate::{
    re,
    repo::{Repo, Res},
    srcscan::Src,
};
use std::collections::BTreeSet;

pub const READS: &[&str] = &["src/*", "tests/picture_reads_pending.tsv"];
const INVENTORY: &str = "tests/picture_reads_pending.tsv";
const OWNERS: &[(&str, &[&str])] = &[
    ("src/render_record.cpp", &["ProjectHook"]),
    ("src/gun_shake.cpp", &["Shake"]),
    ("src/gunpunch_bench.cpp", &["Drawn"]),
    (
        "src/firstperson.cpp",
        &["CameraSubmitHook", "CaptureRenderCamera", "FirstProjection"],
    ),
    (
        "src/scope_lens.cpp",
        &[
            "ProjectHook",
            "Recording",
            "TakeOff",
            "SelectLens",
            "ArmFor",
            "ArmPip",
            "Aim",
            "AimPip",
            "SubmitHook",
            "OnTail",
            "PipCommand",
        ],
    ),
    ("src/camcorder_capture.cpp", &["OnPresent"]),
    ("src/view.cpp", &["FovScaleHook"]),
];

fn live(statement: &str) -> bool {
    if re!(r"\b(?:LocalPlayers|PlayerHuman|GameFrame|FrameRateAlpha|GamePaused|PlayerOf|MapOwnsView|GameSystem|System|CameraState|CameraPlayer|EnvNow|ViewDistanceWanted|Ensure|PlaceAll|SetCurrent)\s*\(|\b(?:players|states|pipWant|hasDrawn)\b|\bbench\s*\.|\bstate\s*->").is_match(statement) {
        return true;
    }
    // A direct debug flag on the immutable config is the sole exception.
    re!(r"\bCfg\s*\(")
        .find_iter(statement)
        .any(|m| !re!(r"^\s*\)\s*\.\s*debug\b").is_match(&statement[m.end()..]))
}

fn check_body(name: &str, body: &str, mut note: impl FnMut(String)) {
    let mut nesting = 0usize;
    let mut begin = 0;
    // The separators in a for loop and the braces of a temporary such
    // as SetCurrent(slot, Weak{}) belong to the same expression.
    for (i, b) in body.bytes().enumerate() {
        match b {
            b'(' => nesting += 1,
            b')' => nesting = nesting.saturating_sub(1),
            _ => {}
        }
        if nesting != 0 || !matches!(b, b';' | b'{' | b'}') {
            continue;
        }
        let part = &body[begin..=i];
        begin = i + 1;
        if live(part)
            || name == "Drawn" && re!(r"\bdrawn\b").is_match(part)
            || matches!(name, "SelectLens" | "TakeOff" | "ArmFor" | "ArmPip")
                && re!(r"\blens\b").is_match(part)
        {
            note(part.split_whitespace().collect());
        }
    }
}

fn scan(src: &Src, mandatory: &[&str], mut note: impl FnMut(&str, String)) -> Res {
    let signature = re!(
        r"(?m)\b(?:void|bool|float|int|unsigned(?:\s+char)?|auto)\s*\*?\s+(?:(?:__fastcall|__cdecl|WINAPI)\s+)?(?:\w+::)*(\w+)\s*\([^;{}]*\)\s*(?:const\s*)?(?:noexcept\s*)?\{"
    );
    let mut found = BTreeSet::new();
    for capture in signature.captures_iter(&src.mask) {
        let name = capture.get(1).unwrap().as_str();
        // The bench also has a simulation-only Aim(human, angles).
        // Its only projection callback is Drawn. In the picture modules
        // check all named entry points, even after moving a definition.
        let picture_module = mandatory.is_empty()
            || mandatory
                .iter()
                .any(|n| matches!(*n, "ProjectHook" | "Shake" | "FirstProjection"));
        let entry = matches!(
            name,
            "Shake"
                | "ArmFor"
                | "Aim"
                | "AimPip"
                | "ProjectHook"
                | "OnTail"
                | "SubmitHook"
                | "DrawPoses"
                | "DrawCameras"
                | "DrawRounds"
                | "DrawEffects"
                | "MarksHook"
        );
        if !mandatory.contains(&name) && !(picture_module && entry) {
            continue;
        }
        let offset = capture.get(0).unwrap().start();
        // Check every definition, including overloads, not just the first
        // match of a function name. Strings and comments cannot satisfy a check.
        let masked = Src::from_code(src.mask[offset..].to_string());
        let body = masked.body_re(signature);
        if body.trim().is_empty() {
            return Err(format!("{name} has no inspectable body"));
        }
        found.insert(name);
        check_body(name, body, |line| note(name, line));
    }
    for name in mandatory {
        if !found.contains(name) {
            return Err(format!("missing projection callback {name}"));
        }
    }
    Ok(())
}

fn probes() -> bool {
    let sample = Src::new(
        r#"
        void Shake60() { LocalPlayers(h, 4); GameFrame(); }
        void Shake(void* cam) noexcept {
            const char* s="GameFrame()"; // PlayerHuman()
            if(Cfg().debug) render(cam);
            if(ordinary) Shake60();
        }
    "#,
    );
    let mut found = vec![];
    if scan(&sample, &["Shake"], |_, line| found.push(line)).is_err() || !found.is_empty() {
        return false;
    }
    for bad in [
        "GameFrame()",
        "Cfg().gunShake",
        "Cfg().debugArray",
        "Cfg()",
        "MapOwnsView()",
        "PlayerOf(h, true)",
        "players[0]",
        "a::GameSystem ()",
        "EnvNow()",
        "PlayerHuman()",
        "LocalPlayers(h,4)",
        "bench.phase",
        "Ensure(a,b,c)",
        "GamePaused()",
        "state->on",
    ] {
        let text =
            format!("void __fastcall Shake(void*) noexcept {{ if(active){{ /*x*/ {bad}; }} }}");
        found.clear();
        if scan(&Src::new(&text), &["Shake"], |_, line| found.push(line)).is_err()
            || found.len() != 1
        {
            return false;
        }
    }
    let duplicate = Src::new(
        "void DrawPoses(){ Apply(); } bool DrawPoses(int i){ GameFrame(); GameFrame(); return i>0; } void Shake() { LocalPlayers(h,4); }",
    );
    found.clear();
    scan(&duplicate, &[], |_, line| found.push(line)).is_ok()
        && found.len() == 3
        && scan(&Src::new("void Shake();"), &["Shake"], |_, _| {}).is_err()
}

pub fn run(repo: &Repo) -> Res {
    repo.need(probes(), "picture reads: positive and negative samples")?;
    let mut pending = BTreeSet::new();
    for line in repo
        .text(INVENTORY)?
        .lines()
        .filter(|l| !l.is_empty() && !l.starts_with('#'))
    {
        let fields: Vec<_> = line.split('\t').collect();
        repo.need(
            fields.len() == 4 && !fields[3].is_empty(),
            format!("malformed line in {INVENTORY}: {line}"),
        )?;
        repo.need(
            OWNERS
                .iter()
                .any(|(p, n)| *p == fields[0] && n.contains(&fields[1])),
            format!("only known legacy callbacks can have an inventory entry: {line}"),
        )?;
        repo.need(
            pending.insert(fields[..3].join("\t")),
            format!("duplicate unresolved statement in {INVENTORY}: {line}"),
        )?;
    }
    let before = pending.len();
    repo.need(
        before <= 38,
        "unreviewed additions to the split-12 source inventory",
    )?;
    for &(path, names) in OWNERS {
        scan(repo.src(path)?.as_ref(), names, |name, line| {
            let key = format!("{path}\t{name}\t{line}");
            repo.expect(
                pending.remove(&key),
                format!("new projection access: {key}"),
            );
        })
        .map_err(|why| format!("{path}: {why}"))?;
    }
    for key in &pending {
        repo.expect(
            false,
            format!("closed or changed projection access, remove from {INVENTORY}: {key}"),
        );
    }
    for path in repo.list("src", &[".cpp"], false)? {
        if !path.starts_with("src/picture_") {
            continue;
        }
        scan(repo.src(&path)?.as_ref(), &[], |name, line| {
            repo.expect(false, format!("live read in {path} {name}: {line}"));
        })
        .map_err(|why| format!("{path}: {why}"))?;
    }
    for path in ["src/picture_draw_inputs.h", "src/picture_inset_logic.h"] {
        check_body("", &repo.src(path)?.mask, |line| {
            repo.expect(false, format!("live input in {path}: {line}"))
        });
    }
    if before != 0 {
        println!("picture_reads_guard: {before} pending statements in {INVENTORY}; thread isolation remains unverified");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    #[test]
    fn camera_callbacks() {
        assert!(super::probes());
    }
}
