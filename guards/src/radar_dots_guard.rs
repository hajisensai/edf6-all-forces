//! The radar's dot lists have one owner (src/radar_dots_native.cpp), and the packet interface it draws through
//! (src/draw/draw.h) names no graphics API: the next rewritten draw loop is to be recorded, not only drawn on D3D11.
use crate::{re, repo::{Repo, Res, SOURCES}};

pub const READS: &[&str] = &["src/*"];

const OWNER: &str = "src/radar_dots_native.cpp";
const SITES: [&str; 9] =
    ["0X82A890", "0X82B8F6", "0X82B932", "0X82B975", "0X82BB3D", "0X82BB7B", "0X82BBDC", "0X82BC18", "0X82BD2E"];

pub fn run(r: &Repo) -> Res {
    for rel in r.list("src", SOURCES, true)? {
        let code = r.src(&rel)?.mask.to_ascii_uppercase();
        for at in SITES {
            r.expect((rel == OWNER) == code.contains(at), format!("{rel}: {at} belongs to {OWNER} alone"));
        }
    }
    let packets = r.src("src/draw/draw.h")?.mask.clone();
    let api = re!(r"\bI?D3D1\d|\bID3D1|\bDXGI|\bUINT\b|\bHRESULT\b|<d3d|<dxgi|<[Ww]indows");
    r.expect(!api.is_match(&packets), "src/draw/draw.h: a graphics API's or Windows' type in the packet interface");
    let hook = r.src(OWNER)?.mask.clone();
    r.need(
        hook.matches("RedirectCall(").count() == 1 && hook.contains("list->count<2"),
        format!("{OWNER}: one redirect loop, and a list of one dot left to the game"),
    )
}
