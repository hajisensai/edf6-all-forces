#pragma once
#include <cstddef>
#include <string_view>

namespace crew::tickclass {
enum class Class : unsigned char {
    kDelete,      // 可删（现在没有）
    kChange,      // 输入变了才重算
    kWorker,      // 主体可移到工作线程，读或写回仍在模拟线程
    kMain,        // 影响玩法、联机、输入或引擎句柄，留在模拟线程
    kDevIdle,     // 只有 Debug=1 或测试探针请求时才工作，平时立刻返回
};
struct Row { std::string_view name; Class type; };

// Names follow PROFILE_WRAPPED / PROFILE_DIRECT in module_table.h. See docs/notes/tick-classes.md.
inline constexpr Row kTickRows[]={
    {"loadtime::Frame",Class::kMain},
    {"frame::UnderPlayerTick",Class::kMain},
    {"frame::ExitGroundWatchTick",Class::kMain},
    {"RescueTick",Class::kMain},
    {"WarnTick",Class::kMain},
    {"ThermalTick",Class::kMain},
    {"TickContinuousLaser",Class::kMain},
    {"TickFortressAA",Class::kMain},
    {"TickAntBurrow",Class::kChange},
    {"GpuFxTick",Class::kWorker},
    {"PvpFrame",Class::kMain},
    {"EnemyControlFrame",Class::kMain},
    {"EnemyControlNetworkFrame",Class::kMain},
    {"HudPublish",Class::kMain},
    {"BigWorldProbe",Class::kMain},
    {"PlayAreaTick",Class::kMain},
    {"SupportDispatchTick",Class::kMain},
    {"ZwVehicleGearTick",Class::kMain},
    {"VehiclerStartTick",Class::kMain},
    {"PlayerEjectTick",Class::kMain},
    {"ViewDiagTick",Class::kMain},
    {"BoardingTick",Class::kMain},
    {"DebugSpawnTick",Class::kMain},
    {"UltimateTick",Class::kMain},
    {"BlackholeTick",Class::kMain},
    {"BarrageTick",Class::kMain},
    {"AndryushaTick",Class::kMain},
    {"SupportPointsTick",Class::kMain},
    {"SupportWarningTick",Class::kMain},
    {"insects::Tick",Class::kMain},
    {"GravityTick",Class::kMain},
    {"JetSoundTick",Class::kMain},
    {"WindTick",Class::kMain},
    {"BlastSoundTick",Class::kMain},
    {"MapCommandQueueTick",Class::kMain},
    {"StreamWorldTick",Class::kWorker},
    {"TerrainDestructTick",Class::kMain},
    {"BlastPresentTick",Class::kMain},
    {"BlastWaveTick",Class::kMain},
    {"BlastEffectsTick",Class::kMain},
    {"AmmoBallisticsTick",Class::kMain},
    {"StreamWorldShiftTick",Class::kDevIdle},
    {"mappacks::Tick",Class::kMain},
    {"StreamWorldObjectsTick",Class::kDevIdle},
    {"StreamWorldPropsTick",Class::kMain},
    {"GunPunchBenchTick",Class::kDevIdle},
    {"BenchViewTick",Class::kDevIdle},
    {"voxel::VoxelBuildingsTick",Class::kMain},
    {"AuraTick",Class::kMain},
    {"CombinedArmsTick",Class::kMain},
};

inline constexpr Row kVehicleRows[]={
    {"GroundDriveInput",Class::kMain},
    {"DrillInput",Class::kMain},
    {"EmcInput",Class::kMain},
    {"NpcPostInput",Class::kMain},
    {"NpcGunnersInput",Class::kMain},
    {"DreadnoughtInput",Class::kMain},
    {"SeatTurretsInput",Class::kMain},
    {"GunPunchBenchInput",Class::kDevIdle},
    {"EmplacementInput",Class::kMain},
    {"JetSoundTick",Class::kMain},
    {"TurretCamFrame",Class::kMain},
    {"MechJumpFrame",Class::kMain},
    {"ProteusFrame",Class::kMain},
    {"HighCamFrame",Class::kMain},
    {"TraceSoundStep",Class::kMain},
    {"SoundStep",Class::kMain},
    {"EmcFrame",Class::kMain},
    {"EmcTick",Class::kMain},
    {"SazabiSoundTick",Class::kMain},
    {"frame::CrewVehicle",Class::kMain},
    {"SeatSwitchFrame",Class::kMain},
    {"StabFrame",Class::kMain},
    {"frame::AimLinesVehicle",Class::kMain},
    {"SightZoomStock",Class::kMain},
    {"frame::JetReapVehicle",Class::kMain},
    {"frame::HeliReapVehicle",Class::kMain},
    {"PlayerJetFrame",Class::kMain},
    {"SazabiFrame",Class::kMain},
    {"DreadnoughtFrame",Class::kMain},
    {"frame::SubVehicle",Class::kMain},
    {"JetVehicle",Class::kMain},
    {"frame::HeliVehicle",Class::kMain},
    {"HeliCueStep",Class::kMain},
    {"frame::GroundVehicle",Class::kMain},
    {"DrillFrame",Class::kMain},
    {"SidecarFrame",Class::kMain},
    {"AuraVehicleFrame",Class::kMain},
    {"VehicleShieldFrame",Class::kMain},
    {"VehicleRamFrame",Class::kMain},
    {"HudSee",Class::kMain},
    {"LauncherFrame",Class::kMain},
    {"AndryushaFrame",Class::kMain},
    {"PayloadFrame",Class::kMain},
    {"SeatTurretsFrame",Class::kMain},
    {"TwinBarrelFrame",Class::kMain},
    {"HeliSightFrame",Class::kMain},
    {"StockHudFrame",Class::kMain},
    {"BargaAimFrame",Class::kMain},
    {"JetSound",Class::kMain},
    {"JetLeverFrame",Class::kMain},
    {"LockSound",Class::kMain},
    {"frame::UnderVehicleStep",Class::kMain},
    {"ShieldVehicle",Class::kMain},
    {"NetProbe",Class::kDevIdle},
};

// 0: every entry has its row. Else the first row (counted from 1) whose name differs, or that only one side has.
template<class Entry,std::size_t N,std::size_t M>
constexpr std::size_t FirstBadRow(const Row (&rows)[N],const Entry (&entries)[M]) noexcept {
    for(std::size_t i=0;i<N && i<M;++i)
        if(rows[i].name!=std::string_view(entries[i].function))return i+1;
    return N==M ? 0 : (N<M ? N : M)+1;
}
// The number the compiler prints with the error (TicksClassified<21>) is that row's.
template<std::size_t BadRow> struct TicksClassified {
    static_assert(BadRow==0,"kTicks (module_table.h) and kTickRows (tick_class.h) differ at row BadRow, counted from 1: "
                  "add, remove, rename or move the row in tick_class.h, then the same row in docs/notes/tick-classes.md");
    static constexpr bool value=true;
};
template<std::size_t BadRow> struct VehicleStepsClassified {
    static_assert(BadRow==0,"kVehicleSteps (module_table.h) and kVehicleRows (tick_class.h) differ at row BadRow, counted from 1: "
                  "add, remove, rename or move the row in tick_class.h, then the same row in docs/notes/tick-classes.md");
    static constexpr bool value=true;
};
}  // namespace crew::tickclass
