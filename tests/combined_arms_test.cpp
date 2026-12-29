// Offline unit tests for src/combined_arms_logic.h (pre-deploy minimap layout & hit-testing,
// multiplayer roster & wire protocol 'AFCA', airfield / FARP rearm rules, CSAR rescue helicopter,
// and Forward FARP shuttle transfer).
#include "combined_arms_logic.h"
#include "steel_tide_support.h"
#include "fleet_escort.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace crew::combined_arms;

static void CheckImpl(bool cond, const char* file, int line, const char* expr) {
    if (!cond) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
        std::exit(1);
    }
}
#define CHECK(cond) CheckImpl((cond), __FILE__, __LINE__, #cond)

namespace {

void TestGeometryAndDeployPoints() {
    // Rear airfield & FARP are well separated on the plain.
    CHECK(InAirfield(kRunwayCenterX, kRunwayCenterZ));
    CHECK(InAirfield(kCsarPadX, kCsarPadZ));
    CHECK(!InFarp(kRunwayCenterX, kRunwayCenterZ));

    CHECK(InFarp(kFarpCenterX, kFarpCenterZ));
    CHECK(!InAirfield(kFarpCenterX, kFarpCenterZ));

    // Air roles deploy inside Rear Airfield apron; ground & heli roles deploy near Forward Staging / FARP.
    for (int i = 0; i < static_cast<int>(Role::count); ++i) {
        const Role r = static_cast<Role>(i);
        const SpawnPoint sp = DeployPoint(r, 0);
        if (IsAirRole(r)) {
            CHECK(InAirfield(sp.x, sp.z));
        } else {
            CHECK(!InAirfield(sp.x, sp.z));
        }
    }
    const SpawnPoint heli0 = DeployPoint(Role::heli, 0);
    CHECK(InFarp(heli0.x, heli0.z));

    // Different slots for same role do not overlap.
    const SpawnPoint f0 = DeployPoint(Role::fighter, 0);
    const SpawnPoint f1 = DeployPoint(Role::fighter, 1);
    CHECK(Dist2D(f0.x, f0.z, f1.x, f1.z) >= 5.0f);
}

void TestForwardAirfield() {
    const auto rear = DeployPoint(Role::fighter, 0, true, true);
    CHECK(InAirfield(rear.x, rear.z, true, true));
    CHECK(!InAirfield(rear.x, rear.z, true, false));
    CHECK(!InAirfield(kStripX, kForwardZ, true, true));
    CHECK(InRefuelStrip(kStripX, kForwardZ, true));
    CHECK(!InRefuelStrip(kStripX, kForwardZ, false));
    CHECK(Guide(320, 0, 100, 38, true, true).lowFuel);
    CHECK(!Guide(320, 0, 100, 39, true, true).lowFuel);
    CHECK(Guide(320, 0, 100, -1, true, true).shortStrip);
    CHECK(!Guide(320, -8500, 100, -1, true, true).shortStrip);
    CHECK(kStripLength == 1600.0f && kStripWidth == 104.0f);
    CHECK(InAirfield(kStripX, kStripZ, true));
    CHECK(InAirfield(kFieldPadX, kFieldPadZ, true));
    CHECK(!InAirfield(kRunwayCenterX, kRunwayCenterZ, true));
    CHECK(!InAirfield(110.0f, kStripZ, true));
    const auto layout = ComputeLayout(1920.0f, 1080.0f, 1.0f, true);
    for (int i = 0; i < static_cast<int>(Role::count); ++i) {
        const Role r = static_cast<Role>(i);
        CHECK(InRect(layout.map, layout.pinX[i], layout.pinY[i]));
        for (int j = 0; j < kMaxMembers; ++j) {
            const auto sp = DeployPoint(r, j, true);
            CHECK(InAirfield(sp.x, sp.z, true) == IsAirRole(r));
        }
    }
    CsarState rescue{};
    CHECK(!RequestCsar(rescue, kFieldPadX, kFieldHeight, kFieldPadZ, "pilot", true));
    rescue.phase = CsarPhase::returning;
    StepCsar(rescue, true, kCsarPadX, kCsarPadZ, true, true, .5f, true);
    CHECK(rescue.phase == CsarPhase::returning);
    StepCsar(rescue, true, kFieldPadX, kFieldPadZ, true, true, .5f, true);
    CHECK(rescue.phase == CsarPhase::arrived);
    RearmState jet{};
    CHECK(StepRearm(jet, kStripX, kStripZ, false, true, 2, true, .5f, true) == RearmStatus::working);
    CHECK(StepRearm(jet, kStripX, kStripZ, false, false, 2, true, .5f, true) == RearmStatus::idle);
}

// Every state of the room: which of them the panel can deploy in, and on whose word.
void TestDeployLink() {
    CHECK(LinkOf(false, false, false, false) == DeployLink::solo);     // offline
    CHECK(LinkOf(true, false, true, false) == DeployLink::solo);       // hosting an empty online room: no peer, so not Ready
    CHECK(LinkOf(true, false, false, false) == DeployLink::waiting);   // the room's handshake still running
    CHECK(LinkOf(true, true, false, false) == DeployLink::online);
    CHECK(LinkOf(true, false, false, true) == DeployLink::solo);       // the room shut for the rest of the mission
    CHECK(DeployNow(DeployLink::solo, false, true, false, false, false));
    CHECK(!DeployNow(DeployLink::solo, false, false, true, true, true));
    CHECK(!DeployNow(DeployLink::waiting, true, true, true, true, true));
    CHECK(DeployNow(DeployLink::online, true, false, true, false, false));   // the host's order
    CHECK(DeployNow(DeployLink::online, true, true, false, true, false));
    CHECK(!DeployNow(DeployLink::online, true, true, false, false, false));
    CHECK(DeployNow(DeployLink::online, false, false, false, false, true));
    CHECK(!DeployNow(DeployLink::online, false, true, true, true, false));
}

void TestMinimapLayout() {
    DeployPointer p{};
    const auto field=ComputeLayout(3840.f,2160.f,2.f,true);
    const auto move=[&](bool front,float dx,float dy,bool left){return p.Move(field,true,3840,2160,front,dx,dy,left);};
    // Held since before the panel: neither its press nor its release is a click.
    CHECK(move(true,0,0,true)==-1);
    CHECK(InRect(field.readyBtn,p.x,p.y));
    CHECK(move(true,0,0,false)==-1);
    for(int i=0;i<6;++i) {
        CHECK(move(true,(field.pinX[i]-p.x)/2,(field.pinY[i]-p.y)/2,true)==-1);
        CHECK(p.hot==i && p.pressed==i);
        CHECK(move(true,0,0,true)==-1);
        CHECK(move(true,0,0,false)==i);
        CHECK(p.pressed==-1);
        CHECK(move(true,0,0,false)==-1);
    }
    // Pressed on a pin, let go off it: nothing; pressed off it, let go on it: nothing.
    CHECK(move(true,0,0,true)==-1);
    CHECK(move(true,-60,0,false)==-1);
    CHECK(move(true,0,0,true)==-1);
    CHECK(move(true,60,0,false)==-1);
    // The window lost while pressed: the press is gone.
    CHECK(move(true,0,0,true)==-1);
    CHECK(move(false,0,0,true)==-1);
    CHECK(move(true,0,0,true)==-1);
    CHECK(move(true,0,0,false)==-1);
    CHECK(move(true,5000,-5000,false)==-1);
    CHECK(p.x==3839.f && p.y==0.f);
    const MinimapLayout L = ComputeLayout(1920.0f, 1080.0f, 1.0f);
    for (int i = 0; i < static_cast<int>(Role::count); ++i) {
        // Clicking each side role card hits that exact role.
        const float cx = (L.roleBtn[i].x0 + L.roleBtn[i].x1) * 0.5f;
        const float cy = (L.roleBtn[i].y0 + L.roleBtn[i].y1) * 0.5f;
        CHECK(HitRole(L, cx, cy) == i);
        // Clicking each minimap pin hits a valid role (pin itself or close neighbor).
        const int pinHit = HitRole(L, L.pinX[i], L.pinY[i]);
        CHECK(pinHit >= 0 && pinHit < static_cast<int>(Role::count));
    }
    CHECK(HitRole(L, 0.0f, 0.0f) == -1);
    // Every target at least 40 px high at 1080p, none over another; a pin is hit on exactly its drawn box.
    const auto high = [](const Rect& r) { return r.y1 - r.y0 >= 40.0f; };
    CHECK(high(L.readyBtn) && high(L.forceBtn) && L.forceBtn.y0 > L.roleBtn[5].y1 && L.forceBtn.y1 < L.readyBtn.y0);
    for (int i = 0; i < 6; ++i) {
        const auto pin = PinRect(L, i);
        CHECK(high(L.roleBtn[i]) && high(pin));
        CHECK(HitRole(L, pin.x0 + 1.0f, pin.y0 + 1.0f) == i && HitRole(L, pin.x1 - 1.0f, pin.y1 - 1.0f) == i);
        CHECK(HitRole(L, L.pinX[i], pin.y0 - 1.0f) == -1);
    }
    // The force button is a target of the host's only.
    CHECK(HitTarget(L, true, L.forceBtn.x0 + 5.0f, L.forceBtn.y0 + 5.0f) == kTargetForce);
    CHECK(HitTarget(L, false, L.forceBtn.x0 + 5.0f, L.forceBtn.y0 + 5.0f) == -1);
    // The pad's focus: down the column as drawn, stopping at its ends, never on a button that is not there.
    CHECK(StepFocus(0, -1, true) == 0 && StepFocus(0, 1, true) == 1);
    CHECK(StepFocus(5, 1, true) == kTargetForce && StepFocus(kTargetForce, 1, true) == kTargetReady);
    CHECK(StepFocus(5, 1, false) == kTargetReady && StepFocus(kTargetReady, -1, false) == 5);
    CHECK(StepFocus(kTargetReady, -1, true) == kTargetForce && StepFocus(kTargetForce, -1, true) == 5);
    CHECK(StepFocus(kTargetReady, 1, true) == kTargetReady && StepFocus(kTargetForce, 0, false) == kTargetReady);
    CHECK(ShortcutKeys(true, false, false) && !ShortcutKeys(true, true, false) && !ShortcutKeys(true, false, true) && !ShortcutKeys(false, false, false));
    CHECK(InRect(L.readyBtn, (L.readyBtn.x0 + L.readyBtn.x1) * 0.5f, (L.readyBtn.y0 + L.readyBtn.y1) * 0.5f));
}

void TestRearmRules() {
    // Fixed-wing jet CANNOT rearm at Forward FARP; MUST land on Rear Airfield.
    RearmState jet{};
    CHECK(StepRearm(jet, kFarpCenterX, kFarpCenterZ, false, true, 0.0f, true, 2.0f) == RearmStatus::idle);
    CHECK(jet.progress == 0.0f);

    // Fixed-wing jet flying over Rear Airfield (not grounded) cannot rearm.
    CHECK(StepRearm(jet, kRunwayCenterX, kRunwayCenterZ, false, false, 120.0f, true, 2.0f) == RearmStatus::idle);
    // Rolling too fast on runway (> 10 m/s) cannot rearm yet.
    CHECK(StepRearm(jet, kRunwayCenterX, kRunwayCenterZ, false, true, 25.0f, true, 2.0f) == RearmStatus::idle);

    // Landed & slowed down on Rear Airfield runway -> completes in kAirfieldRearmSec (7s).
    for (int i = 0; i < 13; ++i) {
        CHECK(StepRearm(jet, kRunwayCenterX, kRunwayCenterZ, false, true, 2.0f, true, 0.5f) == RearmStatus::working);
    }
    CHECK(StepRearm(jet, kRunwayCenterX, kRunwayCenterZ, false, true, 2.0f, true, 0.6f) == RearmStatus::completed);
    CHECK(jet.cooldown > 0.0f);
    CHECK(StepRearm(jet, kRunwayCenterX, kRunwayCenterZ, false, true, 0.0f, true, 0.5f) == RearmStatus::cooldown);

    // Helicopter CAN rearm at Forward FARP in kFarpRearmSec (5s).
    RearmState heli{};
    for (int i = 0; i < 9; ++i) {
        CHECK(StepRearm(heli, kFarpCenterX, kFarpCenterZ, true, true, 1.0f, true, 0.5f) == RearmStatus::working);
        CHECK(heli.atFarp);
    }
    CHECK(StepRearm(heli, kFarpCenterX, kFarpCenterZ, true, true, 1.0f, true, 0.6f) == RearmStatus::completed);
}

void TestCsarStateMachine() {
    CsarState st{};
    // Already at Rear Airfield -> no rescue needed.
    CHECK(!RequestCsar(st, kRunwayCenterX, 10.0f, kRunwayCenterZ, "P1"));
    CHECK(st.phase == CsarPhase::idle);

    // Stranded on central plain -> rescue heli takes off.
    CHECK(RequestCsar(st, 50.0f, 10.0f, 200.0f, "P1"));
    CHECK(st.phase == CsarPhase::inbound);
    CHECK(!RequestCsar(st, 80.0f, 10.0f, 220.0f, "P2"));   // busy

    // Heli flies in and lands near pilot -> waiting for boarding.
    StepCsar(st, true, 60.0f, 180.0f, true, false, 0.5f);
    CHECK(st.phase == CsarPhase::waiting);

    // Pilot boards -> heli flies back to Rear Airfield pad.
    StepCsar(st, true, 60.0f, 180.0f, true, true, 0.5f);
    CHECK(st.phase == CsarPhase::returning);

    // Heli lands at Rear Airfield pad -> arrived; pilot exits -> idle.
    StepCsar(st, true, kCsarPadX, kCsarPadZ, true, true, 0.5f);
    CHECK(st.phase == CsarPhase::arrived);
    StepCsar(st, true, kCsarPadX, kCsarPadZ, true, false, 0.5f);
    CHECK(st.phase == CsarPhase::idle);

    // Between loss of one control block and binding the next, the host
    // reports the old helicopter gone. The replacement inherits no job.
    const CsarPhase phases[] = {CsarPhase::inbound, CsarPhase::waiting, CsarPhase::returning, CsarPhase::arrived};
    for (const auto phase : phases) {
        CHECK(RequestCsar(st, 50.f, 10.f, 200.f, "P1"));
        st.phase=phase;st.waitSec=3.f;
        StepCsar(st, false, 0.f, 0.f, false, false, .1f);
        CHECK(st.phase==CsarPhase::idle && !st.requesterPuid[0] && st.waitSec==0.f);
        CHECK(st.targetX==0.f && st.targetY==0.f && st.targetZ==0.f);
        StepCsar(st, true, 50.f, 200.f, true, true, .1f);
        CHECK(st.phase==CsarPhase::idle);
    }
}

void TestFarpTransferAndNoDownedRespawn() {
    FarpTransfer ft{};
    ft.active = true;
    // Downed player CANNOT transfer (strictly no auto-respawn).
    CHECK(!StepFarpTransfer(ft, false, true, kFarpCenterX, kFarpCenterZ, 1.0f));
    CHECK(!ft.active);

    // Alive player on foot inside FARP completes in 5s.
    ft.active = true;
    for (int i = 0; i < 9; ++i) {
        CHECK(!StepFarpTransfer(ft, true, true, kFarpCenterX, kFarpCenterZ, 0.5f));
        CHECK(ft.active);
    }
    CHECK(StepFarpTransfer(ft, true, true, kFarpCenterX, kFarpCenterZ, 0.6f));
    CHECK(!ft.active);
}

void TestWireProtocol() {
    unsigned char buf[1024]{};
    // Pick round-trip
    const std::size_t np = EncodePick(Role::gunshipGunner, true, buf, sizeof(buf));
    CHECK(np > 0 && OwnedPacket(buf, np));
    Role r = Role::ground;
    bool ready = false;
    CHECK(DecodePick(buf, np, &r, &ready));
    CHECK(r == Role::gunshipGunner && ready);

    // CSAR request round-trip
    const std::size_t nc = EncodeCsarRequest(123.5f, 12.0f, 456.25f, buf, sizeof(buf));
    CHECK(nc > 0 && OwnedPacket(buf, nc));
    float x = 0, y = 0, z = 0;
    CHECK(DecodeCsarRequest(buf, nc, &x, &y, &z));
    CHECK(std::fabs(x - 123.5f) < 1e-4f && std::fabs(z - 456.25f) < 1e-4f);

    // Roster state round-trip
    Roster src{};
    src.deployed = true;
    src.csarPhase = CsarPhase::inbound;
    src.csarTarget[0] = 10.0f; src.csarTarget[1] = 20.0f; src.csarTarget[2] = 30.0f;
    CHECK(UpsertMember(src, "PUID_HOST", Role::fighter, true));
    CHECK(UpsertMember(src, "PUID_GUEST", Role::ground, true));
    CHECK(AllReady(src));
    const std::size_t ns = EncodeState(src, buf, sizeof(buf));
    CHECK(ns > 0 && OwnedPacket(buf, ns));
    Roster dst{};
    CHECK(DecodeState(buf, ns, &dst));
    CHECK(dst.deployed == src.deployed && dst.csarPhase == src.csarPhase && dst.count == 2);
    CHECK(std::strcmp(dst.members[0].puid, "PUID_HOST") == 0 && dst.members[0].role == Role::fighter);
    CHECK(std::strcmp(dst.members[1].puid, "PUID_GUEST") == 0 && dst.members[1].role == Role::ground);
}

}  // namespace

