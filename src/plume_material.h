// What an exhaust plume strikes (plume_heat.cpp): the surface kinds and each one's thermal numbers. Pure, no game
// memory; tests/plume_logic_test.cpp drives it offline. docs/notes/plume-heat.md has the sources of the numbers.
//
// The user (2026-12-12): 「热量的话我觉得得看每种东西是什么东西，温度熔融效果多少」. Each kind carries the temperature its
// surface gives way at (melts, fuses, spalls, burns off, boils), the energy that takes per m^3 (heating it up from where it
// stood plus the latent part), how fast heat runs off into the body under it, when it glows, and how loose ground is
// blown away by the jet's pressure alone. Real magnitudes; the game's multipliers are ini PlumeHeatScale /
// PlumeMeltScale (plume_logic.h Step).
//
// The surface numbers (an int, so the GPU side, gpufx GpuFxQueueJetWash's `surface`, takes the same values without this
// header): 0 soil, 1 sand, 2 grass, 3 rock, 4 concrete, 5 paving (asphalt), 6 metal, 7 ice / snow, 8 water.
#pragma once
#include <cstdint>

namespace crew::plume {

enum Surface : int {
    kSoil=0,kSand=1,kGrass=2,kRock=3,kConcrete=4,kPaving=5,kMetal=6,kIce=7,kWater=8,
    kSurfaceCount=9
};

// What the surface does once it is past `removeK` (the effects' look; the geometry is the same removal for all).
enum class After : std::uint8_t {
    sinter,    // soil: dries, fuses into a hard crust (烧结)
    vitrify,   // sand: melts to glass (玻璃化釉面)
    burn,      // grass / paving: the cover burns off, the ground under it scorched
    lava,      // rock: glows red, melts, sets again (熔岩)
    spall,     // concrete: the water in it flashes to steam and flakes the face off (剥落开裂)
    drip,      // metal: glows, melts in drops (发红熔滴)
    thaw,      // ice / snow: to water
    boil       // water: to steam (no geometry)
};

struct Material {
    const char* name;
    float removeK;      // K the face gives way at (melting / fusing / spalling / burning off / boiling)
    float ignitionK;    // K it catches fire at (0: it does not burn)
    float volHeat;      // J/(m^3 K): density x specific heat
    float latent;       // J/m^3 the change itself takes past removeK (fusion, the soil's water boiled off, vaporisation)
    float conductivity; // W/(m K)
    float emissivity;   // of the hot face (radiation loss)
    float glowK;        // K it is seen to glow from (Draper's 798 K for solids; 0: never)
    float ambientK;     // K it stands at before any heat (ice is below freezing)
    float erodeQ;       // Pa of jet pressure on the face before loose grains go (0: not eroded by pressure)
    float erodeRate;    // m/s of depth blown away per Pa past erodeQ
    bool terrain;       // the removal digs the terrain (TerrainMeltAt) where the face is the map's ground
    After after;
};

// Removal temperature, then the energy per m^3 (volHeat (removeK - ambient) + latent) set the order in which they give
// way under the same plume: ice, then the loose grounds (sand also blown away by pressure first), concrete (spalls at a
// few hundred degrees), rock, metal (which also leads its heat away fastest).
inline constexpr Material kMaterials[kSurfaceCount]={
    //  name       removeK ignite  volHeat  latent   k      eps   glow    amb     erodeQ erodeRate terrain after
    {"soil",     1450.0f,  0.0f, 1.60e6f, 9.4e8f,  0.60f, 0.92f, 798.0f, 293.0f,  900.0f, 2.5e-7f, true,  After::sinter},
    {"sand",     1700.0f,  0.0f, 1.33e6f, 2.6e8f,  0.30f, 0.90f, 798.0f, 293.0f,  300.0f, 6.0e-7f, true,  After::vitrify},
    {"grass",    1450.0f,573.0f, 1.80e6f, 1.1e9f,  0.60f, 0.95f, 798.0f, 293.0f, 2500.0f, 1.0e-7f, true,  After::burn},
    {"rock",     1500.0f,  0.0f, 2.13e6f, 1.08e9f, 2.50f, 0.90f, 798.0f, 293.0f,    0.0f, 0.0f,    true,  After::lava},
    {"concrete",  650.0f,  0.0f, 2.02e6f, 3.0e8f,  1.70f, 0.90f, 798.0f, 293.0f,    0.0f, 0.0f,    true,  After::spall},
    {"paving",    700.0f,600.0f, 2.10e6f, 4.0e8f,  0.75f, 0.93f, 798.0f, 293.0f,    0.0f, 0.0f,    false, After::burn},
    {"metal",    1700.0f,  0.0f, 3.85e6f, 2.1e9f, 45.0f,  0.40f, 798.0f, 293.0f,    0.0f, 0.0f,    false, After::drip},
    {"ice",       273.15f, 0.0f, 1.05e6f, 1.67e8f, 0.50f, 0.97f,   0.0f, 263.0f,  150.0f, 1.0e-6f, false, After::thaw},
    {"water",     373.15f, 0.0f, 4.18e6f, 2.26e9f,50.0f,  0.96f,   0.0f, 291.0f,    0.0f, 0.0f,    false, After::boil},
};

inline const Material& MaterialOf(int surface) noexcept {
    return kMaterials[surface>=0 && surface<kSurfaceCount ? surface : kSoil];
}

// The map's ground as terrain_destruct.cpp knows it (the DESTRUCT hardness records, docs/notes/destruct-format.md): its
// hardness 0..3 at the point, whether the piece is a city model block (kind 1, hardness from the mesh's material and
// texture names: 3 paved, 1 grass / soil, 2 unclassified) or an FMB ground tile (hardness from the layer's colour, an
// override or MAPINFO: 0 only set by hand = the loosest, 1 brown / yellow / green, 2 dark or unsaturated, 3 bright
// grey / white), and whether it lies in a building's footprint (its base). The records keep no colour nor texture
// name, so green and brown ground (both 1) and bright rock and snow (both 3) cannot be told apart: the rules below.
inline int SurfaceFromTerrain(int hardness,bool block,bool footprint) noexcept {
    if(footprint)return kConcrete;   // a building's base
    if(block) {
        if(hardness>=3)return kPaving;   // asphalt, pavement, sidewalk (make_destruct_data.mdx_hardness)
        if(hardness==1)return kGrass;    // grass, soil, dirt, sand names: a city's green
        return kConcrete;                // an unclassified mesh of a city block: its plazas and kerbs
    }
    switch(hardness<0 ? 0 : hardness) {
    case 0: return kSand;    // set by hand (overrides / MAPINFO) only: the loosest ground
    case 1: return kGrass;   // the colour's hue brown / yellow / green: vegetated ground
    case 2: return kSoil;    // dark or of no clear hue: bare earth
    default: return kRock;   // bright and unsaturated: rock faces, cliffs
    }
}

}  // namespace crew::plume
