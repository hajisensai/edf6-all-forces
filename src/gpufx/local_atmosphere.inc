// Included in gpufx.cpp after ListenerPosition. Only simulation touches
// the physics world. The render thread holds an immutable copy per view.
using Occluders=worldgeo::Mesh;
struct LocalWeather {
    struct Eye {
        boundary::Survey survey;
        boundary::Mask mask;
        boundary::Environment weather;
        float pos[3]{};
        std::shared_ptr<const Occluders> geometry;
        worldgeo::Details details;
        std::shared_ptr<const worldgeo::Actors> actors;
        std::shared_ptr<worldgeo::Actors> actorPool[3];
        unsigned actorPoolNext=0;
        float rebuilt=-1;
        worldgeo::Focus focus{};
        void Forget() noexcept {
            survey.Clear();geometry.reset();details.reset();actors.reset();
            for(auto& p:actorPool)p.reset();
            actorPoolNext=0;weather={};mask={};rebuilt=-1;focus={};
        }
        void Follow(const unsigned char* human,const float* next) noexcept {
            const worldgeo::Focus incoming{human,At<const void*>(human,edf::kSelfCtrl)};
            if(focus.Changed(incoming,worldgeo::Point(pos),worldgeo::Point(next)))Forget();
            focus=incoming;
            std::memcpy(pos,next,sizeof(pos));
        }
    };
    Eye nearField[boundary::kViews];
    unsigned count=0;
    windflow::Environment ambient;
    std::unique_ptr<boundary::Survey> probeSurvey;
    std::uint64_t playerSurveySerial=0;
#ifdef EDF6VehicleCrew_EXPORTS
    bool visitedWindow=false;
#endif
    void MeasureWindow(float now,bool single) noexcept {
        const auto mode=single && ambient.grid && optAir.load(std::memory_order_relaxed) ?
            windflow::runtime::WindowProbeMode() : windflow::WindowMode::off;
        if(mode==windflow::WindowMode::off) {
            probeSurvey.reset();ambient.probe.reset();return;
        }
        if(mode==windflow::WindowMode::secondary && ambient.probe && ambient.probe->serial==ambient.grid->serial)return;
        try {
            if(mode==windflow::WindowMode::player) {
                // Use only the ordinary eye's own freshly surveyed mask
                // and local openings. Never recenter it on a target.
                ambient.probe.reset();probeSurvey.reset();
                const auto& eye=nearField[0];
                const auto& vents=ambient.windows[0];
                const auto choice=boundary::PlayerWindow(eye.mask,vents);
#ifdef EDF6VehicleCrew_EXPORTS
                if(playerSurveySerial!=ambient.grid->serial) {
                    playerSurveySerial=ambient.grid->serial;
                    if(!visitedWindow && windflow::runtime::VisitWindow()){visitedWindow=true;return;}
                    Log("WIND player_survey serial=%llu eye=(%.3f,%.3f,%.3f) ready=%u nearby=%zu supported=%u",
                        static_cast<unsigned long long>(playerSurveySerial),eye.pos[0],eye.pos[1],eye.pos[2],
                        eye.weather.ready ? 1u : 0u,vents.jets.size(),choice.jet ? 1u : 0u);
                }
#endif
                if(!choice.jet || !eye.weather.ready)return;
                auto sample=windflow::runtime::ObserveWindow(nullptr,choice.jet);
                if(!sample || !sample->player || sample->serial!=ambient.grid->serial)return;
                std::copy_n(choice.cell,3,sample->cell);
                sample->local=vents;
                sample->ready=true;sample->walls=std::make_shared<boundary::Mask>(eye.mask);
                ambient.probe=std::move(sample);
                return;
            }
            auto sample=windflow::runtime::ObserveWindow(ambient.probe.get(),nullptr);
            if(!sample){ambient.probe.reset();probeSurvey.reset();return;}
            const auto* p=sample->target.center;
            if(!probeSurvey || !ambient.probe || ambient.probe->building!=sample->building ||
               worldgeo::Distance2(worldgeo::Point(p),worldgeo::Point(ambient.probe->target.center))>.01f)
                probeSurvey=std::make_unique<boundary::Survey>();
            probeSurvey->SampleRays(p,now,64u,[](const float* a,const float* b,float* hit,float* normal) noexcept {
                return MapFixedRayNormal(a,b,hit,normal)>=0.f;
            });
            auto mask=std::make_shared<boundary::Mask>();
            const auto v=FlightWind(p);
            const float flow[]={v.x,v.y,v.z};
            sample->ready=probeSurvey->Build(p,now,flow,*mask,nullptr,true).ready;
            mask->Open(sample->local);
            sample->walls=std::move(mask);ambient.probe=std::move(sample);
        } catch(...) {ambient.probe.reset();probeSurvey.reset();}
    }
    void MoveOrigin(const float* delta) noexcept {
        ambient.MoveOrigin(delta);
        for(auto& e:nearField) {
            e.survey.MoveOrigin(delta);e.mask.MoveOrigin(delta);AddOffset(e.pos,delta);
            e.geometry.reset();e.details.reset();e.actors.reset();
            for(auto& p:e.actorPool)p.reset();
            e.actorPoolNext=0;e.rebuilt=-1;
        }
    }
    void Broken(const float* p) noexcept {
        for(auto& e:nearField){e.survey.Invalidate(p,24.f);e.details.reset();e.rebuilt=-1;}
    }
    // A warm static survey usually has the same size as its predecessor.
    // Avoid repeatedly copying the whole mesh during geometric growth.
    static constexpr std::size_t ReserveTriangles(std::size_t last) noexcept {
        return (std::min<std::size_t>)(rays::kMaxExtra,(std::max<std::size_t>)(1024,last+last/8));
    }
    void Step(float now,bool rayTracing) {
        auto& first=nearField[0];
        const auto* primary=PlayerHuman();
        float at[3]{};
        if(!primary || !ListenerPosition(at) || !worldgeo::Finite(worldgeo::Point(at))) {
            if(count)for(auto& field:nearField)field.Forget();
            ambient={};
            count=0;return;
        }
        first.Follow(primary,at);
        count=1;
        unsigned char* players[2]{};
        const int n=LocalPlayers(players,2);
        for(int i=0;i<n && count<2;++i) {
            const auto* h=players[i];
            if(h==primary || !Readable(h,edf::kPosition+12))continue;
            std::memcpy(at,h+edf::kPosition,sizeof(at));
            if(!worldgeo::Finite(worldgeo::Point(at)))continue;
            if(worldgeo::Distance2(worldgeo::Point(at),worldgeo::Point(first.pos))>36.f) {
                nearField[1].Follow(h,at);count=2;
            }
        }
        if(count==1)ambient.windows[1].jets.clear();
        const bool ready=MapRayReady();
        for(unsigned i=0;i<count;++i) {
            auto& e=nearField[i];
            if(ready)e.survey.SampleRays(e.pos,now,count==1 ? 16u : 12u,
              [](const float* a,const float* b,float* hit,float* normal) noexcept {
                return MapFixedRayNormal(a,b,hit,normal)>=0.f;
              });
            else e.survey.Clear();
            const bool rebuild=rayTracing && (now-e.rebuilt>=.2f || now<e.rebuilt || !e.geometry);
            auto mesh=rebuild ? std::make_shared<Occluders>() : nullptr;
            if(mesh)mesh->reserve(ReserveTriangles(e.geometry ? e.geometry->size() : 0));
            windflow::runtime::View(e.pos,i,ambient);
            const auto velocity=FlightWind(e.pos);
            const float flow[3]{velocity.x,velocity.y,velocity.z};
            e.weather=e.survey.Build(e.pos,now,flow,e.mask,mesh.get());
            e.mask.Open(ambient.windows[i]);
            if(mesh) {
                worldgeo::Append(e.pos,mesh,e.details);
                e.geometry=std::move(mesh);e.rebuilt=now;
            }
            if(rayTracing && e.details)e.details->Promote(e.geometry);
            // Fast movers use fresh bone poses. Do not recapture, copy or
            // rebuild the static terrain when one vehicle changes course.
            // Reuse a pooled buffer with use_count() == 1 (unreferenced by publishedWeather
            // or the render thread) so steady-state frames avoid heap allocation + page faults.
            const std::size_t prevActors=e.actors ? e.actors->size() : 0;
            e.actors.reset();
            if(rayTracing) {
                std::shared_ptr<worldgeo::Actors> poses;
                for(unsigned k=0;k<3;++k) {
                    const unsigned idx=(e.actorPoolNext+k)%3;
                    auto& slot=e.actorPool[idx];
                    if(slot && slot.use_count()==1) {
                        poses=slot;
                        e.actorPoolNext=(idx+1)%3;
                        break;
                    }
                }
                if(!poses) {
                    poses=std::make_shared<worldgeo::Actors>();
                    if(prevActors)poses->reserve(prevActors+prevActors/8);
                    for(unsigned k=0;k<3;++k)if(!e.actorPool[k]){e.actorPool[k]=poses;e.actorPoolNext=(k+1)%3;break;}
                }
                worldgeo::CollectActors(e.pos,*poses);
                if(!poses->empty())e.actors=std::move(poses);
            } else {e.geometry.reset();e.details.reset();}
        }
        if(count==1 && nearField[1].focus.human)nearField[1].Forget();
        MeasureWindow(now,ready && count==1 && n==1);
    }
};
std::unique_ptr<LocalWeather> localWeather;
struct WeatherFrame {
    windflow::Environment ambient;
    boundary::Mask field[boundary::kViews]{};
    std::shared_ptr<const Occluders> mesh[boundary::kViews];
    std::shared_ptr<const worldgeo::Actors> actors[boundary::kViews];
    unsigned count=0;
    void Publish(const LocalWeather* local) {
        const unsigned next=local ? local->count : 0u;
        if(next)ambient=local->ambient;
        else ambient={};
        for(unsigned i=0;i<next;++i) {
            field[i]=local->nearField[i].mask;
            mesh[i]=local->nearField[i].geometry;
            actors[i]=local->nearField[i].actors;
        }
        // Drop the producer references as soon as a split view leaves.
        // In-flight draws retain their own shared snapshots.
        for(unsigned i=next;i<count;++i) {
            field[i]={};mesh[i].reset();actors[i].reset();
        }
        count=next;
    }
    void MoveOrigin(const float* delta) noexcept {
        ambient.MoveOrigin(delta);
        for(unsigned i=0;i<count;++i){field[i].MoveOrigin(delta);mesh[i].reset();actors[i].reset();}
    }
};
WeatherFrame publishedWeather;
float DistanceToEither(const float* position,const float* first) noexcept {
    const auto squared=[&](const float* eye){
        const float x=position[0]-eye[0],y=position[1]-eye[1],z=position[2]-eye[2];return x*x+y*y+z*z;
    };
    float d=squared(first);
    if(localWeather && localWeather->count==2)d=(std::min)(d,squared(localWeather->nearField[1].pos));
    return d;
}
