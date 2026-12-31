// The radar's dots of one colour (EDF.dll 0x82A890) as one instanced draw.
// Stock draws a textured quad and a height line per dot, each with its own
// constants, buffer map and draw call. The float arithmetic below keeps the
// stock order of operations, so the numbers handed to the GPU are the same bits.
#pragma once
#include <cstdint>
#include <xmmintrin.h>

namespace crew::radar {
struct alignas(16) Instance {
    float row[3][4];     // the quad's world matrix, transposed as the stock shader reads it
    float foot;          // the line's lower end; its upper end and x are row[1][3] and row[0][3]
    float half;          // half the quad's side, negative beyond the radar's range
    float width,height;  // the viewport; a negative height: lines are quads (MultisampleEnable), else aliased
};
static_assert(sizeof(Instance)==64);

struct Trig { float (*atan2)(float,float); float (*sin)(float); float (*cos)(float); };
struct Frame {
    const float* pose;     // 16 floats, row vectors
    const float* centre;   // 4 floats
    float scale;           // hud+0x8B0
    float size;            // hud+0x8B4
    float width,height;    // Instance's
};
constexpr float kRange=200.0f,kMostHeight=80.0f;

inline __m128 Row(__m128 v,const __m128 (&m)[4]) noexcept {
    __m128 r=_mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(v,v,0x00),m[0]),_mm_mul_ps(_mm_shuffle_ps(v,v,0x55),m[1]));
    r=_mm_add_ps(r,_mm_mul_ps(_mm_shuffle_ps(v,v,0xAA),m[2]));
    return _mm_add_ps(r,_mm_mul_ps(_mm_shuffle_ps(v,v,0xFF),m[3]));
}
// positions: count points of 16 bytes. out may be write-combined memory: written once, in order.
void Build(const Frame& frame,const Trig& trig,const float* positions,std::uint32_t count,Instance* out) noexcept;
}  // namespace crew::radar
