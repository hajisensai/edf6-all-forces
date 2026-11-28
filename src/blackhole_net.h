// The black hole call's plugin_net.h channel (blackhole.cpp; the wire blackhole_net_protocol.h): BHOL, sent to every peer.
// support_net.cpp registers it.
#pragma once
#include "plugin_net_logic.h"

namespace crew {
plugin_net::Channel BlackholeNetChannel() noexcept;
}  // namespace crew
