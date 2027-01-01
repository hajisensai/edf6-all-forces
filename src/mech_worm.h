#pragma once
#include <cstdint>
#include <cstddef>
namespace crew::worm {
enum Part : unsigned { Head,Disc,Jaw,Grinder,Plate,Drive,Broken,Core,Tail,Gate,Mini,Tooth,Link,Fin,Tip,Count };
struct Range { unsigned first,count; };
struct Header { unsigned magic,vertices,indices; Range range[Count]; };
struct Instance { float x[4],y[4],z[4],p[4]; Part part; };
struct Frame { unsigned count; Instance list[384]; };
void Tick(unsigned char* human,const float* pos,bool foot,bool alive) noexcept;
void Reset() noexcept;
void OnlineTick(unsigned char* human,const float* pos,bool foot,bool alive) noexcept;
void OnlineReset() noexcept;
bool IsPose(const void* data,std::size_t size) noexcept;
void Receive(const void* data,std::size_t size) noexcept;
void Shot(unsigned char* round) noexcept;
bool Active() noexcept;
void Snapshot(Frame& frame) noexcept;
int TransitPulse() noexcept;
// Game-thread query for the rider and, if mounted, the vehicle being moved.
bool Carries(const void* actor) noexcept;
void Drawn() noexcept;
}
