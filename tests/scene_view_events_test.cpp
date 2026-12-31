#include "scene_draw/view_events.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace crew::scenedraw;
namespace {
int checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::printf("FAIL %d: %s\n",__LINE__,#x);}}while(0)

int camera;
unsigned char commander,view;
alignas(16) unsigned char contextToken;
auto* const context=reinterpret_cast<ID3D11DeviceContext*>(&contextToken);
unsigned edges=0,collections=0,commands=0,opaque=0;

template<unsigned Index>
void Edge(void* cam,unsigned char* owner,bool begin) noexcept {
    CHECK(Index==edges%4);
    CHECK(cam==&camera && owner==&commander);
    CHECK(begin==(edges<4));
    ++edges;
}
void Dispatch() {
    NoteViewEdge(&camera,&commander,true);
    NoteCollected(&camera,&commander);
    CHECK(!SkipCommand(&commander,4));
    NoteOpaque(context,&view);
    NoteViewEdge(&camera,&commander,false);

    CHECK(AddViewEdge(Edge<0>));
    CHECK(AddViewEdge(Edge<1>));
    CHECK(AddViewEdge(Edge<2>));
    CHECK(AddViewEdge(Edge<3>));
    NoteViewEdge(&camera,&commander,true);
    CHECK(edges==4);
    CHECK(!AddViewEdge(Edge<4>));
    NoteViewEdge(&camera,&commander,false);
    CHECK(edges==8);

    onCollected.store([](void* cam,unsigned char* owner) noexcept {
        CHECK(cam==&camera && owner==&commander);
        ++collections;
    },std::memory_order_release);
    onSkip.store([](unsigned char* owner,unsigned command) noexcept {
        CHECK(owner==&commander);
        CHECK(command==3+commands);
        ++commands;
        return command==4;
    },std::memory_order_release);
    onOpaque.store([](ID3D11DeviceContext* dc,const unsigned char* data) noexcept {
        CHECK(dc==context && data==&view);
        ++opaque;
    },std::memory_order_release);
    NoteCollected(&camera,&commander);
    CHECK(!SkipCommand(&commander,3));
    CHECK(SkipCommand(&commander,4));
    NoteOpaque(context,&view);
    CHECK(collections==1 && commands==2 && opaque==1);
}
void CommandOrder() {
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path()/"src/frame_pacing.cpp");
    const std::string code((std::istreambuf_iterator<char>(file)),{});
    const auto start=code.find("void WorldCommand(");
    const auto barrier=code.find("scenedraw::NoteBarrier(command)",start);
    const auto skip=code.find("scenedraw::SkipCommand(",start);
    const auto call=code.find("kCommander)(",start);
    const auto collected=code.find("scenedraw::NoteCollected(",start);
    const auto restore=code.find("__finally",start);
    const auto end=code.find("void WorldFlush(",start);
    CHECK(start<barrier && barrier<skip && skip<call);
    CHECK(call<collected && collected<restore && restore<end && end!=std::string::npos);
}
}

int main() {
    Dispatch();
    CommandOrder();
    std::printf("scene view events: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
