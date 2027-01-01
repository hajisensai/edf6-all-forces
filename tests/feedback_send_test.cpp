// 游戏内反馈的后台线程（src/feedback_send.cpp）对着本机的假服务器：收日志（正在写的也收）、打包、截图编码、上传、
// 各种拒绝、断线、中途取消、退出时收尾。只连 127.0.0.1；没有假服务器时必须拒绝发送。
#include <winsock2.h>
#include <ws2tcpip.h>
#include "../src/feedback_send.h"
#include <cstdio>
#include <string>
#include <thread>

namespace fb=crew::feedback;
static int bad=0;
#define CHECK(c) do{ if(!(c)){std::printf("FAIL %d: %s\n",__LINE__,#c);++bad;} }while(0)
static void Say(const char* s) noexcept { std::printf("%s\n",s); }

// 收一个请求，回 `reply`（空：不答，直接断）。hang：收了头就不动，等对方断开。
struct Server {
    SOCKET s=INVALID_SOCKET;
    unsigned short port=0;
    std::string got;
    std::thread t;
    Server(std::string reply,bool hang=false) {
        s=socket(AF_INET,SOCK_STREAM,0);
        sockaddr_in a{};
        a.sin_family=AF_INET;
        a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        int n=sizeof(a);
        bind(s,reinterpret_cast<sockaddr*>(&a),n);
        listen(s,1);
        getsockname(s,reinterpret_cast<sockaddr*>(&a),&n);
        port=ntohs(a.sin_port);
        t=std::thread([this,reply=std::move(reply),hang]{
            const SOCKET c=accept(s,nullptr,nullptr);
            if(c==INVALID_SOCKET)return;
            char part[65536];
            std::size_t want=0;
            for(;;) {
                const int r=recv(c,part,sizeof(part),0);
                if(r<=0)break;
                if(hang)continue;
                got.append(part,static_cast<std::size_t>(r));
                const std::size_t end=got.find("\r\n\r\n");
                if(!want && end!=std::string::npos) {
                    const std::size_t at=got.find("Content-Length: ");
                    want=end+4+(at<end ? std::strtoull(got.c_str()+at+16,nullptr,10) : 0);
                }
                if(want && got.size()>=want)break;
            }
            if(!reply.empty())send(c,reply.data(),static_cast<int>(reply.size()),0);
            shutdown(c,SD_SEND);
            closesocket(c);
        });
    }
    void Join() { closesocket(s);if(t.joinable())t.join(); }
    ~Server() { Join(); }
};
static std::string Http(int code,const char* body) {
    return "HTTP/1.1 "+std::to_string(code)+" x\r\nContent-Length: "+std::to_string(std::strlen(body))+"\r\nConnection: close\r\n\r\n"+body;
}
static fb::Outcome Wait(fb::Courier& c) {
    fb::Outcome o;
    for(int i=0;i<6000;++i){if(c.TakeDone(&o))return o;Sleep(10);}
    return o;
}
static void Put(const std::wstring& path,const std::string& s) {
    FILE* f=nullptr;
    if(!_wfopen_s(&f,path.c_str(),L"wb") && f){std::fwrite(s.data(),1,s.size(),f);std::fclose(f);}
}
int main() {
    WSADATA w;
    if(WSAStartup(MAKEWORD(2,2),&w))return 2;
    wchar_t temp[MAX_PATH],root[MAX_PATH];
    GetTempPathW(MAX_PATH,temp);
    if(!GetTempFileNameW(temp,L"fbk",0,root))return 2;
    DeleteFileW(root);
    const std::wstring game=root,mods=game+L"\\Mods",plugins=mods+L"\\Plugins";
    CreateDirectoryW(game.c_str(),nullptr);CreateDirectoryW(mods.c_str(),nullptr);CreateDirectoryW(plugins.c_str(),nullptr);
    Put(plugins+L"\\EDF6VehicleCrew.log","x EDF6VehicleCrew 1 loading (build a)\nold run\ny EDF6VehicleCrew 1 loading (build b)\nthis run\n");
    Put(plugins+L"\\EDF6AutoTurret.log","rotated, no start here\n");
    Put(plugins+L"\\EDF6AutoTurret.log.1","a EDF6AutoTurret 1 loading (build a)\nold run\nz EDF6AutoTurret 1 loading (build b)\n");
    // 直连插件：暗号、地址不出门，别人的插件整个不收，横幅之前是以前的运行
    Put(plugins+L"\\EDF6Coop.ini","[DirectNet]\r\nKey=hunter2\r\nPublicAddress=home.example.org\r\nHostAddress=\r\n");
    Put(plugins+L"\\EDF6Coop.log","[1] ==== EDF6Coop 1 ====\nold run\n[2] ==== EDF6Coop 1 ====\nplayer from 198.51.100.7:27015 home.example.org\nhost 'late.example.com' refused\n");
    Put(plugins+L"\\EDF6MultiSlot.log","room late.example.com\n");
    Put(plugins+L"\\Other.ini","secret=1\r\n");
    Put(plugins+L"\\Other.log","other\n");
    Put(plugins+L"\\EDF6VehicleCrew.ini","[EDF6VehicleCrew]\r\nEnabled=1\r\n");
    Put(plugins+L"\\EDF6VehicleCrew.dll",std::string(200,'\0'));
    Put(game+L"\\ModLoader.log","loader\n");
    Put(mods+L"\\.edf6_install.json","{}");
    // 插件自己正开着写的日志
    const HANDLE writing=CreateFileW((plugins+L"\\EDF6VehicleCrew.log").c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    const fb::Folders from{game,plugins,"in-game feedback\r\n"};
    {
        const fb::Logs l=fb::Collect(from,[](void*){return false;},nullptr);
        std::string names;
        for(const fb::Item& i:l.items)names+=i.name+"="+std::to_string(i.size)+" ";
        std::printf("items %s\n",names.c_str());
        CHECK(l.ok && l.zip.substr(0,2)=="PK");
        for(const char* n:{"Plugins/EDF6AutoTurret.log.1","Plugins/EDF6VehicleCrew.ini","game/ModLoader.log","Mods/.edf6_install.json","versions.txt"})
            CHECK(names.find(n)!=std::string::npos);
        CHECK(names.find("Plugins/EDF6VehicleCrew.log=47 ")!=std::string::npos);   // 只有这一次运行的两行
        CHECK(names.find("Plugins/EDF6AutoTurret.log.1=37 ")!=std::string::npos);  // 上一段也只要最后一次启动起
        CHECK(names.find("Other")==std::string::npos);
        // 小文件多半存原样或能在 zip 里直接看到；名字和大小对得上打码后的
        CHECK(names.find("Plugins/EDF6Coop.ini="+std::to_string(std::strlen("[DirectNet]\r\nKey=<set>\r\nPublicAddress=<set>\r\nHostAddress=<not set>\r\n"))+" ")!=std::string::npos);
        CHECK(names.find("Plugins/EDF6Coop.log="+std::to_string(std::strlen("[2] ==== EDF6Coop 1 ====\nplayer from <addrN>:27015 <addrN>\nhost '<addrN>' refused\n"))+" ")!=std::string::npos);
        CHECK(names.find("Plugins/EDF6MultiSlot.log=13 ")!=std::string::npos);     // 域名是从别的日志学来的
        for(const char* word:{"hunter2","198.51.100.7","home.example","late.example"})CHECK(l.zip.find(word)==std::string::npos);
    }
    CloseHandle(writing);
    {   // 一次很长的运行：开头比 12 MiB 还早，也认得出来，不去拿 .log.1；裁掉多少写明
        std::string big="old\nq EDF6AutoTurret 1 loading (build c)\n";
        while(big.size()<(14u<<20))big+="a line of this long run, all the same as the others\n";
        Put(plugins+L"\\EDF6AutoTurret.log",big);
        const fb::Logs l=fb::Collect(from,[](void*){return false;},nullptr);
        bool before=false;
        std::size_t size=0;
        for(const fb::Item& i:l.items){before=before || i.name=="Plugins/EDF6AutoTurret.log.1";if(i.name=="Plugins/EDF6AutoTurret.log")size=i.size;}
        CHECK(l.ok && !before && size>(11u<<20) && size<=fb::kLogTail);
    }
    const auto shot=[](bool noise) {
        auto s=std::make_unique<fb::Shot>();
        s->w=noise ? 2560u : 64u;s->h=noise ? 1440u : 32u;
        s->bgra.resize(static_cast<std::size_t>(s->w)*s->h*4,0x40);
        std::uint32_t r=1;
        if(noise)for(unsigned char& b:s->bgra){r=r*1664525u+1013904223u;b=static_cast<unsigned char>(r>>24);}
        return s;
    };
    {   // 缩略图：平均、不放大、不透明
        fb::Shot s;
        s.w=4;s.h=2;
        for(int i=0;i<8;++i)for(const int v:{i%4<2 ? 10 : 30,i<4 ? 0 : 100,7,0})s.bgra.push_back(static_cast<unsigned char>(v));
        const fb::Shot t=fb::Shrink(s,2,2);
        CHECK(t.w==2 && t.h==1 && t.bgra==(std::vector<unsigned char>{10,50,7,255,30,50,7,255}));
        CHECK(fb::Shrink(s,99,99).w==4 && fb::Shrink(fb::Shot{},9,9).bgra.empty());
    }
    const auto packed=[](fb::Courier& c) {
        for(int i=0;i<6000 && c.Look().packing;++i)Sleep(10);
        return c.Look();
    };
    {   // 编不出图片：说没有，日志照样备好；之前那张也不再用
        fb::Courier c(&Say);
        c.Pack(shot(false),true,from);
        fb::Ready r=packed(c);
        CHECK(r.ok && r.shot && r.thumb && r.thumb->w==64);
        auto broken=shot(false);
        broken->bgra.pop_back();
        c.Pack(std::move(broken),false,from);
        r=packed(c);
        CHECK(r.ok && !r.shot && !r.shotSize && !r.thumb);
        // 打到一半不要了：旧结果作废，只有新的
        c.Pack(shot(true),true,from);
        c.Forget();
        CHECK(!c.Look().packing && !c.Look().ok);
        c.Pack(shot(false),true,from);
        r=packed(c);
        CHECK(r.ok && r.shot && r.thumb && r.thumb->w==64);
        Sleep(300);
        CHECK(c.Look().thumb==r.thumb);
    }
    {   // 线程起不来：当场说没打成，不一直停在「准备中」；能起了再交，照样做
        static bool up=false;
        fb::Courier c(&Say,[](LPTHREAD_START_ROUTINE run,void* self) noexcept -> HANDLE { return up ? fb::Courier::Start(run,self) : nullptr; });
        c.Pack(shot(false),true,from);
        CHECK(!c.Look().packing && !c.Look().ok && !c.Look().shot);
        c.Send(fb::Letter{});
        fb::Outcome o;
        CHECK(c.TakeDone(&o) && o.result==fb::Result::packFailed && !c.TakeDone(&o));
        up=true;
        c.Pack(shot(false),true,from);
        const fb::Ready r=packed(c);
        CHECK(r.ok && r.shot && !c.TakeDone(&o));
    }
    const fb::Letter letter{"5.1 build b","in-game; scene hq","\xE4\xB8\xAD\xE6\x96\x87",true};
    {
        fb::Courier c(&Say);
        c.Pack(shot(false),true,from);
        {   // 没有假服务器的测试环境：不发
            fb::RefuseLiveServer();
            c.Send(letter);
            CHECK(Wait(c).result==fb::Result::noTestServer);
        }
        {
            Server s(Http(201,"{\"id\":77,\"files\":2}"));
            fb::UseTestServer(s.port);
            c.Send(letter);
            const fb::Outcome o=Wait(c);
            s.Join();
            CHECK(o.result==fb::Result::sent && o.id==77 && c.Percent()==100);
            CHECK(s.got.find("POST /api/exe-feedback HTTP/1.1")==0 && s.got.find("X-EDF6-Machine: "+fb::MachineId()+"\r\n")!=std::string::npos);
            CHECK(fb::MachineId().size()==64 && s.got.find("Origin:")==std::string::npos);
            CHECK(s.got.find("name=\"note\"\r\n\r\n\xE4\xB8\xAD\xE6\x96\x87\r\n")!=std::string::npos);
            CHECK(s.got.find("name=\"logs\"; filename=\"logs-")!=std::string::npos && s.got.find("name=\"file\"; filename=\"screenshot-")!=std::string::npos);
            CHECK(s.got.find(".png\"")!=std::string::npos);
        }
        struct Case { int code; fb::Result want; } cases[]={{429,fb::Result::busy},{413,fb::Result::tooLarge},{400,fb::Result::refused},{503,fb::Result::server},{302,fb::Result::badReply}};
        for(const Case& k:cases) {
            Server s(Http(k.code,"{}"));
            fb::UseTestServer(s.port);
            c.Send(letter);
            CHECK(Wait(c).result==k.want);
        }
        {   // 不带截图再发一次：同一份包还在
            Server s(Http(201,"{\"id\":78}"));
            fb::UseTestServer(s.port);
            fb::Letter without=letter;
            without.withShot=false;
            c.Send(without);
            CHECK(Wait(c).id==78);
            s.Join();
            CHECK(s.got.find("screenshot-")==std::string::npos);
        }
        unsigned short dead=0;
        {Server s("");dead=s.port;}
        fb::UseTestServer(dead);
        c.Send(letter);
        CHECK(Wait(c).result==fb::Result::offline);           // 没人听：断网
        {   // 发到一半取消，马上有结果
            Server s("",true);
            fb::UseTestServer(s.port);
            c.Pack(shot(true),false,from);
            c.Send(letter);
            Sleep(1500);
            c.CancelSend();
            CHECK(Wait(c).result==fb::Result::cancelled);
            const fb::Ready r=c.Look();
            CHECK(r.ok && r.shot && r.jpeg && r.shotSize<=fb::kShotMost);   // 大截图换成 JPEG，包还在
        }
        {   // 游戏退出时还在发：两秒内收尾
            Server s("",true);
            fb::UseTestServer(s.port);
            c.Send(letter);
            Sleep(500);
            const ULONGLONG at=GetTickCount64();
            c.Stop(2000);
            CHECK(GetTickCount64()-at<1900);
            c.Send(letter);                                    // 之后的活不收
            fb::Outcome none;
            CHECK(!c.Look().packing && (c.TakeDone(&none),!c.TakeDone(&none)));
        }
    }
    for(const wchar_t* f:{L"\\Mods\\Plugins\\EDF6VehicleCrew.log",L"\\Mods\\Plugins\\EDF6AutoTurret.log",L"\\Mods\\Plugins\\EDF6AutoTurret.log.1",
                          L"\\Mods\\Plugins\\EDF6VehicleCrew.ini",L"\\Mods\\Plugins\\EDF6Coop.ini",L"\\Mods\\Plugins\\EDF6Coop.log",L"\\Mods\\Plugins\\EDF6MultiSlot.log",
                          L"\\Mods\\Plugins\\Other.ini",L"\\Mods\\Plugins\\Other.log",L"\\Mods\\Plugins\\EDF6VehicleCrew.dll",L"\\ModLoader.log",L"\\Mods\\.edf6_install.json"})
        DeleteFileW((game+f).c_str());
    RemoveDirectoryW(plugins.c_str());RemoveDirectoryW(mods.c_str());RemoveDirectoryW(game.c_str());
    WSACleanup();
    std::printf(bad ? "%d FAILED\n" : "feedback send ok\n",bad);
    return bad ? 1 : 0;
}