int main() {
    using Timer = crew::combined_arms::SteelSupport;
    Timer schedule;
    unsigned calls = 0;
    auto fire = [&](Timer::Kind kind, float x, float z) {
        CHECK(x == (calls % 3 == 0 ? 0 : calls % 3 == 1 ? -940 : 940));
        CHECK(z == (calls < 3 ? 980 : calls < 6 ? 1250 : 1500));
        CHECK(kind == (calls < 3 ? Timer::Kind::katyusha : calls < 6 ? Timer::Kind::creeping : Timer::Kind::cluster));
        crew::barrage::Setup setup;
        setup.steel = true;
        setup.target[0] = x;
        setup.target[2] = z;
        crew::barrage::Round rounds[crew::barrage::kMaxRounds];
        const auto flat = [](float, float, float) { return 0.f; };
        const int n = crew::barrage::Plan(kind, setup, flat, rounds, crew::barrage::kMaxRounds);
        CHECK(n == (calls < 3 ? 96 : calls < 6 ? 144 : 208));
        int split = 0;
        for (int j=0; j<n; ++j) {
            CHECK(rounds[j].launch >= 0);
            CHECK(rounds[j].blast == (calls < 3 ? 19.f : calls < 6 ? 22.f : 13.f));
            if (rounds[j].splitAt >= 0) ++split;
        }
        CHECK(split == (calls < 6 ? 0 : 16));
        ++calls;
        return true;
    };
    for (unsigned t = 500; t < 250000; t += 17) schedule.Step(t, true, fire);
    CHECK(calls == 9);
    schedule = {};
    schedule.Step(0, true, fire);
    schedule.Step(96000, false, fire);
    schedule.Step(99000, true, [](auto, float, float) { return false; });
    schedule.Step(99499, true, fire);
    schedule.Step(105000, true, fire);
    CHECK(calls == 9 && schedule.next == 3);
    {
        namespace escort=crew::fleetescort;
        escort::enabled=true;
        for(int i=0;i<3;++i) {
            for(int j=0;j<18;++j) {
                const float side=j%2 ? -1.f : 1.f;
                const float x=side*(166+29*((j%9)/2)),z=(j<9 ? 164.f : -80.f)-47*((j%9)/2);
                const float p[3]={escort::centre(i)+x,0,escort::landing(i)+z};
                const auto slot=escort::Station(p,false);
                CHECK(slot.lane==i && slot.across==x && slot.along==z);
                float at[3]={0,10,0};
                CHECK(!escort::Goal(slot,at));
                escort::hulls[i]={200,100,1,0};
                CHECK(escort::Goal(slot,at) && at[0]==200+z && at[1]==10 && at[2]==100-x);
                escort::hulls[i]={};
            }
        }
        escort::enabled=false;
    }
    TestGeometryAndDeployPoints();
    TestForwardAirfield();
    TestDeployLink();
    TestMinimapLayout();
    TestRearmRules();
    TestCsarStateMachine();
    TestFarpTransferAndNoDownedRespawn();
    TestWireProtocol();
    std::printf("combined_arms_test OK\n");
    return 0;
}
