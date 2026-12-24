//! Every code write goes through the code owner registry, and the call sites named by constant keep one owner.
//!
//! Two ways, side by side. The static scan (call_owners() below, kept from before the registry) reads the k* constants in
//! the first argument of RedirectCall / PatchCall / RedirectImportCall across both plugins and common/ and fails when one
//! RVA is redirected from two files: it sees across the two DLLs (each has its own registry) and fails CI, where the
//! registry only logs. It also keeps 0x1198FA4 (the render recording) with src/render_record.cpp alone,
//! frame_rate_view.cpp and firstperson.cpp registering their turns there. It misses literal addresses (image+0x...), loops
//! over tables, PatchCode writing an E8 and hand-written writes; the registry (common/code_owner.cpp, edf/code_owner.h)
//! covers those at run time: each patch primitive (edf::RedirectCall, PatchCode, RedirectToThunk, RedirectToCode,
//! RedirectImportCall, PatchVtableSlot, ChainVtableSlot) claims its bytes for the calling file (__builtin_FILE() as a
//! default argument) before it looks at them, and a second file's claim is logged ("PATCH conflict: ..."; the first
//! person's culling was left out silently when the frame rate redirected 0x1198FA4 first, #395).
//! tests/code_owner_test.cpp covers the registry.
//!
//! This guard keeps the registry seeing every write:
//!   - the primitives claim before they read or write, the import call and the vtable chain passing the caller on;
//!   - the plugins (src/, autoturret/) write no code by hand: no VirtualProtect at all (code and import / vtable slots go
//!     through PatchCode / RedirectToThunk / RedirectToCode / PatchVtableSlot, a fresh code page through AllocateNearCode /
//!     AllocateCodeAbove; design review 1126 P9), and a pointer swap (InterlockedCompareExchangePointer /
//!     InterlockedExchangePointer) of their own claims its bytes with edf::ClaimCode within the few lines before, unless
//!     it swaps a data pointer listed in DATA_SWAPS (the file and the swapped field: heap objects of the game's, not code;
//!     the registry is for code bytes, and a heap address freed and reused would be a false conflict);
//!   - no plugin file names an owner itself (__builtin_FILE / a file name passed), and only the files listed here chain
//!     (Claim::kLayered) over another's patch;
//!   - both plugins send conflicts to their log before the first patch and log the totals once loaded.
use crate::{re, repo::{find, installs, Repo, Res, SOURCES}, srcscan::{not_after, qualified}};
use std::collections::{BTreeMap, BTreeSet, HashMap};

pub const READS: &[&str] = &["src/*", "autoturret/*", "common/*"];

const LAYERED_OK: &[&str] = &[
    "src/perf_probe.cpp",           // Chain: on top of whatever a site calls now, by design (perf_probe.h)
    "src/bullet_expand_cull.cpp",   // the damage settle 0x23426F chained at kLast over damagestats' redirect (its own Chain)
    "src/gpufx/gpufx.cpp",          // the map preload's two calls chained over terrain_destruct.cpp's redirect (ChainSite)
    "src/blast_present.cpp",        // ExplosionShake and BigShake chain over the two existing presentation hooks.
    "src/blast_wave.cpp",           // the blast's enqueue 0x542FD4 over sidecar.cpp's, the direct hit 0x23250E over damagestats.cpp's (Chain)
];

/// (file, the swapped field as written in the call's first argument): data, not code.
const DATA_SWAPS: &[(&str, &str)] = &[
    // the terrain render chunk's (heap, 0x190 bytes) pointer at +0xF8: the dug terrain's chunk published / restored, the
    // renderer reads which copy to draw from the chunk's +0xF8
    ("src/terrain_destruct.cpp", "+kChunkSelf)"),
    // the same chunk field, a streamed block's leaf drawn from its rebuilt copy / from itself again
    ("src/streamworld.cpp", "+kChunkSelf)"),
    // a model block's MDB mesh record (heap, 0x70 bytes) geometry at +0x58: a dug model block's mesh published / restored,
    // the draw reads its geometry from the mesh record's +0x58
    ("src/terrain_destruct.cpp", "+kRecGeom)"),
];

/// Each of `words` in `text`, every one after the one before it (its first place).
fn rising(text: &str, words: &[&str]) -> bool {
    let at: Vec<i64> = words.iter().map(|w| find(text, w)).collect();
    at[0] > 0 && at.is_sorted_by(|a, b| a < b)
}

