// Shared by the DXBC generator and the source-compiled GPU simulation.
// Construct the macro strings once per build or per source-test device.
#pragma once
#include "gpufx_gpusim.h"
#include <d3dcompiler.h>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace crew::gpufx {
constexpr int kSimGroup=256;
struct ComputeDefines {
    std::vector<std::string> values;
    std::vector<D3D_SHADER_MACRO> macros;
    ComputeDefines(const ComputeDefines&)=delete;
    ComputeDefines& operator=(const ComputeDefines&)=delete;
    ComputeDefines() {
        const std::pair<const char*,float> tune[]={{"NEAR0",disturb::kNearFall0},{"NEAR1",disturb::kNearFall1},
            {"WAKELEN",disturb::kWakeLength},{"WAKESHARE",disturb::kWakeShare},{"VFROM",disturb::kVortexFrom},
            {"VFULL",disturb::kVortexFull},{"VMOST",disturb::kVortexMost},{"SHELL",disturb::kBlastShell},
            {"MOSTAIR",disturb::kMostAir},{"STIRMOST",kStirMost},{"STIRSPEED",kStirSpeed},{"COUPLE",kCouple}};
        for(const auto& t:tune) {
            char b[48];
            std::snprintf(b,sizeof b,"%.9g",static_cast<double>(t.second));
            std::string s(b);
            if(s.find_first_of(".eE")==std::string::npos)s+=".0";
            values.push_back(s);
        }
        // No more insertions into values after capturing c_str pointers.
        values.push_back(std::to_string(kSimGroup));
        values.push_back(std::to_string(kMostDisturbers));
        std::size_t i=0;
        for(const auto& t:tune)macros.push_back({t.first,values[i++].c_str()});
        macros.push_back({"SIMGROUP",values[i++].c_str()});
        macros.push_back({"MOSTDISTURBERS",values[i].c_str()});
        macros.push_back({nullptr,nullptr});
    }
};
} // namespace crew::gpufx
