// The arguments of an autopilot command "probe <name> <args>" handed to another plugin's export (swshift,
// streamworld, swobj): the text after the probe's name, whole or not at all. These buffers were 160 bytes and
// strncpy_s(_TRUNCATE) cut a 206-byte `probe swobj ... row=... shot=1 pack=...` mid-word (2026-12-14): the plugin
// refused the stub ("a token without '='") and the run had no SWOBJ row. Too long is now said and not forwarded.
// Pure (no Windows): tools/streamworld_objects_check.cpp feeds it the runner's command lines.
#pragma once
#include <cstddef>
#include <cstring>

namespace autopilot {
// The command file is read 1023 bytes at a time (autopilot.cpp PollCommand): one argument string fits whatever a
// command line can hold.
constexpr std::size_t kProbeArgsMax=1024;

// `text` is one command line "probe <name> <args...>"; the arguments (leading spaces skipped) into `out` (size `size`).
// False, `out` empty, when the line is not "probe <name>" or the arguments do not fit whole.
inline bool ProbeArgs(const char* text,const char* name,char* out,std::size_t size) noexcept {
    if(!size)return false;
    out[0]='\0';
    if(!text || !name)return false;
    const char* p=text;
    while(*p==' ')++p;
    if(std::strncmp(p,"probe",5) || (p[5]!=' ' && p[5]!='\0'))return false;
    p+=5;
    while(*p==' ')++p;
    const std::size_t n=std::strlen(name);
    if(std::strncmp(p,name,n) || (p[n]!=' ' && p[n]!='\0'))return false;
    p+=n;
    while(*p==' ')++p;
    const std::size_t len=std::strlen(p);
    if(len>=size)return false;
    std::memcpy(out,p,len+1);
    return true;
}
}  // namespace autopilot
