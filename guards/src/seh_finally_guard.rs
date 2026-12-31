//! No `return` (nor `goto`) out of a `__try` whose handler is `__finally`. MSVC does it with a local unwind: a call into
//! RtlUnwindEx, which walks the stack and looks the function's tables up, every time (the glyph cache's hooks did it for
//! every character looked up, 2026-12-31). Keep the result in a local, leave the block by its end or by `__leave`, and
//! return after the `__finally`: the handler is then a plain call.
//! A lambda's own return stays inside the block and is not one. `break` / `continue` are left to review.
use crate::{re, repo::{Repo, Res, SOURCES}};

pub const READS: &[&str] = &["src/*", "autoturret/*", "common/*", "tests/autopilot/*"];

fn close(m: &str, open: usize) -> Option<usize> {
    let mut depth = 0;
    m.bytes().enumerate().skip(open).find_map(|(i, c)| {
        match c {
            b'{' => depth += 1,
            b'}' => depth -= 1,
            _ => return None,
        }
        (depth == 0).then_some(i)
    })
}

/// Where the guarded blocks of `mask` are left early; how many blocks there are.
fn early(mask: &str) -> (usize, Vec<usize>) {
    let (mut blocks, mut out) = (0, Vec::new());
    for t in re!(r"\b__try\s*\{").find_iter(mask) {
        let open = t.end() - 1;
        let Some(end) = close(mask, open) else { continue };
        if !mask[end + 1..].trim_start().starts_with("__finally") {
            continue;
        }
        blocks += 1;
        // Up to two levels of parentheses in a lambda's parameters; what it returns, noexcept, mutable.
        let lambdas: Vec<(usize, usize)> =
            re!(r"\]\s*(?:\((?:[^()]|\([^()]*\))*\))?\s*(?:(?:noexcept|mutable|->\s*[\w:<>*&]+)\s*)*\{").find_iter(&mask[open..end])
                .filter_map(|l| close(mask, open + l.end() - 1).map(|e| (open + l.start(), e))).collect();
        out.extend(re!(r"\b(?:return|goto)\b").find_iter(&mask[open..end]).map(|r| open + r.start())
            .filter(|&at| !lambdas.iter().any(|&(a, b)| a < at && at < b)));
    }
    (blocks, out)
}

pub fn run(repo: &Repo) -> Res {
    let mut blocks = 0;
    for folder in ["src", "autoturret", "common", "tests/autopilot"] {
        for rel in repo.list(folder, SOURCES, true)? {
            let src = repo.src(&rel)?;
            let (n, at) = early(&src.mask);
            blocks += n;
            for p in &at {
                let start = src.code[..*p].rfind('\n').map_or(0, |n| n + 1);
                let line = src.code[start..].lines().next().unwrap_or("").trim();
                repo.expect(false, format!("{rel}: leaves a __try/__finally early (a local unwind; use a local and __leave): {line}"));
            }
            if n > 0 && at.is_empty() {
                repo.expect(true, "");
            }
        }
    }
    repo.need(blocks > 50, format!("only {blocks} __try/__finally blocks found: the scan is broken"))
}

#[cfg(test)]
mod tests {
    use super::early;

    #[test]
    fn finds_only_what_leaves_the_block() {
        assert_eq!(early("__try { return f(); } __finally { g(); }").1.len(), 1);
        assert_eq!(early("__try { __try { return; } __except(1) {} } __finally {}").1.len(), 1);
        assert_eq!(early("__try { for(;;){ if(a)goto x; } } __finally {}").1.len(), 1);
        assert_eq!(early("__try { return 1; } __except(1) {}"), (0, vec![]));
        assert_eq!(early("__try { h([&](int k) noexcept { return k; }); __leave; } __finally {} return 2;"), (1, vec![]));
        assert_eq!(early("__try { a[i]=1; if(b[1]){return;} } __finally {}").1.len(), 1);
    }
}
