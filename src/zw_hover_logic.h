// V9 VZ-9 Avrocar's saucer flight (zw_hover.cpp; docs/newclass-re/vehicler-v4v9-plan.md): the pure part, no game
// (tests/zw_v4v9_test.cpp).
//
// The V9 is a Vehicle506_Helicopter hull (pylib/zw_vehicles.py FLYING keeps its flight block), so it flies by the stock
// slot 57 0x6519A0 (docs/aircraft-re.md 2). The saucer feel is made from the fields that function reads every frame and
// heli.cpp never writes (it owns the speed / blend / yaw / rotor rates of a player's heli, and lifts +0x1610 for the step
// only by the stores' weight, from the value it finds):
//  - +0x1640 max tilt (looks only: the velocity is written directly): a saucer flies level, kTilt;
//  - +0x1618 vertical damping (vy' = lerp(1, d, t) vy + rotor L at hover): lower settles a hover sooner, kVertDamp;
//  - +0x1610 lift per rotor L and +0x161C mass M scaled together by kLiftScale: the hover rotor g M / (60 L) unchanged, the
//    top climb (L - g M / 60) / (1 - d) up: with kVertDamp it is kLiftScale x 0.05 / (1 - kVertDamp) of the stock (~1.25x);
//  - +0x163C the rotor-up multiplier on the ground: a faster lift-off, kGroundRise;
//  - +0x1BCC / +0x1BD0 the rotor's up / down rates: at least kRotorRate (heli.cpp keeps the larger of its own and these),
//    a quicker answer to climb / descend.
// Deterministic by the hull's kind and its own values, written once a hull on every machine that has it: no message.
#pragma once

namespace crew::zwhover {
inline constexpr float kTilt=0.0523599f;      // 3 degrees, rad
inline constexpr float kVertDamp=0.9f;        // stock 0.95
inline constexpr float kLiftScale=2.5f;
inline constexpr float kGroundRise=3.0f;      // stock 1.0
inline constexpr float kRotorRate=0.004f;     // stock up 0.001 / down 0.0007 a frame

struct Flight {
    float tilt=0.0f;       // +0x1640
    float vertDamp=0.0f;   // +0x1618
    float lift=0.0f;       // +0x1610
    float mass=0.0f;       // +0x161C
    float ground=0.0f;     // +0x163C
    float rotorUp=0.0f;    // +0x1BCC
    float rotorDown=0.0f;  // +0x1BD0
};

constexpr float Larger(float a,float b) noexcept { return a>b ? a : b; }
constexpr bool Sane(const Flight& f) noexcept {
    return f.lift>0.0f && f.lift<100.0f && f.mass>0.0f && f.mass<100.0f && f.vertDamp>0.0f && f.vertDamp<=1.0f &&
           f.rotorUp>=0.0f && f.rotorUp<1.0f && f.rotorDown>=0.0f && f.rotorDown<1.0f;
}
// The saucer's values from the hull's own. Its hover rotor (mass / lift) is kept, the rest set as above.
constexpr Flight Saucer(const Flight& own) noexcept {
    Flight f=own;
    f.tilt=kTilt;
    f.vertDamp=kVertDamp<own.vertDamp ? kVertDamp : own.vertDamp;
    f.lift=own.lift*kLiftScale;
    f.mass=own.mass*kLiftScale;
    f.ground=Larger(own.ground,kGroundRise);
    f.rotorUp=Larger(own.rotorUp,kRotorRate);
    f.rotorDown=Larger(own.rotorDown,kRotorRate);
    return f;
}
// The top climb rate, m/frame x 60 (docs/aircraft-re.md: (L - g M / 60) / (1 - d), g 9.8 a second squared).
constexpr float TopClimb(const Flight& f) noexcept { return (f.lift-9.8f*f.mass/60.0f)/(1.0f-f.vertDamp); }
// The hover rotor speed g M / (60 L).
constexpr float HoverRotor(const Flight& f) noexcept { return 9.8f*f.mass/(60.0f*f.lift); }

// V5 Object 760's hovercraft skim (zw_hover.cpp): a Vehicle505_Tank hull, whose car step (CarBase, 0x6746B5) writes the
// chassis body's velocity with its own track grip: sideways it is all but gone each frame. A hovercraft keeps its slide:
// each frame of a player's driving, on the machine that runs the hull, the body's sideways velocity (along its horizontal
// right) is set back to the slide it carries, which keeps kSlideKeep of the last frame's and takes the rest from what the
// chassis made of it. So a turn drifts out and settles over ~1 / ((1 - kSlideKeep)(1 - grip)) frames; under kSkimLeast
// m/s nothing is touched (parking, creeping). Forward and vertical stay the chassis'.
inline constexpr float kSlideKeep=0.95f;
inline constexpr float kSkimLeast=2.0f;    // m/s
inline constexpr float kMostSlide=40.0f;   // m/s: a slide is never more than this (a wall hit, a blast)
struct Skim { float slide=0.0f; bool primed=false; };
// `lateral` the chassis' sideways velocity now (m/s), `speed` its horizontal speed (m/s). Returns the sideways velocity to set.
constexpr float SkimStep(Skim& s,float lateral,float speed) noexcept {
    if(!s.primed || speed<kSkimLeast){s.primed=true;s.slide=lateral;return lateral;}
    float slide=s.slide*kSlideKeep+lateral*(1.0f-kSlideKeep);
    if(slide>kMostSlide)slide=kMostSlide;
    if(slide<-kMostSlide)slide=-kMostSlide;
    s.slide=slide;
    return slide;
}
}  // namespace crew::zwhover
