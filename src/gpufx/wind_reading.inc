// Included at game-thread API scope. The same analytical primitives that
// advect particles are sampled at the listener, excluding the body that
// carries them. A dropped GPU sample never blocks either thread.
wind::Field WindAt(const float* at,const void* rider,const void* vehicle) noexcept {
    using namespace disturb;
    wind::Field field{};
    if(!at || !std::isfinite(at[0]+at[1]+at[2]))return field;
    float drips=0.f;
    RainSoundAt(at,field.rain,drips);field.drips=drips;
    field.foliage=foliage::Density(at);
    const auto background=windflow::runtime::At(at,mapAir,false);
    const auto resolved=windflow::runtime::At(at,mapAir,true);
    field.opening=resolved.whistle;
    field.air={resolved.flow.x,resolved.flow.y,resolved.flow.z};
    field.excess=resolved.flow.heat;
    if(resolved.isolated){field.roof=1.f;field.rain=field.drips=field.foliage=0.f;}
    if(!pool || !optEnabled.load(std::memory_order_relaxed))return field;
    const float now=pool->Now();
    const F3 p=Make(at);
    float nearest=1e10f;
    const boundary::Mask* walls=nullptr;
    if(localWeather)for(unsigned i=0;i<localWeather->count;++i) {
        const auto& e=localWeather->nearField[i];
        const float d=Len(p-Make(e.pos));
        if(d>=nearest || !e.weather.ready)continue;
        nearest=d;walls=&e.mask;
        if(!resolved.isolated){field.roof=e.weather.roof;field.lee=e.weather.windBreak;}
    }
    AirReading read{};
    AcquireSRWLockShared(&windLock);read=deliveredAir;ReleaseSRWLockShared(&windLock);
    // The GPU residual is relative to outdoor weather. A proven sealed
    // volume has its own pressure and heat, even at the same local cell.
    if(!resolved.isolated && now>=read.when && now-read.when<=.28f && optAir.load(std::memory_order_relaxed)) {
        float best=1e9f;
        for(unsigned i=0;i<read.count;++i) {
            const auto& row=read.rows[i];
            const float d=Len(p-Make(row.cell));
            if(!(d<best && d<9.f))continue;
            // A nearby readback may lie across a wall, on another
            // storey, or in the other half of a two-way thermal stream.
            // Keep searching for a valid ear instead of borrowing it.
            if((walls && !walls->ClearSegment(at,row.cell)) ||
               !windflow::runtime::SharesAir(at,row.cell))continue;
            const auto* u=row.sample;
            if(!std::isfinite(u[0]+u[1]+u[2]+u[3]))continue;
            best=d;
            const float w=1.f-Smoothstep(.11f,.28f,now-read.when);
            // The GPU residual includes each jet and thermal perturbation.
            // Cross-fade between the two estimates, never add a window twice.
            const wind::Vec base{background.flow.x,background.flow.y,background.flow.z};
            const wind::Vec fallback{resolved.flow.x,resolved.flow.y,resolved.flow.z};
            const float spatial=1.f-Smoothstep(1.5f,9.f,d);
            const float mix=w*spatial;
            field.air=fallback*(1.f-mix)+(base+wind::Vector(u))*mix;
            field.excess=resolved.flow.heat*(1.f-mix)+(background.flow.heat+u[3])*mix;
            field.sampled=mix>0;
        }
    }
    const bool halls=windflow::runtime::HasSealedHalls();
    if(optAir.load(std::memory_order_relaxed)) {
        F3 flow{},blast{};
        for(int i=0;i<wakeCount;++i) {
            if(wakeOwners[i]==rider || (vehicle && wakeOwners[i]==vehicle))continue;
            const auto& d=bodyWakes[i];
            const F3 r=p-Make(d.center);
            if(Dot(r,r)>d.reach*d.reach)continue;
            if(halls) {
                // The culling sphere of a fast wing can be hundreds of
                // metres behind it. Use the same nearest point as the
                // capsule kernel or the actual rotor hub, in this frame.
                F3 src=Make(d.a);
                if(d.kind==static_cast<std::uint32_t>(DisturbKind::capsule)) {
                    const auto axis=Make(d.b)-src;
                    const auto len2=Dot(axis,axis);
                    if(len2>1.e-8f)src=src+axis*Saturate(Dot(p-src,axis)/len2);
                }
                const float atBody[]{src.x,src.y,src.z};
                if(windflow::runtime::BlockedByHall(at,atBody))continue;
            }
            flow=flow+Induced(&d,1,p,.12f,-1.f,now);
        }
        for(const auto& wave:blastAir)if(wave.live && (!halls || !windflow::runtime::BlockedByHall(at,wave.d.a)))
            Blast(wave.d,p,-1.f,now,blast);
        const auto usable=[](F3 v) {
            const float speed=Len(v);
            if(!std::isfinite(speed))return wind::Vec{};
            if(speed>kMostAir)v=v*(kMostAir/speed);
            return wind::Vec{v.x,v.y,v.z};
        };
        field.wake=usable(flow);field.blast=usable(blast);
    }
    // Only a nearby heat source contributes to the sustained fire layer.
    // The muzzle's short pressure event already has its own report.
    for(unsigned i=0;i<heatfield::current.count;++i) {
        const auto& h=heatfield::current.spots[i];
        if(h.kind!=heatfield::Source::flame && h.kind!=heatfield::Source::blast)continue;
        const auto toward=wind::Vector(h.p)-wind::Vector(at);
        const float d=toward.Speed();
        const float a=h.power*wind::Unit(1.f-d/(5.f+3.f*h.radius));
        if(halls && a>0.f && windflow::runtime::BlockedByHall(at,h.p))continue;
        field.fire=wind::Unit(field.fire+a*a*(h.kind==heatfield::Source::blast ? .28f : 1.f));
        field.fireDirection=field.fireDirection+toward*(a/(1.f+d));
    }
    return field;
}
