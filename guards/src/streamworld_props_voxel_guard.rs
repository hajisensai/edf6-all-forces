//! The runtime does ask the voxel buildings where src/streamworld_props_voxel.h's rules want them asked (their tests:
//! streamworld_props_voxel_test.cpp, voxel_world_test.cpp, voxel_yard_test.cpp inside):
//!   - who is in the place of a building that comes up (RoomFor) is told by what still stands of it, this machine's player
//!     and the units alike;
//!   - a block's marks are worked out again when others are broken by voxels, and the tick asks which they are before it
//!     looks at any block;
//!   - the buildings of a place are placed with what their recipe says, read with the table, and a place without one is not
//!     as installed;
//!   - a move of the room's origin is told to whoever keeps where the players are.
//!
//! Each rule is held against the source and against the source with that very line taken out, which it must refuse.
use crate::{re, repo::{Repo, Res}, srcscan::Src};
use regex::Regex;

pub const READS: &[&str] = &[PROPS, RUNTIME];

const PROPS: &str = "src/streamworld_props.cpp";
const RUNTIME: &str = "src/voxel_runtime.cpp";

struct Rule {
    file: &'static str,
    holds: fn(&Src) -> bool,
    line: &'static str,
    instead: &'static str,
    what: &'static str,
}

/// The function's body without white space.
fn body(s: &Src, head: &Regex) -> String {
    s.body_re(head).split_whitespace().collect()
}

/// Where `part` is in `text` from `from` on.
fn after(text: &str, part: &str, from: usize) -> Option<usize> {
    text[from..].find(part).map(|n| from + n)
}

fn room(s: &Src) -> bool {
    let b = body(s, re!(r"\bRoomFor\s*\("));
    let told = b.split("WhoIsIn(").nth(1).and_then(|t| t.split("WarpHuman(").next()).unwrap_or("");
    b.contains("returnsp::Shuts(t,p,base,origin,x,y,z,[&](constfloatat[3]){constvoxel::Roomis=voxel::VoxelRoom(VoxelKey(it),at,GirthOf(who));asking=asking||is==voxel::Room::asked;returnis;});")
        && b.contains("returnshuts(u.x,u.y,u.z,u.object);")
        && told.contains("if(asking){it.looked=tickNo;returnfalse;}")
        && b.contains("shuts(onFoot.x,onFoot.y,onFoot.z,nullptr)")
        && !b.contains("ShutsIn(")
}

fn marks(s: &Src) -> bool {
    let b = body(s, re!(r"\bMarks\s*\("));
    b.contains("if(!b.marksOf.Old(statesGen,voxelMarks))return;") && b.contains("sp::Marked(s,voxel::VoxelMarked(VoxelKey(it)))")
}

fn asked(s: &Src) -> bool {
    let b = body(s, re!(r"\bStreamWorldPropsTick\s*\("));
    b.find("voxelMarks=voxel::VoxelMarks();").is_some_and(|at| after(&b, "for(auto&kv:blocks)", at).is_some() && after(&b, "Wants(", at).is_some())
}

fn back(s: &Src) -> bool {
    re!(r"marksOf\s*\.\s*Forget\s*\(").find_iter(&s.code).count() == 1
}

fn made_of(s: &Src) -> bool {
    let load = body(s, re!(r"\bStreamWorldPropsMapLoading\s*\("));
    let bad = load.find("if(t&&!sp::OriginsOf(*t,StreamWorldIsPlace(name)||bool(surveys),&recipes,&bad)){");
    let gone = bad.and_then(|at| after(&load, "StreamWorldObjectsBad();t.reset();open.reset();surveys.reset();recipes.clear();}", at));
    gone.zip(load.find("pendingOrigins=std::move(recipes);")).is_some_and(|(gone, kept)| gone < kept)
        && body(s, re!(r"\bTakeTable\s*\(")).contains("origins=std::move(pendingOrigins);")
        && body(s, re!(r"\bPlaceOne\s*\(")).contains("at.origin=origins[TemplateOf(it)];")
}

fn moved(s: &Src) -> bool {
    body(s, re!(r"\bVoxelShift\s*\(")).contains("WorldMoved();")
}

/// Every blast of the probe's is put where the building's own cells say a way out can be opened, not at a fixed place of its box.
fn broken_open(s: &Src) -> bool {
    body(s, re!(r"\bRoomBreak\s*\(")).contains("voxel::VoxelWayOut(VoxelKey(it),feet,{},kRoomShotM,at)")
}

const RULES: &[Rule] = &[
    Rule { file: PROPS, holds: broken_open, line: "voxel::VoxelWayOut(VoxelKey(it),feet,{},kRoomShotM,at)", instead: "false",
           what: "the probe opens a building where its cells say" },
    Rule { file: PROPS, holds: room, line: "voxel::VoxelRoom(VoxelKey(it),at,GirthOf(who))", instead: "voxel::Room::none",
           what: "who is in a building that comes up is told by its voxels" },
    Rule { file: PROPS, holds: room, line: "VoxelKey(it),at,GirthOf(who)", instead: "VoxelKey(it),at,{}", what: "...and by how big he is" },
    Rule { file: PROPS, holds: room, line: "if(asking){it.looked=tickNo;return false;}", instead: "",
           what: "nobody is moved and nothing comes up before that is known" },
    Rule { file: PROPS, holds: marks, line: "Old(statesGen,voxelMarks)", instead: "Old(statesGen,0)",
           what: "the marks are worked out again when others are broken by voxels" },
    Rule { file: PROPS, holds: marks, line: "sp::Marked(s,voxel::VoxelMarked(VoxelKey(it)))", instead: "sp::Marked(s)",
           what: "one broken by voxels is marked" },
    Rule { file: PROPS, holds: asked, line: "voxelMarks=voxel::VoxelMarks();", instead: "",
           what: "the tick asks which are broken by voxels before its blocks" },
    Rule { file: PROPS, holds: back, line: "b.marksOf.Forget();", instead: "", what: "a block that is back has its marks worked out again" },
    Rule { file: PROPS, holds: made_of, line: "pendingOrigins=std::move(recipes);", instead: "",
           what: "the buildings are placed with what their recipes say" },
    Rule { file: PROPS, holds: made_of, line: "StreamWorldObjectsBad();t.reset();open.reset();surveys.reset();recipes.clear();", instead: "",
           what: "a place with a building without one is not as installed" },
    Rule { file: RUNTIME, holds: moved, line: "WorldMoved();", instead: "",
           what: "a move of the origin is told to who keeps where the players are" },
];

pub fn run(r: &Repo) -> Res {
    for rule in RULES {
        let s = r.src(rule.file)?;
        let there = s.code.matches(rule.line).count();
        r.expect(there == 1, format!("{}: `{}` is there {there} times, not once ({})", rule.file, rule.line, rule.what));
        r.expect((rule.holds)(&s), format!("{}: {}", rule.file, rule.what));
        r.expect(!(rule.holds)(&Src::from_code(s.code.replace(rule.line, rule.instead))),
                 format!("the guard does not see it gone: {}: {}", rule.file, rule.what));
    }
    Ok(())
}
