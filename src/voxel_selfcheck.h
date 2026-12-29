// Voxel buildings, tried piece by piece on the buildings that are there, before anybody hits one: what is met in a live game for the first
// time answers for itself, all of it in one launch, instead of one refusal ending all. The test plugin's probe asks for it
// (tests/autopilot/voxel_probe.cpp `self`, through voxel_runtime.h VoxelSelfCheck); in play it never runs. Implementation:
// voxel_selfcheck.cpp. Game thread, once a tick after the physics step.
//
// The product's own code over the yard's own seams, and no copy of either: a building worked out, met and drawn whole beside the
// stock's; holed; felled, one block of it let down on its roof; then all of it put back. Each question is a line of its own:
//   VXSELF name=<question> ok=1|0|- why=<what was seen>
// 0: not as it must be, or a fault. -: it could not be asked, what it needs had failed (`why` names that). None keeps the others from
// being asked. Last: VXSELF done rows=<n> failed=<n>.
#pragma once
#include "voxel_yard.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace crew::voxel {

class SelfCheck {
public:
    struct Subject { Placement at; };
    // `drawn`: voxel_render.h DrawnSince. The subjects: the first is the one that is taken over; near a player, nobody in it.
    SelfCheck(Port& port,Screen& screen,World& world,Post post,std::function<DrawSum()> drawn,std::vector<Subject> subjects);
    ~SelfCheck();                               // its bodies out of the world, the stock's in it, nothing of it drawn
    SelfCheck(const SelfCheck&)=delete;
    SelfCheck& operator=(const SelfCheck&)=delete;
    void Row(const char* name,bool ok,const std::string& why);         // one more, that whoever made this asked itself
    bool Tick(float seconds);                   // true: over
    void Shift(const float offset[3]) noexcept; // the room's origin moved
    std::size_t Failed() const noexcept { return failed_; }
private:
    enum class Answer { wait,yes,no,unasked };
    struct Step { std::string name;std::function<Answer(std::string*)> ask;double most=10; };     // s it may wait
    struct Slot;
    struct Kind;
    struct Block_;
    void Add(std::string name,double most,std::function<Answer(std::string*)> ask);
    std::shared_ptr<Slot> Ask(std::function<void(Slot&)> work);
    Answer Got(const std::shared_ptr<Slot>& slot,std::string* why) const;
    void Plan();
    void Show(bool block);
    Answer Drawn(bool block,std::string* why);
    void Say(const std::string& name,Answer answer,const std::string& why);
    void PutBack() noexcept;
    bool Back(std::string* why);
    // Straight down on the stock's and in at each side: what of it each line meets, and that it is that again.
    struct Line { float from[3]{},to[3]{};bool above=false,met=false;RayMet was; };
    Answer Aim(std::string* why);
    Answer AsBefore(std::string* why);
    Port& port_;
    Screen& screen_;
    World& world_;
    Post post_;
    std::function<DrawSum()> drawn_;
    std::vector<Subject> subjects_;
    std::vector<std::unique_ptr<Kind>> kinds_;  // one of each origin, the nearest kMostKinds; [0] is the first subject's
    std::vector<Step> steps_;
    std::size_t at_=0,rows_=0,failed_=0;
    double waited_=0;float seconds_=0;
    std::shared_ptr<Slot> slot_;                // the step's work
    VertexLayout inside_{};bool material_=false;
    std::unique_ptr<Collider> collider_;
    std::unique_ptr<Block_> block_;
    bool showing_=false;DrawSum sum_{};
    std::vector<Line> lines_;
    std::vector<StockBody> stock_;              // the first subject's own bodies, before
    std::uint64_t ticks_=0;                     // of this check
    std::uint64_t over_=0;                      // when the stock's stood alone again
};

}  // namespace crew::voxel
