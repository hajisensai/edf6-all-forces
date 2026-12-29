// Included inside streamworld.cpp's game-thread state. Measure both
// the original native controls and their projected world positions.
sw::journey::Snapshot JourneySnapshot(const sw::OriginEpoch& to) noexcept {
    struct Check {
        sw::journey::Snapshot sample;
        const unsigned char* human;
        double x,z,room;
    } state{{},PlayerHuman(),origin.x-to.x,origin.z-to.z,HavokHalf()-sw::kShiftRoom};
    auto& s=state.sample;
    s.complete=field.complete && state.human && !state.human[kDead];
    s.players=field.playerCount;s.others=field.others;
    probe.journeyRoots.Begin();
    bool complete=false;
    const auto count=StreamWorldEachObject(&state,[](void* seen,const float* p) noexcept {
        auto& check=*static_cast<Check*>(seen);
        const auto* object=reinterpret_cast<const unsigned char*>(p)-kPosition;
        WeakRef held{ObjRef::Of(object)};
        const bool valid=objref::ExistsHeld(held);
        const bool fits=std::abs(p[0]+check.x)<=check.room && std::abs(p[2]+check.z)<=check.room &&
                        std::isfinite(p[1]) && std::abs(p[1])<=HavokTop();
        if(!valid){check.sample.complete=false;return;}
        try {probe.journeyRoots.Record(check.sample,object,std::move(held),object==check.human,fits);}
        catch(...){check.sample.complete=false;}
    },&complete);
    s.original=probe.journeyRoots.Size();
    s.complete=s.complete && complete && s.roots==count;
    return s;
}

bool JourneyPresence(bool home) noexcept {
    const auto s=JourneySnapshot({originEpoch,origin.x,origin.z,battleBlocks});
    Log("SWJOURNEY %s epoch=%u roots=%u original=%u retained=%u gone=%u outside=%u players=%u others=%d complete=%d "
        "traveller=%d half=%.0f",home ? "home" : "begin",originEpoch,s.roots,s.original,s.retained,s.Gone(),s.outside,
        s.players,s.others,s.complete ? 1 : 0,s.traveller ? 1 : 0,static_cast<double>(HavokHalf()));
    return s.Valid() && !battleBlocks;
}

bool JourneyClearance(const sw::OriginEpoch& from,const sw::OriginEpoch& to,const sw::limits::Contacts& anchors,
                      const sw::FlightBounds& flight) noexcept {
    const auto s=JourneySnapshot(to);
    sw::limits::Bodies bodies;
    const bool complete=StreamWorldBodyBounds(from,bodies);
    const auto clearance=sw::journey::Measure(to,HavokHalf(),anchors,bodies,flight);
    Log("SWJOURNEY shift epoch=%u roots=%u original=%u retained=%u gone=%u outside=%u players=%u others=%d complete=%d "
        "traveller=%d worlds=%u added=%u moving=%u groups=%u fixed=%u shots=%u anchor_room=%.4f body_room=%.4f "
        "flight_room=%.4f protected=%.4f half=%.0f",
        to.epoch,s.roots,s.original,s.retained,s.Gone(),s.outside,s.players,s.others,s.complete && complete ? 1 : 0,
        s.traveller ? 1 : 0,bodies.worlds,bodies.added,bodies.moving,bodies.boxes,bodies.attached,flight.seen,
        clearance.terrain,clearance.motion,clearance.shots,clearance.Minimum(),static_cast<double>(HavokHalf()));
    return complete && s.Valid() && clearance.Valid();
}
