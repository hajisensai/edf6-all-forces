// 游戏内反馈的纯逻辑（src/feedback_core.h）和日志包（src/feedback_zip.cpp）。带一个路径参数时另写一个包给
// tests/test_feedback_core.py：Python 的 zipfile 解得开，机器号与安装器的 machine_hash 一致。
#include "../src/feedback_zip.h"
#include "../src/content_hash.h"
#include <cstdio>
#include <cstdlib>

namespace fb=crew::feedback;
static int bad=0;
#define CHECK(c) do{ if(!(c)){std::printf("FAIL %d: %s\n",__LINE__,#c);++bad;} }while(0)

static void Text() {
    fb::Editor e;
    CHECK(e.Blank());
    e.Insert(L" \r\n");CHECK(e.Text()==L" \n" && e.Blank());
    e.Clear();
    e.Insert(L"ab\x0007\tc");CHECK(e.Text()==L"ab c");
    e.Insert(L"\xD83D\xDE00");CHECK(e.Text().size()==6);
    e.Left();CHECK(e.Caret()==4);
    e.Right();e.Backspace();CHECK(e.Text()==L"ab c");
    e.Insert(L"\xD83D");CHECK(e.Text()==L"ab c");       // 半个代理对不进来
    e.Left();e.Delete();CHECK(e.Text()==L"ab ");
    e.Clear();
    e.Insert(std::wstring(fb::kNoteMost-1,L'x'));
    e.Insert(L"\xD83D\xDE00");CHECK(e.Text().size()==static_cast<std::size_t>(fb::kNoteMost-1));   // 放不下整个就不放
    e.Insert(L"yz");CHECK(e.Text().size()==static_cast<std::size_t>(fb::kNoteMost));
    // 换行：宽 4 个字高
    const std::wstring s=L"一二三四五\n\nab";
    const auto l=fb::Lines(s,4.f);
    CHECK(l.size()==4 && l[0].end==4 && l[1].begin==4 && l[1].end==5 && l[2].begin==6 && l[2].end==6 && l[3].begin==7);
    CHECK(fb::Lines(L"",4.f).size()==1 && fb::Lines(L"a\n",4.f).size()==2);
    e.Clear();e.Insert(s);
    CHECK(e.Vertical(-1,4.f) && e.Caret()==6);
    CHECK(e.Vertical(-1,4.f) && e.Caret()==4);
    CHECK(e.Vertical(-1,4.f) && e.Caret()==0 && !e.Vertical(-1,4.f));
    e.End(4.f);CHECK(e.Caret()==3);                       // 不跳到下一行的行首
    e.Click(4.f,1,9.f);CHECK(e.Caret()==5);
    e.Click(4.f,99,0.f);CHECK(e.Caret()==7);
    CHECK(fb::Utf8(L"a\x00E9\x4E2D\xD83D\xDE00\xD83D")=="a\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80\xEF\xBF\xBD");
    CHECK(fb::Clipped("a\xE4\xB8\xAD",3)=="a" && fb::Clipped("abc",3)=="abc");
}
static void Form() {
    const std::string data("PK\0\r\n--x",8);
    const std::vector<fb::Field> f{{"version","1"},{"note","two\nlines"}};
    const std::vector<fb::File> files{{"logs","logs-1.zip",&data}};
    CHECK(fb::Multipart("B",f,files)==std::string("--B\r\nContent-Disposition: form-data; name=\"version\"\r\n\r\n1\r\n"
        "--B\r\nContent-Disposition: form-data; name=\"note\"\r\n\r\ntwo\nlines\r\n"
        "--B\r\nContent-Disposition: form-data; name=\"logs\"; filename=\"logs-1.zip\"\r\nContent-Type: application/octet-stream\r\n\r\n")
        +data+"\r\n--B--\r\n");
    const std::string first=fb::Boundary(f,files,7);
    const std::string holds="x"+first+"y";
    CHECK(fb::Boundary(f,{{"logs","a.zip",&holds}},7)!=first);
}
static void Logs() {
    CHECK(fb::Tail("abc\ndef\n",100)=="abc\ndef\n");
    const std::string cut=fb::Tail("aaaa\nbbbb\ncccc\n",7);
    CHECK(cut.size()>5 && cut.substr(cut.size()-5)=="cccc\n" && cut.find("10 earlier")!=std::string::npos && cut.find("bbbb")==std::string::npos);
    CHECK(fb::Tail("aaaa\nbbbb\n",5).find("bbbb\n")!=std::string::npos);   // 正好在行首
    const std::string log="1 EDF6VehicleCrew 1 loading (build a)\nold\n2 EDF6VehicleCrew 1 loading (build b)\nnew\n";
    CHECK(log.substr(fb::RunStart(log)).substr(0,1)=="2" && fb::RunStart("nothing")==std::string::npos);
    // 大小裁剪：压不小的大日志砍到放得下，ini 一个字不动
    std::string noise;
    std::uint32_t r=1;
    for(int i=0;i<(3<<20);++i){r=r*1664525u+1013904223u;noise.push_back(static_cast<char>(r>>24));}
    std::vector<fb::Source> in{{"Plugins/a.log",noise,true,0},{"Plugins/a.ini","[x]\nk=1\n",false,0},{"Plugins/b.log","small\n",true,0}};
    const auto never=[]{return false;};
    const auto fit=fb::Fit(in,1u<<20,fb::Deflate,never);
    CHECK(fit.size()==3 && fb::ZipSize(fit)<=(1u<<20) && fb::Zip(fit).size()==fb::ZipSize(fit));
    CHECK(fit[1].size==8 && fit[2].size==6 && fit[0].size>(256u<<10));
    CHECK(fb::Fit(in,1u<<20,fb::Deflate,[]{return true;}).empty());
    CHECK(fb::Fit({{"v.txt",noise,false,0}},1u<<20,fb::Deflate,never).empty());
    static_assert(fb::kShotMost+fb::kLogsMost+fb::kFormRoom==fb::kUploadMost);
}
static void Replies() {
    using R=fb::Result;
    CHECK(fb::Reply(201,"{\"id\":412,\"files\":2}").result==R::sent && fb::Reply(201,"{\"id\": 412}").id==412);
    CHECK(fb::Reply(200,"<html>").result==R::badReply && fb::Reply(302,"").result==R::badReply);
    CHECK(fb::Reply(429,"").result==R::busy && fb::Reply(413,"").result==R::tooLarge && fb::Reply(400,"").result==R::refused);
    CHECK(fb::Reply(503,"").result==R::server && fb::Reply(504,"").result==R::timeout);
    CHECK(fb::Failure(12002).result==R::timeout && fb::Failure(12007).result==R::offline && fb::Failure(12029).result==R::offline);
    CHECK(fb::Failure(12175).result==R::secure && fb::Failure(12017).result==R::cancelled);
    CHECK(fb::LoopbackPort("http://127.0.0.1:8123")==8123 && fb::LoopbackPort("http://127.0.0.1:8123/")==8123);
    for(const char* u:{"https://edf6.fushi.moe","http://127.0.0.1","http://127.0.0.1:0","http://127.0.0.1:99999","http://127.0.0.1:80@x",
                       "http://127.0.0.1.evil:80","http://localhost:80",""})CHECK(fb::LoopbackPort(u)==0);
    fb::Where w;
    w.scene=fb::Scene::mission;w.mission=12;w.online=true;
    CHECK(fb::ClientLine(w,"5.1","abc","Windows 11","")=="in-game; scene mission; mission 12; online; EDF6VehicleCrew 5.1 build abc; Windows 11");
    CHECK(fb::ClientLine(w,"5.1",std::string(900,'b'),"","").size()==fb::kClientMost);
}
static void States() {
    fb::Draft d;
    CHECK(fb::StartsNew(d,true) && !fb::StartsNew(d,false));
    CHECK(!d.Send(true) && d.phase==fb::Phase::writing);
    d.packing=true;
    CHECK(!d.Send(false) && d.phase==fb::Phase::sending && !d.Editable());
    CHECK(d.Packed(true) && !d.Packed(true));                // 包好后发一次
    d.Done(fb::Reply(429,""));
    CHECK(d.phase==fb::Phase::failed && d.Editable() && !fb::StartsNew(d,true) && !fb::StartsNew(d,false));
    CHECK(d.Send(false) && !d.Send(false));                  // 直接重发；发送中不能再按
    d.Done(fb::Reply(201,"{\"id\":5}"));
    CHECK(d.phase==fb::Phase::sent && d.last.id==5 && fb::StartsNew(d,false));
    d=fb::Draft{};d.packing=true;d.Send(false);
    CHECK(!d.Packed(false) && d.phase==fb::Phase::failed && d.last.result==fb::Result::packFailed);
    d=fb::Draft{};d.Send(false);d.Done(fb::Failure(12017));
    CHECK(d.phase==fb::Phase::writing);
}
int main(int argc,char** argv) {
    Text();Form();Logs();Replies();States();
    if(argc>2) {   // <包> <GUID>…：写包，打印每个 GUID 的机器号
        std::vector<fb::Source> in{{"Plugins/EDF6VehicleCrew.log",std::string(100000,'a')+"\n",true,1767225600},
                                   {"Plugins/\xE4\xB8\xAD.ini","k=1\n",false,0},{"empty.txt","",false,0}};
        const std::string zip=fb::Zip(fb::Fit(in,fb::kLogsMost,fb::Deflate,[]{return false;}));
        FILE* f=nullptr;
        if(fopen_s(&f,argv[1],"wb") || !f)return 2;
        std::fwrite(zip.data(),1,zip.size(),f);
        std::fclose(f);
        const auto hash=crew::content::LoadHash();
        if(!hash)return 3;
        for(int i=2;i<argc;++i) {
            std::string t=fb::MachineText(std::wstring(argv[i],argv[i]+std::strlen(argv[i])));
            unsigned char out[32]{};
            if(hash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(t.data()),static_cast<ULONG>(t.size()),out,32)<0)return 4;
            std::printf("HASH %s\n",fb::Hex(out,32).c_str());
        }
    }
    std::printf(bad ? "%d FAILED\n" : "feedback core ok\n",bad);
    return bad ? 1 : 0;
}
