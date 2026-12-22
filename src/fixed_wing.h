#pragma once
#include <cmath>
namespace crew::fixedwing {
// The command at the last solver boundary. Both AI and player flight already
// integrate lift, gravity, drag and thrust. Bring back only the solver's extra
// motion (contact, recoil, explosions), once, including its actual spin.
struct Solver {
    const void* body=nullptr;
    float sent[3]{},spin[3]{};
    float kilograms=0,clean=0;
    float Load(float nominal) const noexcept {
        return std::fmax(1.0f,kilograms>0 && clean>0 ? kilograms/clean : nominal);
    }
    bool valid=false;
    unsigned long long frame=0;
    void Feedback(const void* current,const float* solved,const float* rotation,float fall,float* velocity,float* rate) noexcept {
        if(valid && current==body) {
            for(int i=0;i<3;++i) {
                const float dv=solved[i]-sent[i]+(i==1 ? fall : 0.0f);
                const float dw=rotation[i]-spin[i];
                if(std::isfinite(dv))velocity[i]+=dv;
                if(std::isfinite(dw))rate[i]+=dw;
            }
        }
        body=current;valid=true;
        for(int i=0;i<3;++i){sent[i]=velocity[i];spin[i]=rate[i];}
    }
};
bool Wing(const unsigned char* v) noexcept;
bool Ready() noexcept;
void Install() noexcept;
void Couple(Solver& state,const unsigned char* v,void* body,float burden,bool flying,
            const float* solved,const float* spin,float* velocity,float* rate) noexcept;
}  // namespace crew::fixedwing
