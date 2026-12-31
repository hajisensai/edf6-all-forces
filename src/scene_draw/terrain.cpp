#include "terrain.h"
#include "terrain_logic.h"
#include "view_events.h"
#include "../config.h"
#include "../edf_layout.h"
#include "../plugin_log.h"

namespace crew::scenedraw {
namespace {
thread_local terrain::View terrainView;

void ViewEdge(void*,unsigned char*,bool begin) noexcept {
    terrainView.Edge(begin);
}

void __fastcall Draw(unsigned char* object,unsigned char* ctx,unsigned pass,void* camera) {
    terrainView.Draw(image,Cfg().sceneTerrain,object,ctx,pass,camera);
}
}

void InstallTerrain() noexcept {
    auto** slot=reinterpret_cast<void**>(image+0x1769600);
    auto* original=image+terrain::kDraw;
    if(!terrain::Matches(image) || *slot!=original) {
        Log("SCENE terrain refused: native code or slot mismatch");
        return;
    }
    if(!AddViewEdge(ViewEdge)) {
        Log("SCENE terrain refused: no view callback slot");
        return;
    }
    if(!edf::PatchVtableSlot(slot,original,reinterpret_cast<void*>(&Draw))) {
        for(auto& edge:viewEdges)if(edge.load()==ViewEdge)edge.store(nullptr);
        Log("SCENE terrain refused: vtable patch failed");
        return;
    }
    Log("SCENE terrain installed on=%d",Cfg().sceneTerrain);
}
}
