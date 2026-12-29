//! Every class in every seat (src/allclass.cpp, ini AllClassesRide):
//!   - the seat masks are widened in one place only, the seat build's hook (SeatBuild, through seatclass::Widen, after
//!     the stock build and on the seat it appended), so a closed seat (0) is never opened and the Proteus rework's
//!     closing (proteus.cpp: save the mask, write 0, put the saved one back) keeps working over it;
//!   - no other source writes a seat's class mask but the Proteus rework (save / 0 / restore);
//!   - every seat test of the plugin's is the stock one (human +0x31C & seat +0x30 & seat +0x34), so the player's and the
//!     NPCs' boarding, the seat switch, the boarding hint and the rescue's door seat all see the widened masks the way
//!     the stock board button does; none tests a class by a fixed mask;
//!   - the two hooks are installed at load (plugin.cpp, before a mission makes a vehicle), behind their signatures;
//!   - the option: AllClassesRide=1 in the shipped ini with its Chinese comment (incl. online), read by plugin.cpp,
//!     Cfg's allClassesRide default on, logged, in the manual; the hooks test it (On()).
use crate::{re, repo::{base, find, installs, Repo, Res, SOURCES}, srcscan::Src};

pub const READS: &[&str] = &["src/*", "EDF6VehicleCrew.ini", "docs/manual/vehicle-systems.md", "docs/re/all-classes-ride-re.md"];

