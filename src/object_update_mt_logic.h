#pragma once
// 对象更新里「骨骼 -> 碰撞代理」同步（0x6ED800）的多线程引擎（docs/re/object-update-mt-re.md）。
// 纯逻辑：只依赖 Windows 与 SSE intrinsics，不碰插件的配置 / 日志 / 补丁，离线测试
// （tests/object_update_mt_test.cpp）直接对私有映射的 EDF.dll 跑同一份代码。
//
// 分工：
//  - 登记（游戏线程，slot5 里原来调 0x6ED800 的地方）：Human、Humanoid 和 Monster 路径
//    先复制本次姿态和局部包围盒，再发布任务。其余路径沿用原有受闸门保护的容器读取。
//  - 计算（工作线程，或 flush 时空闲的游戏线程）：每个 part 的 bind x 骨骼合成、0x511C0 正交化、
//    mode 2 的 0x97D9D0 变换；每个活动节点的 0x652F0 包围盒与并集。非快照任务可提前认领。
//  - 提交：整批复核后并行写独占节点、脱离世界的静态刚体和无副作用的尾部。
//    其余操作由游戏线程按登记顺序回放——锁、mode 2 的静止判断与
//    0x11B0AB0、mode 1 的 0x109B50、节点包围盒与 vt+0x88（0xE51570）、0x11B0940 / 0xDA08E0 或
//    0x11B1710、K+0xB4、解锁。算出错（异常、结果区不够）的任务在这里交回原版 0x6ED800 现算。
#include <Windows.h>
#include <immintrin.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <new>
#include <vector>

