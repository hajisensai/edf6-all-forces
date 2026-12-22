// The look page's source picker (look_source.h) over the shared disc.
#pragma once
#include "disc.h"
#include "disc_source.h"
#include "look_source.h"

namespace crew::disc {
class LookSources final : public armory::look::Sources {
public:
    void Watch(disc_source::List* out) noexcept override { disc_source::Watch(out); }
    bool Share(unsigned serial,int app) noexcept override { return disc::Share(serial,app); }
    void Name(wchar_t (&out)[disc_source::kNameChars]) const noexcept override { disc_source::Name(out); }
};
}  // namespace crew::disc
