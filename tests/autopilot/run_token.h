#pragma once

#include <set>
#include <string>
#include <string_view>

namespace autopilot {
constexpr bool ThisRun(std::string_view env, std::string_view file) noexcept {
    return env.size()==32 && env==file && env.find_first_not_of("0123456789abcdefABCDEF")==env.npos;
}

// Each command or key state carries its own first word. An empty payload releases the keys.
constexpr const char* Payload(std::string_view line,std::string_view token) noexcept {
    const auto end=line.find_first_of(" \t");
    if(!ThisRun(token,line.substr(0,end)))return nullptr;
    const auto begin=line.find_first_not_of(" \t",end);
    return line.data()+(begin==line.npos ? line.size() : begin);
}

// A stale keys file can be polled thousands of times. Do not print the credentials.
struct RejectedLines {
    std::set<std::string,std::less<>> seen;
    bool First(std::string_view line) {
        if(seen.find(line)!=seen.end())return false;
        return seen.emplace(line).second;
    }
};
}  // namespace autopilot