pub fn run(r: &Repo) -> Res {
    let memory = r.src("common/memory.cpp")?;
    let patch = r.src("common/patch.cpp")?;
    r.expect(rising(memory.body("bool RedirectCall("), &["ClaimCode(callSite,5,kind,owner)", "callSite[0]"]), "RedirectCall claims its 5 bytes before it reads them");
    r.expect(rising(patch.body("bool PatchCode("), &["ClaimCode(at,size,kind,owner)", "WriteCode(at,expected,replacement,size)"]), "PatchCode claims before it compares and writes");
    let patch_text = r.text("common/patch.cpp")?;
    for writer in ["bool WriteCode(", "bool WriteRedirect("] {
        r.expect(!patch.body(writer).contains("ClaimCode(") && find(&patch_text, writer) < find(&patch_text, "}  // namespace\n"),
                 format!("{writer}) (a write claimed by its caller) is patch.cpp's own"));
    }
    r.expect(rising(patch.body("bool PatchVtableSlot("), &["ClaimCode(slot,sizeof(void*),kind,owner)", "VirtualProtect"]), "PatchVtableSlot claims first");
    r.expect(patch.body("bool ChainVtableSlot(").contains("PatchVtableSlot(slot,current,hook,Claim::kLayered,owner)"), "ChainVtableSlot claims as layered for its caller");
    r.expect(r.src("common/import_call.cpp")?.body("bool RedirectImportCall(").contains("PatchCode(site,sig,code,sizeof(code),Claim::kSole,owner)"),
             "RedirectImportCall's write is claimed for its caller");
    r.expect(rising(patch.body("bool RedirectToThunk("), &["ClaimCode(site,size,kind,owner)", "WriteRedirect(site,expected,size,thunk,branch,written)"]),
             "RedirectToThunk claims first, then writes");
    r.expect(rising(patch.body("const unsigned char* RedirectToCode("),
                    &["ClaimCode(site,size,kind,owner)", "memcmp", "AllocateNearCode(", "WriteRedirect(site,expected,size,page,branch,written)", "VirtualFree(page"]),
             "RedirectToCode claims first, redirects for its caller and gives the page back when not written");
    for (header, names) in [("common/edf/memory.h", &["RedirectCall"][..]),
                            ("common/edf/patch.h", &["PatchVtableSlot", "ChainVtableSlot", "PatchCode", "RedirectImportCall", "RedirectToThunk", "RedirectToCode"][..])] {
        let text = r.text(header)?;
        for name in names {
            let owned = re!(r"(?:bool|const unsigned char\*) (\w+)\(([^;]*)\)\s*noexcept;").captures_iter(&text).find(|c| &c[1] == *name)
                .is_some_and(|c| c[2].contains("const char* owner=__builtin_FILE()"));
            r.expect(owned, format!("{name}'s owner defaults to the calling file"));
        }
    }
    hand_written(r)?;

    for rel in ["src/plugin.cpp", "autoturret/src/plugin.cpp"] {
        let text = r.text(rel)?;
        // the first patch: the module registry's install pass (its first entry the crash dump's), the turret's own list
        let sink = text.find("edf::SetClaimConflictSink(&LogClaimConflict)");
        let patches = |t: &str| ["modules::InstallAll(", "InstallCrashDump();", "HookFlak();"].iter().any(|w| t.contains(w));
        r.expect(sink.is_some_and(|at| patches(&text[at..])), format!("{rel}: conflicts go to the log from before the first patch"));
        r.expect(text.contains("edf::GetClaimStats()") && text.contains("PATCH owners:"), format!("{rel}: the totals logged once loaded"));
    }
    let table = r.text("src/module_table.h")?;
    let first = installs(&table)?.lines().skip(1).map(str::trim_start).find(|l| l.starts_with('{'));
    r.expect(first.is_some_and(|l| l.starts_with("{IP::kCrashDump,Id::kCrashDump,")),
             "src/module_table.h: the crash dump the load's first install (a crash in any patch after it is dumped)");

    let sites = call_owners(r)?;
    r.expect(!sites.is_empty(), "the call sites named by constant are found");
    for (rva, files) in &sites {
        r.expect(files.len() == 1, format!("{rva:#X} is redirected from {} files: {files:?}", files.len()));
    }
    let record = sites.get(&0x1198FA4);
    r.expect(record.is_some_and(|f| f.len() == 1 && f.contains("src/render_record.cpp")),
             format!("0x1198FA4 (the render recording) is redirected by src/render_record.cpp alone ({record:?})"));
    for (rel, turn) in [("src/frame_rate_view.cpp", re!(r"renderrecord::Set(?:Project)?\(renderrecord::Slot::kFrameRate,")),
                        ("src/firstperson.cpp", re!(r"renderrecord::Set(?:Project)?\(renderrecord::Slot::kFirstPerson,"))] {
        let text = strip(&r.text(rel)?);
        r.expect(text.contains("renderrecord::Install()") && turn.is_match(&text), format!("{rel} installs render_record and registers its turn"));
        r.expect(!text.contains("SetBeforeProject"), format!("{rel} takes no projection turn of its own (render_record.cpp shares 0x1197B50 with the lens view)"));
        r.expect(!re!(r"(?i)0x1198FA4|0x11978D0").is_match(&text), format!("{rel} does not name the render recording's call itself (render_record.cpp owns it)"));
    }
    Ok(())
}

