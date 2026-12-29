#pragma once
#include <cmath>
namespace crew::fixedwing {
// Rigid-body contact detected from the solver's linear impulse between two frames.
// Normal points OUTWARD away from the struck surface toward the aircraft.
struct Impulse {
    bool contact=false;
    float magnitude=0.0f;
    float closing=0.0f;
    float normal[3]{};
    float sent[3]{};
};

// Detects a rigid surface collision from a rotor/cruising craft's solver readback (without fixed-wing mass coupling).
// On contact, removes inward velocity and applies a clean outward separation instead of letting the craft slide smoothly.
inline Impulse DetectRotorImpact(const float* sentVel,const float* solved,float fall,bool nearGround,float* velocity) noexcept {
    Impulse imp{};
    float dv[3]{},solvedNoFall[3]{};
    for(int i=0;i<3;++i) {
        solvedNoFall[i]=solved[i]+(i==1 ? fall : 0.0f);
        dv[i]=solvedNoFall[i]-sentVel[i];
        if(!std::isfinite(dv[i]))return imp;
    }
    const float mag=std::sqrt(dv[0]*dv[0]+dv[1]*dv[1]+dv[2]*dv[2]);
    if(!(mag>=6.0f))return imp;
    const float n[3]={dv[0]/mag,dv[1]/mag,dv[2]/mag};
    const float closing=-(sentVel[0]*n[0]+sentVel[1]*n[1]+sentVel[2]*n[2]);
    if(!(closing>=4.5f))return imp;
    if(nearGround && n[1]>0.65f && closing<=12.0f)return imp;
    imp.contact=true;imp.magnitude=mag;imp.closing=closing;
    for(int i=0;i<3;++i){imp.normal[i]=n[i];imp.sent[i]=sentVel[i];}
    if(velocity) {
        const float vNorm=solvedNoFall[0]*n[0]+solvedNoFall[1]*n[1]+solvedNoFall[2]*n[2];
        float rebound=closing*0.35f+5.0f;
        if(rebound<5.0f)rebound=5.0f;
        if(rebound>18.0f)rebound=18.0f;
        const float outN=vNorm>rebound ? vNorm : rebound;
        const float tanKeep=0.65f;
        for(int i=0;i<3;++i) {
            const float tanComp=solvedNoFall[i]-n[i]*vNorm;
            velocity[i]=tanComp*tanKeep+n[i]*outN;
        }
    }
    return imp;
}

// The command at the last solver boundary. Both AI and player flight already
// integrate lift, gravity, drag and thrust. Bring back only the solver's extra
// motion (contact, recoil, explosions), once, including its actual spin.
// Unlike recoil/explosions, a rigid hull contact (high single-step normal deceleration or sustained consecutive
// surface push opposing flight) is NOT folded back as tangential sliding: it deflects cleanly off the outward
// normal and reports Impulse::contact so flight/damage logic responds immediately.
struct Solver {
    const void* body=nullptr;
    float sent[3]{},spin[3]{};
    float contactNormal[3]{};
    float contactAccum=0.0f;
    float kilograms=0,clean=0;
    float Load(float nominal) const noexcept {
        return std::fmax(1.0f,kilograms>0 && clean>0 ? kilograms/clean : nominal);
    }
    bool valid=false;
    unsigned long long frame=0;
    Impulse Feedback(const void* current,const float* solved,const float* rotation,float fall,float* velocity,float* rate,
                     bool nearGround=false) noexcept {
        Impulse imp{};
        if(valid && current==body) {
            float dv[3]{},dw[3]{},solvedNoFall[3]{};
            bool finite=true;
            for(int i=0;i<3;++i) {
                solvedNoFall[i]=solved[i]+(i==1 ? fall : 0.0f);
                dv[i]=solvedNoFall[i]-sent[i];
                dw[i]=rotation[i]-spin[i];
                if(!std::isfinite(dv[i]) || !std::isfinite(dw[i]))finite=false;
            }
            if(finite) {
                const float mag=std::sqrt(dv[0]*dv[0]+dv[1]*dv[1]+dv[2]*dv[2]);
                bool rigidContact=false;
                float n[3]{},closing=0.0f;
                if(mag>1e-4f) {
                    n[0]=dv[0]/mag;n[1]=dv[1]/mag;n[2]=dv[2]/mag;
                    closing=-(sent[0]*n[0]+sent[1]*n[1]+sent[2]*n[2]);
                    const bool groundTouch=nearGround && n[1]>0.65f && closing<=12.0f;
                    if(!groundTouch && mag>=8.0f && closing>=6.0f) {
                        rigidContact=true;
                        contactAccum=0.0f;
                    } else if(!groundTouch && mag>=2.0f && closing>=1.5f) {
                        const float align=contactAccum>0.0f ? (n[0]*contactNormal[0]+n[1]*contactNormal[1]+n[2]*contactNormal[2]) : 1.0f;
                        if(align>0.7f)contactAccum+=mag;
                        else contactAccum=mag;
                        for(int i=0;i<3;++i)contactNormal[i]=n[i];
                        if(contactAccum>=10.0f) {
                            rigidContact=true;
                            closing=closing>contactAccum ? closing : contactAccum;
                            contactAccum=0.0f;
                        }
                    } else {
                        contactAccum=0.0f;
                    }
                } else {
                    contactAccum=0.0f;
                }

                if(rigidContact) {
                    imp.contact=true;
                    imp.magnitude=mag;
                    imp.closing=closing;
                    for(int i=0;i<3;++i){imp.normal[i]=n[i];imp.sent[i]=sent[i];}
                    // Break tangential sliding: shed tangential speed on impact and rebound outward along normal.
                    const float vNorm=solvedNoFall[0]*n[0]+solvedNoFall[1]*n[1]+solvedNoFall[2]*n[2];
                    float frac=closing/40.0f;
                    if(frac<0.25f)frac=0.25f;
                    if(frac>1.0f)frac=1.0f;
                    const float tanKeep=1.0f-0.35f*frac;   // 0.65..0.91
                    float rebound=closing*0.35f+12.0f;
                    if(rebound<12.0f)rebound=12.0f;
                    if(rebound>45.0f)rebound=45.0f;
                    const float outN=vNorm>rebound ? vNorm : rebound;
                    for(int i=0;i<3;++i) {
                        const float tanComp=solvedNoFall[i]-n[i]*vNorm;
                        velocity[i]=tanComp*tanKeep+n[i]*outN;
                        float kick=dw[i];
                        if(kick<-4.0f)kick=-4.0f;
                        if(kick>4.0f)kick=4.0f;
                        rate[i]+=kick;
                    }
                } else {
                    for(int i=0;i<3;++i){velocity[i]+=dv[i];rate[i]+=dw[i];}
                }
            }
        } else {
            contactAccum=0.0f;
        }
        body=current;valid=true;
        for(int i=0;i<3;++i){sent[i]=velocity[i];spin[i]=rate[i];}
        return imp;
    }
};
bool Wing(const unsigned char* v) noexcept;
bool Ready() noexcept;
void Install() noexcept;
Impulse Couple(Solver& state,const unsigned char* v,void* body,float burden,bool flying,
               const float* solved,const float* spin,float* velocity,float* rate,bool nearGround=false) noexcept;
}  // namespace crew::fixedwing
