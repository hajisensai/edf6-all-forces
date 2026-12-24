//! C/C++ source scanning, the port of pylib/srcscan.py's code() / masked() / body(): comments out, literals kept (raw
//! strings too), braces and names inside literals not counted. `mask` has the same byte length as `code`, so a position
//! in one is a position in the other.
use regex::Regex;

#[derive(Clone, Copy, PartialEq)]
enum Kind {
    Line,
    Block,
    Raw,
    Str,
    Chr,
}

fn word(c: char) -> bool {
    c.is_alphanumeric() || c == '_'
}

/// The byte just after a quoted literal opening at `at` ("..." or '...'), None when it does not close on its line.
fn quoted(b: &[u8], at: usize) -> Option<usize> {
    let q = b[at];
    let mut i = at + 1;
    while i < b.len() {
        match b[i] {
            b'\\' => i += 2,
            b'\n' => return None,
            c if c == q => return Some(i + 1),
            _ => i += 1,
        }
    }
    None
}

/// The end of a raw string whose prefix starts at `at`: u?8?[LuU]?R"delim(...)delim".
fn raw(text: &str, at: usize) -> Option<usize> {
    let s = &text[at..];
    let quote = s.bytes().take(5).position(|c| c == b'"')?;
    if !matches!(&s[..quote], "R" | "LR" | "uR" | "UR" | "8R" | "8LR" | "8uR" | "8UR" | "u8R" | "u8LR" | "u8uR" | "u8UR" | "uLR" | "uuR" | "uUR") {
        return None;
    }
    let rest = &s[quote + 1..];
    let open = rest.find('(')?;
    let delim = &rest[..open];
    if delim.chars().count() > 16 || delim.chars().any(|c| c.is_whitespace() || c == '"' || c == '\\') {
        return None;
    }
    let close = format!("){delim}\"");
    let end = rest[open + 1..].find(&close)?;
    Some(at + quote + 1 + open + 1 + end + close.len())
}

/// `text` with each comment and literal given to `put` (its kind, its text), the rest copied.
fn tokens(text: &str, mut put: impl FnMut(Kind, &str, &mut String)) -> String {
    let b = text.as_bytes();
    let mut out = String::with_capacity(text.len());
    let (mut i, mut copied) = (0, 0);
    while i < b.len() {
        let after_word = || text[..i].chars().next_back().is_some_and(word);
        let hit = match b[i] {
            b'/' if b.get(i + 1) == Some(&b'/') => {
                Some((Kind::Line, b[i..].iter().position(|&c| c == b'\n').map_or(b.len(), |n| i + n)))
            }
            b'/' if b.get(i + 1) == Some(&b'*') => text[i + 2..].find("*/").map(|n| (Kind::Block, i + 2 + n + 2)),
            b'"' => quoted(b, i).map(|e| (Kind::Str, e)),
            b'\'' if !after_word() => quoted(b, i).filter(|&e| e > i + 2).map(|e| (Kind::Chr, e)),
            b'R' | b'L' | b'u' | b'U' | b'8' if !after_word() => raw(text, i).map(|e| (Kind::Raw, e)),
            _ => None,
        };
        if let Some((kind, end)) = hit {
            out.push_str(&text[copied..i]);
            put(kind, &text[i..end], &mut out);
            i = end;
            copied = end;
        } else {
            i += 1;
        }
    }
    out.push_str(&text[copied..]);
    out
}

/// `text` with its comments out: a line comment to its line's end, a block comment kept as its line breaks or one space.
pub fn code(text: &str) -> String {
    tokens(text, |kind, s, out| match kind {
        Kind::Line => {}
        Kind::Block => match s.matches('\n').count() {
            0 => out.push(' '),
            n => out.extend(std::iter::repeat_n('\n', n)),
        },
        _ => out.push_str(s),
    })
}

/// Code (comments already out) with every literal's inside blanked, byte for byte.
fn mask(code: &str) -> String {
    fn blank(s: &str, out: &mut String) {
        out.extend(s.bytes().map(|c| if c == b'\n' { '\n' } else { ' ' }));
    }
    tokens(code, |kind, s, out| match kind {
        Kind::Line | Kind::Block => blank(s, out),
        _ => {
            let q = s.find(if kind == Kind::Chr { '\'' } else { '"' }).unwrap();
            out.push_str(&s[..=q]);
            blank(&s[q + 1..s.len() - 1], out);
            out.push_str(&s[s.len() - 1..]);
        }
    })
}

