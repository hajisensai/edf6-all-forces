//! The simulation prepares images; the game-thread handoff installs them.
//! A disappearing placement is the sole synchronous detach path.
use crate::{re, repo::{Repo, Res}, srcscan::Src};

pub const READS: &[&str] = &[
    "src/terrain_destruct.cpp", "src/render_landing.h", "src/frame_seam.cpp",
];

pub fn run(r: &Repo) -> Res {
    let src = r.src(READS[0])?;
    let point = Src::new(src.body("void PointNow("));
    let release = Src::new(src.body("void ReleaseChunks("));
    let land = Src::new(src.body("void LandDraws("));
    let swaps = re!(r"\bInterlockedExchange(?:Pointer)?\s*\(");
    r.expect(swaps.find_iter(&point.mask).count() == 3 && swaps.find_iter(&src.mask).count() == 3 &&
             ["kChunkSelf","kRecGeom","kRecIndexCount"].iter().all(|name| point.mask.contains(name)),
             "geometry, mesh counts and field pointers change together in PointNow");
    let target = re!(r"\bPointNow\b");
    r.expect(target.find_iter(&land.mask).count() == 1 && target.find_iter(&release.mask).count() == 2 &&
             target.find_iter(&src.mask).count() == 4,
             "only frame landing and synchronous detachment can point native records");
    let bounds = re!(r"image\s*\+\s*kUmbraPlace\b|landing::GrowBox\s*\(|chunk\s*\+\s*kChunk(?:Box|Obb)\b");
    r.expect(bounds.find_iter(&src.mask).count() == 4 && bounds.find_iter(&land.mask).count() == 4,
             "expand the native box and update Umbra only after the fence");
    r.expect(release.mask.contains("p.draws.LeaveNow(&PointNow)") &&
             release.mask.contains("retired.Hold(") && !release.mask.contains("GameFrame(") &&
             !release.mask.contains("WaitRenderFence(") && !release.mask.contains("FreePublished("),
             "a loader detaches even a pending restore, but never waits or frees buffers");
    let replace = src.body("void ReplacePlacement(");
    r.expect(matches!((replace.find("HandOn(p)"),replace.find("p=Placed{}")), (Some(a),Some(b)) if a < b) &&
             src.body("void __fastcall AttachHook(").contains("ReplacePlacement(p)") &&
             src.body("void PlaceBlocks(").contains("ReplacePlacement(p)"),
             "neither placement path can overwrite pending records of an earlier owner");
    let restore = src.body("std::size_t RestoreAll(");
    r.expect(matches!((restore.find("WaitRenderFence("),restore.find("AcquireSRWLockExclusive(&placeLock)")),
                      (Some(a),Some(b)) if a < b), "a retry waits outside placeLock");
    for site in ["bool Publish(", "bool PublishBlock(", "void PublishRedrawn("] {
        let body = src.body(site);
        r.expect(body.contains("StageDraw(") && !body.contains("LandDraws("), format!("{site} stages only"));
    }
    r.expect(src.body("void TerrainDestructTick(").contains("retired.Free(now,kRetireFrames,&FreePublished)") &&
             land.mask.contains("retired.Landed(GameFrame())"), "retirement starts at publication and ends on a tick");
    Ok(())
}
