//! ini FrameRateCap=0 is the game's own 59.94 Hz: InstallFrameRate (src/frame_rate.cpp) returns before it installs
//! anything, and every piece of the frames above it (the input move, the flip swap chain and the Present's statistics,
//! the pacing guards, the frame gate, the camera / root interpolation) is installed from InstallFrameRate only, after
//! that test. The developer switch FrameRateDev of stages 2-3 is gone: no source reads it, the shipped ini and the tools
//! do not write it.
use crate::{re, repo::{base, find, installs, Repo, Res}};

pub const READS: &[&str] = &["EDF6VehicleCrew.ini", "tools/installer.py", "tools/build_release.py", "src/*"];

pub fn run(r: &Repo) -> Res {
    let ini = r.text("EDF6VehicleCrew.ini")?;
    r.need(!re!(r"(?im)^\s*;?\s*FrameRateDev\s*=").is_match(&ini), "the shipped ini has no FrameRateDev key")?;
    r.need(re!(r"(?m)^FrameRateCap=-?\d+$").is_match(&ini), "the shipped ini has FrameRateCap")?;
    for tool in ["tools/installer.py", "tools/build_release.py"] {
        r.need(!r.text(tool)?.contains("FrameRateDev"), format!("{tool} does not write FrameRateDev"))?;
    }
    let files = r.list("src", &[".cpp", ".h"], false)?;
    let mut code = Vec::new();
    for rel in &files {
        code.push((base(rel), r.expanded_code(rel)?));
    }
    for (name, text) in &code {
        r.need(!re!("frameRateDev|FrameRateDev").is_match(text), format!("src/{name} reads no FrameRateDev"))?;
    }
    let config = r.expanded("src/config.h")?;
    r.need(re!(r"\bint frameRateCap=170;").is_match(&config), "Config::frameRateCap defaults to 170 (the maintainer, 2026-11-27; as the shipped ini)")?;
    r.need(re!(r"(?m)^FrameRateCap=170$").is_match(&ini), "the shipped ini has FrameRateCap=170")?;

    let fr = r.expanded_code("src/frame_rate.cpp")?;
    let body = re!(r"(?s)void InstallFrameRate\(\) noexcept \{\n(.*?)\n\}\n").captures(&fr).map(|c| c.get(1).unwrap().as_str());
    r.need(body.is_some(), "InstallFrameRate found")?;
    let body = body.unwrap_or("");
    // The return says so first (its FRAMERATE line: tools/perf_report.py notes the game's own pacing), nothing else.
    let off = re!(r#"if\(c\.frameRateCap==framerate::kOff\) \{\s*Log\("FRAMERATE [^"]*"[^;]*\);\s*return;\s*\}"#).find(body);
    r.need(off.is_some(), "InstallFrameRate logs and returns at FrameRateCap=0")?;
    let first = ["Install", "Swap", "framerateview::"].iter().filter_map(|w| body.find(w)).min();
    r.need(matches!((off, first), (Some(o), Some(f)) if o.start() < f), "nothing is installed before the FrameRateCap=0 return")?;

    let callers = |call: &str| -> Vec<&str> { code.iter().filter(|(_, t)| t.contains(call)).map(|(n, _)| *n).collect() };
    let only = |call: &str, want: &[&str]| {
        let have = callers(call);
        r.need(have == want, format!("{call} only from {want:?}: {have:?}"))
    };
    only("InstallSwapFlip(", &["frame_rate.cpp", "swap_flip.cpp", "swap_flip.h"])?;
    // The flip model is a developer switch: the shipped ini has no FrameRateFlip, the Config defaults it off, and the
    // creation's hook goes in only when it is asked for (the review of #386, 1 and 2).
    r.need(!re!(r"(?im)^\s*;?\s*FrameRateFlip\s*=").is_match(&ini), "the shipped ini has no FrameRateFlip key")?;
    r.need(re!(r"\bbool frameRateFlip=false;").is_match(&config), "Config::frameRateFlip defaults to off")?;
    // The independent native presenter also needs a single-sampled flip
    // chain. It cannot run on the translated whole-frame backend.
    r.need(re!(r"\bbool nativePresent12=false;").is_match(&config), "native presentation is opt-in")?;
    r.need(re!(r"(?m)^NativePresent12=0$").is_match(&ini), "the shipped ini leaves native presentation off")?;
    let flip = re!(r"const bool wantFlip=c\.frameRateFlip \|\| \(c\.nativePresent12 && !c\.frameD3D12\);\s*const bool present=InstallSwapFlip\(wantFlip\);");
    r.need(flip.is_match(body) && body.matches("InstallSwapFlip(").count()==1,
           "only the flip switch or an independent native presenter selects the flip chain")?;
    let sf = r.expanded_code("src/swap_flip.cpp")?;
    let install = sf.split_once("bool InstallSwapFlip(bool flipModel)").map_or("", |s| s.1);
    let at = ["if(!InstallPresent())return false;", "if(!flipModel)return true;", "callTo(kColourCall", "callTo(kCreateCall"].map(|w| find(install, w));
    r.need(at[0] >= 0 && at.is_sorted_by(|a, b| a < b), "both colour and creation hooks only with flipModel, after the Present")?;
    only("framerateview::Install()", &["frame_rate.cpp"])?;
    // Stage 4 (frame_rate_objects.cpp): installed from framerateview::Install only (after its hooks are in, so with the
    // frame gate), and every entry point does nothing before it.
    only("frameobjects::Install();", &["frame_rate_view.cpp"])?;
    let view = r.expanded_code("src/frame_rate_view.cpp")?;
    let view = re!(r"(?s)bool Install\(\) noexcept \{\n(.*?)\n\}\n").captures(&view).map_or("", |c| c.get(1).unwrap().as_str());
    let last = view.rfind("return false;").map_or(-1, |n| n as i64);
    r.need(!view.is_empty() && find(view, "frameobjects::Install();") > last, "frameobjects::Install after every failing return of framerateview::Install")?;
    let objs = r.expanded_code("src/frame_rate_objects.cpp")?;
    for (entry, guard) in [("void Sample(bool unticked) noexcept {", "if(!on)return;"), ("void Pose(float alpha,", "if(!on || "),
                           ("void Restore() noexcept {", "if(on "), ("void SceneOver() noexcept {", "if(!on)"),
                           ("void NoteRootRefusal(", "if(on ")] {
        let own = objs.find(entry).map_or("", |at| &objs[at..]);
        let own = &own[..own.find("\n}").unwrap_or(0)];
        r.need(own.contains(guard), format!("frameobjects {entry} does nothing before Install"))?;
    }
    only("InstallGate()", &["frame_rate.cpp"])?;
    only("InstallInputMove()", &["frame_rate.cpp"])?;
    r.need(callers("SwapFlipUseWaitable(").iter().all(|n| ["frame_rate.cpp", "swap_flip.cpp", "swap_flip.h"].contains(n)), "the waitable object only with the frame gate")?;
    r.need(body.contains("if(gateOn && flip && c.maxFrameLatency>0)SwapFlipUseWaitable("), "the waitable object only with the gate on")?;
    r.need(re!(r"viewOn=framerateview::Install\(\);\s*gateOn=viewOn && InstallGate\(\);").is_match(body), "no interpolation, no gate (#394 review b)")?;
    let table = r.expanded_code("src/module_table.h")?;
    r.need(installs(&table)?.matches("&Install<&InstallFrameRate>}").count() == 1, "the load installs the frame rate once (module_table.h kInstalls)")
}