pub struct Src {
    pub code: String,
    pub mask: String,
}

impl Src {
    pub fn new(text: &str) -> Src {
        Src::from_code(code(text))
    }

    pub fn from_code(code: String) -> Src {
        let mask = mask(&code);
        Src { code, mask }
    }

    /// The body, braces kept, of the first definition whose head has the literal `head`; a head followed by `;` before
    /// its `{` (a declaration, a call) is passed over. "" when there is none.
    pub fn body(&self, head: &str) -> &str {
        self.find_body(|at| self.code[at..].find(head).map(|n| (at + n, at + n + head.len())))
    }

    /// The same by a pattern (searched outside literals), without the braces.
    pub fn body_re(&self, head: &Regex) -> &str {
        let b = self.find_body(|at| head.find_at(&self.mask, at).map(|m| (m.start(), m.end())));
        if b.is_empty() { b } else { &b[1..b.len() - 1] }
    }

    fn find_body(&self, next: impl Fn(usize) -> Option<(usize, usize)>) -> &str {
        let m = self.mask.as_bytes();
        let mut pos = 0;
        while let Some((start, end)) = next(pos) {
            let Some(open) = (start.max(end - 1)..m.len()).find(|&i| m[i] == b'{') else { return "" };
            if open < end || !m[end..open].contains(&b';') {
                return close(m, open).map_or("", |e| &self.code[open..=e]);
            }
            pos = start + 1;
        }
        ""
    }
}

fn close(m: &[u8], open: usize) -> Option<usize> {
    let mut depth = 0;
    for (i, c) in m.iter().enumerate().skip(open) {
        match c {
            b'{' => depth += 1,
            b'}' => {
                depth -= 1;
                if depth == 0 {
                    return Some(i);
                }
            }
            _ => {}
        }
    }
    None
}

/// `first` is in `text` before any `then` (a gate before the work it guards).
pub fn precedes(text: &str, first: &str, then: &str) -> bool {
    matches!((text.find(first), text.find(then)), (Some(a), Some(b)) if a < b)
}

/// The matches of `re` in `text` that no character `bad` accepts comes right before (a pattern's look-behind).
pub fn not_after<'t>(re: &Regex, text: &'t str, bad: impl Fn(char) -> bool) -> Vec<regex::Match<'t>> {
    re.find_iter(text).filter(|m| !text[..m.start()].chars().next_back().is_some_and(&bad)).collect()
}

/// A name's own start: not inside a word, not after `::`.
pub fn qualified(c: char) -> bool {
    word(c) || c == ':'
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn comments_out_literals_kept() {
        assert_eq!(code("a // b\nc"), "a \nc");
        assert_eq!(code("a/* b */c/*\n\n*/d"), "a c\n\nd");
        assert_eq!(code("\"http://x\" // y"), "\"http://x\" ");
        assert_eq!(code("'\"' // x\n\"/*\""), "'\"' \n\"/*\"");
        assert_eq!(code("1'000 // x"), "1'000 ");
        assert_eq!(code("R\"d(// \" )d\" // x"), "R\"d(// \" )d\" ");
        assert_eq!(code("\"a\\\"// b\" // c"), "\"a\\\"// b\" ");
    }

    #[test]
    fn mask_keeps_positions() {
        let s = Src::new("f(\"{中\\\"}\",'{'); // {\nR\"({)\"");
        assert_eq!(s.code.len(), s.mask.len());
        assert!(!s.mask.contains('{') && s.code.contains('{'));
    }

    #[test]
    fn body_of_the_definition_not_the_declaration() {
        let s = Src::new("void F(int);\nvoid G(){F(1);}\nvoid F(int a) { if(a){x(\"}\");} }\n");
        assert_eq!(s.body("void F("), "{ if(a){x(\"}\");} }");
        assert_eq!(s.body_re(&Regex::new(r"void F\(").unwrap()), " if(a){x(\"}\");} ");
        assert_eq!(s.body("void H("), "");
    }

    #[test]
    fn look_behind() {
        let re = Regex::new(r"Tick\(\)").unwrap();
        assert_eq!(not_after(&re, "Tick() aTick() b::Tick() .Tick()", qualified).len(), 2);
    }
}
