// 游戏内反馈的纯逻辑（src/feedback_core.h）和日志包（src/feedback_zip.cpp）。带一个路径参数时另写一个包给
// tests/test_feedback_core.py：Python 的 zipfile 解得开，机器号与安装器的 machine_hash 一致。
#include "../src/feedback_zip.h"
#include "../src/content_hash.h"
#include "../src/feedback_mouse.h"
#include "../src/feedback_redact.h"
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
    CHECK(!d.CanSend(false));                                // 清单还没有：看不到要发什么，不能发
    d.packing=true;
    CHECK(fb::StartsNew(d,true) && !d.Send(false) && d.phase==fb::Phase::writing);   // 没写字时重开：打到一半的旧包也作废
    d.Packed(true);
    CHECK(!d.Send(true) && d.Send(false) && d.phase==fb::Phase::sending && !d.Editable());
    d.Done(fb::Reply(429,""));
    CHECK(d.phase==fb::Phase::failed && d.Editable() && !fb::StartsNew(d,true) && !fb::StartsNew(d,false));
    CHECK(d.Send(false) && !d.Send(false));                  // 直接重发；发送中不能再按
    d.Done(fb::Reply(201,"{\"id\":5}"));
    CHECK(d.phase==fb::Phase::sent && d.last.id==5 && fb::StartsNew(d,false));
    d=fb::Draft{};d.packing=true;d.Packed(false);
    CHECK(!d.CanSend(false) && d.phase==fb::Phase::failed && d.last.result==fb::Result::packFailed);
    d.packing=true;d.Packed(true);                           // 重开后打成了
    CHECK(d.CanSend(false) && d.phase==fb::Phase::writing);
    d.packing=true;
    CHECK(!d.CanSend(false));                                // 换截图、收新日志的时候先等它
    d=fb::Draft{};d.Packed(true);d.Send(false);d.Done(fb::Failure(12017));
    CHECK(d.phase==fb::Phase::writing);
}
// 鼠标：框开着时游戏的三个函数只改「想要的」；关框照它恢复，要锁就先居中再清（0x11845B0 的次序）。
static unsigned char freeByte=0,showByte=0,focusByte=1;
static int centred=0;
static bool freeWhenCentred=false;
static void Mouse() {
    fb::MouseHold m;
    m.Frame(true);CHECK(!m.Held());                          // 没接上：什么都不动
    m.Use({&freeByte,&showByte,&focusByte,[]() noexcept {++centred;freeWhenCentred=freeByte!=0;}});
    m.Set(true);CHECK(freeByte && showByte);
    m.Show(false);CHECK(freeByte && !showByte);
    m.Lock(false);CHECK(freeByte && !centred);
    m.Lock(true);CHECK(!freeByte && !showByte && centred==1);   // 没按住时和原版一样
    // 任务里打开、关上：期间每帧的 Lock 不动光标，关框先居中再锁
    m.Frame(true);CHECK(m.Held() && freeByte && showByte && !m.WantFree());
    m.Lock(true);CHECK(freeByte && showByte && centred==1);
    m.Frame(false);CHECK(!m.Held() && !freeByte && !showByte && centred==2 && freeWhenCentred);
    // 任务里打开，期间切到菜单：关框后菜单的鼠标是放开的
    m.Frame(true);m.Lock(true);m.Set(true);m.Frame(true);m.Frame(false);
    CHECK(freeByte && showByte && centred==2);
    // 反过来：菜单里打开，期间进了任务
    m.Frame(true);m.Set(false);m.Show(false);m.Lock(true);m.Frame(false);
    CHECK(!freeByte && !showByte && centred==3);
    // 窗口不在前面：照样恢复，只是不去动别的程序的光标
    m.Frame(true);focusByte=0;m.Lock(true);m.Frame(false);
    CHECK(!m.Held() && !freeByte && !showByte && centred==3);
    focusByte=1;
    // 关框时还按着键：输入没还，鼠标也还扣着；松开时一起还，只居中一次（feedback.cpp GiveBack、Frame 的次序）
    fb::Hold h;
    const auto frame=[&](bool keys,ULONGLONG now){const bool over=h.Over(keys,now);if(over)m.Frame(false);m.Frame(h.Mine());return over;};
    CHECK(!frame(true,0) && !m.Held());
    h.Take();frame(false,1000);m.Lock(true);
    h.Shut(1000);
    for(ULONGLONG t=1016;t<2000;t+=16){CHECK(!frame(true,t) && m.Held() && freeByte && showByte && centred==3);m.Lock(true);}
    CHECK(frame(false,2000) && !m.Held() && !freeByte && !showByte && centred==4 && freeWhenCentred);
    CHECK(!frame(false,2016) && centred==4);
    h.Take();frame(false,3000);h.Shut(3000);
    CHECK(!frame(true,7999) && m.Held() && frame(true,8000) && !m.Held());   // 一直不松的键最多等五秒
    h.Take();frame(false,9000);h.Shut(9000);frame(true,9016);h.Take();        // 还没还完又打开：一直扣着
    CHECK(!frame(false,9032) && m.Held());
}
static void Redacted() {
    CHECK(fb::OurFile("EDF6Coop.ini") && fb::OurFile("edf6vehiclecrew.packs.ini") && !fb::OurFile("EDF6CoopX.ini") && !fb::OurFile("EDF6VR.log"));
    fb::Redactor r;
    const std::string wide="\xFF\xFE"+[]{const std::wstring w=L"[DirectNet]\r\nKey = \x6697\x53F7 1\r\nHostAddress=Play.Example.net:27015\r\n[CopyArmor]\r\nKey=F6\r\n";
        return std::string(reinterpret_cast<const char*>(w.data()),w.size()*2);}();
    CHECK(r.Ini(wide)=="[DirectNet]\r\nKey =<set>\r\nHostAddress=<set>\r\n[CopyArmor]\r\nKey=F6\r\n");
    r.Learn("Key = 1\nlink to late.example.com:27015: refused",false);          // 后面才露出端口的域名，前面的也换
    CHECK(r.Log("late.example.com, xlate.example.com")=="<addr1>, xlate.example.com");
    CHECK(r.Log("cannot resolve host 'nas'; host '127.0.0.1' host 'open\n")=="cannot resolve host '<addr2>'; host '127.0.0.1' host 'open\n");
    r=fb::Redactor{};
    CHECK(r.Ini(";[DirectNet]\n;Key=old\nKey=live\n[CopyArmor]\nKey=F6\n")==";[DirectNet]\n;Key=<set>\nKey=<set>\n[CopyArmor]\nKey=F6\n");
    CHECK(r.Ini(wide).size());
    CHECK(r.Log("connect to play.example.net:27015 at 203.0.113.9:27015")=="connect to <addr1>:27015 at <addr2>:27015");
    CHECK(r.Log("again 203.0.113.9")=="again <addr2>");      // 同一个地址同一个代号
}
int main(int argc,char** argv) {
    if(argc==3 && !std::strcmp(argv[1],"--redact")) {   // <文件>：'\x1E' 分开的几份，"I" 开头是 ini；各自打码后照样分开（Python 版对照）
        FILE* f=nullptr;
        if(fopen_s(&f,argv[2],"rb") || !f)return 2;
        std::string all,out;
        char part[4096];
        for(std::size_t n=0;(n=std::fread(part,1,sizeof(part),f))>0;)all.append(part,n);
        std::fclose(f);
        fb::Redactor r;
        for(const bool learn:{true,false})for(std::size_t at=0;at<all.size();) {
            const std::size_t end=(std::min)(all.find('\x1E',at),all.size());
            const std::string_view one=std::string_view(all).substr(at,end-at);
            const bool ini=one.substr(0,1)=="I";
            if(learn)r.Learn(one.substr(1),ini);
            else out+=(ini ? r.Ini(one.substr(1)) : r.Log(one.substr(1)))+'\x1E';
            at=end+1;
        }
        if(fopen_s(&f,argv[2],"wb") || !f)return 2;
        std::fwrite(out.data(),1,out.size(),f);
        std::fclose(f);
        return 0;
    }
    Text();Form();Logs();Replies();States();Mouse();Redacted();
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
