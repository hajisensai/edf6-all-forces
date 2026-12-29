// The origin shift probe (docs/re/streamworld-re.md §9.1, step 0): run only when the autopilot asks for it
// (`probe swshift mode=ABC d=2000 n=6`, through the export EDF6VehicleCrew_StreamWorldShiftV1), in the test range,
// alone. It places a parked tank, then shifts both Havok worlds (shiftWorld, write interface slot 76) and the game
// side with them back and forth, and logs one SWSHIFT line a sample (tests/autopilot/streamworld_shift_analyze.py).
#pragma once
#include <cstdint>

namespace crew {
namespace streamworld {struct OriginEpoch;struct FlightBounds;namespace limits {struct Bodies;}}
// Raw pointers are used only inside a single game-thread call. The
// offline probe retains a WeakRef for the next tick's identity check.
struct ShiftRound {
    const unsigned char* object=nullptr;
    int age=-1,life=0,team=-1;
    double damage=0.,speed=0.,x=0.,z=0.;
    unsigned mode=0;
    double sweep=0.;
};
// The caller must have checked its retained control block this tick.
bool StreamWorldReadFlying(const unsigned char* object,ShiftRound& out) noexcept;
// Read on the game thread only, just before the host announces a shift.
bool StreamWorldFlightBounds(const streamworld::OriginEpoch& now,double half,streamworld::FlightBounds& out,
                            ShiftRound* witness=nullptr) noexcept;
// Game thread (TP::kAfterHudPublish, outside both physics steps): one atomic load while no request is queued.
void StreamWorldShiftTick() noexcept;
// The mission's end: a run in progress is dropped (logged); a queued request stays for the next mission.
void ResetStreamWorldShift() noexcept;

// The runtime shift's game side (streamworld.cpp ShiftOrigin; the same code the probe measures).
// Whether this EDF.dll's shift is what this was written for and world 0 is there.
bool StreamWorldShiftReady() noexcept;
// Scripts request named RMPA points as a fresh pose. In a shifted mission
// convert that pose only, never the shared RMPA or an existing actor.
bool InstallStreamWorldMissionPoints() noexcept;
bool StreamWorldMissionPointsReady() noexcept;
// Only for a verified script-owned creation pose on the standalone geographic range.
void StreamWorldSeatCreation(float* pose,unsigned kind,std::uint64_t cellOrigin) noexcept;
// Original FMEX instances only. Called with the stream's lock, including
// the callbacks from the loader/destructor. The map owns their lifetime.
void StreamWorldTrackPlaced(unsigned char* fmex,bool attached) noexcept;
void StreamWorldClearPlaced() noexcept;
struct ShiftDone {
    double us=0;
    unsigned objects=0,rounds=0,kept=0,out=0,boxes=0;
    unsigned otherOut=0,measured=0,lost=0;
    double nativeError=0.,projectedError=0.,flightError=0.;
    unsigned flightChecked=0,flightOutside=0;
    ShiftRound watched;
    double watchedError=0.,historyError=0.,spanError=0.;
    unsigned historyModes[4]{},historyMoved=0,repeated=0;
    unsigned detached=0,detachedMoved=0,shared=0;
    bool observeJourney=false;
    bool observeMotions=false;    // offline probe only, never used to accept or refuse a shift
};   // out: bodies outside the box after it (0 is right); boxes: swshift::ShiftWorldBox
// Everything of the game moved by `off` (m) at once: both physics worlds (their box written back round the new origin; a fixed
// body that would leave it stays where it was), the GameObjects, the cameras, the rounds in flight, and every module's own
// positions (origin_shift.h). Not the move area (it is the box's: the same round every origin), nor what streamworld.cpp draws
// (its blocks' chunks). Game thread, outside the
// physics steps. False: nothing was moved.
// All streamed missions publish the absolute destination for RMPA lookups.
// Only a native core needs the source for restoration of fixed shapes.
bool StreamWorldMoveLocal(const float* off,ShiftDone* done,const streamworld::OriginEpoch& destination,
                          const streamworld::OriginEpoch* nativeFrom=nullptr) noexcept;
// Every GameObject's local position, handed to `see`; how many.
unsigned StreamWorldEachObject(void* ctx,void(*see)(void*,const float*),bool* complete=nullptr) noexcept;
// Before publishing an outermost move, read both native rosters and
// their current generation, centre plus residual and expanded bounds.
bool StreamWorldBodyBounds(const streamworld::OriginEpoch& now,streamworld::limits::Bodies& out) noexcept;
// Where a car's hull stands in world 0 (its body's origin, local) and which way it points (radians about up): the probes'. False: unread.
bool StreamWorldCarPose(unsigned char* car,double* local,float* yaw) noexcept;
}  // namespace crew
