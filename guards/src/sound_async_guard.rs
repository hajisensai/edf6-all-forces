//! Bypassing the queue can send a playback token to CRI or free a bank still in use.
use crate::{re, repo::{installs, Repo, Res}, srcscan::{precedes, Src}};

pub const READS: &[&str] = &["src/*", "autoturret/*", "common/*"];
const OWNER: &str = "src/sound_async.cpp";

// Keep the addresses independent of the hook table so moving a redirect cannot remove its protection.
const CRI: [u32; 30] = [
    0xFE24B8, 0xFE24DC, 0xFE257C, 0xFE2964, 0xFE35AC, 0xFE36AC, 0xFE5A84, 0xFE60E0,
    0xFE6234, 0xFE6388, 0xFE693C, 0xFE7354, 0xFE75F4, 0xFE765C, 0xFE7688, 0xFE7784,
    0xFE7884, 0xFE7B50, 0xFE7C6C, 0xFE7DFC, 0xFE7F74, 0xFE7F9C, 0xFE7FC8, 0xFE8008,
    0xFE8030, 0xFE81AC, 0xFE8BB8, 0xFE8C44, 0xFEE4A4, 0x1005A3C,
];
const SITES: [u32; 48] = [
    0x7AEDAB, 0x7AEDD1, 0x7AEDDE, 0x7AEDF4, 0x7AAF7B, 0x7AEDFF, 0x7AAF86, 0x7AAFD0,
    0x7AEE44, 0x7AEEDE, 0x7AEEEE, 0x7AEF06, 0x7AEF17, 0x7AAD4F, 0x7AAD8A, 0x7AAF9A,
    0x7AAFB3, 0x7AAFC5, 0x7AAF24, 0x7AAF55, 0x7AAF61, 0x7AAF6F, 0x7AAE15, 0x7AAE1E,
    0x7AAFA3, 0x7AAFBA, 0x7AF664, 0x7AF67A, 0x7AF68A, 0x7A8A30, 0x7A8A57, 0x7A8A8A,
    0x7A8761, 0x7A8811, 0x7A8B61, 0x7A8E3C, 0x7A8ADF, 0x7A8AF6, 0x7A895C, 0x7A8973,
    0x7AD65C, 0x7AED15, 0x7AF6C9, 0x7AAC00, 0x7AAC12, 0x7ADE71, 0x705957, 0x7AAE49,
];

fn check_owners(repo: &Repo) -> Res {
    let hex = re!(r"(?i)\b0x[0-9a-f']+");
    for folder in ["src", "autoturret", "common"] {
        for path in repo.list(folder, &[""], true)? {
            if path == OWNER || path.ends_with(".bin") {
                continue;
            }
            let src = repo.src(&path)?;
            let hit = hex.find_iter(&src.mask).find(|m| {
                let digits = m.as_str()[2..].replace('\'', "");
                u32::from_str_radix(&digits, 16).is_ok_and(|a| CRI.contains(&a) || SITES.contains(&a))
            });
            repo.need(hit.is_none(), hit.map_or_else(String::new, |m| {
                let line = src.mask[..m.start()].matches('\n').count() + 1;
                format!("{path}:{line}: {} belongs to {OWNER}", m.as_str())
            }))?;
        }
    }
    Ok(())
}

fn body(repo: &Repo, src: &Src, head: &regex::Regex, name: &str) -> Res<String> {
    let code = src.body_re(head);
    repo.need(!code.trim().is_empty(), format!("missing definition of {name}"))?;
    Ok(Src::from_code(code.into()).mask)
}

pub fn run(repo: &Repo) -> Res {
    check_owners(repo)?;
    let hooks = repo.src(OWNER)?;
    // Both unload sites instantiate the same template. Its ordering only helps if both still use it.
    let unload = body(repo, &hooks, re!(r"\bvoid\s+__fastcall\s+UnloadHook\s*\("), "UnloadHook")?;
    let close = body(repo, &hooks, re!(r"\bvoid\s+__fastcall\s+CloseHook\s*\("), "CloseHook")?;
    let table = hooks.mask.split_whitespace().collect::<String>();
    for binding in [
        "{0x7AAE49,0xFEE4A4,AddressOf<CueInfoHook>}",
        "{0x7AAC00,0xFF024C,AddressOf<UnloadHook<0xFF024C>>}",
        "{0x7AAC12,0xFED32C,AddressOf<UnloadHook<0xFED32C>>}",
        "{0x7ADE71,0x7AEA00,AddressOf<CloseHook>}",
    ] {
        repo.need(table.contains(binding), format!("{OWNER}: missing {binding}"))?;
    }
    let unload = unload.split_whitespace().collect::<String>();
    let release = "Native<void(__fastcall*)(void*)>(Address)(";
    let clear = "ifconstexpr(Address==0xFF024C)ClearCueCategories(resource);";
    repo.expect(precedes(&unload, "engine->Drain(", release),
                "UnloadHook must Drain before releasing either bank");
    repo.expect(precedes(&unload, "engine->Drain(", clear) && precedes(&unload, clear, release),
                "UnloadHook must clear cue categories after Drain and before ACB release");
    let close = close.split_whitespace().collect::<String>();
    repo.expect(precedes(&close, "engine->Close(", "Native<void(__fastcall*)(void*)>(0x7AEA00)("),
                "CloseHook must Close before sound system teardown");
    repo.expect(precedes(&close, "engine->Close(", "ClearCueCategories(nullptr);"),
                "CloseHook must clear cue categories after Close");

    let core = repo.src("src/sound_async_core.cpp")?;
    let playing = body(repo, &core, re!(r"\bbool\s+Engine\s*::\s*Playing\s*\("), "Engine::Playing")?;
    repo.expect(!re!(r"AcquireSRWLock|lock\s*\(|cri\s*\.").is_match(&playing),
                "Engine::Playing must read the token state without locking or calling CRI");

    let modules = repo.src("src/module_table.h")?;
    let entries = installs(&modules.mask)?.split_whitespace().collect::<String>();
    repo.expect(entries.contains("{IP::kBeforeAppInit,Id::kSoundAsync,&Install<&InstallSoundAsync>}"),
                "kSoundAsync must install before application initialization");
    Ok(())
}
