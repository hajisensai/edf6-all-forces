// The mission packs' texts for the player (src/mission_packs.h is the pure identity and is included nearly everywhere; the
// words live here so only the files that show them take src/i18n.h's T macro). Include this one LAST, after every
// system and third-party header.
#pragma once
#include "mission_packs.h"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include "i18n.h"

namespace crew::packs {

// Each pack's name for the player (the dialogs), by content id.
inline const wchar_t* Name(std::int64_t id) noexcept {
    static const wchar_t* const names[kCount]={N_(L"EDF5 本篇"),N_(L"EDF5 任务包１"),N_(L"EDF5 任务包２"),N_(L"EDF6VehicleCrew 测试场"),
        N_(L"EDF4.1 本篇"),N_(L"EDF4.1 任务包１"),N_(L"EDF4.1 任务包２")};
    return Reserved(id) ? i18n::Tr(names[id-kBase]) : EDF_TR(L"（未知任务包）");
}

// The dialog a refused guest sees: which pack, and what differs. False for kOk.
inline bool Explain(std::int64_t dlc,const Admission& a,const Pack* local,wchar_t* out,std::size_t size) noexcept {
    const wchar_t* name=Name(dlc);
    switch(a.verdict) {
    case Verdict::kOk: return false;
    case Verdict::kNotInstalled:
        std::swprintf(out,size,EDF_TR(L"房间的任务包是「%ls」（内容编号 %lld），本机没有安装它。\n\n请运行全军出击安装器"
            L"（EDF4.1 的任务包需要本机有 EDF4.1 或 EDF4.1 素材包）。"),name,static_cast<long long>(dlc));
        return true;
    case Verdict::kNoIdentity:
        std::swprintf(out,size,EDF_TR(L"房间的任务包是「%ls」，但开房者的全军出击没有发布任务包身份（旧版本），"
            L"无法确认两边的关卡列表一致。\n\n请双方更新到同一版本的全军出击。"),name);
        return true;
    case Verdict::kMalformed: case Verdict::kOtherPack:
        std::swprintf(out,size,EDF_TR(L"房间的任务包信息与它的内容编号对不上（「%ls」），无法核对。\n\n请双方更新到同一版本的全军出击。"),name);
        return true;
    case Verdict::kOtherVersion:
        std::swprintf(out,size,EDF_TR(L"房间的「%ls」任务包与本机的版本不同（开房者 %hs / %d 关，本机 %hs / %d 关）："
            L"同一个关号在两边会是不同的关。\n\n请双方使用同一版本的全军出击，并重新运行安装器。"),
            name,a.host.digest,a.host.rows,local ? local->digest : "-",local ? local->rows : 0);
        return true;
    case Verdict::kRowsMissing:
        std::swprintf(out,size,EDF_TR(L"本机的「%ls」任务包有 %d 关缺资源（第 %d 关等），开房者可以选这些关。\n\n"
            L"请补齐资源后重新运行安装器（EDF4.1 的任务包需要 EDF4.1 或 EDF4.1 素材包）。"),
            name,a.missingHere,a.firstMissingHere+1);
        return true;
    }
    return false;
}

}  // namespace crew::packs
