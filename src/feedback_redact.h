#pragma once
// 反馈日志包里哪些文件能进、哪些内容不能原样发（游戏内 src/feedback_send.cpp；安装器 tools/testhub.py 的同名规则，
// tests/test_feedback_core.py 用同一组输入对照）。纯逻辑：
//  - Plugins 目录的 ini / log 只收自家插件的（kFamily）：别人的插件里有什么不知道。
//  - ini：EDF6Coop 的直连暗号（[DirectNet] Key；别的段的 Key 是热键，照留）、PublicAddress、HostAddress 只写设没设，注释掉的旧值也一样。
//  - ini 和日志里的 IP 地址、「域名:端口」、上面两个键里的域名换成 <addrN>，同一个地址在整个包里同一个代号。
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
    // ini 的原始字节（UTF-8，或带标记的 UTF-16 LE，写成 UTF-8）。先做完所有 ini 再做日志：日志要用这里学到的域名。
    std::string Ini(std::string_view raw) {
        std::string text;
        if(raw.size()>=2 && raw[0]=='\xFF' && raw[1]=='\xFE') {
            std::wstring wide((raw.size()-2)/2,L'\0');
            std::memcpy(wide.data(),raw.data()+2,wide.size()*2);
            text=Utf8(wide);
        }else text=raw;
        std::string out,section;
        for(std::size_t at=0;at<text.size();) {
            std::size_t end=text.find('\n',at);
            end=end==std::string::npos ? text.size() : end+1;
            const std::string_view line=std::string_view(text).substr(at,end-at);
            at=end;
            std::string_view s=Trim(line.substr(0,3)=="\xEF\xBB\xBF" ? line.substr(3) : line);
            if(!s.empty() && s[0]=='['){section=Lower(Trim(s.substr(1,s.find(']')-1)));out+=line;continue;}
            while(!s.empty() && (s[0]==';' || s[0]=='#' || s[0]==' ' || s[0]=='\t'))s.remove_prefix(1);
            const std::size_t eq=s.find('=');
            const std::string key=eq==std::string_view::npos ? std::string() : Lower(Trim(s.substr(0,eq)));
            const bool address=key=="publicaddress" || key=="hostaddress";
            if(!address && !(key=="key" && section=="directnet")){out+=line;continue;}
            const std::string_view value=Trim(s.substr(eq+1));
            if(address)Learn(value);
            const std::size_t tail=line.find_last_not_of("\r\n");
            out.append(line.substr(0,line.find('=')+1)).append(value.empty() ? "<not set>" : "<set>").append(line.substr(tail+1));
        }
        return Log(out);
    }
    std::string Log(std::string_view s) {
        std::string named;
        if(!hosts_.empty()){named=Hosts(s);s=named;}
        std::string out;
        out.reserve(s.size());
        std::size_t done=0;
        for(std::size_t i=0;i<s.size();) {
            if(!Run(s[i])){++i;continue;}
            std::size_t end=i;
            int dots=0,colons=0;
            for(;end<s.size() && Run(s[end]);++end){dots+=s[end]=='.';colons+=s[end]==':';}
            if(colons>=2 || dots>=3 || (dots && colons)) {
                out.append(s.substr(done,i-done));
                Mask(s.substr(0,i),s.substr(i,end-i),&out);
                done=end;
            }
            i=end;
        }
        return out.append(s.substr(done));
    }
private:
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
    // 两个地址键里写的是域名：日志里再见到就换掉。
    void Learn(std::string_view value) {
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
        if(std::find(hosts_.begin(),hosts_.end(),low)==hosts_.end())hosts_.push_back(low);
    }
    std::string Hosts(std::string_view s) {
        std::string text(s);
        for(const std::string& h:hosts_) {
            const std::string low=Lower(text);
            std::string out;
            std::size_t done=0;
            for(std::size_t at=low.find(h);at!=std::string::npos;at=low.find(h,at+1)) {
                if(at<done || (at && (Word(low[at-1]) || low[at-1]=='-')) || (at+h.size()<low.size() && Word(low[at+h.size()])))continue;
                out.append(text,done,at-done).append(Name(h));
                done=at+h.size();
            }
            text=out.append(text,done,std::string::npos);
        }
        return text;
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
        // IPv6，可以跟在「word:」后面；后面多出来的标点、没加方括号的端口不算它的
        for(std::size_t at=0;at<run.size();) {
            std::size_t n=run.size();
            while(n>at && (run[n-1]=='.' || run[n-1]=='-' || (run[n-1]==':' && !(n-at>=2 && run[n-2]==':'))))--n;
            const std::string_view whole=run.substr(at,n-at);
            const std::size_t last=whole.rfind(':');
            for(const std::string_view a:{whole,whole.substr(0,last==std::string_view::npos ? 0 : last)})
                if(V6(a)){
                    Rest(before,run.substr(0,at),out);
                    out->append(Keep(a) ? std::string(a) : Name(a)).append(run.substr(at+a.size()));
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
        const std::size_t colon=run.rfind(':');
        if(colon!=std::string_view::npos && Host(run.substr(0,colon),run.substr(colon+1))) {
            const std::string_view name=run.substr(0,colon);
            out->append(Name(name)).append(run.substr(colon));
            return;
        }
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
    // 「域名:端口」，不是「文件名:行号」。
    static bool Host(std::string_view name,std::string_view port) {
        if(port.size()<2 || port.size()>5 || name.empty() || !(Letter(name[0]) || Digit(name[0])))return false;
        for(const char c:port)if(!Digit(c))return false;
        for(const char c:name)if(c==':' || c=='_')return false;
        const std::size_t dot=name.rfind('.');
        if(dot==std::string_view::npos || name.size()-dot<3 || !Letter(name[dot+1]))return false;
        const std::string end=Lower(name.substr(dot+1));
        for(const char* k:{"cpp","hpp","inc","lua","py","mjs","js","ts","sgo","dll","exe","ini","log","txt","json","mab","rab","cs","rs","asm"})if(end==k)return false;
        return true;
    }
    std::map<std::string,int> names_;
    std::vector<std::string> hosts_;
};

}  // namespace crew::feedback
