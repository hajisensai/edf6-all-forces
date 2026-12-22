#pragma once
namespace crew::insects {
void Glimmer(const float* pos,const float* basis,float beat,float progress,bool frenzy) noexcept;
void Unfurl(const float* pos,const float* basis) noexcept;
bool Shed(unsigned char* owner,const float* pos,const float* right,const float* target,bool heavy,bool frenzy,float phase) noexcept;
bool FlameShot(unsigned char* weapon,unsigned muzzle,bool replay,const float* modifiers) noexcept;
void Tick() noexcept;
void Reset() noexcept;
}
