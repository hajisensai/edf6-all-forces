//! Plugin entry checks must not read into ObjectUpdateMT's gates (2026-11-30 「载具手入场应该开载具入场」).
//!
//! ObjectUpdateMT (object_update_mt_logic.h kGateSites) patches a jump into some functions at load. One of them is
//! Delete 0x118A1B0, at +0xF. Every plugin check of Delete's entry used to copy the same 16 bytes, and those reach
//! 0x118A1BF. So once OBJMT was on, all of these checks failed:
//!   - support_spawn.cpp: support ground vehicles were disabled, nothing was preloaded, and the Vehicler walked in
//!     without its vehicle;
//!   - debug_spawn.cpp: the debug spawn;
//!   - the lazily-installed net controls.
//! What this guard holds in place:
//!   - scene_object.h kDeleteObjectEntry is the one copy of Delete's entry bytes, and it ends before Delete's gate site;
//!   - nothing in src defines another kDeleteSig or writes the old 16-byte literal;
//!   - no `{<gated function>,{bytes}}` signature row, whether written as a hex RVA or as kDelete / kDeleteObject, is long
//!     enough to reach its function's gate site;
//!   - Matches(kDelete...) is only ever given kDeleteObjectEntry;
//!   - no Matches(<address>, <bytes>, ...) reads over any gate's bytes, wherever it starts (run 24 of 2026-12-24: the
//!     vehicle shift was checked at 0x6ED6C5, the very bytes its gate replaces, and never ran);
//!   - no byte list anywhere in src, autoturret or common holds a gate's own bytes, whatever address it is compared at and
//!     by whatever name (the address rules above see only what one file spells out), nor begins or ends with PART of them
//!     or more.
use crate::{re, repo::{base, Repo, Res, SOURCES}};
use std::collections::HashMap;

pub const READS: &[&str] = &["src/*", "autoturret/*", "common/*"];
const DELETE: u64 = 0x118A1B0;
/// Bytes of a gate a list may end or begin with and still be another function's: fewer are any prologue's.
const PART: usize = 5;

fn hex(s: &str) -> u64 {
    u64::from_str_radix(s.trim_start_matches("0x"), 16).unwrap_or(u64::MAX)
}

fn bytes(text: &str) -> Vec<u8> {
    re!(r"0x([0-9A-Fa-f]{1,2})\b").captures_iter(text).map(|c| hex(&c[1]) as u8).collect()
}

/// (from, to, the call) of every Matches(<address>, <bytes>, ...) whose two names the same file defines.
fn signatures(text: &str) -> Vec<(u64, u64, String)> {
    let at: HashMap<&str, u64> = re!(r"\b(k\w+)\s*=\s*0x([0-9A-Fa-f]+)\b").captures_iter(text)
        .map(|c| c.extract::<2>().1).map(|[n, v]| (n, hex(v))).collect();
    let size: HashMap<&str, u64> = re!(r"\b(k\w+)\s*\[\]\s*=?\s*\{([^{}]*)\}").captures_iter(text)
        .map(|c| c.extract::<2>().1).map(|[n, b]| (n, bytes(b).len() as u64)).collect();
    let mut out = Vec::new();
    for c in re!(r"\bMatches\s*\(\s*(?:image\s*,\s*)?(\w+)\s*(?:\+\s*(\w+)\s*)?,\s*(\w+)\s*,").captures_iter(text) {
        let first = if c[1].starts_with("0x") { Some(hex(&c[1])) } else { at.get(&c[1]).copied() };
        if let (Some(mut first), Some(n)) = (first, size.get(&c[3])) {
            first += match c.get(2).map(|m| m.as_str()) {
                Some(o) if o.starts_with("0x") => hex(o),
                Some(o) if o.starts_with(|d: char| d.is_ascii_digit()) => o.parse().unwrap_or(0),
                Some(o) => at.get(o).copied().unwrap_or(0),
                None => 0,
            };
            out.push((first, first + n, c[0].to_string()));
        }
    }
    out
}

fn over_gate(have: &[u8], gate: &[u8]) -> bool {
    have.windows(gate.len()).any(|w| w == gate)
        || (PART..gate.len()).any(|n| have.ends_with(&gate[..n]) || have.starts_with(&gate[gate.len() - n..]))
}

