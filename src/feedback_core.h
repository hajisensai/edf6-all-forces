#pragma once
// 游戏内反馈（src/feedback.cpp、src/feedback_send.cpp）的纯逻辑：输入框的文字、要发送的包、日志裁剪、服务端答复的含义。
// 服务端是测试站的匿名接口（testhub/src/worker.js exeFeedback），安装器走的也是它（tools/testhub.py feedback_request）：
// 上限、字段、日志包里的目录名都和那边一致。不碰 Windows、不碰游戏；tests/feedback_core_test.cpp。
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crew::feedback {

// --- 上限（tools/testhub.py FEEDBACK_*、LOG_TAIL；服务端 exeFeedback）---
inline constexpr std::size_t kUploadMost=25u<<20;        // 一次请求
inline constexpr std::size_t kLogsMost=16u<<20;          // 日志包
inline constexpr std::size_t kFormRoom=256u<<10;         // 表单的字段和分隔
inline constexpr std::size_t kShotMost=kUploadMost-kLogsMost-kFormRoom;
inline constexpr std::size_t kLogTail=12u<<20;           // 一个日志
inline constexpr std::size_t kLogFloor=64u<<10;          // 压不进去时一个日志最少留这么多
inline constexpr std::size_t kClientMost=500,kVersionMost=80;
inline constexpr int kNoteMost=2000;                     // 输入框的字数（服务端收 20000）
inline constexpr char kMachineSalt[]="edf6-all-forces/feedback/v1";
inline constexpr wchar_t kHost[]=L"edf6.fushi.moe",kPath[]=L"/api/exe-feedback";

// --- 文字 ---
constexpr bool HighSurrogate(wchar_t c) noexcept { return c>=0xD800 && c<=0xDBFF; }
constexpr bool LowSurrogate(wchar_t c) noexcept { return c>=0xDC00 && c<=0xDFFF; }
inline std::string Utf8(std::wstring_view s) {
    std::string out;
    out.reserve(s.size()*3);
    for(std::size_t i=0;i<s.size();++i) {
        std::uint32_t c=static_cast<std::uint16_t>(s[i]);
        if(HighSurrogate(s[i]) && i+1<s.size() && LowSurrogate(s[i+1]))c=0x10000u+((c-0xD800u)<<10)+(static_cast<std::uint16_t>(s[++i])-0xDC00u);
        else if(c>=0xD800u && c<=0xDFFFu)c=0xFFFDu;
        if(c<0x80u)out.push_back(static_cast<char>(c));
        else if(c<0x800u){out.push_back(static_cast<char>(0xC0u|(c>>6)));out.push_back(static_cast<char>(0x80u|(c&0x3Fu)));}
        else if(c<0x10000u) {
            out.push_back(static_cast<char>(0xE0u|(c>>12)));
            out.push_back(static_cast<char>(0x80u|((c>>6)&0x3Fu)));
            out.push_back(static_cast<char>(0x80u|(c&0x3Fu)));
        }else{
            out.push_back(static_cast<char>(0xF0u|(c>>18)));
            out.push_back(static_cast<char>(0x80u|((c>>12)&0x3Fu)));
            out.push_back(static_cast<char>(0x80u|((c>>6)&0x3Fu)));
            out.push_back(static_cast<char>(0x80u|(c&0x3Fu)));
        }
    }
    return out;
}
// 至多 `most` 个字节，不切开一个字。
inline std::string Clipped(std::string s,std::size_t most) {
    if(s.size()<=most)return s;
    while(most>0 && (static_cast<unsigned char>(s[most])&0xC0u)==0x80u)--most;
    s.resize(most);
    return s;
}

// 输入框里的一行（自动换行后的）：text 里的 [begin,end)。
struct Span { std::size_t begin=0,end=0; };
// 一个字占几分之一个字高，与整备的换行估算一致（armory_logic.h Layer::Wrap）；画的时候每行另给 maxW，不会出框。
inline float Advance(wchar_t c) noexcept { return LowSurrogate(c) ? 0.f : c>=0x2E80 || HighSurrogate(c) ? 1.f : 0.56f; }
// `widthEm`：一行多少个字高。总有至少一行；以换行结尾时最后多一个空行（光标在那里）。一行至多 `mostChars` 个字符。
inline std::vector<Span> Lines(std::wstring_view s,float widthEm,std::size_t mostChars=150) {
    std::vector<Span> out;
    std::size_t at=0;
    for(;;) {
        std::size_t end=at,space=0;
        float w=0.f;
        while(end<s.size() && s[end]!=L'\n') {
            const float a=Advance(s[end]);
            if(end>at && (w+a>widthEm || end-at>=mostChars) && !LowSurrogate(s[end]))break;
            w+=a;
            if(s[end]==L' ')space=end+1;
            ++end;
        }
        if(end>=s.size()){out.push_back({at,end});return out;}
        if(s[end]==L'\n'){out.push_back({at,end});at=end+1;continue;}
        if(space>at)end=space;
        out.push_back({at,end});
        at=end;
    }
}
inline std::size_t LineOf(const std::vector<Span>& lines,std::size_t caret) noexcept {
    std::size_t at=0;
    for(std::size_t i=0;i<lines.size();++i)if(lines[i].begin<=caret)at=i;
    return at;
}

// 多行输入框。caret 总不落在一个代理对中间。
class Editor {
public:
    const std::wstring& Text() const noexcept { return text_; }
    std::size_t Caret() const noexcept { return caret_; }
    bool Blank() const noexcept { return text_.find_first_not_of(L" \n\t\x3000")==std::wstring::npos; }
    void Clear() noexcept { text_.clear();caret_=0; }
    // 粘贴和打字都走这里：\r\n 和 \r 变 \n，制表符变空格，别的控制字符和单独半个代理对不要；满了就丢掉多的。
    void Insert(std::wstring_view s) {
        std::wstring in;
        for(std::size_t i=0;i<s.size();++i) {
            const wchar_t c=s[i];
            if(c==L'\r'){in.push_back(L'\n');if(i+1<s.size() && s[i+1]==L'\n')++i;}
            else if(c==L'\n')in.push_back(c);
            else if(c==L'\t')in.push_back(L' ');
            else if(c<0x20 || c==0x7F)continue;
            else if(HighSurrogate(c)){if(i+1<s.size() && LowSurrogate(s[i+1])){in.push_back(c);in.push_back(s[++i]);}}
            else if(!LowSurrogate(c))in.push_back(c);
        }
        const std::size_t room=static_cast<std::size_t>(kNoteMost)-text_.size();
        if(in.size()>room) {
            std::size_t n=room;
            if(n>0 && HighSurrogate(in[n-1]))--n;
            in.resize(n);
        }
        text_.insert(caret_,in);
        caret_+=in.size();
    }
    void Backspace() {
        const std::size_t from=Before(caret_);
        text_.erase(from,caret_-from);
        caret_=from;
    }
    void Delete() { text_.erase(caret_,After(caret_)-caret_); }
    void Left() noexcept { caret_=Before(caret_); }
    void Right() noexcept { caret_=After(caret_); }
    void Home(float widthEm) { const auto l=Lines(text_,widthEm);caret_=l[LineOf(l,caret_)].begin; }
    void End(float widthEm) { const auto l=Lines(text_,widthEm);caret_=LastOf(l,LineOf(l,caret_)); }
    // 上 / 下一行里最接近的位置；没有那一行：false（焦点离开输入框）。
    bool Vertical(int dy,float widthEm) {
        const auto l=Lines(text_,widthEm);
        const std::size_t at=LineOf(l,caret_);
        if((dy<0 && at==0) || (dy>0 && at+1>=l.size()))return false;
        float x=0.f;
        for(std::size_t i=l[at].begin;i<caret_;++i)x+=Advance(text_[i]);
        Place(l,dy<0 ? at-1 : at+1,x);
        return true;
    }
    // 第 `line` 行、离行首 `x` 个字高的地方（鼠标点）。
    void Click(float widthEm,std::size_t line,float x) {
        const auto l=Lines(text_,widthEm);
        Place(l,(std::min)(line,l.size()-1),x);
    }
private:
    std::size_t Before(std::size_t i) const noexcept {
        if(i==0)return 0;
        return i>=2 && LowSurrogate(text_[i-1]) && HighSurrogate(text_[i-2]) ? i-2 : i-1;
    }
    std::size_t After(std::size_t i) const noexcept {
        if(i>=text_.size())return text_.size();
        return HighSurrogate(text_[i]) && i+1<text_.size() ? i+2 : i+1;
    }
    // 一行里光标最后能在的地方：自动换行的行，行尾那个位置已经是下一行的行首。
    std::size_t LastOf(const std::vector<Span>& l,std::size_t i) const noexcept {
        return i+1<l.size() && l[i].end==l[i+1].begin && l[i].end>l[i].begin ? Before(l[i].end) : l[i].end;
    }
    void Place(const std::vector<Span>& l,std::size_t i,float x) noexcept {
        std::size_t at=l[i].begin;
        const std::size_t last=LastOf(l,i);
        float w=0.f;
        while(at<last) {
            const float a=Advance(text_[at]);
            if(w+a*0.5f>x)break;
            w+=a;
            at=After(at);
        }
        caret_=(std::min)(at,last);
    }
    std::wstring text_;
    std::size_t caret_=0;
};

// --- 表单 ---
struct Field { std::string name,value; };
struct File { std::string field,name; const std::string* data=nullptr; };
// 与任何一段内容都不撞的分隔串。
inline std::string Boundary(const std::vector<Field>& fields,const std::vector<File>& files,std::uint64_t seed) {
    for(;;++seed) {
        char b[48];
        std::snprintf(b,sizeof(b),"----edf6feedback%016llx",static_cast<unsigned long long>(seed*0x9E3779B97F4A7C15ull));
        bool clash=false;
        for(const Field& f:fields)clash=clash || f.value.find(b)!=std::string::npos;
        for(const File& f:files)clash=clash || (f.data && f.data->find(b)!=std::string::npos);
        if(!clash)return b;
    }
}
inline std::string Multipart(const std::string& boundary,const std::vector<Field>& fields,const std::vector<File>& files) {
    std::string out;
    std::size_t n=1024;
    for(const Field& f:fields)n+=f.value.size()+160;
    for(const File& f:files)n+=(f.data ? f.data->size() : 0)+320;
    out.reserve(n);
    for(const Field& f:fields)
        out.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"").append(f.name).append("\"\r\n\r\n")
            .append(f.value).append("\r\n");
    for(const File& f:files) {
        out.append("--").append(boundary).append("\r\nContent-Disposition: form-data; name=\"").append(f.field).append("\"; filename=\"")
            .append(f.name).append("\"\r\nContent-Type: application/octet-stream\r\n\r\n");
        if(f.data)out.append(*f.data);
        out.append("\r\n");
    }
    out.append("--").append(boundary).append("--\r\n");
    return out;
}

