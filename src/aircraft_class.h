#pragma once
#include <cstdint>

namespace crew::aircraft {
inline constexpr wchar_t kName[]=L"EDF6VC_FixedWing";
inline constexpr char kVehicleClass[]="EDF6VC_FixedWing";
inline constexpr bool PlayerMark(float mark) noexcept {return mark==7201.f || mark==7202.f;}
#if defined(EDF6VehicleCrew_EXPORTS) || defined(EDF6_TEST_AIRCRAFT_CLASS)
bool Installed() noexcept;
bool FlightReady() noexcept;
bool OwnTable(const void* table) noexcept;
bool Dedicated(const void* object) noexcept;
// Own dispatch entries. Only shared VehicleBase and seat/weapon ABI are native.
void __fastcall FixedWingInput(void* v,std::uintptr_t hasInput,void* a3,void* a4) noexcept;
unsigned char* __fastcall FixedWingSeat(void* v,void* human) noexcept;
void __fastcall FixedWingRide(void* v,bool spawned) noexcept;
void __fastcall Physics(void* v) noexcept;
bool __fastcall Message(void* v,std::uint32_t msg,void* data) noexcept;
#else
// Standalone native fixtures have no class registry or script factories.
inline bool Installed() noexcept {return false;}
inline bool FlightReady() noexcept {return false;}
inline bool OwnTable(const void*) noexcept {return false;}
inline bool Dedicated(const void*) noexcept {return false;}
#endif
bool Install() noexcept;
} // namespace crew::aircraft
