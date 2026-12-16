#pragma once
namespace crew::insects {
bool Shed(unsigned char* owner,const float* pos,const float* right,const float* velocity,bool heavy,float phase) noexcept;
void Tick() noexcept;
void Reset() noexcept;
}