// --- 日志包 ---
// 压缩由调用方给（feedback_zip.cpp 的 miniz），这里只写容器；压不小的存原样。UTF-8 名字。
struct Packed { std::string data; std::uint32_t crc=0; bool deflated=false; };
struct Entry { std::string name; Packed packed; std::size_t size=0; std::time_t modified=0; };
namespace detail {
inline void P16(std::string& o,unsigned v) { o.push_back(static_cast<char>(v&0xFFu));o.push_back(static_cast<char>((v>>8)&0xFFu)); }
inline void P32(std::string& o,std::uint32_t v) { P16(o,v&0xFFFFu);P16(o,v>>16); }
inline void DosTime(std::time_t t,unsigned* time,unsigned* date) noexcept {
    std::tm v{};
#ifdef _WIN32
    if(t<=0 || localtime_s(&v,&t)!=0 || v.tm_year<80){*time=0;*date=(1u<<5)|1u;return;}
#else
    if(t<=0 || !localtime_r(&t,&v) || v.tm_year<80){*time=0;*date=(1u<<5)|1u;return;}
#endif
    *time=static_cast<unsigned>((v.tm_hour<<11)|(v.tm_min<<5)|(v.tm_sec/2));
    *date=static_cast<unsigned>(((v.tm_year-80)<<9)|((v.tm_mon+1)<<5)|v.tm_mday);
}
}
inline std::size_t ZipSize(const std::vector<Entry>& entries) noexcept {
    std::size_t n=22;
    for(const Entry& e:entries)n+=30+46+2*e.name.size()+e.packed.data.size();
    return n;
}
inline std::string Zip(const std::vector<Entry>& entries) {
    using namespace detail;
    std::string out,dir;
    out.reserve(ZipSize(entries));
    for(const Entry& e:entries) {
        unsigned time=0,date=0;
        DosTime(e.modified,&time,&date);
        const std::uint32_t at=static_cast<std::uint32_t>(out.size());
        std::string head;
        P16(head,20);P16(head,0x0800);P16(head,e.packed.deflated ? 8u : 0u);P16(head,time);P16(head,date);
        P32(head,e.packed.crc);P32(head,static_cast<std::uint32_t>(e.packed.data.size()));P32(head,static_cast<std::uint32_t>(e.size));
        P16(head,static_cast<unsigned>(e.name.size()));P16(head,0);
        P32(out,0x04034B50u);out+=head;out+=e.name;out+=e.packed.data;
        P32(dir,0x02014B50u);P16(dir,20);dir+=head;P16(dir,0);P16(dir,0);P16(dir,0);P32(dir,0);P32(dir,at);dir+=e.name;
    }
    const std::uint32_t at=static_cast<std::uint32_t>(out.size());
    out+=dir;
    P32(out,0x06054B50u);P16(out,0);P16(out,0);
    P16(out,static_cast<unsigned>(entries.size()));P16(out,static_cast<unsigned>(entries.size()));
    P32(out,static_cast<std::uint32_t>(dir.size()));P32(out,at);P16(out,0);
    return out;
}