pub fn run(r: &Repo) -> Res {
    let gates = r.src("src/object_update_mt_logic.h")?;
    let table = re!(r"(?s)kGateSites\[\]\s*\{(.*?)\n\};").captures(&gates.code).ok_or("object_update_mt_logic.h: kGateSites not found")?;
    // (the function, its gate's place, the bytes the gate replaces)
    let sites: Vec<(u64, u64, Vec<u8>)> = re!(r"\{\s*0x([0-9A-Fa-f]+)\s*,\s*0x([0-9A-Fa-f]+)\s*,\s*(\d+)\s*,[^{}]*\{([^{}]*)\}")
        .captures_iter(&table[1]).map(|c| c.extract::<4>().1)
        .filter(|[_, _, n, b]| n.parse() == Ok(bytes(b).len()) && bytes(b).len() >= PART)
        .map(|[f, s, _, b]| (hex(f), hex(s), bytes(b))).collect();
    r.expect(!sites.is_empty() && sites.len() == table[1].matches("Gate::").count(), "object_update_mt_logic.h: a kGateSites row this guard cannot read");
    let gate_of = |function: u64| sites.iter().rev().find(|s| s.0 == function).map(|s| s.1);
    let delete = gate_of(DELETE).ok_or("kGateSites has no Delete 0x118A1B0 row (update this guard together with the gate table)")?;

    let scene = r.src("src/scene_object.h")?;
    let entry = re!(r"kDeleteObjectEntry\[\]\s*=\s*\{([^}]*)\}").captures(&scene.code).map(|c| bytes(&c[1]).len() as u64);
    r.expect(entry.is_some(), "scene_object.h: kDeleteObjectEntry missing");
    r.expect(entry.is_none_or(|n| DELETE + n <= delete), format!("scene_object.h kDeleteObjectEntry has {entry:?} bytes; it reaches the OBJMT gate at {delete:#x}"));

    for folder in ["src", "autoturret", "common"] {
        for rel in r.list(folder, SOURCES, true)? {
            let src = r.src(&rel)?;
            let text = &src.code;
            r.expect(!re!(r"\bkDeleteSig\b").is_match(text), format!("{rel}: kDeleteSig is back; use scene::kDeleteObjectEntry"));
            r.expect(!re!(r"(?i)0x48\s*,\s*0x89\s*,\s*0x5C\s*,\s*0x24\s*,\s*0x08\s*,\s*0x48\s*,\s*0x89\s*,\s*0x74\s*,\s*0x24\s*,\s*0x10\s*,\s*0x57\s*,\s*0x48\s*,\s*0x83\s*,\s*0xEC\s*,\s*0x60\s*,\s*0x48\b").is_match(text),
                     format!("{rel}: the old 16-byte Delete entry literal reaches OBJMT's gate at 0x118A1BF"));
            for c in re!(r"\{\s*(0x[0-9A-Fa-f]+|[A-Za-z_][\w:]*)\s*,\s*\{([^{}]*)\}").captures_iter(text) {
                let rva = match &c[1] {
                    "kDelete" | "kDeleteObject" | "scene::kDeleteObject" => DELETE,
                    key if key.starts_with("0x") => hex(key),
                    _ => continue,
                };
                let n = bytes(&c[2]).len() as u64;
                if let Some(gate) = gate_of(rva).filter(|gate| rva + n > *gate) {
                    r.expect(false, format!("{rel}: signature row at {rva:#x} has {n} bytes; it reaches the OBJMT gate at {gate:#x}"));
                }
            }
            for (first, last, call) in signatures(text) {
                r.expect(!sites.iter().any(|(_, at, b)| first < at + b.len() as u64 && *at < last), format!("{rel}: {call} reads {first:#x}..{last:#x}, over an OBJMT gate"));
            }
            if base(&rel) != "object_update_mt_logic.h" {   // the table itself
                for c in re!(r"\{((?:\s*0x[0-9A-Fa-f]{1,2}\s*,?){5,})\}").captures_iter(text) {
                    let have = bytes(&c[1]);
                    for (_, at, _) in sites.iter().filter(|s| over_gate(&have, &s.2)) {
                        r.expect(false, format!("{rel}: the bytes {have:02x?} are those of the OBJMT gate at {at:#x}: they are not there once it is cut"));
                    }
                }
            }
            for c in re!(r"Matches\s*\(\s*(?:scene::)?(?:kDelete|kDeleteObject)\s*,\s*([\w:]+)").captures_iter(text) {
                r.expect(["kDeleteObjectEntry", "scene::kDeleteObjectEntry"].contains(&&c[1]),
                         format!("{rel}: Matches(kDelete,{},...) checks Delete with something other than scene::kDeleteObjectEntry", &c[1]));
            }
        }
    }
    Ok(())
}
