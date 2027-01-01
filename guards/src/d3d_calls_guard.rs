use crate::{re, repo::{Repo, Res}};

pub const READS: &[&str] = &["src/*", "autoturret/*", "common/*", "CMakeLists.txt"];

pub fn run(r: &Repo) -> Res {
    const OWNER: &str = "src/render_device.cpp";
    let network = re!(r"(?i)winhttp|wininet|internetopen|urldownload|wsastartup");
    let entry = re!(r"\b(?:d3dcalls\s*::\s*Attach|HookPresent|StartRecord)\s*\(");
    let extensions = &[".cpp", ".h", ".inc", ".cc", ".hpp", ".cxx", ".inl", ".c"];
    for folder in ["src", "autoturret", "common"] {
        for path in r.list(folder, extensions, true)? {
            let src = r.src(&path)?;
            if path == "src/feedback_send.cpp" {
                // The user-submitted feedback courier is the sole HTTP owner. It must stay separate from recording.
                r.expect(!re!(r"(?i)d3d_?calls|wininet|internetopen|urldownload|wsastartup").is_match(&src.code)
                    && src.mask.matches("WinHttpConnect(").count() == 1
                    && src.mask.matches("WinHttpOpenRequest(").count() == 1
                    && src.code.contains(r#"WinHttpConnect(session.h,port ? L"127.0.0.1" : kHost,"#)
                    && src.code.contains(r#"WinHttpOpenRequest(connection.h,L"POST",kPath,"#),
                    "feedback: only the explicit feedback POST, no recording access");
            } else {
                r.expect(!network.is_match(&src.code), format!("{path}: network API outside the feedback courier"));
            }
            if path != OWNER {
                let declarations = match path.as_str() {
                    "src/d3d_calls/record.h" | "src/d3d_calls/record.cpp" =>
                        re!(r"\bbool\s+(?:HookPresent|StartRecord)\s*\(\s*\)\s*noexcept\s*[;{]").find_iter(&src.mask).count(),
                    _ => 0,
                };
                r.expect(entry.find_iter(&src.mask).count() == declarations, format!("{path}: only {OWNER} may install the recorder"));
            }
        }
    }

    for path in ["src/d3d_calls/table.h", "src/d3d_calls/thunks.cpp"] {
        let hot = r.src(path)?;
        let slow = re!(r"mutex|CRITICAL_SECTION|SRWLOCK|CreateFile|WriteFile|\bLog\s*\(|\bnew\s|malloc|fetch_add");
        r.expect(!slow.is_match(&hot.code), format!("{path}: blocking, allocation or shared counter on the call path"));
    }
    r.expect(r.src("src/config.inc")?.mask.contains("int d3dCalls=0;"), "D3DCalls must default to off");

    let device = r.src(OWNER)?;
    let record = device.body("void RecordCalls(");
    let install = device.body("bool InstallRenderDevice(");
    let gate = re!(r"const\s+int\s+setting\s*=\s*Cfg\(\)\.d3dCalls\s*;\s*if\s*\(\s*!setting\s*\)\s*return\s*;");
    let hook = re!(r"if\s*\(\s*ok\s*&&\s*Cfg\(\)\.d3dCalls\s*\)\s*$");
    r.expect(entry.find_iter(&device.mask).count() == 3, "one call per recorder entry point");
    for (name, body, condition) in [("Attach", record, gate), ("StartRecord", record, gate), ("HookPresent", install, hook)] {
        let prefix = body.split_once(&format!("d3dcalls::{name}(")[..]).map(|p| p.0);
        r.expect(prefix.is_some_and(|p| condition.is_match(p)), format!("{OWNER}: guard {name} with d3dCalls first"));
    }
    r.expect(install.contains("if(!image || !Cfg().enabled || !Cfg().d3dCalls)return false;"),
             "InstallRenderDevice requires D3DCalls");

    let thunks = r.src("src/d3d_calls/thunks.cpp")?;
    r.expect(thunks.body("STDMETHODCALLTYPE Call(").contains("original[I][S]"), "Call must reload the live slot");
    r.expect(!re!(r"\bstatic\s+(?:const\s+)?Fn\b").is_match(&thunks.mask), "never cache a runtime target");
    let cmake = r.text("CMakeLists.txt")?;
    for file in ["src/d3d_calls/calls.cpp", "src/d3d_calls/thunks.cpp"] {
        r.expect(!cmake.contains(file), format!("{file}: keep the core in its /Ob2 library"));
    }
    Ok(())
}
