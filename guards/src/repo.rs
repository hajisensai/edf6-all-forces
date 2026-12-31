//! The repository as one guard sees it: each file read once, and only what the guard's READS names. The test selection
//! (tools/test_domains.py) takes a guard's dependencies from READS, so a read outside it is an error, not a surprise.
use crate::srcscan::{self, Src};
use std::{cell::RefCell, collections::HashMap, fs, path::PathBuf, rc::Rc};

pub type Res<T = ()> = Result<T, String>;

pub struct Repo {
    root: PathBuf,
    reads: &'static [&'static str],
    texts: RefCell<HashMap<String, Rc<str>>>,
    sources: RefCell<HashMap<String, Rc<Src>>>,
    failures: RefCell<Vec<String>>,
    checks: RefCell<usize>,
}

pub const SOURCES: &[&str] = &[".cpp", ".h", ".inc"];

impl Repo {
    pub fn new(root: PathBuf, reads: &'static [&'static str]) -> Repo {
        Repo { root, reads, texts: Default::default(), sources: Default::default(), failures: Default::default(), checks: RefCell::new(0) }
    }

    fn allowed(&self, rel: &str) -> Res {
        // 'src/*' covers everything under src/, as in test_domains.py (fnmatch: '*' crosses folders)
        if self.reads.iter().any(|r| r.strip_suffix('*').map_or(*r == rel, |folder| rel.starts_with(folder))) {
            return Ok(());
        }
        Err(format!("the guard reads {rel}, which its READS does not name"))
    }

    pub fn exists(&self, rel: &str) -> Res<bool> {
        self.allowed(rel)?;
        Ok(self.root.join(rel).is_file())
    }

    /// The text on disk, line ends as \n.
    pub fn text(&self, rel: &str) -> Res<Rc<str>> {
        self.allowed(rel)?;
        if let Some(t) = self.texts.borrow().get(rel) {
            return Ok(t.clone());
        }
        let bytes = fs::read(self.root.join(rel)).map_err(|e| format!("{rel}: {e}"))?;
        let mut text = String::from_utf8(bytes).map_err(|e| format!("{rel}: {e}"))?;
        if text.contains('\r') {
            text = text.replace("\r\n", "\n").replace('\r', "\n");
        }
        let text: Rc<str> = text.into();
        self.texts.borrow_mut().insert(rel.into(), text.clone());
        Ok(text)
    }

    pub fn src(&self, rel: &str) -> Res<Rc<Src>> {
        if let Some(s) = self.sources.borrow().get(rel) {
            return Ok(s.clone());
        }
        let s = Rc::new(Src::new(&*self.text(rel)?));
        self.sources.borrow_mut().insert(rel.into(), s.clone());
        Ok(s)
    }

    /// text() with each src/config.inc section it includes written out after its #include (tools/gen_config.py expand):
    /// what the compiler sees of config.h and plugin.cpp.
    pub fn expanded(&self, rel: &str) -> Res<String> {
        let text = self.text(rel)?;
        if !text.contains("\n#include \"config.inc\"") {
            return Ok(text.to_string());
        }
        let inc = self.text("src/config.inc")?;
        let mut sections: HashMap<&str, String> = HashMap::new();
        let mut open: Option<(&str, String)> = None;
        let mut lines = inc.split_inclusive('\n').peekable();
        while let Some(line) = lines.next() {
            if line.starts_with("#el") {
                if let Some((name, body)) = open.take() {
                    sections.insert(name, body);
                }
            }
            let head = line.strip_prefix("#if defined(").or_else(|| line.strip_prefix("#elif defined("));
            let name = head.and_then(|h| h.strip_suffix(")\n")).filter(|n| n.starts_with("EDF6_CONFIG_"));
            match name {
                Some(n) if lines.peek().and_then(|l| l.trim_end().strip_prefix("#undef ")) == Some(n) => {
                    lines.next();
                    open = Some((n, String::new()));
                }
                _ => {
                    if let Some((_, body)) = &mut open {
                        body.push_str(line);
                    }
                }
            }
        }
        let mut out = String::with_capacity(text.len() * 2);
        let mut last = "";
        for line in text.split_inclusive('\n') {
            out.push_str(line);
            if line.starts_with("#include \"config.inc\"") {
                if let Some(name) = last.strip_prefix("#define ").map(str::trim_end).filter(|n| n.starts_with("EDF6_CONFIG_")) {
                    out.push_str(sections.get(name).ok_or(format!("{rel}: src/config.inc has no {name} section"))?);
                }
            }
            last = line;
        }
        Ok(out)
    }

    pub fn expanded_code(&self, rel: &str) -> Res<String> {
        if self.text(rel)?.contains("\n#include \"config.inc\"") {
            return Ok(srcscan::code(&self.expanded(rel)?));
        }
        Ok(self.src(rel)?.code.clone())
    }

    /// The files of `folder` with one of `ext`, sorted, as paths from the root; its folders' too with `deep`.
    pub fn list(&self, folder: &str, ext: &[&str], deep: bool) -> Res<Vec<String>> {
        self.allowed(&format!("{folder}/"))?;
        let mut out = Vec::new();
        for entry in fs::read_dir(self.root.join(folder)).map_err(|e| format!("{folder}: {e}"))? {
            let entry = entry.map_err(|e| format!("{folder}: {e}"))?;
            let name = entry.file_name().into_string().map_err(|n| format!("{folder}: {n:?}"))?;
            let rel = format!("{folder}/{name}");
            if entry.file_type().map_err(|e| format!("{rel}: {e}"))?.is_dir() {
                if deep && name != "__pycache__" {   // what Python left there, not a source
                    out.extend(self.list(&rel, ext, true)?);
                }
            } else if ext.iter().any(|e| name.ends_with(e)) {
                out.push(rel);
            }
        }
        out.sort();
        Ok(out)
    }

    /// One more check: a failure recorded, the guard goes on.
    pub fn expect(&self, ok: bool, why: impl Into<String>) {
        *self.checks.borrow_mut() += 1;
        if !ok {
            self.failures.borrow_mut().push(why.into());
        }
    }

    /// One more check whose failure ends the guard (what follows needs it).
    pub fn need(&self, ok: bool, why: impl Into<String>) -> Res {
        *self.checks.borrow_mut() += 1;
        if ok { Ok(()) } else { Err(why.into()) }
    }

    pub fn done(self) -> (usize, Vec<String>) {
        (self.checks.into_inner(), self.failures.into_inner())
    }
}

/// The file's own name.
pub fn base(rel: &str) -> &str {
    rel.rsplit('/').next().unwrap()
}

/// Where `part` is in `text`, -1 when it is not (the guards compare places).
pub fn find(text: &str, part: &str) -> i64 {
    text.find(part).map_or(-1, |n| n as i64)
}

/// The text of the module registry's install table (src/module_table.h kInstalls).
pub fn installs(table: &str) -> Res<&str> {
    const HEAD: &str = "constexpr InstallEntry kInstalls[]={";
    let from = &table[table.find(HEAD).ok_or("src/module_table.h: kInstalls not found")?..];
    Ok(&from[..from.find("\n};").ok_or("src/module_table.h: kInstalls does not end")?])
}

/// A regular expression compiled once.
#[macro_export]
macro_rules! re {
    ($pattern:expr) => {{
        static RE: std::sync::OnceLock<regex::Regex> = std::sync::OnceLock::new();
        RE.get_or_init(|| regex::Regex::new($pattern).unwrap())
    }};
}