// 只留最后 `limit` 个字节，从整行开始，头一行写明少了多少。`earlier`：s 前面已经没读进来的字节。
inline std::string Tail(std::string_view s,std::size_t limit,std::uint64_t earlier=0) {
    if(s.size()<=limit && !earlier)return std::string(s);
    std::size_t from=s.size()<=limit ? 1 : s.size()-limit;
    const std::size_t line=s.find('\n',from-1);
    if(line!=std::string_view::npos && line+1<s.size())from=line+1;
    char head[96];
    std::snprintf(head,sizeof(head),"[... %llu earlier bytes cut by the in-game feedback ...]\n",static_cast<unsigned long long>(from+earlier));
    return std::string(head).append(s.substr(from));
}
// 一次运行的第一行里有什么：本仓库两个插件的 EML6_Load（src/plugin.cpp、autoturret/src/plugin.cpp），EDF6Coop 一家的横幅。
inline constexpr const char* kRunMarks[]={" loading (build ","==== EDF6"};
// 本次运行从哪里开始：最后一条带 `mark` 的行。没有：npos（日志已轮换，开头在 .log.1 里）。
inline std::size_t RunStart(std::string_view s,std::string_view mark=kRunMarks[0]) noexcept {
    const std::size_t at=s.rfind(mark);
    if(at==std::string_view::npos)return at;
    const std::size_t line=s.rfind('\n',at);
    return line==std::string_view::npos ? 0 : line+1;
}
// 要进包的一份：原文，能不能裁（日志能，ini 和版本清单不裁）。
struct Source { std::string name,data; bool log=false; std::time_t modified=0; };
// 压进 `most` 以内：超了就把压完最大的日志砍一半再压，砍到 kLogFloor 还不行就不要它。`pack`：Packed(std::string_view)；
// `stop()`：要退出了。空：放不下或停了。
template<class Pack,class Stop>
std::vector<Entry> Fit(std::vector<Source> in,std::size_t most,Pack&& pack,Stop&& stop) {
    std::vector<Entry> out;
    for(Source& s:in) {
        if(stop())return {};
        if(s.log)s.data=Tail(s.data,kLogTail);
        out.push_back(Entry{s.name,pack(std::string_view(s.data)),s.data.size(),s.modified});
    }
    while(ZipSize(out)>most) {
        if(stop())return {};
        std::size_t big=in.size();
        for(std::size_t i=0;i<in.size();++i)
            if(in[i].log && (big==in.size() || out[i].packed.data.size()>out[big].packed.data.size()))big=i;
        if(big==in.size())return {};
        Source& s=in[big];
        if(s.data.size()<=kLogFloor) {
            in.erase(in.begin()+static_cast<std::ptrdiff_t>(big));
            out.erase(out.begin()+static_cast<std::ptrdiff_t>(big));
            continue;
        }
        s.data=Tail(s.data,s.data.size()/2);
        out[big]=Entry{s.name,pack(std::string_view(s.data)),s.data.size(),s.modified};
    }
    return out;
}

