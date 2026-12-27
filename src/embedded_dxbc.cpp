#include "embedded_dxbc.h"
#include <cstring>

namespace crew::dxbc {
namespace {
struct Program {const char* unit;const char* entry;const char* profile;Code code;};
#include "dxbc_table.inc"
}

bool Get(const char* unit,const char* entry,const char* profile,Code& out) noexcept {
    out={};
    for(const auto& p:programs) {
        if(std::strcmp(entry,p.entry) || std::strcmp(profile,p.profile) || std::strcmp(unit,p.unit))continue;
        out=p.code;
        return true;
    }
    return false;
}
} // namespace crew::dxbc
