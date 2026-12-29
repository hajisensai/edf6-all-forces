#pragma once
// Local acoustic enclosure. A new seat or a pause disarms the edge
// until release, even if the key was already down at the handoff.
namespace crew::wind {
struct Canopy {
    bool open=false,held=true;
    template<class Allow> bool Update(bool down,Allow allow) noexcept {
        const bool edge=down && !held;
        held=down;
        if(!edge || !allow())return false;
        open=!open;
        return true;
    }
};

// A background keyboard is not a reason to override a player's binding.
// Only this explicitly armed range pilot can use a transient test key.
constexpr int kCanopyProbeKey=0xDB;
constexpr int CanopyKey(int binding,bool armed,bool offline,bool pilot,bool cockpit) noexcept {
    return armed && offline && pilot && cockpit ? kCanopyProbeKey : binding;
}
} // namespace crew::wind
