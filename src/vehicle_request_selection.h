#pragma once
#include "support_config.h"
#include "weapon_series.h"
#include <cwchar>

namespace crew::requestownership {
inline const wlist::VehicleRequestAlias* AliasOf(const wchar_t* id) noexcept {
    if(id && std::wcsncmp(id,L"EDF6VC_CUSTOM_",14)==0)
        for(const auto& pair:wlist::kVehicleRequestAliases)if(!std::wcscmp(id,pair.alias))return &pair;
    return nullptr;
}
inline const wlist::VehicleRequestAlias* Selected(wlist::RequestKind kind,const SupportConfig& cfg) noexcept {
    using wlist::RequestKind;
    const VehicleBody body=kind==RequestKind::mech ? VehicleBody::mech :
                           kind==RequestKind::vehicle ? VehicleBody::ground : VehicleBody::crawler;
    const auto& l=cfg.playerVehicle[PlayerVehicleOfBody(body)];
    if(l.body!=body || !LoadoutVariant(l))return nullptr;
    const int request=body==VehicleBody::mech ? l.mech.request : l.ground.request;
    for(const auto& pair:wlist::kVehicleRequestAliases)
        if(pair.kind==kind && pair.request==request)return &pair;
    return nullptr;
}
inline const wchar_t* EffectiveId(const wchar_t* id,const SupportConfig& cfg) noexcept {
    const auto* pair=AliasOf(id);
    if(!pair)return id;
    const auto* active=Selected(pair->kind,cfg);
    return active ? active->alias : nullptr;
}
// UI-thread notification after the INI edit/preset transaction loads the new configuration.
void RefreshConfiguredRequests() noexcept;
}
