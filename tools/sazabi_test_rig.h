#pragma once
#include "../src/sazabi_pose.h"
namespace sazabi {
// The model folder's joints when this was written (pylib/sazabi_model.py skeleton(), sz_ bones in kBones order).
inline constexpr float kTestJoints[kBoneCount][3]={
    {0.00000f,0.00000f,0.00000f}, // sz_root
    {0.00000f,12.97782f,-0.42953f}, // sz_pelvis
    {0.00000f,14.69594f,-0.42953f}, // sz_waist
    {0.00000f,16.62883f,-0.42953f}, // sz_chest
    {0.00000f,20.49460f,0.64430f}, // sz_head
    {0.00000f,16.72000f,4.10000f}, // sz_cannon
    {0.00000f,19.42077f,-2.14765f}, // sz_backpack
    {2.36242f,22.42749f,-3.22148f}, // sz_funnelpack_l
    {2.94819f,24.95028f,-4.97487f}, // sz_funnel_l1
    {2.53910f,24.21046f,-4.05868f}, // sz_funnel_l2
    {2.13385f,23.47758f,-3.15109f}, // sz_funnel_l3
    {2.57718f,19.42077f,-3.00671f}, // sz_tube_l
    {-2.36242f,22.42749f,-3.22148f}, // sz_funnelpack_r
    {-4.31865f,24.73871f,-4.18530f}, // sz_funnel_r1
    {-3.68064f,24.02938f,-3.38289f}, // sz_funnel_r2
    {-3.04862f,23.32669f,-2.58799f}, // sz_funnel_r3
    {-2.57718f,19.42077f,-3.00671f}, // sz_tube_r
    {3.65101f,20.70936f,-0.42953f}, // sz_shoulder_l
    {3.65101f,20.49460f,-0.42953f}, // sz_upperarm_l
    {4.72483f,18.34695f,0.00000f}, // sz_forearm_l
    {6.44295f,16.84359f,2.14765f}, // sz_hand_l
    {5.58389f,17.59527f,1.07383f}, // sz_shield
    {5.94886f,20.55046f,-3.14787f}, // sz_missile
    {-3.65101f,20.70936f,-0.42953f}, // sz_shoulder_r
    {-3.65101f,20.49460f,-0.42953f}, // sz_upperarm_r
    {-4.61745f,18.77648f,0.42953f}, // sz_forearm_r
    {-6.22819f,14.69594f,1.71812f}, // sz_hand_r
    {-6.22819f,14.69594f,1.71812f}, // sz_rifle
    {-6.48819f,15.16594f,8.87812f}, // sz_muzzle
    {2.57718f,12.11876f,-0.42953f}, // sz_thigh_l
    {5.58389f,9.97111f,0.85906f}, // sz_shin_l
    {7.08725f,4.38722f,-1.28859f}, // sz_foot_l
    {-2.57718f,12.11876f,-0.42953f}, // sz_thigh_r
    {-5.58389f,9.97111f,0.85906f}, // sz_shin_r
    {-7.08725f,4.38722f,-1.28859f}, // sz_foot_r
    {8.19600f,16.33493f,2.87431f}, // sz_axe
    {4.61109f,19.47172f,-1.60682f}, // sz_axe_blade
};
}
