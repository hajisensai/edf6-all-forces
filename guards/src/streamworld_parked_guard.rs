//! A ground ray cannot take the streaming lock. Every pool state change must publish its parked ID.
use crate::{re, repo::{Repo, Res}};

pub const READS: &[&str] = &["src/streamworld.cpp"];

pub fn run(repo: &Repo) -> Res {
    let src = repo.src(READS[0])?;
    let code = &src.mask;
    let writes = re!(r"\.\s*(?:live|resolved)\s*=[^=]|=\s*Block\s*\{\s*\}");
    let note = re!(r"\bNoteParked\s*\(");
    let mut count = 0;
    for change in writes.find_iter(code) {
        // Check each write in its own scope so a call in another branch or function cannot cover it.
        let tail = &code[change.end()..];
        let scope = &tail[..tail.find(['{', '}']).unwrap_or(tail.len())];
        let line = code[..change.start()].matches('\n').count() + 1;
        repo.expect(note.is_match(scope), format!("{}:{line} missing NoteParked after pool state change", READS[0]));
        count += 1;
    }
    repo.need(count > 0, "no streamed block state changes found")
}
