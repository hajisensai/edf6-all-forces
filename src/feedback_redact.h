#pragma once
// 反馈日志包里哪些文件能进、哪些内容不能原样发（游戏内 src/feedback_send.cpp；安装器 tools/testhub.py 的同名规则，
// tests/test_feedback_core.py 用同一组输入对照）。纯逻辑：
//  - Plugins 目录的 ini / log 只收自家插件的（kFamily）：别人的插件里有什么不知道。
//  - ini：EDF6Coop 的直连暗号（[DirectNet] Key；别的段的 Key 是热键，照留）、PublicAddress、HostAddress 只写设没设，注释掉的旧值也一样。
//  - ini 和日志里的 IP 地址、域名换成 <addrN>，同一个地址在整个包里同一个代号。域名先从整个包里学（Learn）：上面两个键、
//    「域名:端口」、「host '……'」里写的；学到的在哪里出现都换。「host '……'」引号里的不论是什么都换（不带端口，也可能不是域名）。
//    版本号（前面写着 version / build / v……的四段数字）、时间、文件名:行号不动；127.*、0.0.0.0、::、::1 照留。
#include "feedback_core.h"
#include <cctype>
#include <map>

namespace crew::feedback {

inline constexpr const char* kFamily[]={"edf6vehiclecrew","edf6autoturret","edf6coop","edf6multislot","edf6directnet",
                                        "edf6clearloot","edf6vehicleimpact","edf6autopilot"};
inline std::string Lower(std::string_view s) {
    std::string out(s);
    for(char& c:out)if(c>='A' && c<='Z')c=static_cast<char>(c+32);
    return out;
}
// "EDF6VehicleCrew.packs.ini"：名字到第一个点为止是自家的。
inline bool OurFile(std::string_view name) {
    const std::string stem=Lower(name.substr(0,name.find('.')));
    for(const char* f:kFamily)if(stem==f)return true;
    return false;
}

class Redactor {
public:
    // 先把包里每一份都学过，再逐份打码：域名在哪一份里露过端口不要紧。
    void Learn(std::string_view raw,bool ini) {
        std::string text;
        if(ini){text=Keys(raw);raw=text;}
        Quoted(raw,[this](std::string_view name){Add(name);return std::string();},nullptr);
        Runs(raw,[this,raw](std::size_t at,std::size_t n) {
            const Port p=PortOf(raw.substr(at,n));
            if(p.len)Add(raw.substr(at+p.at,p.len));
        });
    }
    // ini 的原始字节（UTF-8，或带标记的 UTF-16 LE，写成 UTF-8）。
    std::string Ini(std::string_view raw) { return Log(Keys(raw)); }
    std::string Log(std::string_view s) {
        std::string quoted,named,out;
        Quoted(s,[this](std::string_view name){return Loopback(name) ? std::string(name) : Name(name);},&quoted);
        s=quoted;
        if(!hosts_.empty()){named=Hosts(s);s=named;}
        out.reserve(s.size());
        std::size_t done=0;
        Runs(s,[&](std::size_t at,std::size_t n) {
            out.append(s.substr(done,at-done));
            Mask(s.substr(0,at),s.substr(at,n),&out);
            done=at+n;
        });
        return out.append(s.substr(done));
    }
private:
    // 三个键只写设没设，地址键里的域名学下来。
    std::string Keys(std::string_view raw) {
        std::string text;
        if(raw.size()>=2 && raw[0]=='\xFF' && raw[1]=='\xFE') {
            std::wstring wide((raw.size()-2)/2,L'\0');
            std::memcpy(wide.data(),raw.data()+2,wide.size()*2);
            text=Utf8(wide);
        }else text=raw;
        std::string out,section,noted;      // noted：注释掉的段头。它下面注释掉的键算它的；真的段头把它作废
        for(std::size_t at=0;at<text.size();) {
            std::size_t end=text.find('\n',at);
            end=end==std::string::npos ? text.size() : end+1;
            const std::string_view line=std::string_view(text).substr(at,end-at);
            at=end;
            std::string_view s=Trim(line.substr(0,3)=="\xEF\xBB\xBF" ? line.substr(3) : line);
            const bool live=!s.empty() && s[0]!=';' && s[0]!='#';
            while(!s.empty() && (s[0]==';' || s[0]=='#' || s[0]==' ' || s[0]=='\t'))s.remove_prefix(1);
            if(!s.empty() && s[0]=='[') {
                noted=Lower(Trim(s.substr(1,s.find(']')-1)));
                if(live)section=noted;
                out+=line;
                continue;
            }
            const std::size_t eq=s.find('=');
            const std::string key=eq==std::string_view::npos ? std::string() : Lower(Trim(s.substr(0,eq)));
            const bool address=key=="publicaddress" || key=="hostaddress";
            if(!address && !(key=="key" && (section=="directnet" || noted=="directnet"))){out+=line;continue;}
            const std::string_view value=Trim(s.substr(eq+1));
            if(address)Add(value);
            const std::size_t tail=line.find_last_not_of("\r\n");
            out.append(line.substr(0,line.find('=')+1)).append(value.empty() ? "<not set>" : "<set>").append(line.substr(tail+1));
        }
        return out;
    }
    // 值得看的一串地址字符，逐个交给 f(从哪, 多长)。
    template<class F> static void Runs(std::string_view s,F&& f) {
        for(std::size_t i=0;i<s.size();) {
            if(!Run(s[i])){++i;continue;}
            std::size_t end=i;
            int dots=0,colons=0;
            for(;end<s.size() && Run(s[end]);++end){dots+=s[end]=='.';colons+=s[end]==':';}
            if(colons>=2 || dots>=3 || (dots && colons))f(i,end-i);
            i=end;
        }
    }
    // 「host '……'」「HostAddress '……'」引号里的（EDF6Coop 连不上时这样写，不带端口）：换成 f 给的，写进 out（可以没有）。
    template<class F> static void Quoted(std::string_view s,F&& f,std::string* out) {
        std::size_t done=0;
        for(std::size_t at=s.find('\'');at!=std::string_view::npos;at=s.find('\'',at+1)) {
            if(!at || s[at-1]!=' ')continue;
            std::size_t from=at-1;
            while(from && at-from<13 && Word(s[from-1]))--from;
            const std::string word=Lower(s.substr(from,at-1-from));
            if(word!="host" && word!="hostaddress")continue;
            std::size_t end=at+1;
            while(end<s.size() && s[end]!='\'' && s[end]!='\n')++end;
            if(end==at+1 || end==s.size() || s[end]!='\'')continue;
            const std::string with=f(s.substr(at+1,end-at-1));
            if(out)out->append(s.substr(done,at+1-done)).append(with);
            done=at=end;
        }
        if(out)out->append(s.substr(done));
    }
    static bool Digit(char c) noexcept { return c>='0' && c<='9'; }
    static bool HexDigit(char c) noexcept { return Digit(c) || (c>='a' && c<='f') || (c>='A' && c<='F'); }
    static bool Letter(char c) noexcept { return (c>='a' && c<='z') || (c>='A' && c<='Z'); }
    static bool Word(char c) noexcept { return Digit(c) || Letter(c) || c=='_'; }
    static bool Run(char c) noexcept { return Word(c) || c=='.' || c==':' || c=='-'; }
    static std::string_view Trim(std::string_view s) noexcept {
        const auto blank=[](char c) noexcept { return c==' ' || c=='\t' || c=='\r' || c=='\n'; };
        while(!s.empty() && blank(s.front()))s.remove_prefix(1);
        while(!s.empty() && blank(s.back()))s.remove_suffix(1);
        return s;
    }
    std::string Name(std::string_view address) {
        const auto [at,fresh]=names_.try_emplace(Lower(address),static_cast<int>(names_.size())+1);
        (void)fresh;
        return "<addr"+std::to_string(at->second)+">";
    }
    // 一个域名（可以带着端口）：以后见到就换。
    void Add(std::string_view value) {
        const std::size_t colon=value.find(':');
        if(colon!=std::string_view::npos) {
            if(value.find(':',colon+1)!=std::string_view::npos)return;   // IPv6
            value=value.substr(0,colon);
        }
        value=Trim(value);
        bool name=false;
        for(const char c:value)name=name || !(Digit(c) || c=='.');
        if(!name || value.size()<4 || value.find('.')==std::string_view::npos)return;
        const std::string low=Lower(value);
        std::vector<std::string>& same=hosts_[low.substr(0,Label(low,0))];
        if(std::find(same.begin(),same.end(),low)!=same.end())return;
        same.push_back(low);
        std::stable_sort(same.begin(),same.end(),[](const std::string& a,const std::string& b){return a.size()>b.size();});
    }
    static bool Part(char c) noexcept { return Word(c) || c=='-'; }
    static std::size_t Label(std::string_view s,std::size_t at) noexcept {
        std::size_t end=at;
        while(end<s.size() && Part(s[end]))++end;
        return end-at;
    }
    // 一遍走完，和学到多少个域名无关：按第一段找候选，长的在前。
    std::string Hosts(std::string_view s) {
        const std::string low=Lower(s);
        std::string out,label;
        std::size_t done=0;
        for(std::size_t i=0;i<s.size();) {
            const std::size_t n=Label(low,i);
            label.assign(low,i,n);
            const auto found=i && Part(low[i-1]) ? hosts_.end() : hosts_.find(label);
            std::size_t hit=0;
            if(found!=hosts_.end())
                for(const std::string& h:found->second)
                    if(low.compare(i,h.size(),h)==0 && (i+h.size()==low.size() || !Word(low[i+h.size()]))) {
                        out.append(s.substr(done,i-done)).append(Name(h));
                        hit=h.size();
                        done=i+hit;
                        break;
                    }
            i+=hit ? hit : n ? n : 1;
        }
        return out.append(s.substr(done));
    }
    // 整个是一个 IPv6：至少两组、有一位数字，"::" 至多一处；没有就得满八组。末组可以是 IPv4。
    static bool V6(std::string_view s) noexcept {
        int groups=0;
        bool gap=false,digit=false;
        std::size_t i=0;
        if(s.substr(0,2)=="::"){gap=true;i=2;}
        else if(s.empty() || s[0]==':')return false;
        while(i<s.size()) {
            std::size_t n=i;
            while(n<s.size() && HexDigit(s[n])){digit=digit || Digit(s[n]);++n;}
            if(n<s.size() && s[n]=='.'){if(V4(s.substr(i))!=s.size()-i)return false;groups+=2;i=s.size();break;}
            if(n==i || n-i>4)return false;
            ++groups;
            i=n;
            if(i==s.size())break;
            if(s[i]!=':')return false;
            if(s.substr(i,2)=="::"){if(gap)return false;gap=true;i+=2;}
            else if(++i==s.size())return false;
        }
        return digit && groups>=(s.substr(0,2)=="::" ? 1 : 2) && (gap ? groups<8 : groups==8);
    }
    // 开头是一个 IPv4：它多长，不是：0。
    static std::size_t V4(std::string_view s) noexcept {
        std::size_t i=0;
        for(int part=0;part<4;++part) {
            if(part){if(i>=s.size() || s[i]!='.')return 0;++i;}
            int v=0,n=0;
            while(i<s.size() && Digit(s[i]) && n<4){v=v*10+(s[i]-'0');++i;++n;}
            if(!n || n>3 || v>255)return 0;
        }
        return i;
    }
    static bool Keep(std::string_view a) noexcept { return a=="::1" || a=="0.0.0.0" || a.substr(0,4)=="127."; }
    // 前面那个词说它是版本号。
    static bool Version(std::string_view before) {
        while(!before.empty() && !Word(before.back()) && before.back()!='\n' && static_cast<unsigned char>(before.back())<0x80)before.remove_suffix(1);
        std::size_t from=before.size();
        while(from && Word(before[from-1]))--from;
        const std::string w=Lower(before.substr(from));
        for(const char* k:{"version","ver","v","build","driver","sdk","fileversion","productversion"})if(w==k)return true;
        constexpr std::string_view zh="\xE7\x89\x88\xE6\x9C\xAC";   // 版本
        return before.size()>=zh.size() && before.substr(before.size()-zh.size())==zh;
    }
    void Mask(std::string_view before,std::string_view run,std::string* out) {
        // IPv6，可以跟在「word:」后面；后面多出来的标点、没加方括号的端口不算它的。最长 45 个字符，更长的不用看
        std::size_t end=run.size();
        while(end && (run[end-1]=='.' || run[end-1]=='-' || (run[end-1]==':' && !(end>=2 && run[end-2]==':'))))--end;
        const std::size_t last=run.substr(0,end).rfind(':');
        for(std::size_t at=0;at<end;) {
            for(const std::size_t stop:{end,last}) {
                if(stop==std::string_view::npos || stop<=at || stop-at>45)continue;
                const std::string_view a=run.substr(at,stop-at);
                if(!V6(a))continue;
                Rest(before,run.substr(0,at),out);
                out->append(Keep(a) ? std::string(a) : Name(a)).append(run.substr(stop));
                return;
            }
            const std::size_t colon=run.find(':',at);
            if(colon==std::string_view::npos)break;
            at=colon+1;
            while(at<run.size() && run[at]==':')++at;
        }
        Rest(before,run,out);
    }
    void Rest(std::string_view before,std::string_view run,std::string* out) {
        const Port p=PortOf(run);
        Numbers(before,p.len ? run.substr(0,p.at) : run,out);
        if(p.len)out->append(Name(run.substr(p.at,p.len))).append(run.substr(p.at+p.len));
    }
    void Numbers(std::string_view before,std::string_view run,std::string* out) {
        for(std::size_t i=0;i<run.size();) {
            const bool starts=Digit(run[i]) && (!i || !(Word(run[i-1]) || run[i-1]=='.' || (run[i-1]=='-' && i>1 && Letter(run[i-2]))));
            const std::size_t n=starts ? V4(run.substr(i)) : 0;
            const std::string_view after=run.substr(i+n);
            const bool ends=after.empty() || !(Word(after[0]) || (after.size()>1 && ((after[0]=='.' && Word(after[1])) || (after[0]=='-' && Letter(after[1])))));
            if(!n || !ends){out->push_back(run[i++]);continue;}
            const std::string_view a=run.substr(i,n);
            const bool port=after.size()>1 && after[0]==':' && Digit(after[1]);
            if(Keep(a) || (!port && !i && Version(before)))out->append(a);
            else out->append(Name(a));
            i+=n;
        }
    }
    static bool Loopback(std::string_view s) noexcept { return Keep(s) && (s=="::1" || V4(s)==s.size()); }
    // 一串字符末尾的「域名:端口」，不是「文件名:行号」：域名在哪、多长（0：不是）。前面可以有「word:」，后面可以有标点。
    struct Port { std::size_t at=0,len=0; };
    static Port PortOf(std::string_view run) {
        while(!run.empty() && (run.back()=='.' || run.back()=='-' || run.back()==':'))run.remove_suffix(1);
        const std::size_t colon=run.rfind(':');
        if(colon==std::string_view::npos || !colon)return {};
        const std::string_view port=run.substr(colon+1);
        const std::size_t before=run.rfind(':',colon-1),at=before==std::string_view::npos ? 0 : before+1;
        const std::string_view name=run.substr(at,colon-at);
        if(port.size()<2 || port.size()>5 || name.empty() || !(Letter(name[0]) || Digit(name[0])))return {};
        for(const char c:port)if(!Digit(c))return {};
        for(const char c:name)if(c=='_')return {};
        const std::size_t dot=name.rfind('.');
        if(dot==std::string_view::npos || name.size()-dot<3 || !Letter(name[dot+1]))return {};
        const std::string end=Lower(name.substr(dot+1));
        for(const char* k:{"cpp","hpp","inc","lua","py","mjs","js","ts","sgo","dll","exe","ini","log","txt","json","mab","rab","cs","rs","asm"})if(end==k)return {};
        return {at,name.size()};
    }
    std::map<std::string,int> names_;
    std::map<std::string,std::vector<std::string>> hosts_;   // 第一段 → 域名，长的在前
};

}  // namespace crew::feedback