/// No code written by hand in the plugins, no owner named, chains only where listed.
fn hand_written(r: &Repo) -> Res {
    let (mut scanned, mut layered) = (0, 0);
    let mut swaps = vec![0; DATA_SWAPS.len()];
    for folder in ["src", "autoturret"] {
        for rel in r.list(folder, SOURCES, true)? {
            let text = r.text(&rel)?;
            let lines: Vec<&str> = text.lines().collect();
            scanned += 1;
            for (i, line) in lines.iter().enumerate() {
                r.expect(!re!(r"\bVirtualProtect\(").is_match(line),
                         format!("{rel}:{}: a hand-written VirtualProtect (write through edf::PatchCode / RedirectToThunk / PatchVtableSlot, \
                                  allocate code by AllocateNearCode / AllocateCodeAbove)", i + 1));
                if re!(r"Interlocked(?:CompareExchange|Exchange)Pointer\(").is_match(line) {
                    match DATA_SWAPS.iter().position(|(file, field)| *file == rel && line.contains(field)) {
                        Some(n) => swaps[n] += 1,
                        None => r.expect(lines[i.saturating_sub(4)..=i].iter().any(|l| l.contains("edf::ClaimCode(")),
                                         format!("{rel}:{}: a code write of its own claims its bytes first", i + 1)),
                    }
                }
            }
            r.expect(!text.contains("__builtin_FILE")
                         && !re!(r#"(?:RedirectCall|PatchCode|RedirectToThunk|RedirectToCode|RedirectImportCall|PatchVtableSlot|ChainVtableSlot)\([^;]*"[^"]*\.(?:cpp|h)""#).is_match(&text),
                     format!("{rel}: names an owner itself (the registry's owner is the calling file)"));
            if text.contains("Claim::kLayered") {
                layered += 1;
                r.expect(LAYERED_OK.contains(&rel.as_str()), format!("{rel}: chains over another's patch (Claim::kLayered) only where listed"));
            }
        }
    }
    r.expect(scanned >= 100, format!("the plugin sources scanned ({scanned})"));
    r.expect(layered == LAYERED_OK.len(), "the listed files' Chains are layered");
    for ((file, field), n) in DATA_SWAPS.iter().zip(swaps) {
        r.expect(n > 0, format!("{file}: the data pointer swap listed ({field}) is still there"));
    }
    Ok(())
}

fn strip(text: &str) -> String {
    re!(r"(?s)//[^\n]*|/\*.*?\*/").replace_all(text, "").into_owned()
}

fn first_arg(text: &str) -> &str {
    let mut depth = 0;
    for (i, c) in text.bytes().enumerate() {
        match c {
            b'(' | b'[' | b'{' => depth += 1,
            b')' | b']' | b'}' if depth == 0 => return &text[..i],
            b')' | b']' | b'}' => depth -= 1,
            b',' if depth == 0 => return &text[..i],
            _ => {}
        }
    }
    text
}

/// RVA -> the files redirecting it, from the k* constants in the calls' first argument (scalars or arrays).
fn call_owners(r: &Repo) -> Res<BTreeMap<u64, BTreeSet<String>>> {
    let hex = |s: &str| u64::from_str_radix(&s[2..], 16).unwrap_or(0);
    let mut sites: BTreeMap<u64, BTreeSet<String>> = BTreeMap::new();
    for folder in ["src", "autoturret", "common"] {
        for rel in r.list(folder, SOURCES, true)? {
            let text = strip(&r.text(&rel)?);
            let calls = not_after(re!(r"(?:edf::)?(?:RedirectCall|PatchCall|RedirectImportCall)\("), &text, qualified);
            if calls.is_empty() {
                continue;
            }
            let mut values: HashMap<&str, Vec<u64>> = HashMap::new();
            for c in re!(r"\b(k\w+)\s*=\s*(0x[0-9A-Fa-f]+)\b").captures_iter(&text) {
                let [name, v] = c.extract::<2>().1;
                values.entry(name).or_default().push(hex(v));
            }
            for c in re!(r"\b(k\w+)\s*\[\s*\w*\s*\]\s*=\s*\{([^}]*)\}").captures_iter(&text) {
                let [name, row] = c.extract::<2>().1;
                values.entry(name).or_default().extend(re!(r"0x[0-9A-Fa-f]+").find_iter(row).map(|m| hex(m.as_str())));
            }
            for call in calls {
                for name in re!(r"\bk\w+").find_iter(first_arg(&text[call.end()..])) {
                    for v in values.get(name.as_str()).into_iter().flatten() {
                        sites.entry(*v).or_default().insert(rel.clone());
                    }
                }
            }
        }
    }
    Ok(sites)
}