// --- 机器号：sha256(salt + MachineGuid)，与安装器同一个（tools/testhub.py machine_hash），服务端按它数次数 ---
inline std::string MachineText(std::wstring_view guid) {
    const auto blank=[](wchar_t c) noexcept { return c==L' ' || (c>=L'\t' && c<=L'\r'); };
    while(!guid.empty() && blank(guid.front()))guid.remove_prefix(1);
    while(!guid.empty() && blank(guid.back()))guid.remove_suffix(1);
    std::wstring low(guid);
    for(wchar_t& c:low)if(c>=L'A' && c<=L'Z')c=static_cast<wchar_t>(c+32);
    return std::string(kMachineSalt)+Utf8(low);
}
inline std::string Hex(const unsigned char* p,std::size_t n) {
    static const char digits[]="0123456789abcdef";
    std::string s;
    for(std::size_t i=0;i<n;++i){s.push_back(digits[p[i]>>4]);s.push_back(digits[p[i]&15]);}
    return s;
}

// --- 服务端的答复 ---
enum class Result : unsigned char {
    none,sent,offline,timeout,secure,busy,tooLarge,refused,server,badReply,cancelled,noTestServer,packFailed
};
struct Outcome { Result result=Result::none; int status=0; long id=0; unsigned long error=0; };
// {"id":123,...} 的编号；没有：0。
inline long ReplyId(std::string_view body) noexcept {
    const std::size_t at=body.find("\"id\"");
    if(at==std::string_view::npos)return 0;
    std::size_t i=at+4;
    while(i<body.size() && (body[i]==' ' || body[i]==':'))++i;
    long v=0;
    int digits=0;
    while(i<body.size() && body[i]>='0' && body[i]<='9' && digits<9){v=v*10+(body[i]-'0');++i;++digits;}
    return v;
}
inline Outcome Reply(int status,std::string_view body) noexcept {
    Outcome o;
    o.status=status;
    if(status>=200 && status<300){o.id=ReplyId(body);o.result=o.id>0 ? Result::sent : Result::badReply;}
    else if(status==429)o.result=Result::busy;
    else if(status==413)o.result=Result::tooLarge;
    else if(status==408 || status==504)o.result=Result::timeout;
    else if(status>=500)o.result=Result::server;
    else if(status>=400)o.result=Result::refused;
    else o.result=Result::badReply;   // 转到别处（网络登录页）：不跟
    return o;
}
// WinHTTP 的错误号（winhttp.h ERROR_WINHTTP_*；这里不带那个头，feedback_send.cpp 里核对）。
inline Outcome Failure(unsigned long error) noexcept {
    Outcome o;
    o.error=error;
    switch(error) {
    case 12002:o.result=Result::timeout;break;
    case 12017:o.result=Result::cancelled;break;
    case 12037:case 12038:case 12044:case 12045:case 12057:case 12157:case 12169:case 12170:case 12175:case 12179:o.result=Result::secure;break;
    default:o.result=Result::offline;break;
    }
    return o;
}

