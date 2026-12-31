#include "radar_dots.h"
#include <cmath>
#include <cstring>

namespace crew::radar {
void Build(const Frame& f,const Trig& trig,const float* positions,std::uint32_t count,Instance* out) noexcept {
    const __m128 zero=_mm_setzero_ps(),one=_mm_set1_ps(1.0f);
    const __m128 p0=_mm_loadu_ps(f.pose),p1=_mm_loadu_ps(f.pose+4),p2=_mm_loadu_ps(f.pose+8),p3=_mm_loadu_ps(f.pose+12);
    const __m128 p2none=_mm_mul_ps(p2,zero),p3none=_mm_mul_ps(p3,zero),p3one=_mm_mul_ps(p3,one);
    const __m128 place[4]={_mm_setr_ps(1,0,0,0),_mm_setr_ps(0,1,0,0),_mm_setr_ps(0,0,1,0),_mm_setr_ps(150,150,0,1)};
    const __m128 up=Row(_mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(p0,zero),_mm_mul_ps(p1,zero)),_mm_mul_ps(p2,one)),p3none),place);
    const float half=f.size*5.0f;
    for(std::uint32_t i=0;i<count;++i,positions+=4) {
        // 0x82C690: seen from the centre, cut to the range circle, the height to the scale's ends.
        float x=(positions[0]-f.centre[0])*-1.0f,y=(positions[2]-f.centre[2])*-1.0f;
        float rise=(positions[1]-f.centre[1])*-1.0f*0.5f;
        const float length=std::sqrt(y*y+x*x);
        const bool beyond=length>kRange;
        if(beyond){x=x/length*kRange;y=y/length*kRange;}
        x*=f.scale;y*=f.scale;
        if(rise>kMostHeight)rise=kMostHeight;
        else if(-kMostHeight>rise)rise=-kMostHeight;
        // The quad points away from the centre.
        const float angle=x==0.0f && -y==0.0f ? 0.0f : trig.atan2(x,-y);
        const __m128 s=_mm_set1_ps(trig.sin(angle)),c=_mm_set1_ps(trig.cos(angle));
        __m128 a=_mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(s,p1),_mm_mul_ps(p0,c)),p2none),p3none);
        __m128 b=_mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_xor_ps(s,_mm_set1_ps(-0.0f)),p0),_mm_mul_ps(p1,c)),p2none),p3none);
        __m128 d=_mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(x),p0),_mm_mul_ps(_mm_set1_ps(y),p1)),p2none),p3one);
        a=Row(a,place);b=Row(b,place);d=Row(d,place);
        const float foot=_mm_cvtss_f32(_mm_shuffle_ps(d,d,0x55));
        // d.y += rise
        d=_mm_shuffle_ps(d,d,0xE1);
        d=_mm_move_ss(d,_mm_set_ss(foot+rise));
        d=_mm_shuffle_ps(d,d,0xE1);
        __m128 e=up;
        _MM_TRANSPOSE4_PS(a,b,e,d);
        _mm_store_ps(out->row[0],a);_mm_store_ps(out->row[1],b);_mm_store_ps(out->row[2],e);
        _mm_store_ps(&out->foot,_mm_setr_ps(foot,beyond?-half:half,f.width,f.height));
        ++out;
    }
}
}  // namespace crew::radar
