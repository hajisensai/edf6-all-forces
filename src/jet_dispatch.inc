// Included in namespace crew by jet.cpp and the isolated pilot fixture.
// Legacy fixed-wing bodies share the native 506 ABI, never rotor state.
void JetPilotStep(unsigned char* vehicle) noexcept {
    if(!IsJet(vehicle))return;
    SupportAircraftFrame(vehicle);
    if(vehicle[kDead])return;
    NoteAirTraffic(vehicle,false);
    JetPropellers(vehicle);  // visual motion on replicas as well
    if(!JetFliesItself(vehicle) && !NpcDriver(vehicle)){JetPilotOff(vehicle);return;}
    if(Cfg().jetPilot && OnlineRunsHere(vehicle))JetFrame(vehicle);
    else JetPilotOff(vehicle);
}