// 测试用的地址只认本机："http://127.0.0.1:<端口>"；别的一律不收（0）。
inline unsigned short LoopbackPort(std::string_view url) noexcept {
    constexpr std::string_view head="http://127.0.0.1:";
    if(url.substr(0,head.size())!=head)return 0;
    url.remove_prefix(head.size());
    if(!url.empty() && url.back()=='/')url.remove_suffix(1);
    if(url.empty() || url.size()>5)return 0;
    unsigned v=0;
    for(const char c:url){if(c<'0' || c>'9')return 0;v=v*10+static_cast<unsigned>(c-'0');}
    return v>0 && v<65536 ? static_cast<unsigned short>(v) : static_cast<unsigned short>(0);
}

// --- 在哪里 ---
enum class Scene : unsigned char { menu,hq,room,mission };
struct Where { Scene scene=Scene::menu; int mission=-1; bool online=false,paused=false; char name[64]{}; };
inline const char* SceneName(Scene s) noexcept {
    return s==Scene::hq ? "hq" : s==Scene::room ? "room" : s==Scene::mission ? "mission" : "menu";
}
// client 字段：安装器的 system_summary 那一行，开头注明来自游戏内。
inline std::string ClientLine(const Where& w,std::string_view version,std::string_view build,std::string_view windows,std::string_view kind) {
    char at[160];
    std::snprintf(at,sizeof(at),"in-game; scene %s%s; mission %d%s%s; %s",SceneName(w.scene),w.paused ? " (paused)" : "",w.mission,
                  w.name[0] ? " " : "",w.name,w.online ? "online" : "offline");
    std::string s(at);
    s.append("; EDF6VehicleCrew ").append(version).append(" build ").append(build).append("; ").append(windows);
    if(!kind.empty())s.append("; kind ").append(kind);
    return Clipped(std::move(s),kClientMost);
}

