#pragma once

namespace crew::idleslot {
struct Work {
    unsigned (*begin)() noexcept;
    // One bounded computation only: no queries, worker dispatch, logging or waits.
    void (*item)(unsigned) noexcept;
};
bool Install() noexcept;
bool Installed() noexcept;
bool Set(const Work& work) noexcept;
void Open() noexcept;
void Close() noexcept;
void Reset() noexcept;
}