#pragma warning(push)
#pragma warning(disable:4324)   // alignas 带来的结构体填充
namespace crew::objmt {
// ---- 原版代码地址（tests/object_update_mt_sig_audit.py 按名字读这些常量核对真 EDF.dll）----
constexpr unsigned kBonesToProxies=0x6ED800;     // 骨骼 -> 代理（被替代的整段）
constexpr unsigned kPhysicsToBones=0x6EDCA0;     // 代理 -> 骨骼
constexpr unsigned kProxyLock=0xDAC5B0,kProxyUnlock=0xDB04B0;   // 两个都是 ret 0
constexpr unsigned kOrthonormalize=0x511C0,kMatrixToTransform=0x97D9D0,kTransformAabb=0x652F0,kHasNan4=0x650E0;
constexpr unsigned kSetNodeMatrix=0x109B50,kCompoundUpdate=0x109B80,kPartTransform=0x6E9130;
constexpr unsigned kBodyLinear=0x11B1300,kBodyAngular=0x11B1060,kMotionMatches=0x11BAD40,kBodySetTransform=0x11B0AB0;
constexpr unsigned kBodyQuaternion=0x98BDB0,kBodyMove=0x11B0B20,kStateAngular=0xDF68A0;
constexpr unsigned kReader=0x18BC9C0,kReadBody=0xDAB170,kReadMotion=0xDABA20;
constexpr unsigned kIsAdded=0xDAC150,kIsActive=0x17E720;
constexpr unsigned kBodyActivate=0x11B0940,kBodyDeactivate=0x11B1710,kShapeSetAabb=0xDA08E0;
constexpr unsigned kWorldSetPose=0xE51570,kSetPoseImpl=0xDB0660;
constexpr unsigned kPoseApproxEq=0x989580,kBodyWritePose=0xDE96C0,kBodyUpdateInv=0xDE9790;
constexpr unsigned kShapeFunctions=0x20F1930;
constexpr unsigned kPoseEpsFlt=0x1C36980,kPoseEpsDbl=0x18BFBE0,kHalfVec=0x1F82930,kMaxU16Vec=0x18BD880;
constexpr unsigned kDeleteNoopSlot=0x125690;     // vslot 8 (OnDestroy) ret 0 shared by ParticleObject/Decal/Bullet/ModelDebris
constexpr unsigned kRestMask=0x1824540,kRestTolerance=0x1792EF0,kStepDt=0x179F358;
constexpr unsigned kAabbInitMin=0x1769300,kAabbInitMax=0x1769310,kAabbDefaultMin=0x1765C30,kAabbDefaultMax=0x1765B90;
constexpr unsigned kFilterWrapper=0x20B2970;     // [image+此处] +8 = hknpGroupCollisionFilter，+0x24 起 32 个层掩码
constexpr unsigned kCollisionFilter=0x1061E0;    // 过滤函数本身（只审计，不调用）

// 原版代码指纹（FNV-1a 64），安装前逐段核对。0x6EDC0C 的调用被 native_body_math 改过，跳开它。
struct CodeRange { unsigned begin,end; std::uint64_t fnv; };
constexpr CodeRange kAuditBodyOwner{0x108260,0x1082DD,0x5AFA5A44AF88BDB4ull};
constexpr CodeRange kCodeRanges[]{
    {0x6ED800,0x6EDC0C,0x2AD13D763DA350E6ull},{0x6EDC11,0x6EDC92,0x58D70AC3D2D8D66Aull},
    {0x109B80,0x109D93,0x5A5C1E5453175EA1ull},{0x109B50,0x109B7A,0xAE9EA9E428BFFDF8ull},
    {0x6E9130,0x6E92C1,0xA44CFB291B6F9096ull},{0x652F0,0x653E7,0x15B9F0F71A73C348ull},
    {0x511C0,0x514B6,0x5CC9765166287E42ull},{0x97D9D0,0x97DA0D,0x18C9CC0E2368432Bull},
    {0x650E0,0x650FB,0xEC28CF16ED9B2A8Dull},
};
// Optional accelerations, independent of the mandatory proxy signatures.
// A modified wrapper or getter must keep exercising its native path.
constexpr CodeRange kRotationCode[]{
    {0x11B0AB0,0x11B0B12,0xE95FB157CF686BE4ull},
    {0x98BDB0,0x98BF22,0xB995DDD63A2D5CBEull},
    {0x11B0B20,0x11B0C7D,0x4E62EDB63A1EA373ull},
};
constexpr CodeRange kMotionCode[]{
    {0x11B1300,0x11B1354,0x138C1D3C91F62B33ull},
    {0x11B1060,0x11B10F1,0x41CB580302C66DCDull},
    {0xDF68A0,0xDF691A,0x742D949318242D5Full},
    {0xDAB170,0xDAB183,0x40943DA61589FBF8ull},
    {0xDABA20,0xDABA2F,0x39C1DC6138194098ull},
};
// Detached static proxy commit path inside hknpWorld::setBodyTransform (0xE51570 -> 0xDB0660 -> 0xDB0F15).
// Skips 0xE51651..0xE51656 and 0xE51683..0xE516B0 which native_body_math.cpp patches.
constexpr CodeRange kParallelCommitCode[]{
    {0xE51570,0xE51651,0x4917566A31C34201ull},
    {0xE51656,0xE51683,0xB994D470AC820337ull},
    {0xE51793,0xE517A9,0x67EE077D85779584ull},
    {0xDB0660,0xDB0707,0xE246DD7386125448ull},
    {0xDB07D5,0xDB07E7,0xF087896F327FE0C1ull},
    {0xDB0F15,0xDB0FB0,0x5F08266C3AF8F462ull},
    {0xDB0CB8,0xDB0CE9,0x4C95953C8D1A956Eull},
    {0xDB0D7F,0xDB0E33,0x776882A19F855000ull},
    {0x989580,0x9895CB,0xBA9C2A120069A512ull},
    {0xDE96C0,0xDE9740,0x24A5E6D5BCE4C02Cull},
    {0xDE9790,0xDE97DC,0x44B88FBE07D827D2ull},
    {0x11B0940,0x11B0981,0x979EA14227E93CA9ull},
    {0x17E720,0x17E793,0x7A4F3FCDA7AB578Full},
    {0xDAC150,0xDAC19F,0xD3F063CA8592DCABull},
    {0xDA08E0,0xDA0939,0xCDDD718DD2DA1E69ull},
};
// Deferred-delete path (0x118A1C6..0x118A3D3 -> 0x1195E80 / 0x11975A0 -> 0x11905F0) and ret-0 vslot 8 (0x125690):
// when vslot 8 is 0x125690, 0x118A1B0 never destroys the object immediately (it pushes a strong shared_ptr onto
// System+0x3C0 for post-window teardown) and recurses into Gate::kDelete for every child, so flushing pending
// bone-to-proxy tasks on ParticleObject/Decal/Bullet/ModelDebris deletes is unnecessary.
constexpr CodeRange kDeleteNoopCode[]{
    {0x118A1C6,0x118A3D3,0x9E7A2F9C9A74A6BCull},
    {0x1195E80,0x1195F17,0xFD8799C8630F6B07ull},
    {0x11975A0,0x119767C,0x52A46CC9FD5D4098ull},
    {0x11905F0,0x1190695,0x740D64FD20DE2950ull},
    {0x125690,0x125693,0x69BC481C23DE2D4Dull},
};
inline std::uint64_t Fnv1a64(const unsigned char* p,std::size_t n) noexcept {
    std::uint64_t h=14695981039346656037ull;
    for(std::size_t i=0;i<n;++i)h=(h^p[i])*1099511628211ull;
    return h;
}

// ---- 改写的调用点 ----
constexpr unsigned kWindowOpen=0x11993CE;    // System::update 里 slot5 循环前的 call 0xDAC5B0
constexpr unsigned kWindowClose=0x119945B;   // 循环后的 call 0xDB04B0
// These two sites remain synchronous. A vehicle's slot 45 can be
// reached through either a direct call or a vtable and returns through
// a tail jump. The fortress proceeds to attached parts and ray batches.
constexpr unsigned kImmediateVehicle=0x62E82B,kImmediateFortress=0x4C7339,kNodeWrite=0x6EDC0C;
constexpr unsigned char kVehicleTail[]{0xE9,0xD0,0xEF,0x0B,0x00};
constexpr CodeRange kVehiclePath{0x62E7D0,0x62E830,0x17053D17CC926C04ull};
constexpr CodeRange kFortressPath{0x4C7311,0x4C734A,0x804C905336EBE383ull};
constexpr unsigned kHullPoseSite=0x4C732D,kHullPoseStock=0x1100B90;
constexpr unsigned kHullReadSite=0x4C731D,kHullAfterSite=0x4C7345,kHullAfterStock=0x6C7700;
static_assert(kHullReadSite+5<=kHullPoseSite && kHullPoseSite+5<=kImmediateFortress &&
              kImmediateFortress+5<=kHullAfterSite && kHullAfterSite+5==kFortressPath.end);
constexpr unsigned kRegisterInsect=0x4A985C; // InsectBase：call 0x6ED800（rcx = rdi+0xB10）
constexpr unsigned kRegisterHuman=0x57584E;  // HumanBase：call 0x6ED800（rcx = rsi+0xD90）
// 0x496B30 runs from HumanoidBase and detached HumanoidPartsBreak
// slot 5. The first and each following model have distinct +0x500
// containers at 0x710 stride. MonsterBase slot 5 has its own +0xDA0.
constexpr unsigned kRegisterHumanoid=0x496B98,kRegisterPiece=0x496CAB,kRegisterMonster=0x4BD392;
constexpr CodeRange kHumanoidPath[]{
    {0x496B30,0x496CE6,0xDC84DC057E4DBCD2ull},
    {0x472AAF,0x472B08,0xF1F54E4542E03F20ull},
    {0x489725,0x489757,0xA9718F63552907E5ull},
};
constexpr CodeRange kMonsterPath{0x4BD344,0x4BD3C6,0xCBEDDE10DB4AB16Aull};
// Additional slot-5 horde enemy classes following the same
// PhysicsToBones (0x6EDCA0) -> skeleton (0x1100B90) -> BonesToProxies (0x6ED800) -> 0x6C7700 sequence:
// - BasicAnimationCharacter (0x317B20): base slot 5 shared by 22 enemy classes including all EDF6_BerserkerBase Androids,
//   FlyingDyno, GiantDangoLarge, GrandMotherPartsBase, and Jormungand_PartsBase.
// - UfoSmall507 (0x52EF70) and UfoSmall515 (0x5371C0): Type-1 / Type-2 / Type-3 drone swarms.
// - Nephila (0x4E0870): Aranea.
// - DeiroiFootParts (0x328410), EntityMissileBody (0x266D40), Deiroi (0x31F6F0), UfoCarrier (0x4F74D0),
//   UfoMother511 (0x505920): large multi-part bosses, missile swarms, and teleportation ships.
constexpr unsigned kRegisterBasicAnim=0x317B9E,kRegisterUfo507=0x52F74A,kRegisterUfo515=0x537830,kRegisterNephila=0x4E08BE;
constexpr unsigned kRegisterDeiroiFoot=0x328487,kRegisterMissile=0x266E16,kRegisterDeiroi=0x31F738;
constexpr unsigned kRegisterUfoCarrier=0x4F7BEA,kRegisterUfoMother511=0x5059C3;
constexpr CodeRange kBasicAnimPath{0x317B64,0x317BAF,0x7EC0D88EBA1DE316ull};
constexpr CodeRange kUfo507Path{0x52F71E,0x52F75B,0xFB37E50BE40E644Aull};
constexpr CodeRange kUfo515Path{0x537803,0x537841,0x1429E201EBF31CE4ull};
constexpr CodeRange kNephilaPath{0x4E0892,0x4E08CF,0xBAC74FE0A496D912ull};
constexpr CodeRange kDeiroiFootPath{0x32845D,0x3284A4,0xBD64FCE57C6A7B01ull};
constexpr CodeRange kMissilePath{0x266DF3,0x266E27,0x6624AC1AF7131E9Eull};
constexpr CodeRange kDeiroiPath{0x31F715,0x31F73D,0x6B7026A789741AD9ull};
constexpr CodeRange kUfoCarrierPath{0x4F7BC6,0x4F7C0E,0x386B428FDA70B429ull};
constexpr CodeRange kUfoMother511Path{0x5059A0,0x5059DF,0x48DEDDEF876FB948ull};
// MovingFortress_Battery::slot5 and its attached models. Both follow
// PhysicsToBones -> skeleton propagation -> BonesToProxies.
constexpr unsigned kRegisterBattery=0x4D1E4E,kRegisterAttachment=0x4D4DD5;
constexpr unsigned char kCallBattery[]{0xE8,0xAD,0xB9,0x21,0x00};
constexpr unsigned char kCallAttachment[]{0xE8,0x26,0x8A,0x21,0x00};
constexpr unsigned char kCallLock[]{0xE8,0xDD,0x31,0xC1,0xFF};
constexpr unsigned char kCallUnlock[]{0xE8,0x50,0x70,0xC1,0xFF};
constexpr unsigned char kCallInsect[]{0xE8,0x9F,0x3F,0x24,0x00};
constexpr unsigned char kCallHuman[]{0xE8,0xAD,0x7F,0x17,0x00};

// ---- flush 原因 ----
enum class Reason : unsigned char {
    kWindowEnd,   // slot5 循环结束
    kRayQuery,    // 0x11A7EE0 射线（过滤后可能碰到代理层）
    kBoxQuery,    // 0x11A70B0 盒体投射（同上）
    kBodyQuery,   // 0x11A7480 / 0x11A77C0 对刚体的投射
    kPoseMode,    // 0x6ED480 / 0x6ED6B0 / 0x6E93B0：布娃娃 / 模式切换
    kSetPosition, // 0x11B1A00 刚体改位置
    kDelete,      // 0x118A1B0 删对象
    kRecall,      // 有待提交任务的容器被直接调 0x6ED800 / 0x6EDCA0
    kDuplicate,   // 同一容器同一窗口登记第二次
    kCapacity,    // 任务表或结果区快满
    kPlugin,      // 插件自己直接读写代理（enemy_control_native_pose FlushRag）
    kCount
};
constexpr const char* kReasonNames[]{"window","ray","box","body","pose","setpos","delete","recall","dup","capacity","plugin"};
static_assert(sizeof(kReasonNames)/sizeof(kReasonNames[0])==static_cast<unsigned>(Reason::kCount));

// ---- 闸门：函数中段插一段 cave（入口不能动：heli / edf41classes / *_net 会核对入口字节）----
// 每个站点：被挪走的原字节都不含 rip 相对寻址，rsp 16 对齐，标志位在此处死亡（或由挪走的指令自己设置）。
enum class Src : unsigned char { kRcx,kRdx,kR8 };
enum class Gate : unsigned char { kRay,kBox,kBody,kPose,kSetPosition,kDelete,kContainer };
struct GateSite { unsigned function,site; unsigned char size; Src src; Gate gate; unsigned char bytes[10]; };
constexpr GateSite kGateSites[]{
    {0x11A7EE0,0x11A7F1E,7,Src::kR8,Gate::kRay,{0x41,0x8B,0x40,0x20,0x49,0x8B,0xF8}},          // r8 = 射线输入，[r8+0x20] 过滤信息
    {0x11A70B0,0x11A70EE,6,Src::kRcx,Gate::kBox,{0x4D,0x8B,0xE1,0x4D,0x8B,0xF8}},              // rcx = 收集器，[rcx+0x10] 过滤信息
    {0x11A7480,0x11A74A7,7,Src::kRcx,Gate::kBody,{0x4C,0x8B,0xF1,0x4C,0x8B,0x69,0x58}},
    {0x11A77C0,0x11A77F1,6,Src::kRcx,Gate::kBody,{0x49,0x8B,0xD9,0x4D,0x8B,0xF8}},
    {0x6ED480,0x6ED48A,9,Src::kRcx,Gate::kPose,{0x8B,0x81,0x9C,0x00,0x00,0x00,0x48,0x8B,0xD9}},
    {0x6ED6B0,0x6ED6C5,6,Src::kRcx,Gate::kPose,{0x48,0x8B,0xE9,0x4C,0x8B,0xF2}},
    {0x6E93B0,0x6E93C5,10,Src::kRcx,Gate::kPose,{0x4C,0x8B,0xF1,0x48,0x8B,0x89,0xC0,0x00,0x00,0x00}},
    {0x11B1A00,0x11B1A1D,7,Src::kRcx,Gate::kSetPosition,{0x0F,0x10,0x0A,0x4C,0x8D,0x45,0x00}},
    {0x118A1B0,0x118A1BF,7,Src::kRcx,Gate::kDelete,{0x48,0x8B,0xD9,0xF6,0x41,0x18,0x04}},     // test 在恢复标志后执行
    {0x6ED800,0x6ED82D,10,Src::kRcx,Gate::kContainer,{0x48,0x8B,0xF1,0x48,0x8B,0x89,0xC0,0x00,0x00,0x00}},
    {0x6EDCA0,0x6EDCB2,10,Src::kRcx,Gate::kContainer,{0x48,0x8B,0x99,0xE0,0x00,0x00,0x00,0x48,0x8B,0xF9}},
};
constexpr unsigned kGateCount=sizeof(kGateSites)/sizeof(kGateSites[0]);
constexpr std::size_t kCaveMax=192;

// cave：pushfq / push rax；[pending]==0 直接走原字节；否则保存易失寄存器与 xmm0-5，rcx = 源寄存器，
// edx = arg，调 fn，全部恢复，执行挪走的原字节，jmp [rip] 回 ret。返回字节数，0 = 放不下。
inline std::size_t BuildGateCave(unsigned char* out,std::size_t cap,const volatile std::uint32_t* pending,Src src,
                                 std::uint32_t arg,const void* fn,const unsigned char* displaced,std::size_t n,
                                 const void* ret) noexcept {
    unsigned char b[kCaveMax];
    std::size_t k=0;
    const auto put=[&](std::initializer_list<unsigned char> bytes) noexcept {for(const auto x:bytes)b[k++]=x;};
    const auto put64=[&](const void* p) noexcept {const auto v=reinterpret_cast<std::uint64_t>(p);std::memcpy(b+k,&v,8);k+=8;};
    if(n>16)return 0;
    put({0x9C,0x50,0x48,0xB8});put64(const_cast<const std::uint32_t*>(pending));   // pushfq; push rax; mov rax,&pending
    put({0x83,0x38,0x00,0x74,0x00});                                                 // cmp dword [rax],0; je fast
    const std::size_t jeAt=k-1;
    put({0x51,0x52,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53});                         // push rcx rdx r8 r9 r10 r11
    put({0x48,0x81,0xEC,0x80,0x00,0x00,0x00});                                       // sub rsp,0x80
    for(unsigned i=0;i<6;++i)put({0xF3,0x0F,0x7F,static_cast<unsigned char>(0x44+8*i),0x24,static_cast<unsigned char>(0x20+16*i)});
    if(src==Src::kRdx)put({0x48,0x89,0xD1});        // mov rcx,rdx
    else if(src==Src::kR8)put({0x4C,0x89,0xC1});    // mov rcx,r8
    b[k++]=0xBA;std::memcpy(b+k,&arg,4);k+=4;       // mov edx,arg
    put({0x48,0xB8});put64(fn);put({0xFF,0xD0});    // mov rax,fn; call rax
    for(unsigned i=0;i<6;++i)put({0xF3,0x0F,0x6F,static_cast<unsigned char>(0x44+8*i),0x24,static_cast<unsigned char>(0x20+16*i)});
    put({0x48,0x81,0xC4,0x80,0x00,0x00,0x00});                                       // add rsp,0x80
    put({0x41,0x5B,0x41,0x5A,0x41,0x59,0x41,0x58,0x5A,0x59});                         // pop r11 r10 r9 r8 rdx rcx
    b[jeAt]=static_cast<unsigned char>(k-(jeAt+1));
    put({0x58,0x9D});                                                                // fast: pop rax; popfq
    std::memcpy(b+k,displaced,n);k+=n;
    put({0xFF,0x25,0,0,0,0});put64(ret);                                             // jmp [rip]
    if(k>cap)return 0;
    std::memcpy(out,b,k);
    return k;
}

// 过滤信息 info 的查询会不会碰到代理（层 5 节点、层 6 mode-2 部件）：照 0x1061E0 两个方向都看，
// 带组号（bit 15-30）时组逻辑可能放行，一律当会碰。
constexpr std::uint32_t kProxyLayerMask=(1u<<5)|(1u<<6);
inline bool FilterMayHitProxies(std::uint32_t info,const std::uint32_t* layers) noexcept {
    if(info&0x7FFF8000u)return true;
    const unsigned q=info&0x1Fu;
    return (layers[q]&kProxyLayerMask)!=0 || ((layers[5]>>q)&1u) || ((layers[6]>>q)&1u);
}

// ---- 容器布局（0x6ED800 / 0x109B80 的汇编）----
constexpr unsigned kCParts=0x78,kCPartCount=0x88,kCOwner=0xC0,kCCompound=0x110,kPartStride=0xC0;
constexpr unsigned kPartBind=8,kPartBody=0x50,kPartMode=0x9C,kPartActive=0xA4,kPartNode=0xB0;
constexpr unsigned kKWorldBody=0x68,kKShape=0x78,kKAabb=0x80,kKNodes=0xA0,kKDone=0xB4;
constexpr unsigned kNodeBody=0x10,kNodeLocal=0x20,kNodeBox=0x40,kNodeMatrix=0x60,kNodePos=0x90,kNodeActive=0xA0;
constexpr unsigned kBodyId=0xF0,kBodyHolder=0x100,kHolderWorld=0x58;   // [[body+0x100]+0x58] = H；H+0x18 世界，H+0x20 运动
constexpr std::size_t kMaxParts=1024,kMaxNodes=1024;

template<class T> inline T At(const void* p,std::size_t off) noexcept {T v;std::memcpy(&v,static_cast<const unsigned char*>(p)+off,sizeof(T));return v;}


// 原版的合成：row_i = ((b[4i]·R0 + b[4i+1]·R1) + b[4i+2]·R2) + b[4i+3]·R3，R = 骨骼 +0xB0..+0xEF。
// 原版先算 b[4i+1]·R1 再加 b[4i]·R0，加法可交换，逐位相同。
inline void ComposeRows(const float* bind,const unsigned char* bone,__m128* m) noexcept {
    const __m128 r0=_mm_loadu_ps(reinterpret_cast<const float*>(bone)),r1=_mm_loadu_ps(reinterpret_cast<const float*>(bone+16));
    const __m128 r2=_mm_loadu_ps(reinterpret_cast<const float*>(bone+32)),r3=_mm_loadu_ps(reinterpret_cast<const float*>(bone+48));
    for(unsigned i=0;i<4;++i) {
        __m128 v=_mm_add_ps(_mm_mul_ps(_mm_set1_ps(bind[4*i+1]),r1),_mm_mul_ps(_mm_set1_ps(bind[4*i]),r0));
        v=_mm_add_ps(v,_mm_mul_ps(_mm_set1_ps(bind[4*i+2]),r2));
        m[i]=_mm_add_ps(v,_mm_mul_ps(_mm_set1_ps(bind[4*i+3]),r3));
    }
}
inline void Compose(const float* bind,const unsigned char* bone,__m128* m) noexcept {
    ComposeRows(bind,bone+0xB0,m);
}
// 原版的静止判断：|v - 0| <= tol 的前三分量都成立（NaN 不成立）。
inline bool AtRest(const float* v,__m128 signMask,__m128 tolerance) noexcept {
    const __m128 x=_mm_sub_ps(_mm_loadu_ps(v),_mm_setzero_ps());
    return (_mm_movemask_ps(_mm_cmple_ps(_mm_andnot_ps(signMask,x),tolerance))&7)==7;
}
inline bool HasNan4(const float* v) noexcept {for(unsigned i=0;i<4;++i)if(v[i]!=v[i])return true;return false;}
// 0x109B80 的并集一步：候选 min = (c-h).xyz、max = (c+h).xyz，minps / maxps（NaN 取候选），只写回 xyz。
inline void Accumulate(float* mn,float* mx,const float* box) noexcept {
    const __m128 c=_mm_loadu_ps(box),h=_mm_loadu_ps(box+4);
    alignas(16) float lo[4],hi[4];
    _mm_store_ps(lo,_mm_min_ps(_mm_loadu_ps(mn),_mm_sub_ps(c,h)));
    _mm_store_ps(hi,_mm_max_ps(_mm_loadu_ps(mx),_mm_add_ps(c,h)));
    for(unsigned i=0;i<3;++i){mn[i]=lo[i];mx[i]=hi[i];}
}

// ---- 原版函数 ----
struct Stock {
    void(*bonesToProxies)(void*);
    void(*lock)(void*);
    void(*unlock)(void*);
    void(*orthonormalize)(void*);
    void(*matrixToTransform)(void*,const void*);
    void(*transformAabb)(void*,const void*,const void*);
    void(*setNodeMatrix)(void*,void*,const void*);
    void(*compoundUpdate)(void*);
    void(*partTransform)(void*,void*);
    const float*(*bodyLinear)(void*);
    const float*(*bodyAngular)(void*,void*);
    bool(*motionMatches)(void*,const void*);
    void(*bodySetTransform)(void*,const void*,float);
    void(*bodyQuaternion)(void*,const void*);
    void(*bodyMove)(void*,const void*,const void*,float);
    void(*stateAngular)(const void*,void*);
    const void* reader;
    const void* readBody;
    const void* readMotion;
    void(*bodyActivate)(void*);
    void(*bodyDeactivate)(void*);
    void(*shapeSetAabb)(void*,void*);
    const void* worldSetPose;
    int(*isAdded)(void*,unsigned);
    bool(*poseApproxEq)(const void*,const void*,const float*);
    void(*bodyWritePose)(void*,const void*,const double*);
    void(*bodyUpdateInv)(void*);
    const unsigned char* const* shapeFunctions;
    float poseEpsFlt;
    double poseEpsDbl;
    __m128 halfVec,maxU16Vec;
    bool parallelCommit;
    const void* deleteNoop;
    __m128 restMask,restTolerance;
    float stepDt;
    float aabbInit[8],aabbDefault[8];
};
template<class F> inline void Bind(F& f,unsigned char* image,unsigned rva) noexcept {f=reinterpret_cast<F>(image+rva);}
template<std::size_t N>
inline bool OriginalSequence(const unsigned char* image,const CodeRange (&ranges)[N]) noexcept {
    __try {
        for(const auto& range:ranges)
            if(Fnv1a64(image+range.begin,range.end-range.begin)!=range.fnv)return false;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
inline Stock ResolveStock(unsigned char* image) noexcept {
    Stock s{};
    Bind(s.bonesToProxies,image,kBonesToProxies);Bind(s.lock,image,kProxyLock);Bind(s.unlock,image,kProxyUnlock);
    Bind(s.orthonormalize,image,kOrthonormalize);Bind(s.matrixToTransform,image,kMatrixToTransform);
    Bind(s.transformAabb,image,kTransformAabb);Bind(s.setNodeMatrix,image,kSetNodeMatrix);
    Bind(s.compoundUpdate,image,kCompoundUpdate);Bind(s.partTransform,image,kPartTransform);
    Bind(s.bodyLinear,image,kBodyLinear);Bind(s.bodyAngular,image,kBodyAngular);Bind(s.motionMatches,image,kMotionMatches);
    Bind(s.bodySetTransform,image,kBodySetTransform);Bind(s.bodyActivate,image,kBodyActivate);
    Bind(s.bodyDeactivate,image,kBodyDeactivate);Bind(s.shapeSetAabb,image,kShapeSetAabb);
    if(OriginalSequence(image,kRotationCode)) {
        Bind(s.bodyQuaternion,image,kBodyQuaternion);
        Bind(s.bodyMove,image,kBodyMove);
    }
    if(OriginalSequence(image,kMotionCode)) {
        Bind(s.stateAngular,image,kStateAngular);
        s.reader=image+kReader;s.readBody=image+kReadBody;s.readMotion=image+kReadMotion;
    }
    constexpr unsigned char kRet0[]{0xC2,0x00,0x00};
    if(OriginalSequence(image,kParallelCommitCode) &&
       !std::memcmp(image+kProxyLock,kRet0,3) && !std::memcmp(image+kProxyUnlock,kRet0,3)) {
        s.worldSetPose=image+kWorldSetPose;
        Bind(s.isAdded,image,kIsAdded);
        Bind(s.poseApproxEq,image,kPoseApproxEq);
        Bind(s.bodyWritePose,image,kBodyWritePose);
        Bind(s.bodyUpdateInv,image,kBodyUpdateInv);
        s.shapeFunctions=reinterpret_cast<const unsigned char* const*>(image+kShapeFunctions);
        std::memcpy(&s.poseEpsFlt,image+kPoseEpsFlt,4);
        std::memcpy(&s.poseEpsDbl,image+kPoseEpsDbl,8);
        s.halfVec=_mm_loadu_ps(reinterpret_cast<const float*>(image+kHalfVec));
        s.maxU16Vec=_mm_loadu_ps(reinterpret_cast<const float*>(image+kMaxU16Vec));
        s.parallelCommit=true;
    }
    if(OriginalSequence(image,kDeleteNoopCode)) {
        s.deleteNoop=image+kDeleteNoopSlot;
    }
    s.restMask=_mm_loadu_ps(reinterpret_cast<const float*>(image+kRestMask));
    s.restTolerance=_mm_loadu_ps(reinterpret_cast<const float*>(image+kRestTolerance));
    std::memcpy(&s.stepDt,image+kStepDt,4);
    std::memcpy(s.aabbInit,image+kAabbInitMin,16);std::memcpy(s.aabbInit+4,image+kAabbInitMax,16);
    std::memcpy(s.aabbDefault,image+kAabbDefaultMin,16);std::memcpy(s.aabbDefault+4,image+kAabbDefaultMax,16);
    return s;
}
inline unsigned char* Holder(void* body) noexcept {return At<unsigned char*>(At<unsigned char*>(body,kBodyHolder),kHolderWorld);}
using MotionOf=void*(*)(void*,unsigned);
using SetPose=void(*)(void*,unsigned,const void*,const double*,int);

// ---- 结果 ----
struct alignas(16) Action {
    float m[16],rotation[4];
    void* target;
    void* part;
    void* claimedBody;
    std::uint32_t nodeSlot;
    std::uint16_t previous;   // 1-based writer index, at most kMaxParts
    unsigned char mode,committed;
};   // mode 1：m = M，target = 节点；mode 2：m = T，target = 刚体
struct alignas(16) NodeOut {
    float box[8];
    double position[4];
    void* node;
    const void* matrix;
    unsigned char* world18;
    unsigned char* bodyPtr;
    unsigned bodyId;
    std::uint32_t nodeSlot,bodySlot;
    unsigned char eligible,committed;
};                             // 0x652F0 的输出（写到 node+0x40..+0x5F）
struct alignas(16) Result {
    float aabb[8];        // 并集（已按 0x650E0 换成默认值）
    Action* actions;
    NodeOut* nodes;
    unsigned actionCount,nodeCount;
    unsigned status;      // kOk / kFault / kOverflow
    bool compound;        // 计算时 K+0x68 非空
    bool any;             // 有活动节点
    std::uint16_t rotationCsr;  // zero when the native conversion must stay on the game thread
};
enum : unsigned { kOk=0,kFault=1,kOverflow=2,kRunning=3 };

// Reserve stable addresses for the full battle capacity. Commit only
// the prefix actually reached by concurrent tasks. A failed extension
// returns the original overflow result, never a pointer into MEM_RESERVE.
struct Arena {
    static constexpr std::size_t kBlock=64u*1024;
    unsigned char* base=nullptr;
    std::size_t size=0;
    std::atomic<std::size_t> used{0};
    // Plain external buffers used by the standalone comparison are
    // already committed. Reserved engine storage starts at zero instead.
    std::atomic<std::size_t> committed{~std::size_t{0}};
    SRWLOCK growth=SRWLOCK_INIT;
    void Attach(unsigned char* memory,std::size_t capacity) noexcept {
        base=memory;size=capacity;
        used.store(0,std::memory_order_relaxed);
        committed.store(0,std::memory_order_relaxed);
    }
    __declspec(noinline) bool Grow(std::size_t end) noexcept {
        if(end>size)return false;
        AcquireSRWLockExclusive(&growth);
        const auto current=committed.load(std::memory_order_relaxed);
        const auto rounded=(end+kBlock-1)&~(kBlock-1);
        const auto next=rounded<size ? rounded : size;
        bool ok=current>=end;
        if(!ok && VirtualAlloc(base+current,next-current,MEM_COMMIT,PAGE_READWRITE)) {
            committed.store(next,std::memory_order_release);
            ok=true;
        }
        ReleaseSRWLockExclusive(&growth);
        return ok;
    }
    void* Take(std::size_t n) noexcept {
        if(n>size)return nullptr;
        n=(n+15)&~std::size_t{15};
        const std::size_t at=used.fetch_add(n,std::memory_order_relaxed);
        if(at>size || n>size-at)return nullptr;
        const auto end=at+n;
        if(end>committed.load(std::memory_order_acquire) && !Grow(end))return nullptr;
        return base+at;
    }
};

// Extra model pieces may be reposed while the next object is updated.
// Keep immutable matrix values and local bounds in the same arena as the
// results. The pointers retained in Action and NodeOut are identity keys
// only until Commit runs on the game thread.
struct alignas(16) BonePose {float matrix[16];};
struct alignas(16) NodePose {float local[8],matrix[16];};
struct CapturedPose {BonePose* bones;NodePose* nodes;};

// Both routes share last-writer resolution, transforms and reduction order.
// The captured variant never follows a pointer into a game object.
template<bool Captured>
inline unsigned NodeBounds(const Stock& s,Result& r,unsigned active,unsigned char* sentinel,const NodePose* copy) noexcept {
    // A large compound has many more node/part pairs than writers. Chain just
    // mode 1, newest first, using the padding in the task's own action array.
    const auto bucket=[](const void* n) noexcept {
        return ((reinterpret_cast<std::uintptr_t>(n)>>4)*0x9E3779B97F4A7C15ull)>>58;
    };
    unsigned writers[64];
    const bool indexed=active*r.actionCount>=96;
    if(indexed) {
        std::memset(writers,0,sizeof(writers));
        for(unsigned j=0;j<r.actionCount;++j) {
            Action& a=r.actions[j];
            if(a.mode!=1)continue;
            auto& last=writers[bucket(a.target)];
            static_assert(kMaxParts<=UINT16_MAX);
            a.previous=static_cast<std::uint16_t>(last);
            last=j+1;
        }
    }
    [[maybe_unused]] unsigned char* next=nullptr;
    if constexpr(!Captured)next=At<unsigned char*>(sentinel,0);
    for(unsigned i=0;i<active;++i) {
        NodeOut& o=r.nodes[i];
        const void* matrix=nullptr;
        const void* local=nullptr;
        if constexpr(Captured) {
            matrix=copy[i].matrix;
            local=copy[i].local;
        } else {
            while(next!=sentinel && !next[kNodeActive])next=At<unsigned char*>(next,0);
            if(next==sentinel)return kOverflow;
            o.node=next;
            local=next+kNodeLocal;
            matrix=next+kNodeMatrix;
            next=At<unsigned char*>(next,0);
        }
        const void* n=o.node;
        if(indexed) {
            for(unsigned j=writers[bucket(n)];j;j=r.actions[j-1].previous)
                if(r.actions[j-1].target==n){matrix=r.actions[j-1].m;break;}
        } else {
            for(unsigned j=r.actionCount;j-->0;)if(r.actions[j].mode==1 && r.actions[j].target==n){matrix=r.actions[j].m;break;}
        }
        // Use exactly the matrix the last mode-1 writer will publish,
        // including the existing node matrix for nodes without a writer.
        // Compound writes use the exact pose whose box we computed.
        // In particular a node without a writer cannot pick up a later
        // animation matrix through its live pointer on the captured route.
        o.matrix=Captured ? matrix : nullptr;
        const auto* const row=static_cast<const unsigned char*>(matrix)+(kNodePos-kNodeMatrix);
        const __m128 t=_mm_loadu_ps(reinterpret_cast<const float*>(row));
        _mm_store_pd(o.position,_mm_cvtps_pd(t));
        _mm_store_pd(o.position+2,_mm_cvtps_pd(_mm_movehl_ps(t,t)));
        s.transformAabb(o.box,local,matrix);
        Accumulate(r.aabb,r.aabb+4,o.box);
    }
    r.nodeCount=active;r.any=true;
    if(HasNan4(r.aabb) || HasNan4(r.aabb+4))std::memcpy(r.aabb,s.aabbDefault,sizeof(r.aabb));
    return kOk;
}

// In 0x11B0AB0 only 0x98BDB0 precedes the call that reads a live
// world. It takes the transform and writes exactly one float4. When
// exceptions are unmasked it must not run speculatively on skipped parts.
inline std::uint16_t RotationControls(const Stock& s) noexcept {
    const unsigned csr=_mm_getcsr();
    return s.bodyQuaternion && (csr&0x1F80)==0x1F80 ? static_cast<std::uint16_t>(csr&0xFFC0) : 0;
}
inline void PrepareBody(const Stock& s,const Result& r,Action& action,const __m128* rows) noexcept {
    s.matrixToTransform(action.m,rows);
    if(r.rotationCsr)s.bodyQuaternion(action.rotation,action.m);
}

// 纯计算（不含需要析构的对象，可在 __try 里调）。只读容器、part、bind、骨骼、节点；只写 r 与 arena。
inline unsigned Compute(const Stock& s,unsigned char* c,Result& r,Arena& arena) noexcept {
    r.rotationCsr=RotationControls(s);
    r.actions=nullptr;r.nodes=nullptr;r.actionCount=r.nodeCount=0;r.compound=r.any=false;
    auto* const parts=At<unsigned char*>(c,kCParts);
    const auto count=At<std::uint64_t>(c,kCPartCount);
    if(count>kMaxParts)return kOverflow;
    if(count) {
        r.actions=static_cast<Action*>(arena.Take(count*sizeof(Action)));
        if(!r.actions)return kOverflow;
    }
    for(std::uint64_t i=0;i<count;++i) {
        auto* const part=parts+i*kPartStride;
        if(!part[kPartActive])continue;
        const auto mode=At<unsigned>(part,kPartMode);
        if(mode!=1 && mode!=2)continue;
        const auto* const bind=At<const float*>(part,kPartBind);
        const auto* const bone=At<const unsigned char*>(At<const void*>(bind,0x40),0);
        __m128 m[4];
        Compose(bind,bone,m);
        s.orthonormalize(m);
        Action& a=r.actions[r.actionCount++];
        a.part=part;a.mode=static_cast<unsigned char>(mode);
        if(mode==2) {
            PrepareBody(s,r,a,m);
            a.target=At<void*>(part,kPartBody);
        } else {
            _mm_store_ps(a.m,m[0]);_mm_store_ps(a.m+4,m[1]);_mm_store_ps(a.m+8,m[2]);_mm_store_ps(a.m+12,m[3]);
            a.target=At<void*>(part,kPartNode);
        }
    }
    auto* const k=c+kCCompound;
    if(!At<void*>(k,kKWorldBody))return kOk;
    r.compound=true;
    auto* const sentinel=At<unsigned char*>(k,kKNodes);
    unsigned total=0,active=0;
    for(auto* n=At<unsigned char*>(sentinel,0);n!=sentinel;n=At<unsigned char*>(n,0)) {
        if(++total>kMaxNodes)return kOverflow;
        if(n[kNodeActive])++active;
    }
    std::memcpy(r.aabb,s.aabbInit,sizeof(r.aabb));
    if(!active)return kOk;
    r.nodes=static_cast<NodeOut*>(arena.Take(active*sizeof(NodeOut)));
    if(!r.nodes)return kOverflow;
    return NodeBounds<false>(s,r,active,sentinel,nullptr);
}

// Freeze only the purely computational inputs. The main thread still
// reads body velocities, activity and Havok identities at ordered commit.
inline unsigned Capture(const Stock& s,unsigned char* c,Result& r,CapturedPose& copy,Arena& arena) noexcept {
    r.actions=nullptr;r.nodes=nullptr;r.actionCount=r.nodeCount=0;r.compound=r.any=false;
    copy={};
    auto* const parts=At<unsigned char*>(c,kCParts);
    const auto count=At<std::uint64_t>(c,kCPartCount);
    if(count>kMaxParts)return kOverflow;
    if(count) {
        r.actions=static_cast<Action*>(arena.Take(count*(sizeof(Action)+sizeof(BonePose))));
        if(!r.actions)return kOverflow;
        copy.bones=reinterpret_cast<BonePose*>(r.actions+count);
    }
    for(std::uint64_t i=0;i<count;++i) {
        auto* const p=parts+i*kPartStride;
        if(!p[kPartActive])continue;
        const auto mode=At<unsigned>(p,kPartMode);
        if(mode!=1 && mode!=2)continue;
        const auto* bind=At<const float*>(p,kPartBind);
        const auto* bone=At<const unsigned char*>(At<const void*>(bind,0x40),0);
        Action& a=r.actions[r.actionCount];
        a.part=p;a.mode=static_cast<unsigned char>(mode);
        a.target=At<void*>(p,mode==1 ? kPartNode : kPartBody);
        // m is scratch until the worker converts it into the final matrix.
        std::memcpy(a.m,bind,sizeof(a.m));
        std::memcpy(copy.bones[r.actionCount].matrix,bone+0xB0,sizeof(a.m));
        ++r.actionCount;
    }
    auto* const k=c+kCCompound;
    if(!At<void*>(k,kKWorldBody))return kOk;
    r.compound=true;
    std::memcpy(r.aabb,s.aabbInit,sizeof(r.aabb));
    auto* const sentinel=At<unsigned char*>(k,kKNodes);
    unsigned total=0,active=0;
    for(auto* n=At<unsigned char*>(sentinel,0);n!=sentinel;n=At<unsigned char*>(n,0)) {
        if(++total>kMaxNodes)return kOverflow;
        if(n[kNodeActive])++active;
    }
    if(!active)return kOk;
    r.nodes=static_cast<NodeOut*>(arena.Take(active*(sizeof(NodeOut)+sizeof(NodePose))));
    if(!r.nodes)return kOverflow;
    copy.nodes=reinterpret_cast<NodePose*>(r.nodes+active);
    for(auto* n=At<unsigned char*>(sentinel,0);n!=sentinel;n=At<unsigned char*>(n,0)) {
        if(!n[kNodeActive])continue;
        if(r.nodeCount==active)return kOverflow;
        r.nodes[r.nodeCount].node=n;
        auto& dst=copy.nodes[r.nodeCount++];
        std::memcpy(dst.local,n+kNodeLocal,sizeof(dst.local));
        std::memcpy(dst.matrix,n+kNodeMatrix,sizeof(dst.matrix));
    }
    return r.nodeCount==active ? kOk : kOverflow;
}
inline unsigned ComputeCaptured(const Stock& s,Result& r,const CapturedPose& copy) noexcept {
    r.rotationCsr=RotationControls(s);
    for(unsigned i=0;i<r.actionCount;++i) {
        auto& a=r.actions[i];
        __m128 m[4];
        ComposeRows(a.m,reinterpret_cast<const unsigned char*>(copy.bones[i].matrix),m);
        s.orthonormalize(m);
        if(a.mode==2)PrepareBody(s,r,a,m);
        else std::memcpy(a.m,m,sizeof(a.m));
    }
    if(!r.nodeCount)return kOk;
    return NodeBounds<true>(s,r,r.nodeCount,nullptr,copy.nodes);
}

// 两份结果是否逐位相同；不同时 what 给出第一处。
inline bool SameResult(const Result& a,const Result& b,const char** what) noexcept {
    const auto fail=[&](const char* w) noexcept {if(what)*what=w;return false;};
    if(a.status!=b.status)return fail("status");
    if(a.status!=kOk)return true;
    if(a.actionCount!=b.actionCount)return fail("part count");
    for(unsigned i=0;i<a.actionCount;++i) {
        const Action &x=a.actions[i],&y=b.actions[i];
        if(x.mode!=y.mode || x.target!=y.target || x.part!=y.part)return fail("part target");
        if(std::memcmp(x.m,y.m,sizeof(x.m)))return fail(x.mode==2 ? "body transform" : "node matrix");
        if(x.mode==2 && a.rotationCsr && a.rotationCsr==b.rotationCsr &&
           std::memcmp(x.rotation,y.rotation,sizeof(x.rotation)))return fail("body quaternion");
    }
    if(a.compound!=b.compound || a.any!=b.any || a.nodeCount!=b.nodeCount)return fail("node count");
    for(unsigned i=0;i<a.nodeCount;++i) {
        if(a.nodes[i].node!=b.nodes[i].node)return fail("node order");
        if(std::memcmp(a.nodes[i].box,b.nodes[i].box,sizeof(a.nodes[i].box)))return fail("node box");
        if(std::memcmp(a.nodes[i].position,b.nodes[i].position,sizeof(a.nodes[i].position)))return fail("node position");
    }
    if(a.compound && std::memcmp(a.aabb,b.aabb,sizeof(a.aabb)))return fail("union");
    return true;
}

struct BodyStats {unsigned direct=0,prepared=0,native=0,unchanged=0;};

// Both native velocity getters call reader+80h, then reader+F8h. These
// are address calculations for the stock world. Resolve the two records
// once per action on the game thread. Never cache either across a body
// write: the next action may address this same motion.
template<bool LivePart=false>
inline bool Unchanged(const Stock& s,const Action& a,BodyStats& stats) noexcept {
    void* const body=a.target;
    alignas(16) float angular[4];
    if(s.reader) {
        auto* const reader=Holder(body)+0x20;
        const auto* const vt=At<const void*>(reader,0);
        const unsigned id=At<unsigned>(body,kBodyId);
        const unsigned index=id&0xFFFFFF;
        if(vt==s.reader && At<const void*>(vt,0x80)==s.readBody && At<const void*>(vt,0xF8)==s.readMotion &&
           index!=0xFFFFFF && static_cast<int>(index)<At<int>(reader,0x20)) {
            auto* const record=At<unsigned char*>(reader,0x18)+index*std::size_t{0xB0};
            const int motion=At<int>(record,0x80);
            if(At<unsigned>(record,0x50)==id && (record[0x54]&3) && motion>=0 && motion<At<int>(reader,0x160)) {
                const auto* const state=At<const unsigned char*>(reader,0x158)+static_cast<std::size_t>(motion)*0x80;
                ++stats.direct;
                if(!AtRest(reinterpret_cast<const float*>(state+0x60),s.restMask,s.restTolerance))return false;
                s.stateAngular(state,angular);
                return AtRest(angular,s.restMask,s.restTolerance) && s.motionMatches(record,a.m);
            }
        }
    }
    // Foreign readers and changed slots still own their full control flow.
    const auto currentBody=[&]() noexcept {
        if constexpr(LivePart)return At<void*>(a.part,kPartBody);
        else return body;
    };
    if(!AtRest(s.bodyLinear(body),s.restMask,s.restTolerance) ||
       !AtRest(s.bodyAngular(currentBody(),angular),s.restMask,s.restTolerance))return false;
    void* const latest=currentBody();
    auto* const current=Holder(latest)+0x20;
    void* const record=At<MotionOf>(At<void*>(current,0),0x80)(current,At<unsigned>(latest,kBodyId));
    return s.motionMatches(record,a.m);
}

// Slot 45 and fortress body writes can affect the very next part.
// Do not queue a pose or snapshot later actions here. Each transform
// is consumed immediately, keeping the original live compound walk and
// re-reading the owner for unlock. The only fused native getters are
// the verified pure ones in Unchanged. No temporary heap allocation.
using NodeWrite=void(*)(void*,void*,const void*);
inline void Immediate(const Stock& s,unsigned char* c,NodeWrite setNode,BodyStats& stats,float dt) noexcept {
    s.lock(At<void*>(At<const void*>(c,kCOwner),0x58));
    auto* const parts=At<unsigned char*>(c,kCParts);
    const auto count=At<std::uint64_t>(c,kCPartCount);
    for(std::uint64_t i=0;i<count;++i) {
        auto* const p=parts+i*kPartStride;
        if(!p[kPartActive])continue;
        const auto mode=At<unsigned>(p,kPartMode);
        if(mode!=1 && mode!=2)continue;
        const auto* bind=At<const float*>(p,kPartBind);
        const auto* bone=At<const unsigned char*>(At<const void*>(bind,0x40),0);
        __m128 m[4];
        Compose(bind,bone,m);
        s.orthonormalize(m);
        if(mode==2) {
            Action a;
            s.matrixToTransform(a.m,m);
            a.part=p;
            a.target=At<void*>(p,kPartBody);
            if(!Unchanged<true>(s,a,stats))s.bodySetTransform(At<void*>(p,kPartBody),a.m,dt);
        } else setNode(c+kCCompound,At<void*>(p,kPartNode),m);
    }
    s.compoundUpdate(c+kCCompound);
    s.unlock(At<void*>(At<const void*>(c,kCOwner),0x58));
}

// Verify world-level preconditions for detached static body commit (cached per world18 inside a task).
inline bool WorldAllowsParallelCommit(const Stock& s,unsigned char* world18,unsigned char*& outBodies,
                                      const unsigned char*& outShapeTable) noexcept {
    if(!s.parallelCommit || !world18)return false;
    if(At<const void*>(At<const void*>(world18,0),0x88)!=s.worldSetPose)return false;
    if(At<std::uint64_t>(world18,0x760)!=0 || At<std::uint64_t>(world18,0x7B8)!=0)return false;
    const auto* const world=world18-0x18;
    const auto* const p4B8=At<const unsigned char*>(world,0x4B8);
    if(!p4B8 || At<int>(p4B8,0x28)>0)return false;
    auto* const bodies=At<unsigned char*>(world18,0x20);
    const auto* const table=s.shapeFunctions ? *s.shapeFunctions : nullptr;
    if(!bodies || !table)return false;
    outBodies=bodies;
    outShapeTable=table;
    return true;
}

inline bool EligibleBodySlot(unsigned char* bodies,const unsigned char* shapeTable,unsigned id,
                             unsigned char*& outBody) noexcept {
    auto* const body=bodies+static_cast<std::size_t>(id&0xFFFFFFu)*0xB0;
    if(At<std::uint32_t>(body,0x80)!=0 || body[0x88]!=0 ||
       At<std::uint32_t>(body,0x84)!=At<std::uint32_t>(body,0x50))return false;
    const auto* const shape=At<const unsigned char*>(body,0x78);
    if(!shape)return false;
    const unsigned shapeType=shape[0x18];
    if(shapeType>=32u || !At<const void*>(shapeTable,static_cast<std::size_t>(shapeType)*0x100+0x18))return false;
    outBody=body;
    return true;
}

// Bit-exact replica of hknpWorld::setBodyTransform (0xE51570 -> 0xDB0660 -> 0xDB0F15) for a detached,
// unlinked, static compound child proxy body when world listener heads and world+0x4B8 are empty.
// Touches zero shared world state: reads immutable world/shape constants and writes exclusively to `body`.
// Returns false on any unexpected state so the caller falls back to stock vt+0x88 serially.
inline bool EligibleDetachedStaticBody(const Stock& s,unsigned char* world18,unsigned id,unsigned char*& outBody) noexcept {
    unsigned char* bodies=nullptr;
    const unsigned char* shapeTable=nullptr;
    return WorldAllowsParallelCommit(s,world18,bodies,shapeTable) && EligibleBodySlot(bodies,shapeTable,id,outBody);
}

inline bool UpdateDetachedStaticBody(const Stock& s,unsigned char* world18,unsigned char* body,
                                     const void* matrix,const double* posDouble) noexcept {
    // 0xE515AF..0xE51633: tolerance early-out (rotation via 0x989580, double position split at body+0x30/+0x40).
    const __m128 p30=_mm_loadu_ps(reinterpret_cast<const float*>(body+0x30));
    const __m128 p40=_mm_loadu_ps(reinterpret_cast<const float*>(body+0x40));
    const __m128d sumLo=_mm_add_pd(_mm_cvtps_pd(p40),_mm_cvtps_pd(p30));
    const __m128d sumHi=_mm_add_pd(_mm_cvtps_pd(_mm_shuffle_ps(p40,p40,0x4E)),
                                   _mm_cvtps_pd(_mm_shuffle_ps(p30,p30,0x4E)));
    const float epsFlt=s.poseEpsFlt;
    if(s.poseApproxEq(body,matrix,&epsFlt)) {
        const __m128d dLo=_mm_sub_pd(sumLo,_mm_loadu_pd(posDouble));
        const __m128d dHi=_mm_sub_pd(sumHi,_mm_loadu_pd(posDouble+2));
        const __m128d epsDbl=_mm_set1_pd(s.poseEpsDbl);
        const __m128i absLo=_mm_srli_epi64(_mm_slli_epi64(_mm_castpd_si128(dLo),1),1);
        const __m128i absHi=_mm_srli_epi64(_mm_slli_epi64(_mm_castpd_si128(dHi),1),1);
        const int mLo=_mm_movemask_pd(_mm_cmple_pd(_mm_castsi128_pd(absLo),epsDbl));
        const int mHi=_mm_movemask_pd(_mm_cmple_pd(_mm_castsi128_pd(absHi),epsDbl));
        if((((mHi<<2)|mLo)&7)==7)return true;
    }
    // 0xE51656..0xE5167E + 0xDB06BA + 0xDB0F15..0xDB0FA2。先在副本上完成所有可能
    // 访问外部数据的计算。否则中途异常后，串行补交会在 0xE51633 看到新姿态而提前返回。
    alignas(16) unsigned char next[0xB0];
    std::memcpy(next,body,sizeof(next));
    s.bodyWritePose(next,matrix,posDouble);
    const std::uint16_t flags58=static_cast<std::uint16_t>(At<std::uint16_t>(next,0x58)|0x80u);
    std::memcpy(next+0x58,&flags58,2);
    s.bodyUpdateInv(next);
    const auto* const shape=At<const unsigned char*>(next,0x78);
    const auto* const table=*s.shapeFunctions;
    using ComputeAabbFn=void(*)(const void*,const void*,float*);
    const auto computeAabb=At<ComputeAabbFn>(table,static_cast<std::size_t>(shape[0x18])*0x100+0x18);
    alignas(16) float aabb[8];
    computeAabb(shape,next,aabb);
    const auto* const world=world18-0x18;
    const __m128 margin=_mm_mul_ps(_mm_loadu_ps(reinterpret_cast<const float*>(world+0x5F0)),s.halfVec);
    const __m128 lo=_mm_sub_ps(_mm_load_ps(aabb),margin);
    const __m128 hi=_mm_add_ps(margin,_mm_load_ps(aabb+4));
    const __m128 shLo=_mm_shuffle_ps(lo,lo,0xA4);
    const __m128 hiLoZ=_mm_unpackhi_ps(hi,shLo);
    const __m128 packed=_mm_shuffle_ps(hi,hiLoZ,0xC4);
    _mm_store_ps(reinterpret_cast<float*>(next+0x60),packed);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(next+0x70),_mm_castps_si128(lo));
    __m128 m16=_mm_mul_ps(_mm_loadu_ps(reinterpret_cast<const float*>(world+0x5D0)),margin);
    m16=_mm_max_ps(m16,_mm_setzero_ps());
    m16=_mm_min_ps(m16,s.maxU16Vec);
    const std::uint16_t ax=static_cast<std::uint16_t>(_mm_cvtsi128_si32(_mm_cvttps_epi32(m16)));
    std::memcpy(next+0x90,&ax,2);
    std::memcpy(next+0x92,&ax,2);

    // 只发布原版写的 118 字节。逆变换占前三行的 W 和 +A0 的四元数，保留 +3C、+4C。
    std::atomic_signal_fence(std::memory_order_seq_cst);
    std::memcpy(body,next,0x3C);
    std::memcpy(body+0x40,next+0x40,12);
    std::memcpy(body+0x58,next+0x58,2);
    std::memcpy(body+0x60,next+0x60,24);
    std::memcpy(body+0x90,next+0x90,4);
    std::memcpy(body+0xA0,next+0xA0,16);
    return true;
}

// 提交：游戏线程，照原版 0x6ED800 + 0x109B80 的顺序回放写操作。prefetch 保留 0x6EDC0C 补丁的效果；
// 节点的 vt+0x88 就是 0xE51570，0xE51651 / 0xE51683 两处补丁照旧生效。
// `skipCommitted`: true when the parallel detached-body pass already wrote committed actions/nodes.
template<bool SkipCommitted=false>
inline void Commit(const Stock& s,unsigned char* c,const Result& r,BodyStats& stats,
                   bool allActionsDone,bool allNodesDone,float dt) noexcept {
    const bool prepared=r.rotationCsr && r.rotationCsr==RotationControls(s);
    bool skipLock=false,skipActions=false,skipNodes=false;
    if constexpr(SkipCommitted) {
        skipActions=allActionsDone;
        skipNodes=allNodesDone;
        skipLock=allActionsDone && allNodesDone;
    } else {
        (void)allActionsDone;(void)allNodesDone;
    }
    void* const lockArg=skipLock ? nullptr : At<void*>(At<unsigned char*>(c,kCOwner),0x58);
    if(!skipLock)s.lock(lockArg);
    if(!skipActions) {
        for(unsigned i=0;i<r.actionCount;++i) {
            const Action& a=r.actions[i];
            if(a.mode==2) {
                if(Unchanged(s,a,stats)){++stats.unchanged;continue;}
                if(prepared) {
                    // MoveTo still handles both the active-body velocity
                    // path and the detached-body world transform in order.
                    s.bodyMove(a.target,a.m+12,a.rotation,dt);
                    ++stats.prepared;
                } else {
                    s.bodySetTransform(a.target,a.m,dt);
                    ++stats.native;
                }
            } else {
                if constexpr(SkipCommitted)if(a.committed)continue;
                const auto* const nodeBody=At<const char*>(a.target,kNodeBody);
                _mm_prefetch(nodeBody+kBodyId,_MM_HINT_T0);
                _mm_prefetch(nodeBody+kBodyHolder,_MM_HINT_T0);
                s.setNodeMatrix(c+kCCompound,a.target,a.m);
            }
        }
    }
    auto* const k=c+kCCompound;
    if(At<void*>(k,kKWorldBody)) {
        if(!r.compound)s.compoundUpdate(k);   // 计算时还没有世界刚体：交给原版现算
        else {
            if(!skipNodes) {
                for(unsigned i=0;i<r.nodeCount;++i) {
                    if constexpr(SkipCommitted)if(r.nodes[i].committed)continue;
                    auto* const n=static_cast<unsigned char*>(r.nodes[i].node);
                    std::memcpy(n+kNodeBox,r.nodes[i].box,sizeof(r.nodes[i].box));
                    void* const body=At<void*>(n,kNodeBody);
                    auto* const w18=Holder(body)+0x18;
                    At<SetPose>(At<void*>(w18,0),0x88)(w18,At<unsigned>(body,kBodyId),
                        r.nodes[i].matrix ? r.nodes[i].matrix : n+kNodeMatrix,r.nodes[i].position,1);
                }
            }
            void* const worldBody=At<void*>(k,kKWorldBody);
            if(r.any) {
                s.bodyActivate(worldBody);
                alignas(16) float box[8];
                std::memcpy(box,r.aabb,sizeof(box));
                s.shapeSetAabb(At<void*>(k,kKShape),box);
                std::memcpy(k+kKAabb,box,sizeof(box));
            } else s.bodyDeactivate(worldBody);
            k[kKDone]=1;
        }
    }
    if(!skipLock)s.unlock(lockArg);
}

// Lock-free per-flush uniqueness table for parallel detached-body commit.
// Early claims use bounded probes. Flush checks the batch size before allowing any parallel write.
// Pass 1 returns each slot index so Pass 2 verifies exclusivity in one direct array load (zero re-hashing).
struct alignas(64) CommitClaimTable {
    static constexpr unsigned kSlots=262144,kMask=kSlots-1;
    static constexpr std::uint32_t kInvalidSlot=0xFFFFFFFFu;
    std::atomic<std::uint64_t> nodes[kSlots]{};   // [62..55]=gen8, [54]=conflict, [53..43]=taskIdx11, [42..0]=ptr>>4
    std::atomic<std::uint64_t> bodies[kSlots]{};  // [63..48]=gen16, [47..1]=ptr>>1, [0]=conflict
    std::uint8_t nodeGen=0;
    std::uint16_t bodyGen=0;
    alignas(64) std::atomic<bool> overflow{false};
#ifdef OBJMT_TEST
    void(*beforeBegin)()=nullptr;
#endif

    void Begin() noexcept {
#ifdef OBJMT_TEST
        if(beforeBegin)beforeBegin();
#endif
        if(++nodeGen==0) {
            for(auto& x:nodes)x.store(0,std::memory_order_relaxed);
            nodeGen=1;
        }
        if(++bodyGen==0) {
            for(auto& x:bodies)x.store(0,std::memory_order_relaxed);
            bodyGen=1;
        }
        overflow.store(false,std::memory_order_relaxed);
    }
    static unsigned HashPtr(std::uintptr_t v) noexcept {
        v=(v>>4)*0x9E3779B97F4A7C15ull;
        return static_cast<unsigned>(v>>46)&kMask;
    }
    std::uint32_t ClaimNode(const void* p,unsigned taskIdx) noexcept {
        const auto addr=reinterpret_cast<std::uintptr_t>(p);
        if(!addr || (addr&15u)!=0 || addr>=(std::uintptr_t{1}<<47) || taskIdx>=2048u) {
            overflow.store(true,std::memory_order_relaxed);
            return kInvalidSlot;
        }
        const std::uint64_t key=addr>>4;
        const std::uint64_t want=(static_cast<std::uint64_t>(nodeGen)<<55)|
                                 (static_cast<std::uint64_t>(taskIdx&0x7FFu)<<43)|key;
        unsigned slot=HashPtr(addr);
        for(unsigned probe=0;probe<256;++probe,slot=(slot+1)&kMask) {
            std::uint64_t cur=nodes[slot].load(std::memory_order_relaxed);
            for(;;) {
                if((cur>>55)!=nodeGen) {
                    if(nodes[slot].compare_exchange_weak(cur,want,std::memory_order_relaxed))
                        return static_cast<std::uint32_t>(slot);
                    continue;
                }
                if((cur&0x000007FFFFFFFFFFull)==key) {
                    if(((cur>>43)&0x7FFu)!=taskIdx && !(cur&(std::uint64_t{1}<<54)))
                        nodes[slot].fetch_or(std::uint64_t{1}<<54,std::memory_order_relaxed);
                    return static_cast<std::uint32_t>(slot);
                }
                break;
            }
        }
        overflow.store(true,std::memory_order_relaxed);
        return kInvalidSlot;
    }
    bool NodeExclusiveSlot(std::uint32_t slot,unsigned taskIdx) const noexcept {
        if(slot>=kSlots)return false;
        const std::uint64_t cur=nodes[slot].load(std::memory_order_relaxed);
        return (cur>>55)==nodeGen && !(cur&(std::uint64_t{1}<<54)) && ((cur>>43)&0x7FFu)==taskIdx;
    }
    std::uint32_t ClaimBody(const void* p,bool forceConflict) noexcept {
        const auto addr=reinterpret_cast<std::uintptr_t>(p);
        if(!addr || (addr&1u)!=0 || addr>=(std::uintptr_t{1}<<48)) {
            overflow.store(true,std::memory_order_relaxed);
            return kInvalidSlot;
        }
        const std::uint64_t tag=(static_cast<std::uint64_t>(bodyGen)<<48)|addr;
        const std::uint64_t want=tag|(forceConflict ? 1ull : 0ull);
        unsigned slot=HashPtr(addr);
        for(unsigned probe=0;probe<256;++probe,slot=(slot+1)&kMask) {
            std::uint64_t cur=bodies[slot].load(std::memory_order_relaxed);
            for(;;) {
                if((cur>>48)!=bodyGen) {
                    if(bodies[slot].compare_exchange_weak(cur,want,std::memory_order_relaxed))
                        return static_cast<std::uint32_t>(slot);
                    continue;
                }
                if((cur&~1ull)==tag) {
                    if(!(cur&1ull))bodies[slot].fetch_or(1ull,std::memory_order_relaxed);
                    return static_cast<std::uint32_t>(slot);
                }
                break;
            }
        }
        overflow.store(true,std::memory_order_relaxed);
        return kInvalidSlot;
    }
    bool BodyExclusiveSlot(std::uint32_t slot) const noexcept {
        if(slot>=kSlots)return false;
        const std::uint64_t cur=bodies[slot].load(std::memory_order_relaxed);
        return (cur>>48)==bodyGen && (cur&1ull)==0;
    }
};

// ---- 待提交集合（指针开放寻址，按代清空）----
struct PendingSet {
    static constexpr unsigned kSlots=8192;
    struct Slot { const void* key; unsigned gen; };
    Slot slots[kSlots]{};
    unsigned gen=1;
    static unsigned Hash(const void* p) noexcept {auto v=reinterpret_cast<std::uintptr_t>(p);v^=v>>17;v*=0x9E3779B97F4A7C15ull;return static_cast<unsigned>(v>>40);}
    bool Contains(const void* p) const noexcept {
        for(unsigned i=Hash(p),n=0;n<kSlots;++n,++i) {const Slot& s=slots[i%kSlots];if(s.gen!=gen)return false;if(s.key==p)return true;}
        return false;
    }
    bool Insert(const void* p) noexcept {   // false：已在里面
        for(unsigned i=Hash(p),n=0;n<kSlots;++n,++i) {
            Slot& s=slots[i%kSlots];
            if(s.gen!=gen){s.key=p;s.gen=gen;return true;}
            if(s.key==p)return false;
        }
        return false;
    }
    void Clear() noexcept {if(++gen==0){std::memset(slots,0,sizeof(slots));gen=1;}}
};

// ---- 引擎 ----
struct Stats {
    unsigned spanDirect=0;
    unsigned registered=0,inlineCalls=0,committed=0,handedBack=0,faults=0,overflows=0,ranByGame=0,shadowed=0,mismatches=0;
    unsigned batteries=0,attachments=0,preparedNodes=0,parallelFlushes=0;
    std::atomic<unsigned> parallelNodes{0};
    BodyStats bodies{},syncBodies{};
    unsigned vehicleCalls=0,fortressCalls=0;
    unsigned heldSignals=0,wakeCalls=0;
    unsigned watched=0;
    unsigned captures=0,captureFallback=0,capturedParts=0,capturedNodes=0,poseAdvanced=0,captureChecked=0;
    unsigned audited=0,changedOwn=0,changedLate=0,auditLost=0;
    static constexpr unsigned kLateSamples=8;
    unsigned lateOwners[kLateSamples]{};
    unsigned flushes[static_cast<unsigned>(Reason::kCount)]{};
    long long commitTicks=0,waitTicks=0;
    std::atomic<long long> computeTicks{0};
    void Reset() noexcept {
        spanDirect=registered=inlineCalls=committed=handedBack=faults=overflows=ranByGame=shadowed=mismatches=0;
        batteries=attachments=preparedNodes=parallelFlushes=0;parallelNodes.store(0,std::memory_order_relaxed);
        bodies={};syncBodies={};
        vehicleCalls=fortressCalls=0;
        heldSignals=wakeCalls=watched=0;
        captures=captureFallback=capturedParts=capturedNodes=poseAdvanced=captureChecked=0;
        audited=changedOwn=changedLate=auditLost=0;
        for(auto& rva:lateOwners)rva=0;
        for(auto& f:flushes)f=0;
        commitTicks=waitTicks=0;computeTicks.store(0,std::memory_order_relaxed);
    }
};

// A query can recycle the entire task arena before the end of slot 5.
// Keep only part indices and values across that boundary, never a bind or bone pointer.
struct PoseCommitAudit {
    struct Bone {std::size_t part;BonePose value;};
    struct Sample {
        const unsigned char* c;
        std::size_t begin,end;
        const void* owner;
        unsigned bodyId,ownerRva;
    };
    std::vector<Bone> bones;
    std::vector<Sample> samples;
    const void*(*bodyOwner)(unsigned)=nullptr;
    const unsigned char* imageBase=nullptr;
    unsigned imageSize=0;
    bool enabled=false,awaiting=false;
    std::size_t drained=0;

    void Track(const unsigned char* c,const Result& r,const CapturedPose& copy) {
        const auto* parts=At<const unsigned char*>(c,kCParts);
        Sample sample{c,bones.size(),bones.size()+r.actionCount,nullptr,0,0};
        for(unsigned i=0;i<r.actionCount;++i) {
            const auto* p=static_cast<const unsigned char*>(r.actions[i].part);
            bones.push_back({static_cast<std::size_t>(p-parts)/kPartStride,copy.bones[i]});
            // kCOwner is the physics interface. Body property zero names the scene object.
            if(!sample.owner && bodyOwner) {
                const auto* body=At<const void*>(p,kPartBody);
                if(!body)continue;
                sample.bodyId=At<unsigned>(body,kBodyId);
                sample.owner=bodyOwner(sample.bodyId);
                if(sample.owner) {
                    const auto vt=At<std::uintptr_t>(sample.owner,0);
                    const auto rva=vt-reinterpret_cast<std::uintptr_t>(imageBase);
                    if(rva<imageSize)sample.ownerRva=static_cast<unsigned>(rva);
                }
            }
        }
        samples.push_back(sample);
        awaiting=true;
    }
    enum class Comparison { Same,Changed,Missing };
    Comparison Compare(const Sample& sample,bool update) noexcept {
        if(sample.begin==sample.end)return Comparison::Same;
        const auto* parts=At<const unsigned char*>(sample.c,kCParts);
        const auto count=At<std::uint64_t>(sample.c,kCPartCount);
        auto result=Comparison::Same;
        for(auto i=sample.begin;i<sample.end;++i) {
            auto& b=bones[i];
            if(!parts || b.part>=count)return Comparison::Missing;
            const auto* bind=At<const void*>(parts+b.part*kPartStride,kPartBind);
            const auto* slot=bind ? At<const void*>(bind,0x40) : nullptr;
            const auto* bone=slot ? At<const unsigned char*>(slot,0) : nullptr;
            if(!bone)return Comparison::Missing;
            if(std::memcmp(b.value.matrix,bone+0xB0,sizeof(b.value.matrix))) {
                if(!update)return Comparison::Changed;
                result=Comparison::Changed;
                std::memcpy(b.value.matrix,bone+0xB0,sizeof(b.value.matrix));
            }
        }
        return result;
    }
    void Boundary(Stats& stats) noexcept {
        if(!awaiting)return;
        awaiting=false;
        const auto result=Compare(samples.back(),true);
        if(result==Comparison::Changed)++stats.changedOwn;
        if(result==Comparison::Missing) {
            ++stats.auditLost;
            bones.resize(samples.back().begin);
            samples.pop_back();
        }
    }
    void Finish(Stats& stats) noexcept {
        Boundary(stats);
        for(std::size_t i=0;i<samples.size();++i) {
            const auto& s=samples[i];
            // After an intervening flush a deletion may have retired the container.
            // Check the full body id before following any pointer from that batch.
            if(i<drained && s.begin!=s.end && (!s.owner || bodyOwner(s.bodyId)!=s.owner)) {
                ++stats.auditLost;
                continue;
            }
            const auto result=Compare(s,false);
            if(result==Comparison::Missing){++stats.auditLost;continue;}
            ++stats.audited;
            if(result==Comparison::Same)continue;
            if(stats.changedLate<Stats::kLateSamples)stats.lateOwners[stats.changedLate]=s.ownerRva;
            ++stats.changedLate;
        }
        drained=0;
        samples.clear();
        bones.clear();
    }
};

struct Engine {
    unsigned span=1;
    static constexpr unsigned kMaxTasks=2048,kMaxThreads=8,kCommitChunk=16,kParallelMinNodes=1024,kParallelMinTasks=64;
    static constexpr std::size_t kArenaBytes=std::size_t{24}<<20,kShadowArenaBytes=std::size_t{2}<<20;
    struct alignas(64) Task {
        unsigned char* c;
        unsigned mxcsr,span;
        std::atomic<unsigned> done;
#ifdef OBJMT_TEST
        DWORD ranOn;
#endif
        Result r;
        Result* shadow;
        CapturedPose inputs;
        void* claimedWorldBody;
        bool captured,shadowFailed,allActionsDone,allNodesDone,claimed,tailDone,quiet;
    };

    Stock stock{};
    Task* tasks=nullptr;
    Arena arena,shadowArena;
    PendingSet* pendingSet=nullptr;
    CommitClaimTable* claimTable=nullptr;
    // 队列：bit 48.. 代，bit 24..47 已发布，bit 0..23 已认领。工作线程 CAS 认领，代号防止跨 flush 的旧 CAS 成功。
    // Claimants modify queue, and the arena bumps on every task. Keep
    // both off the idle workers' polling line, and pending's gate line
    // away from active so registration does not disturb spinning readers.
    alignas(64) std::atomic<std::uint64_t> queue{0};
    // Parallel commit queue: bit 48..63 gen16, bit 46..47 phase (0=idle,1=claim,2=write), bit 24..45 total, bit 0..23 claimed.
    alignas(64) std::atomic<std::uint64_t> commitQueue{0};
    // Read-mostly phase indicator on its own cache line (written only by game thread at pass boundaries)
    // so early-finishing workers wait for pass 2 without polling commitQueue during active CAS claims.
    alignas(64) std::atomic<unsigned> commitPhase{0};
    alignas(64) std::atomic<unsigned> commitPending{0};
    alignas(64) std::atomic<bool> commitFault{false};
    std::atomic<bool> quietTail{false};
    bool claimAhead=false;
    bool foldCommit=true;   // false: claims and unchanged tails stay in the commit pass, for a comparison in one run
#ifdef OBJMT_TEST
    void(*beforeClaim)(unsigned)=nullptr;
    enum class Point { beforeRegister, registered, beforeWait, leavingWatch };
    void(*pauseAt)(Engine&,Point)=nullptr;
    std::atomic<unsigned> waiting{0};
#endif
    std::uint16_t commitGen=0;
    alignas(64) volatile std::uint32_t pending=0;   // 已登记未提交的任务数（cave 的快速路径读）
    alignas(64) std::atomic<bool> active{false},stop{false};
    // 窗口内没活的工作线程：自旋 kSpin 次后睡在 nap 上（不空转抢核：实机 stress:100 里 8 个线程空转各吃 26% 核，
    // 把 ai::World / Havok / 游戏线程的超线程兄弟拖慢，2026-11-27）。sleepers 是睡着且还没人叫的个数；叫醒方
    // CAS 减一后 ReleaseSemaphore，线程醒来不再减。跨窗口沿用同一个等待队列，按未认领任务量唤醒。
    static constexpr unsigned kSpin=256,kWakeBatch=8,kSmallPose=32;
    HANDLE nap=nullptr;
    alignas(64) std::atomic<int> sleepers{0};
    // One worker stays up while the window is open: a small pose then needs no system call to be taken. One only: eight
    // spinning threads slowed the game thread's hyper-thread siblings (kSpin above).
    static constexpr unsigned kWatchBacklog=16;
    alignas(64) std::atomic<bool> watch{false};
    std::atomic<bool> watchOn{false};   // game thread, between windows
    HANDLE threads[kMaxThreads]{};
    unsigned threadCount=0;
    DWORD gameThread=0;
    bool open=false,inFlush=false,disabled=false;   // disabled：出过一次异常，此后全交原版
    unsigned shadowEvery=0,shadowTick=0;
    bool measure=false;   // frozen at Open until every published task has finished
    // 回调（可空）：工作线程异常（在 __except 过滤器里调，写 minidump）；影子比对不一致。
    void(*onFault)(EXCEPTION_POINTERS*,void* container)=nullptr;
    void(*onMismatch)(void* container,const char* what,const char* when)=nullptr;
    Stats stats;
    PoseCommitAudit audit;

    static unsigned Claimed(std::uint64_t q) noexcept {return static_cast<unsigned>(q&0xFFFFFF);}
    static unsigned Published(std::uint64_t q) noexcept {return static_cast<unsigned>((q>>24)&0xFFFFFF);}

    bool Init(unsigned char* image,unsigned workers) noexcept {
        stock=ResolveStock(image);
        constexpr std::size_t taskBytes=sizeof(Task)*kMaxTasks;
        constexpr std::size_t claimOffset=(taskBytes+sizeof(PendingSet)+63)&~std::size_t{63};
        constexpr auto header=(claimOffset+sizeof(CommitClaimTable)+4095)&~std::size_t{4095};
        auto* const mem=static_cast<unsigned char*>(VirtualAlloc(nullptr,header+kArenaBytes+kShadowArenaBytes,
                                                                 MEM_RESERVE,PAGE_READWRITE));
        if(!mem)return false;
        if(!VirtualAlloc(mem,header,MEM_COMMIT,PAGE_READWRITE)){VirtualFree(mem,0,MEM_RELEASE);return false;}
        tasks=reinterpret_cast<Task*>(mem);
        for(unsigned i=0;i<kMaxTasks;++i)new(tasks+i) Task{};
        pendingSet=new(mem+taskBytes) PendingSet();
        claimTable=new(mem+claimOffset) CommitClaimTable();
        arena.Attach(mem+header,kArenaBytes);
        shadowArena.Attach(arena.base+kArenaBytes,kShadowArenaBytes);
        // Keep the first dispatch allocation-free in ordinary battles.
        // Under pressure a smaller first request can still succeed.
        arena.Grow(4*Arena::kBlock);
        if(shadowEvery)shadowArena.Grow(Arena::kBlock);
        nap=CreateSemaphoreW(nullptr,0,kMaxThreads,nullptr);
        if(!nap){ReleaseStorage();return false;}
        if(workers>kMaxThreads)workers=kMaxThreads;
        for(unsigned i=0;i<workers;++i) {
            threads[threadCount]=CreateThread(nullptr,256*1024,&Worker,this,0,nullptr);
            if(threads[threadCount])++threadCount;
        }
        claimTable->Begin();
        return true;
    }
    void ReleaseStorage() noexcept {
        if(!tasks)return;
        for(unsigned i=0;i<kMaxTasks;++i)tasks[i].~Task();
        pendingSet->~PendingSet();
        claimTable->~CommitClaimTable();
        VirtualFree(tasks,0,MEM_RELEASE);
        tasks=nullptr;pendingSet=nullptr;claimTable=nullptr;
        arena.Attach(nullptr,0);
        shadowArena.Attach(nullptr,0);
    }
    void Shutdown() noexcept {   // 只给测试用：游戏里线程随进程走
        stop.store(true);
        WakeAll();
        for(unsigned i=0;i<threadCount;++i){WaitForSingleObject(threads[i],INFINITE);CloseHandle(threads[i]);}
        threadCount=0;
        if(nap){CloseHandle(nap);nap=nullptr;}
        ReleaseStorage();
    }

    // 跑一个已认领的任务（工作线程或游戏线程）。
    void Run(unsigned index) noexcept {
        Task& t=tasks[index];
        const unsigned saved=_mm_getcsr();
        _mm_setcsr(t.mxcsr);
        if(measure) {
            LARGE_INTEGER a,b;
            QueryPerformanceCounter(&a);
            t.r.status=Calculate(t);
            QueryPerformanceCounter(&b);
            stats.computeTicks.fetch_add(b.QuadPart-a.QuadPart,std::memory_order_relaxed);
        } else t.r.status=Calculate(t);
        _mm_setcsr(saved);
        if(t.r.status==kOk && !t.captured && claimAhead && threadCount && stock.parallelCommit)
            ClaimEarly(index);
#ifdef OBJMT_TEST
        t.ranOn=GetCurrentThreadId();
#endif
        t.done.store(1,std::memory_order_release);
    }
    void ClaimEarly(unsigned index) noexcept {
        Task& t=tasks[index];
        __try {
            t.r.status=kOk;
#ifdef OBJMT_TEST
            if(beforeClaim)beforeClaim(index);
#endif
            CommitClaimTask(index);
            t.claimed=true;
        } __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION ?
                   EXCEPTION_EXECUTE_HANDLER : Filter(GetExceptionInformation(),t.c)) {
            // The world can replace the body array during the window. Discard even
            // partial claims and use the live array at serial commit.
            claimTable->overflow.store(true,std::memory_order_relaxed);
            t.claimed=false;
            if(GetExceptionCode()!=EXCEPTION_ACCESS_VIOLATION)t.r.status=kFault;
        }
    }
    unsigned Calculate(Task& t) noexcept {
        if(!t.captured)return Guarded(t.c,t.r,arena);
        __try {
            return ComputeCaptured(stock,t.r,t.inputs);
        } __except(Filter(GetExceptionInformation(),t.c)) {
            return kFault;
        }
    }
    unsigned Freeze(Task& t) noexcept {
        __try {
            return Capture(stock,t.c,t.r,t.inputs,arena);
        } __except(Filter(GetExceptionInformation(),t.c)) {
            return kFault;
        }
    }
    unsigned Guarded(unsigned char* c,Result& r,Arena& a) noexcept {
        __try {
            return Compute(stock,c,r,a);
        } __except(Filter(GetExceptionInformation(),c)) {
            return kFault;
        }
    }
    int Filter(EXCEPTION_POINTERS* info,void* c) noexcept {
        if(onFault)onFault(info,c);
        return EXCEPTION_EXECUTE_HANDLER;
    }
    bool TryClaim(unsigned& index) noexcept {
        std::uint64_t q=queue.load(std::memory_order_acquire);
        while(Claimed(q)<Published(q)) {
            if(queue.compare_exchange_weak(q,q+1,std::memory_order_acq_rel,std::memory_order_acquire)){index=Claimed(q);return true;}
        }
        return false;
    }
    bool Backlog() const noexcept {
        const std::uint64_t q=queue.load(std::memory_order_seq_cst);
        if(Claimed(q)<Published(q))return true;
        const std::uint64_t cq=commitQueue.load(std::memory_order_seq_cst);
        const unsigned phase=static_cast<unsigned>((cq>>46)&3u);
        const unsigned total=static_cast<unsigned>((cq>>24)&0x3FFFFFu);
        const unsigned at=static_cast<unsigned>(cq&0xFFFFFFu);
        return phase!=0 && at<total;
    }
    void* Mode2Body(void* target) const noexcept {
        if(!target)return nullptr;
        auto* const w=Holder(target)+0x18;
        if(At<const void*>(At<const void*>(w,0),0x88)!=stock.worldSetPose)return nullptr;
        auto* const bodies=At<unsigned char*>(w,0x20);
        return bodies ? bodies+std::size_t{At<unsigned>(target,kBodyId)&0xFFFFFFu}*0xB0 : nullptr;
    }
    // Keep the expensive world checks local to one task and one pass. Never
    // carry world table pointers across the compute / commit barrier.
    struct BodyLookup {
        unsigned char *world=nullptr,*bodies=nullptr;
        const unsigned char* table=nullptr;
        bool allowed=false;
        unsigned char* Find(const Stock& s,unsigned char* w,unsigned id) noexcept {
            if(w!=world) {
                world=w;
                allowed=WorldAllowsParallelCommit(s,w,bodies,table);
            }
            unsigned char* ptr=nullptr;
            return allowed && EligibleBodySlot(bodies,table,id,ptr) ? ptr : nullptr;
        }
    };
    // Claiming never writes game memory. Record eligibility as well as the
    // actual addresses protected by the table, including mode-2 exclusions.
    void CommitClaimTask(unsigned taskIdx) noexcept {
        Task& t=tasks[taskIdx];
        t.allActionsDone=false;t.allNodesDone=false;
        if(t.r.status!=kOk || t.shadowFailed)return;
        t.quiet=!t.r.compound || t.r.any;
        for(unsigned j=0;j<t.r.actionCount;++j) {
            Action& a=t.r.actions[j];
            a.committed=0;a.nodeSlot=CommitClaimTable::kInvalidSlot;a.claimedBody=nullptr;
            if(a.mode==1) {
                a.nodeSlot=claimTable->ClaimNode(a.target,taskIdx);
            } else {
                t.quiet=false;
                a.claimedBody=Mode2Body(a.target);
                if(a.claimedBody)claimTable->ClaimBody(a.claimedBody,true);
            }
        }
        auto* const k=t.c+kCCompound;
        t.claimedWorldBody=At<void*>(k,kKWorldBody);
        if(!t.r.compound || !t.claimedWorldBody) {
            if(t.r.compound || t.claimedWorldBody)t.quiet=false;
            return;
        }
        const bool masked=(t.mxcsr&0x1F80u)==0x1F80u;
        BodyLookup lookup;
        for(unsigned j=0;j<t.r.nodeCount;++j) {
            if(j+4<t.r.nodeCount) {
                const auto* const nn=static_cast<const unsigned char*>(t.r.nodes[j+4].node);
                _mm_prefetch(reinterpret_cast<const char*>(nn+kNodeBody),_MM_HINT_T0);
            }
            NodeOut& o=t.r.nodes[j];
            o.committed=0;o.eligible=0;o.world18=nullptr;o.bodyPtr=nullptr;o.bodyId=0;
            // In compound objects actions[j] and nodes[j] typically target the same node within the same task;
            // reuse the already-claimed slot directly instead of probing the 2 MiB table a second time.
            if(j<t.r.actionCount && t.r.actions[j].mode==1 && t.r.actions[j].target==o.node)
                o.nodeSlot=t.r.actions[j].nodeSlot;
            else o.nodeSlot=claimTable->ClaimNode(o.node,taskIdx);
            o.bodySlot=CommitClaimTable::kInvalidSlot;
            if(!masked){t.quiet=false;continue;}
            auto* const n=static_cast<unsigned char*>(o.node);
            void* const body=At<void*>(n,kNodeBody);
            if(!body){t.quiet=false;continue;}
            auto* const world18=Holder(body)+0x18;
            const unsigned id=At<unsigned>(body,kBodyId);
            if(auto* const bodyPtr=lookup.Find(stock,world18,id)) {
                o.world18=world18;o.bodyPtr=bodyPtr;o.bodyId=id;o.eligible=1;
                o.bodySlot=claimTable->ClaimBody(bodyPtr,false);
            } else t.quiet=false;
        }
    }
    bool Recheck(const Task& t) const noexcept {
        const Result& r=t.r;
        void* const wb=At<void*>(t.c+kCCompound,kKWorldBody);
        if((wb!=nullptr)!=r.compound || wb!=t.claimedWorldBody)return false;
        for(unsigned j=0;j<r.actionCount;++j) {
            const Action& a=r.actions[j];
            if(a.target!=At<void*>(a.part,a.mode==1 ? kPartNode : kPartBody))return false;
            if(a.mode==2 && a.claimedBody!=Mode2Body(a.target))return false;
        }
        if((t.mxcsr&0x1F80u)!=0x1F80u)return true; // all nodes remain serial
        BodyLookup lookup;
        for(unsigned j=0;j<r.nodeCount;++j) {
            const NodeOut& o=r.nodes[j];
            void* const body=At<void*>(o.node,kNodeBody);
            if(!body) {
                if(o.eligible)return false;
                continue;
            }
            auto* const w=Holder(body)+0x18;
            const unsigned id=At<unsigned>(body,kBodyId);
            if(o.eligible && (w!=o.world18 || id!=o.bodyId))return false;
            // An ineligible node becoming eligible can alias an exclusive writer too.
            if(lookup.Find(stock,w,id)!=o.bodyPtr)return false;
        }
        return true;
    }
    void VerifyClaim(unsigned index) noexcept {
        Task& t=tasks[index];
        if(t.r.status==kOk && !t.shadowFailed) {
            if(!t.claimed)CommitClaimTask(index);
            else if(!Recheck(t))claimTable->overflow.store(true,std::memory_order_relaxed);
            if(t.quiet)return;
        }
        if(quietTail.load(std::memory_order_relaxed))quietTail.store(false,std::memory_order_relaxed);
    }
    bool TailUnchanged(void* body,const unsigned char* shape,const float* box) const noexcept {
        // 0xDA08E0 ignores both W lanes. Ordered comparisons reject NaNs.
        const auto lo=_mm_cmpeq_ps(_mm_loadu_ps(reinterpret_cast<const float*>(shape+0x40)),_mm_load_ps(box));
        const auto hi=_mm_cmpeq_ps(_mm_loadu_ps(reinterpret_cast<const float*>(shape+0x50)),_mm_load_ps(box+4));
        if((_mm_movemask_ps(_mm_and_ps(lo,hi))&7)!=7 || At<float>(shape,0x20)!=0.0f)return false;
        auto* const h=Holder(body);
        const void* const vt=At<const void*>(h,0x20);
        if(!stock.reader || vt!=stock.reader || At<decltype(stock.isAdded)>(vt,0x70)!=stock.isAdded)return false;
        const unsigned id=At<unsigned>(body,kBodyId);
        if(stock.isAdded(h+0x20,id))return true;
        const int i=At<const int*>(h,0x138)[id&0xFFFFFFu];
        return i!=-1 && At<const int*>(h,0x128)[std::ptrdiff_t{i}*3+1]!=-1;
    }
    // Pass 2 (write) for task `taskIdx`: publish exclusive mode-1 node matrices, node boxes,
    // and detached static hknpBody transforms/AABBs directly in parallel.
    void CommitWriteTask(unsigned taskIdx) noexcept {
        Task& t=tasks[taskIdx];
        if(t.r.status!=kOk || t.shadowFailed)return;
        const unsigned saved=_mm_getcsr();
        __try {
            _mm_setcsr(t.mxcsr);
            WriteClaimed(t,taskIdx);
        } __finally {
            _mm_setcsr(saved);
        }
    }
    void WriteClaimed(Task& t,unsigned taskIdx) noexcept {
        bool allAct=true;
        for(unsigned j=0;j<t.r.actionCount;++j) {
            Action& a=t.r.actions[j];
            if(a.mode!=1){allAct=false;continue;}
            if(claimTable->NodeExclusiveSlot(a.nodeSlot,taskIdx)) {
                stock.setNodeMatrix(t.c+kCCompound,a.target,a.m);
                a.committed=1;
            } else allAct=false;
        }
        t.allActionsDone=allAct;
        auto* const k=t.c+kCCompound;
        if(t.r.compound && At<void*>(k,kKWorldBody)) {
            unsigned doneNodes=0;
            bool allNod=true;
            for(unsigned j=0;j<t.r.nodeCount;++j) {
                if(j+4<t.r.nodeCount && t.r.nodes[j+4].bodyPtr) {
                    const char* const nb=reinterpret_cast<const char*>(t.r.nodes[j+4].bodyPtr);
                    _mm_prefetch(nb,_MM_HINT_T0);
                    _mm_prefetch(nb+0x40,_MM_HINT_T0);
                }
                NodeOut& o=t.r.nodes[j];
                if(!o.eligible || !claimTable->NodeExclusiveSlot(o.nodeSlot,taskIdx) ||
                   !claimTable->BodyExclusiveSlot(o.bodySlot)) {
                    allNod=false;
                    continue;
                }
                auto* const n=static_cast<unsigned char*>(o.node);
                std::memcpy(n+kNodeBox,o.box,sizeof(o.box));
                if(UpdateDetachedStaticBody(stock,o.world18,o.bodyPtr,o.matrix ? o.matrix : n+kNodeMatrix,o.position)) {
                    o.committed=1;
                    ++doneNodes;
                } else allNod=false;
            }
            t.allNodesDone=allNod;
            if(doneNodes)stats.parallelNodes.fetch_add(doneNodes,std::memory_order_relaxed);
            if(allAct && allNod && t.r.any && quietTail.load(std::memory_order_relaxed) &&
               TailUnchanged(At<void*>(k,kKWorldBody),At<const unsigned char*>(k,kKShape),t.r.aabb)) {
                std::memcpy(k+kKAabb,t.r.aabb,sizeof(t.r.aabb));
                k[kKDone]=1;
                t.tailDone=true;
            }
        }
    }
    void GuardedCommitRange(unsigned phase,unsigned begin,unsigned end) noexcept {
        for(unsigned i=begin;i<end;++i) {
            __try {
                if(phase==1)VerifyClaim(i);
                else CommitWriteTask(i);
            } __except(Filter(GetExceptionInformation(),tasks[i].c)) {
                commitFault.store(true,std::memory_order_release);
                break;
            }
        }
    }
    bool TryCommitWork(unsigned& donePhase) noexcept {
        const unsigned curPhase=commitPhase.load(std::memory_order_acquire);
        if(!curPhase || curPhase==donePhase)return false;
        std::uint64_t q=commitQueue.load(std::memory_order_acquire);
        for(;;) {
            const unsigned phase=static_cast<unsigned>((q>>46)&3u);
            const unsigned total=static_cast<unsigned>((q>>24)&0x3FFFFFu);
            const unsigned at=static_cast<unsigned>(q&0xFFFFFFu);
            if(!phase || at>=total){donePhase=curPhase;return false;}
            const unsigned rem=total-at;
            const unsigned div=threadCount*2u+2u;
            const unsigned want=rem/div;
            const unsigned chunk=want==0 ? 1u : (want<kCommitChunk ? want : kCommitChunk);
            const unsigned take=rem<chunk ? rem : chunk;
            if(commitQueue.compare_exchange_weak(q,q+take,std::memory_order_acq_rel,std::memory_order_acquire)) {
                if(!commitFault.load(std::memory_order_acquire))GuardedCommitRange(phase,at,at+take);
                commitPending.fetch_sub(take,std::memory_order_release);
                return true;
            }
        }
    }
    void PublishCommitPass(unsigned phase,unsigned n,bool wake) noexcept {
        ++commitGen;
        commitPending.store(n,std::memory_order_relaxed);
        const std::uint64_t q=(static_cast<std::uint64_t>(commitGen)<<48)|
                              (static_cast<std::uint64_t>(phase&3u)<<46)|
                              (static_cast<std::uint64_t>(n)<<24);
        commitQueue.store(q,std::memory_order_seq_cst);
        commitPhase.store((static_cast<unsigned>(commitGen)<<2)|(phase&3u),std::memory_order_seq_cst);
        if(wake)WakeFor(n);
        unsigned localDone=0;
        while(TryCommitWork(localDone)) {}
        unsigned spins=0;
        while(commitPending.load(std::memory_order_acquire)!=0) {
            if(++spins>=128){SwitchToThread();spins=0;}
            else _mm_pause();
        }
    }
    // Count both claimants and signalled-but-not-yet-running workers.
    // An idle thread registering after this check will see Backlog in Nap.
    void WakeFor(unsigned backlog) noexcept {
        if(!backlog || !threadCount)return;
        const unsigned wanted=1+(backlog-1)/kWakeBatch;
        const int keep=static_cast<int>(wanted>=threadCount ? 0u : threadCount-wanted);
        int s=sleepers.load(std::memory_order_seq_cst);
        while(s>keep) {
            if(sleepers.compare_exchange_weak(s,keep,std::memory_order_seq_cst)) {
                ++stats.wakeCalls;
                ReleaseSemaphore(nap,s-keep,nullptr);
                return;
            }
        }
    }
    void WakeAll() noexcept {
        const int s=sleepers.exchange(0,std::memory_order_seq_cst);
        if(s>0 && nap)ReleaseSemaphore(nap,s,nullptr);
    }
    // 睡在 nap 上，直到被叫醒；登记成睡眠者之后再看一次积压 / 停止，有就撤回（撤回不成说明已有人
    // 替它减过一，吃掉那次 Release）。
    void Nap() noexcept {
#ifdef OBJMT_TEST
        if(pauseAt)pauseAt(*this,Point::beforeRegister);
#endif
        sleepers.fetch_add(1,std::memory_order_seq_cst);
#ifdef OBJMT_TEST
        if(pauseAt)pauseAt(*this,Point::registered);
#endif
        if(Backlog() || stop.load(std::memory_order_seq_cst)) {
            int s=sleepers.load(std::memory_order_seq_cst);
            while(s>0 && !sleepers.compare_exchange_weak(s,s-1,std::memory_order_seq_cst)) {}
            if(s>0)return;
        }
#ifdef OBJMT_TEST
        ++waiting;
        if(pauseAt)pauseAt(*this,Point::beforeWait);
#endif
        WaitForSingleObject(nap,INFINITE);
#ifdef OBJMT_TEST
        --waiting;
#endif
    }
    static DWORD WINAPI Worker(void* self) noexcept {
        auto* const e=static_cast<Engine*>(self);
        unsigned idle=0,donePhase=0;
        bool watching=false;
        while(!e->stop.load(std::memory_order_relaxed)) {
            unsigned index;
            if(e->TryClaim(index)){e->Run(index);idle=0;continue;}
            if(e->TryCommitWork(donePhase)){idle=0;continue;}
            const bool up=e->active.load(std::memory_order_acquire) && e->watchOn.load(std::memory_order_relaxed);
            if(watching) {
                if(up){_mm_pause();continue;}
                // Cleared before the queue is looked at again: what was published while it stood is claimed here or seen by Nap.
#ifdef OBJMT_TEST
                if(e->pauseAt)e->pauseAt(*e,Point::leavingWatch);
#endif
                e->watch.store(false,std::memory_order_seq_cst);
                watching=false;idle=0;
                continue;
            }
            if(up && !e->watch.load(std::memory_order_relaxed) && !e->watch.exchange(true,std::memory_order_seq_cst)) {
                watching=true;
                continue;
            }
            if((e->commitPhase.load(std::memory_order_relaxed)&3u)==1u && ++idle<kSpin){_mm_pause();continue;}
            if(e->active.load(std::memory_order_acquire) && ++idle<kSpin){_mm_pause();continue;}
            idle=0;
            e->Nap();
        }
        if(watching)e->watch.store(false,std::memory_order_seq_cst);
        return 0;
    }

    // ---- 游戏线程 ----
    void Open() noexcept {gameThread=GetCurrentThreadId();open=!disabled;}
    void Close() noexcept {
        if(audit.enabled)audit.Finish(stats);
        Flush(Reason::kWindowEnd);
        open=false;
        active.store(false,std::memory_order_release);
        span=1;
    }
    bool OnGameThread() const noexcept {return GetCurrentThreadId()==gameThread;}
    bool IsPending(const void* c) const noexcept {return pending && pendingSet->Contains(c);}

    void Direct(unsigned char* c,unsigned steps) noexcept {
        if(steps<=1 || At<std::uint64_t>(c,kCPartCount)>kMaxParts){stock.bonesToProxies(c);return;}
        ++stats.spanDirect;
        Immediate(stock,c,stock.setNodeMatrix,stats.bodies,stock.stepDt*static_cast<float>(steps));
    }

    void Register(unsigned char* c,bool capture=false) noexcept {
        if(!open || inFlush || !OnGameThread()){
            ++stats.inlineCalls;
            if(OnGameThread())Direct(c,span);
            else stock.bonesToProxies(c);
            return;
        }
        if(audit.enabled)audit.Boundary(stats);
        if(pending>=kMaxTasks || arena.used.load(std::memory_order_relaxed)>kArenaBytes/4*3) {
            Flush(Reason::kCapacity);
            if(!open){++stats.inlineCalls;Direct(c,span);return;}
        }
        if(!pendingSet->Insert(c)) {
            Flush(Reason::kDuplicate);
            if(!open){++stats.inlineCalls;Direct(c,span);return;}
            pendingSet->Insert(c);
        }
        const unsigned index=pending;
        Task& t=tasks[index];
        t.c=c;t.span=span;t.mxcsr=_mm_getcsr();t.done.store(0,std::memory_order_relaxed);t.r.status=kRunning;t.shadow=nullptr;
        t.captured=capture;t.shadowFailed=false;t.claimed=false;t.tailDone=false;
        if(capture) {
            const auto status=Freeze(t);
            if(status!=kOk) {
                // No partially captured task is published. Drain previously
                // accepted work first, then execute the original synchronously.
                if(pending)Flush(Reason::kCapacity);
                else {arena.used.store(0,std::memory_order_relaxed);pendingSet->Clear();}
                ++stats.captureFallback;
                if(status==kFault){++stats.faults;disabled=true;open=false;}
                else ++stats.overflows;
                Direct(c,span);
                return;
            }
            ++stats.captures;
            if(audit.enabled)audit.Track(c,t.r,t.inputs);
            stats.capturedParts+=t.r.actionCount;
            stats.capturedNodes+=t.r.nodeCount;
        }
        if(shadowEvery && ++shadowTick>=shadowEvery) {
            shadowTick=0;
            auto* const shadow=static_cast<Result*>(shadowArena.Take(sizeof(Result)));
            if(shadow) {
                shadow->status=Guarded(c,*shadow,shadowArena);
                t.shadow=shadow;
                // The synchronous reference belongs to the registration
                // instant. A later animation pass may change the bones.
                if(capture && shadow->status==kOk && !NativeParts(*shadow))shadow->status=kFault;
            }
        }
        // Read size only before publication. A worker may start writing
        // the result as soon as the queue is incremented.
        const bool smallPose=capture && t.r.actionCount+t.r.nodeCount<=kSmallPose;
        pending=index+1;
        ++stats.registered;
        const std::uint64_t q=queue.fetch_add(std::uint64_t{1}<<24,std::memory_order_seq_cst)+(std::uint64_t{1}<<24);
        if(!active.load(std::memory_order_relaxed))active.store(true,std::memory_order_release);
        const auto backlog=Published(q)-Claimed(q);
        // Publication must precede the watch check so a departing watcher sees this task before sleeping.
        // Without a watcher the caller can still claim a lone frozen pose at the next flush without a wake.
        if(smallPose && backlog<=kWatchBacklog && watchOn.load(std::memory_order_relaxed) &&
           watch.load(std::memory_order_seq_cst))++stats.watched;
        else if(smallPose && backlog==1) {
            if(threadCount && sleepers.load(std::memory_order_seq_cst)==static_cast<int>(threadCount))
                ++stats.heldSignals;
        } else WakeFor(backlog);
    }

    void Flush(Reason why) noexcept {
        if(!pending || inFlush)return;
        inFlush=true;
        if(audit.enabled) {
            audit.Boundary(stats);
            audit.drained=audit.samples.size();
        }
        ++stats.flushes[static_cast<unsigned>(why)];
        LARGE_INTEGER t0{},t1{},t2{};
        long long wait=0,commit=0;
        const unsigned n=pending;
        // Wait for all compute tasks first (the game thread helps drain remaining compute tasks).
        unsigned totalActions=0,totalNodes=0;
        for(unsigned i=0;i<n;++i) {
            Task& t=tasks[i];
            if(!t.done.load(std::memory_order_acquire)) {
                if(measure)QueryPerformanceCounter(&t0);
                unsigned spins=0;
                while(!t.done.load(std::memory_order_acquire)) {
                    unsigned index;
                    if(TryClaim(index)){Run(index);++stats.ranByGame;spins=0;}
                    else if(++spins>=128){SwitchToThread();spins=0;}
                    else _mm_pause();
                }
                if(measure) {
                    QueryPerformanceCounter(&t1);
                    wait+=t1.QuadPart-t0.QuadPart;
                }
            }
            if(t.r.status==kOk) {
                totalActions+=t.r.actionCount;
                if(t.r.compound)totalNodes+=t.r.nodeCount;
            }
        }
        // Check whether detached static proxy writes should run in parallel across worker threads + game thread.
        const bool tryParallel=stock.parallelCommit && threadCount>0 && n>=kParallelMinTasks &&
                               totalNodes>=kParallelMinNodes &&
                               totalActions+totalNodes<=CommitClaimTable::kSlots/2 &&
                               ((_mm_getcsr()&0x1F80u)==0x1F80u);
        if(measure)QueryPerformanceCounter(&t1);
        bool usedParallel=false,shadowChecked=false;
        if(tryParallel) {
            // Run any shadow checks before mutating live node matrices.
            for(unsigned i=0;i<n;++i) {
                Task& t=tasks[i];
                if(t.r.status==kOk && t.shadow && !CheckShadow(t))t.shadowFailed=true;
            }
            shadowChecked=true;
            quietTail.store(foldCommit,std::memory_order_relaxed);
            commitFault.store(false,std::memory_order_relaxed);
            PublishCommitPass(1,n,true);
            if(!commitFault.load(std::memory_order_acquire) && !claimTable->overflow.load(std::memory_order_acquire)) {
                // Transition directly 1 -> 2 while workers wait on commitPhase (zero semaphore wake if sleepers==0).
                PublishCommitPass(2,n,true);
                usedParallel=true;
                ++stats.parallelFlushes;
            }
            commitPhase.store(0,std::memory_order_release);
            commitQueue.store(static_cast<std::uint64_t>(commitGen)<<48,std::memory_order_release);
            if(commitFault.load(std::memory_order_acquire)) {
                ++stats.faults;disabled=true;open=false;
            }
        }
        for(unsigned i=0;i<n;++i) {
            if(i+4<n && !tasks[i+4].tailDone && tasks[i+4].r.status==kOk) {
                const auto* const k=tasks[i+4].c+kCCompound;
                _mm_prefetch(reinterpret_cast<const char*>(k),_MM_HINT_T0);
                if(const auto* shape=At<const char*>(k,kKShape)) {
                    _mm_prefetch(shape+0x20,_MM_HINT_T0);
                    _mm_prefetch(shape+0x40,_MM_HINT_T0);
                }
                if(const auto* body=At<const char*>(k,kKWorldBody))_mm_prefetch(body+kBodyHolder,_MM_HINT_T0);
            }
            CommitTask(tasks[i],usedParallel,shadowChecked);
        }
        // Finish the old table (including speculative claims in a small batch)
        // before publishing the next compute generation.
        if(tryParallel || claimAhead)claimTable->Begin();
        claimAhead=tryParallel && foldCommit;
        if(measure) {
            QueryPerformanceCounter(&t2);
            commit+=t2.QuadPart-t1.QuadPart;
        }
        stats.waitTicks+=wait;stats.commitTicks+=commit;
        // 全部认领且完成：换代清零。
        const std::uint64_t q=queue.load(std::memory_order_acquire);
        queue.store(((q>>48)+1)<<48,std::memory_order_release);
        arena.used.store(0,std::memory_order_relaxed);
        shadowArena.used.store(0,std::memory_order_relaxed);
        pendingSet->Clear();
        pending=0;
        inFlush=false;
    }
    void CommitTask(Task& t,bool parallelDone=false,bool shadowChecked=false) noexcept {
        if(t.r.status!=kOk) {
            ++stats.handedBack;
            if(t.r.status==kFault){++stats.faults;disabled=true;open=false;}else ++stats.overflows;
            Direct(t.c,t.span);   // 交回原版现算（经 0x6ED82D 的闸门：inFlush，直接放行）
            return;
        }
        if(t.shadowFailed || (!shadowChecked && t.shadow && !CheckShadow(t))) {
            // A different target or failed numerical check cannot publish
            // untrusted worker output. Drain this slot in native order.
            ++stats.handedBack;
            disabled=true;open=false;
            Direct(t.c,t.span);
            return;
        }
        stats.preparedNodes+=t.r.nodeCount;
        if(t.tailDone){++stats.committed;return;}
        const float dt=stock.stepDt*static_cast<float>(t.span);
        if(parallelDone)Commit<true>(stock,t.c,t.r,stats.bodies,t.allActionsDone,t.allNodesDone,dt);
        else Commit<false>(stock,t.c,t.r,stats.bodies,false,false,dt);
        ++stats.committed;
    }
    bool NativeParts(const Result& result) const noexcept {
        for(unsigned i=0;i<result.actionCount;++i) {
            const Action& a=result.actions[i];
            alignas(16) float stockT[16],mineT[16];
            stock.partTransform(a.part,stockT);
            if(a.mode==2)std::memcpy(mineT,a.m,sizeof(mineT));
            else stock.matrixToTransform(mineT,a.m);
            if(std::memcmp(stockT,mineT,sizeof(mineT)))return false;
            if(a.mode==2 && result.rotationCsr && result.rotationCsr==RotationControls(stock)) {
                alignas(16) float q[4];
                stock.bodyQuaternion(q,stockT);
                if(std::memcmp(q,a.rotation,sizeof(q)))return false;
            }
        }
        return true;
    }
    // A changed bone alone can explain a different pose. Replay the
    // original bone against the current bind as an independent check:
    // rebinding a part while animating it must still trip the guard.
    bool AnimationOnly(const Task& t,unsigned i) const noexcept {
        const auto& action=t.r.actions[i];
        const auto* bind=At<const float*>(action.part,kPartBind);
        const auto* live=At<const unsigned char*>(At<const void*>(bind,0x40),0);
        const auto* original=reinterpret_cast<const unsigned char*>(t.inputs.bones[i].matrix);
        if(!std::memcmp(original,live+0xB0,sizeof(action.m)))return false;
        const unsigned saved=_mm_getcsr();
        _mm_setcsr(t.mxcsr);
        __m128 rows[4];
        ComposeRows(bind,original,rows);
        stock.orthonormalize(rows);
        alignas(16) float transform[16];
        if(action.mode==2)stock.matrixToTransform(transform,rows);
        else std::memcpy(transform,rows,sizeof(transform));
        _mm_setcsr(saved);
        return !std::memcmp(transform,action.m,sizeof(transform));
    }
    bool CheckShadow(Task& t) noexcept {
        if(t.shadow->status==kOverflow)return true;
        ++stats.shadowed;
        const auto fail=[&](const char* what,const char* when){
            ++stats.mismatches;
            if(onMismatch)onMismatch(t.c,what,when);
            return false;
        };
        const char* what=nullptr;
        if(!SameResult(t.r,*t.shadow,&what))return fail(what,"registration");
        if(t.captured)++stats.captureChecked;
        auto* const now=static_cast<Result*>(shadowArena.Take(sizeof(Result)));
        if(now) {
            now->status=Guarded(t.c,*now,shadowArena);
            if(now->status!=kOverflow && !SameResult(t.r,*now,&what)) {
                // The native call consumed the original pose before the
                // next update. An animation-only change is expected for
                // NPC soldiers. Still require identical ownership/order
                // and independently verify the new native transforms.
                if(!t.captured || now->status!=kOk || now->compound!=t.r.compound ||
                   now->actionCount!=t.r.actionCount || now->nodeCount!=t.r.nodeCount)
                    return fail(what,"commit");
                bool changed=false;
                for(unsigned i=0;i<now->actionCount;++i) {
                    const auto& a=now->actions[i];const auto& b=t.r.actions[i];
                    if(a.mode!=b.mode || a.part!=b.part || a.target!=b.target)return fail("part ownership","commit");
                    if(!std::memcmp(a.m,b.m,sizeof(a.m)))continue;
                    if(!AnimationOnly(t,i))return fail("part binding","commit");
                    changed=true;
                }
                if(!changed)return fail(what,"commit");
                for(unsigned i=0;i<now->nodeCount;++i) {
                    const auto* n=static_cast<const unsigned char*>(now->nodes[i].node);
                    if(n!=t.r.nodes[i].node)return fail("node ownership","commit");
                    const auto& node=t.inputs.nodes[i];
                    if(std::memcmp(node.local,n+kNodeLocal,sizeof(node.local)) ||
                       std::memcmp(node.matrix,n+kNodeMatrix,sizeof(node.matrix)))return fail("node geometry","commit");
                }
                if(!NativeParts(*now))return fail("part transform","commit 0x6E9130");
                ++stats.poseAdvanced;
            }
        }
        if(!t.captured && !NativeParts(t.r))return fail("part transform","0x6E9130");
        return true;
    }
};
}  // namespace crew::objmt
#pragma warning(pop)
