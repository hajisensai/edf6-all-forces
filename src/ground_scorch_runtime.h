#pragma once
#include "terrain_scars.h"

namespace crew::scorch {
void Scene(bool active);
void Tick();
void AppendVisible(const scars::Frustum& view,scars::Visible& out);
}
