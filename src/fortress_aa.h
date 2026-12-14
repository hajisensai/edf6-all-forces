#pragma once
#include "plugin_net_logic.h"

namespace crew {
bool InstallFortressAA() noexcept;
void ResetFortressAA() noexcept;
void TickFortressAA() noexcept;
plugin_net::Channel FortressAAChannel() noexcept;
}
