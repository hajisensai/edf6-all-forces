#pragma once
// Installation runs on the plugin's single load thread. Stage checks
// always precede writes. A failed/partial attempt never claims the same
// patched instructions again.
namespace crew::material12 {
constexpr unsigned Mask(bool plants,bool marks) noexcept {
    return (plants?0x1fu:0u)|(marks?0x6fu:0u);
}
class Once {
    bool attempted_=false,success_=false;
public:
    template<class Install>
    bool Run(Install install) noexcept {
        if(!attempted_){attempted_=true;success_=install();}
        return success_;
    }
};
class Targets {
    unsigned linked_=0;
    bool failed_=false;
public:
    template<class Check,class Bind>
    bool Link(unsigned mask,Check check,Bind bind) noexcept {
        if(!mask || (mask&~0x7fu))return false;
        if((linked_&mask)==mask)return true;
        if(failed_)return false;
        // The original fingerprint covers the entire seven-call block.
        // Subsequent consumers bind only untouched sites through the
        // original-call check inside RedirectCall.
        if(!linked_ && !check()){failed_=true;return false;}
        for(unsigned i=0;i<7;++i) {
            const auto bit=1u<<i;
            if((mask&bit) && !(linked_&bit)) {
                if(!bind(i)){failed_=true;return false;}
                linked_|=bit;
            }
        }
        return true;
    }
};
}
