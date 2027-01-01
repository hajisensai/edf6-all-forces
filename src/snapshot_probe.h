// Developer measurement (ini SnapshotProbe, off): can the simulation and the picture run apart, and are there cores for
// both? D1: the step's end read into a snapshot and checked bit for bit against the next recording. D2: a 160 Hz thread
// making whole picture frames from the snapshots, submitting nothing. snapshot_probe.cpp has the stages and the log.
#pragma once

namespace crew::snapshot {
bool InstallProbe() noexcept;
void ResetProbe() noexcept;     // mission start
void ProbeSceneOver() noexcept; // the scene's objects are about to be freed (frameobjects::SceneOver)
}