pub fn run(r: &Repo) -> Res {
    let allclass = r.src("src/allclass.cpp")?;
    let policy = r.src("src/seat_class.h")?;

    r.expect(policy.code.contains("constexpr std::uint32_t kClassBits=0x0F;"), "seat_class.h: kClassBits is not R|WD|F|AR (0x0F)");
    r.expect(policy.code.contains("return (mask&kClassBits) ? (mask|kClassBits) : mask;"),
             "seat_class.h: Widen must add the class bits only to a seat some class may take (0 stays closed)");
    r.expect(policy.code.contains("kFallbackRide[]=L\"vehicle_striker_rear\""),
             "seat_class.h: the bench pose is vehicle_striker_rear (the one riding state all four CAS have)");

    // The seat build hook: the stock build first, then the appended seat, through Widen, behind On().
    let build = allclass.body_re(re!(r"void __fastcall SeatBuild\("));
    let stock = find(build, "(image+kSeatBuild)(vehicle,entry)");
    let widen = find(build, "seatclass::Widen(");
    let put = find(build, "Put<std::uint32_t>(seat,kSeatClassMask,wide)");
    r.expect(0 <= stock && stock < widen && widen < put, "allclass.cpp SeatBuild: the stock build, then seatclass::Widen, then the write (in that order)");
    r.expect(build.contains("count!=before+1") && build.contains("(count-1)*kSeatStride"), "allclass.cpp SeatBuild: only the seat this build appended is widened");
    r.expect(build.contains("!On()"), "allclass.cpp SeatBuild: AllClassesRide=0 must leave the stock mask");
    r.expect(re!(r"Put<[^>]*>\([^;]*kSeatClassMask").find_iter(&allclass.code).count() == 1, "allclass.cpp: the class mask is written in SeatBuild alone");
    r.expect(allclass.code.contains("bool On() noexcept { return Cfg().enabled && Cfg().allClassesRide; }"), "allclass.cpp: On() is the plugin and the option");
    let ride = allclass.body_re(re!(r"bool __fastcall RideState\("));
    r.expect(["if(stock(cas,casPlayer,name,flag))return true;", "seatclass::kFallbackRide", "!name || !On()"].iter().all(|w| ride.contains(w)),
             "allclass.cpp RideState: the seat's own state first, the bench pose only after a refusal, with the option");
    let install = allclass.body_re(re!(r"bool InstallAllClassesRide\(\) noexcept"));
    for (site, target) in [("kSeatBuildCall", "kSeatBuild"), ("kRideStateCall", "kSetCasState")] {
        r.expect(install.contains(&format!("RedirectCall(image+{site},image+{target},")), format!("allclass.cpp: {site} is redirected only while it still calls {target}"));
    }
    r.expect(install.contains("build &&") && install.contains("pose &&"), "allclass.cpp: each hook only behind its signatures");

    // Nobody else writes a seat's class mask (+0x30) but the Proteus rework's save / close / restore; no seat test asks
    // for one class.
    for rel in r.list("src", SOURCES, true)? {
        let text = r.expanded_code(&rel)?;
        if !["allclass.cpp", "proteus.cpp"].contains(&base(&rel)) {
            for m in re!(r"Put<[^>]*>\(\s*(?:seat|SeatAt\([^)]*\)|s)\s*,\s*(?:0x30|kSeatClassMask|kSeatClass)\b").find_iter(&text) {
                r.expect(false, format!("{rel}: writes a seat class mask ({}): only allclass.cpp / proteus.cpp may", m.as_str()));
            }
        }
        r.expect(!re!(r"(?:0x31C|kHumanMask|kHumanClass|kHumanRideMask)\)\s*==\s*(?:1|2|4|8)\b").is_match(&text),
                 format!("{rel}: tests a class by a fixed mask: the seat test is the stock one"));
    }
    let proteus = r.src("src/proteus.cpp")?;
    let seats = proteus.body_re(re!(r"void Seats\(Unit& u,unsigned char\* v,bool two,bool kick\) noexcept"));
    r.expect(seats.contains("u.seatMask[s]=At<std::int32_t>(SeatAt(v,s),kSeatClassMask);") && seats.contains("Put<std::int32_t>(SeatAt(v,s),kSeatClassMask,0);"),
             "proteus.cpp Seats: closing saves the (widened) mask and writes 0");
    let opens = proteus.body_re(re!(r"void OpenSeats\(Unit& u,unsigned char\* v\) noexcept"));
    r.expect(opens.contains("Put<std::int32_t>(SeatAt(v,s),kSeatClassMask,u.seatMask[s]);"), "proteus.cpp OpenSeats: the saved mask is put back");

    // The plugin's seat tests are the stock one.
    for (rel, test) in [
        ("src/npcai.cpp", "At<std::uint32_t>(h,kHumanMask)&At<std::uint32_t>(seat,kSeatClass)&At<std::uint32_t>(seat,kSeatEnable)"),
        ("src/seatswitch.cpp", "At<std::uint32_t>(human,kHumanClass)&At<std::uint32_t>(seat,kSeatClassOn)&At<std::uint32_t>(seat,kSeatClassMask)"),
        ("src/crew.cpp", "mask & At<std::uint32_t>(seat,0x30) & At<std::uint32_t>(seat,0x34)"),
        ("src/heli.cpp", "mask&At<std::uint32_t>(seat,kSeatClassMask)&At<std::uint32_t>(seat,kSeatMask)"),
    ] {
        r.expect(r.src(rel)?.code.contains(test), format!("{rel}: its seat test is no longer the stock triple test (human +0x31C & seat +0x30 & +0x34)"));
    }
    for (rel, name) in [("src/npcai.cpp", "kHumanMask=0x31C"), ("src/seatswitch.cpp", "kHumanClass=0x31C"), ("src/heli.cpp", "kHumanRideMask=0x31C")] {
        r.expect(r.src(rel)?.code.contains(name), format!("{rel}: {name}"));
    }
    r.expect(r.src("src/crew.cpp")?.code.contains("At<std::uint32_t>(human,0x31C)"), "src/crew.cpp PlayerBoardingEntrance: the human mask is +0x31C");

    // Installed at load, the option wired.
    let plugin = Src::from_code(r.expanded_code("src/plugin.cpp")?).code;
    r.expect(installs(&r.text("src/module_table.h")?)?.matches("Id::kAllClassesRide,&Install<&InstallAllClassesRide>}").count() == 1,
             "module_table.h kInstalls: InstallAllClassesRide is not installed at load (once)");
    r.expect(plugin.contains("n.allClassesRide=ReadBool(L\"AllClassesRide\",n.allClassesRide);"), "plugin.cpp: AllClassesRide is not read");
    r.expect(plugin.contains("allClassesRide=%d"), "plugin.cpp: AllClassesRide is not logged");
    r.expect(r.expanded("src/config.h")?.contains("bool allClassesRide=true;"), "config.h: allClassesRide must default on");
    let ini = r.text("EDF6VehicleCrew.ini")?;
    let comment = re!(r"(?m)((?:^;.*\n)+)AllClassesRide=1\s*$").captures(&ini).map(|c| c.get(1).unwrap().as_str());
    r.expect(comment.is_some(), "EDF6VehicleCrew.ini: AllClassesRide=1 with its comment above it");
    r.expect(comment.is_none_or(|c| ["职业", "联机", "普罗透斯"].iter().all(|w| c.contains(w))),
             "EDF6VehicleCrew.ini: the AllClassesRide comment tells the classes, the Proteus seats and online");
    r.expect(r.text("docs/manual/vehicle-systems.md")?.contains("AllClassesRide"), "docs/manual/vehicle-systems.md: AllClassesRide is not documented");
    r.expect(r.exists("docs/re/all-classes-ride-re.md")?, "docs/re/all-classes-ride-re.md is missing");
    Ok(())
}
