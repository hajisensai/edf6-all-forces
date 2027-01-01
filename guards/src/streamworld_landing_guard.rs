//! Do not publish terrain while the previous draw may still read the native records.
use crate::{re, repo::{Repo, Res}, srcscan::Src};

pub const READS: &[&str] = &[
    "src/streamworld.cpp", "src/module_table.h", "src/frame_seam.cpp", "src/render_landing.h",
];

pub fn run(r: &Repo) -> Res {
    let src = r.src(READS[0])?;
    let land = Src::new(src.body("void LandLooks("));
    let gone = Src::new(src.body("void UnpublishNow("));
    let writes = re!(r"\b(?:memcpy|memmove|memset)\s*\(\s*[^,;]*\bkChunk(?:Self|World|Obb|Box)\b|\bInterlockedExchangePointer\s*\([^,;]*\bkChunkSelf\b|\.CopyTo\s*\([^;]*?\)|\bPlaceUmbra\s*\(\s*\w+\s*(?:\.|->)");
    let in_land = writes.find_iter(&land.mask).count();
    r.expect(in_land >= 3 && writes.find_iter(&gone.mask).count() == 1 &&
             writes.find_iter(&src.mask).count() == in_land + 1,
             "stream terrain writes only after a render fence or to detach a dying native leaf");
    r.expect(land.mask.contains("l.look.CopyTo(l.chunk)") && land.mask.contains("l.look.CopyTo(l.pub->chunk)") &&
             land.mask.contains("Bind(*l.pub,l)") && land.mask.contains("PlaceUmbra(l.chunk)") &&
             land.mask.contains("retired.Landed(GameFrame())"), "publish matching native and cloned transforms before retirement");
    for function in ["void ResetStreamWorld(", "void StreamWorldSceneOver("] {
        let body = src.body(function);
        let positions = ["WaitRenderFence(", "AcquireSRWLockExclusive(&lock)", "PutBackAll(", "LandLooks()",
                         "if(idle)", "retired.FreeAll()"].map(|word| body.find(word));
        r.expect(positions.iter().all(Option::is_some) && positions.windows(2).all(|pair| pair[0] < pair[1]),
                 format!("{function}: no lock while draining, no early purge"));
    }
    let publish = src.body("void MoveLeaves(");
    r.expect(!publish.contains("l.chunk") && publish.contains("l.look.world") && publish.contains("l.look.box"),
             "origin changes read the newest simulation transforms");
    let hook = r.src("src/frame_seam.cpp")?;
    r.expect(hook.body("void __fastcall AfterFence(").contains("next(world)") &&
             hook.body("bool InstallFrameSeam(").contains("perfprobe::ChainCall("),
             "frame publication retains earlier hooks");
    let table = r.src("src/module_table.h")?;
    r.expect(matches!((table.mask.find("IP::kLast,Id::kPerfD0"),table.mask.find("IP::kLast,Id::kFrameSeam")),
                      (Some(a),Some(b)) if a < b), "the frame publisher chains after measurement");
    Ok(())
}