// --- 一份草稿的状态 ---
// 关框、切场景都不动它；只有发成了（或玩家清空）才换新的。
enum class Phase : unsigned char { writing,sending,failed,sent };
struct Draft {
    Phase phase=Phase::writing;
    bool packing=false;      // 截图 / 日志包还在准备
    bool packed=false;       // 包备好了、列在框里了：看得到要发什么才能发
    Outcome last;
    bool Editable() const noexcept { return phase!=Phase::sending && phase!=Phase::sent; }
    bool CanSend(bool blank) const noexcept { return !blank && Editable() && packed && !packing; }
    // 按了发送。true：交给后台。
    bool Send(bool blank) noexcept {
        if(!CanSend(blank))return false;
        phase=Phase::sending;
        last=Outcome{};
        return true;
    }
    void Packed(bool ok) noexcept {
        packing=false;
        packed=ok;
        if(!Editable())return;
        if(!ok){phase=Phase::failed;last=Outcome{};last.result=Result::packFailed;}
        else if(last.result==Result::packFailed){phase=Phase::writing;last=Outcome{};}
    }
    void Done(const Outcome& o) noexcept {
        last=o;
        phase=o.result==Result::sent ? Phase::sent : o.result==Result::cancelled ? Phase::writing : Phase::failed;
    }
};
// 开始一份新的（打开时）：上一份已发成，或还什么都没写、也没失败过（包还没好也一样：旧的作废）。否则接着写原来那份，截图也留着。
inline bool StartsNew(const Draft& d,bool blank) noexcept {
    return d.phase==Phase::sent || (blank && d.phase==Phase::writing);
}

}  // namespace crew::feedback
