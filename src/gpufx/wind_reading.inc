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
    if(!pool || !optEnabled.load(std::memory_order_relaxed)) {
        field.air=FlightWind();
        return field;
    }
    const float now=pool->Now();
    const F3 p=Make(at);
    field.air=wind::Vector(pool->Wind());
    float nearest=1e10f;
    if(localWeather)for(unsigned i=0;i<localWeather->count;++i) {
        const auto& e=localWeather->nearField[i];
        const float d=Len(p-Make(e.pos));
        if(d>=nearest || !e.weather.ready)continue;
        nearest=d;
        field.roof=e.weather.roof;field.lee=e.weather.windBreak;
    }
    AirReading read{};
    AcquireSRWLockShared(&windLock);read=deliveredAir;ReleaseSRWLockShared(&windLock);
    if(now>=read.when && now-read.when<=.28f && optAir.load(std::memory_order_relaxed)) {
        float best=1e9f;
        for(unsigned i=0;i<read.count;++i) {
            const auto& row=read.rows[i];
            const float d=Len(p-Make(row.cell));
            if(!(d<best && d<30.f))continue;
            const auto* u=row.sample;
            if(!std::isfinite(u[0]+u[1]+u[2]+u[3]))continue;
            best=d;
            const float w=1.f-Smoothstep(.11f,.28f,now-read.when);
            field.air=wind::Vector(pool->Wind())+wind::Vector(u)*w;
            field.excess=u[3]*w;field.sampled=true;
        }
    }
    if(optAir.load(std::memory_order_relaxed)) {
        F3 flow{},blast{};
        for(int i=0;i<wakeCount;++i) {
            if(wakeOwners[i]==rider || (vehicle && wakeOwners[i]==vehicle))continue;
            const auto& d=bodyWakes[i];
            const F3 r=p-Make(d.center);
            if(Dot(r,r)>d.reach*d.reach)continue;
            flow=flow+Induced(&d,1,p,.12f,-1.f,now);
        }
        for(const auto& wave:blastAir)if(wave.live)Blast(wave.d,p,-1.f,now,blast);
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
        field.fire=wind::Unit(field.fire+a*a*(h.kind==heatfield::Source::blast ? .28f : 1.f));
        field.fireDirection=field.fireDirection+toward*(a/(1.f+d));
    }
    return field;
}
