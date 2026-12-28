// The stock light kernel permits reassociation. Applying the product of
// the two scalars to RGB matched the DX11 test images on the affected
// adapter. Each live binding still requires its own bitwise comparison.
// Derive expressions and exact literals from the verified local program.
// No shader, assembly text or generated source is written to disk.
namespace material {
struct Unsupported {};
using Str=std::string;
using Vec=std::vector<Str>;
Str Trim(Str x) {
    const auto a=x.find_first_not_of(" \r\t\n");
    return a==Str::npos?Str{}:x.substr(a,x.find_last_not_of(" \r\t\n")-a+1);
}
bool Starts(const Str& s,const char* p){return s.rfind(p,0)==0;}
Vec Parts(const Str& s) {
    Vec a;int depth=0;std::size_t start=0;
    for(std::size_t i=0;i<s.size();++i) {
        if(s[i]=='(' || s[i]=='[')++depth;
        else if(s[i]==')' || s[i]==']')--depth;
        else if(!depth && (a.empty()?s[i]==' ':s[i]==',')) {
            a.push_back(Trim(s.substr(start,i-start)));start=i+1;
        }
    }
    a.push_back(Trim(s.substr(start)));return a;
}
Str Width(std::size_t n){return n==1?"":std::to_string(n);}
Str Select(Str name,const Str& mask) {
    if(mask=="xyzw")return name;
    return "("+name+")."+mask;
}
Str U(Str x,const Str& mask){
    if(Starts(x,"l(")) {
        x=x.substr(2,x.size()-3);
        if(x.find(',')==Str::npos)return "uint("+x+"u)";
        return Select("uint4("+x+")",mask);
    }
    const auto dot=x.rfind('.');
    if(dot==Str::npos)throw Unsupported{};
    auto base=x.substr(0,dot);const auto lanes=x.substr(dot+1);
    if(lanes.size()==1)return x;
    if(lanes.size()!=4)throw Unsupported{};
    if(base=="vThreadID")base="uint4(vThreadID,0)";
    Str chosen;
    for(auto lane:mask)chosen+=lanes.at(Str("xyzw").find(lane));
    return Select(base,chosen);
}
Str F(Str x,const Str& mask){
    const bool negate=x.at(0)=='-';if(negate)x.erase(0,1);
    const bool absolute=x.at(0)=='|';if(absolute)x=x.substr(1,x.size()-2);
    auto f="asfloat("+U(x,mask)+")";
    if(absolute)f="abs("+f+")";
    return negate?"(-"+f+")":f;
}
// Derive the HLSL declarations from reflection, including the declared
// CB sizes. Those can be larger than the registers actually referenced.
enum class Trace : unsigned {off,projection,lighting,terms};
Str Declarations(ID3D11ShaderReflection* ref,Trace trace) {
    D3D11_SHADER_DESC meta{};
    if(FAILED(ref->GetDesc(&meta)))throw Unsupported{};
    std::vector<D3D11_SHADER_INPUT_BIND_DESC> table(meta.BoundResources);
    for(UINT i=0;i<meta.BoundResources;++i)
        if(FAILED(ref->GetResourceBindingDesc(i,&table[i])) || table[i].BindCount!=1)throw Unsupported{};
    std::sort(table.begin(),table.end(),[](const auto& a,const auto& b){return a.BindPoint<b.BindPoint;});
    Str h;
    for(auto type:{D3D_SIT_CBUFFER,D3D_SIT_SAMPLER,D3D_SIT_TEXTURE,D3D_SIT_STRUCTURED,D3D_SIT_UAV_RWTYPED}){
        for(const auto& v:table)if(v.Type==type) {
            const auto n=v.BindPoint;
            const auto id=std::to_string(n);
            if(type==D3D_SIT_CBUFFER){
                D3D11_SHADER_BUFFER_DESC b{};
                if(!v.Name || FAILED(ref->GetConstantBufferByName(v.Name)->GetDesc(&b)) || !b.Size ||
                   b.Size%16)throw Unsupported{};
                h+="cbuffer B"+id+":register(b"+id+"){uint4 cb"+id+"["+std::to_string(b.Size/16)+"];};\n";
            } else if(type==D3D_SIT_SAMPLER)h+="SamplerState s"+id+":register(s"+id+");";
            else if(type==D3D_SIT_TEXTURE){
                if(v.Dimension==D3D_SRV_DIMENSION_TEXTURECUBEARRAY)h+="TextureCubeArray";
                else if(v.Dimension==D3D_SRV_DIMENSION_TEXTURE2DARRAY)h+="Texture2DArray";
                else if(v.Dimension==D3D_SRV_DIMENSION_TEXTURE2D)h+="Texture2D";
                else throw Unsupported{};
                h+="<float4> t"+id+":register(t"+id+");\n";
            } else if(type==D3D_SIT_STRUCTURED) {
                if(n<10 || n>14)throw Unsupported{};
                const auto size=std::to_string(strides[n-10]/4);
                h+="struct S"+id+"{uint a["+size+"];};StructuredBuffer<S"+id+"> t"+id+":register(t"+id+");\n";
            } else if(type==D3D_SIT_UAV_RWTYPED && !n && v.Dimension==D3D_SRV_DIMENSION_TEXTURE2D)
                h+=trace==Trace::off?"RWTexture2D<float4> u0:register(u0);\n":
                    "Buffer<uint2> selected:register(t7); RWTexture2D<uint4> u0:register(u0);\n";
            else throw Unsupported{};
        }
        if(type==D3D_SIT_SAMPLER)h+="\n";
    }
    UINT x=0,y=0,z=0;
    if(ref->GetThreadGroupSize(&x,&y,&z)!=256 || x!=groups || y!=groups || z!=1)throw Unsupported{};
    if(trace!=Trace::off) {
        static_assert(Diagnosis::limit<=16);
        return h+"[numthreads(16,16,1)] void main(uint3 slot:SV_DispatchThreadID){\n"
               "uint row=slot.x; if(slot.y!=0||row>="+std::to_string(Diagnosis::limit)+")return;\n"
               "uint3 vThreadID=uint3(selected[row],slot.z); if(vThreadID.x==0xffffffff)return; uint cursor=0,seen=0;\n";
    }
    return h+"[numthreads(16,16,1)] void main(uint3 vThreadID:SV_DispatchThreadID){\n";
}

struct Chain {std::size_t first=0,second=0;};
bool Scale(const Vec& t) {
    if(t.size()!=4 || t[0]!="mul")return false;
    const auto d=t[1].rfind('.'),s=t[2].rfind('.'),v=t[3].rfind('.');
    return d!=Str::npos && s!=Str::npos && v!=Str::npos && t[1].substr(d)==".xyz" &&
           t[2].size()==s+5 && t[2][s+1]==t[2][s+2] && t[2][s+1]==t[2][s+3] &&
           t[3].compare(v,4,".xyz")==0;
}
// Recognise a separate RGB temporary followed by a second in-place
// scale in the same block. Reject ambiguous uses or an unknown layout.
Chain FindChain(const std::vector<Vec>& lines) {
    Chain match{};
    for(std::size_t i=0;i<lines.size();++i) {
        const auto& a=lines[i];
        if(!Scale(a))continue;
        const auto reg=a[1].substr(0,a[1].rfind('.')+1);
        if(!Starts(reg,"r") || a[2].find(reg)!=Str::npos || a[3].find(reg)!=Str::npos)continue;
        for(auto j=i+1;j<lines.size();++j) {
            const auto& b=lines[j];
            if(b[0]!="mul" && b[0]!="add" && b[0]!="mad")break;
            bool referenced=false;
            for(const auto& operand:b)if(operand.find(reg)!=Str::npos)referenced=true;
            if(!referenced)continue;
            if(Scale(b) && b[1]==a[1] && Starts(b[3],a[1].c_str()) && b[2].find(reg)==Str::npos) {
                if(match.second)throw Unsupported{};
                match={i,j};
            }
            break;
        }
    }
    if(!match.second)throw Unsupported{};
    return match;
}
// A camera-relative vector is formed by subtracting the translation
// from a transformed position, then taking its squared length. Another
// light term multiplies an angular scalar into a vector before adding
// the visibility-weighted vector to its current accumulator.
struct Arithmetic {std::size_t relative=0,diffuse=0;};
Arithmetic FindArithmetic(const std::vector<Vec>& lines) {
    Arithmetic result;
    const auto scalar=[](const Str& x){
        auto dot=x.rfind('.');
        return dot!=Str::npos && x.size()==dot+5 && x[dot+1]==x[dot+2] &&
               x[dot+2]==x[dot+3] && x[dot+3]==x[dot+4];
    };
    for(std::size_t i=1;i+1<lines.size();++i){
        const auto& a=lines[i];const auto& b=lines[i+1];
        if(a.size()!=4)continue;
        if(i>=3 && lines[i-1][0]=="mov" && lines[i-2][0]=="mov" && lines[i-3][0]=="mov" &&
           a[0]=="add" && b.size()==4 && b[0]=="dp3" &&
           Starts(a[3],("-"+a[1]).c_str()) && b[2]==a[3].substr(1) && b[2]==b[3] &&
           a[1].substr(a[1].rfind('.'))==".xyz"){
            if(result.relative)throw Unsupported{};
            result.relative=i;
        }
        if(a[0]=="mul" && scalar(a[2]) && Starts(a[3],"cb") && b.size()==5 &&
           b[0]=="mad" && scalar(b[3]) && Starts(b[2],a[1].c_str()) && Starts(b[4],b[1].c_str()) &&
           b[1].substr(b[1].rfind('.'))==".xyz" && a[1].size()-a[1].rfind('.')==4){
            if(result.diffuse)throw Unsupported{};
            result.diffuse=i;
        }
    }
    if(!result.relative || !result.diffuse)throw Unsupported{};
    return result;
}
// Keep shader data private. The CPU only exports an instruction
// classification, the location within this version, and ULP distances.
unsigned Operation(const Str& op) {
    if(op=="dp3")return 1;
    if(op=="dp4")return 2;
    if(op=="div")return 3;
    if(op=="mad")return 4;
    if(op=="mul")return 5;
    if(op=="add")return 6;
    if(op=="sqrt")return 7;
    if(op=="rsq")return 8;
    if(op=="frc")return 9;
    if(op=="ftoi" || op=="ftou")return 10;
    if(Starts(op,"sample_l"))return 11;
    if(Starts(op,"ld_indexable"))return 12;
    if(op=="exp" || op=="log")return 13;
    if(op=="movc")return 14;
    return 0;
}
Str Source(const char* text,ID3D11ShaderReflection* ref,Trace trace=Trace::off,bool ordered=true) {
    std::stringstream input(text);
    Str h=Declarations(ref,trace);
    std::vector<Vec> lines;
    bool body=false;
    Str line;
    while(std::getline(input,line)){
        line=Trim(line);
        if(line.empty() || Starts(line,"//"))continue;
        auto t=Parts(line);
        if(body){lines.push_back(std::move(t));continue;}
        if(t[0]=="dcl_temps") {
            const auto count=std::stoi(t.at(1));
            for(int i=0;i<count;++i)h+="uint4 r"+std::to_string(i)+"=0;\n";
        } else if(t[0]=="dcl_indexableTemp")h+="uint4 "+t.at(1)+";\n";
        else if(t[0]=="dcl_thread_group")body=true;
    }
    const auto pair=FindChain(lines);
    const auto math=FindArithmetic(lines);
    std::size_t begin=0,end=0;
    if(trace!=Trace::off) {
        // Find the projection block by the first array lookup. Record
        // that block separately to avoid disturbing earlier calculations.
        auto pos=std::find_if(lines.begin(),lines.end(),[](const Vec& v){
            return Starts(v[0],"ld_indexable(texture2darray)");
        });
        if(pos==lines.end())throw Unsupported{};
        begin=end=std::size_t(pos-lines.begin());
        while(begin && !Starts(lines[begin][0],"if_"))--begin;
        while(end<lines.size() && lines[end][0]!="else" && lines[end][0]!="endif")++end;
        if(!begin || end==lines.size())throw Unsupported{};
    }
    for(std::size_t i=0;i<lines.size();++i){
        auto& t=lines[i];
        auto op=t[0];
        if(op=="if_nz" || op=="if_z") {h+="if("+U(t.at(1),"x")+(op=="if_z"?"==0":"!=0")+"){\n";continue;}
        if(op=="else"){h+="}else{\n";continue;}
        if(op=="endif" || op=="endloop"){h+="}\n";continue;}
        if(op=="ret"){h+="return;\n";continue;}
        if(op=="loop"){h+="[loop] while(true){\n";continue;}
        if(op=="breakc_nz"){h+="if("+U(t.at(1),"x")+"!=0)break;\n";continue;}
        if(op=="store_uav_typed"){
            if(trace==Trace::off)h+="u0["+U(t.at(2),"xy")+"]="+F(t.at(3),"xyzw")+";\n";
            else h+="u0[uint2(0,row)]=uint4(cursor,seen,0,0);u0[uint2(1,row)]="+U(t.at(3),"xyzw")+";\n";
            continue;
        }
        if(op=="imul" && t.at(1)=="null")t.erase(t.begin()+1);
        const auto writeTo=t.at(1);
        const auto mask=writeTo.substr(writeTo.rfind('.')+1),k=Width(mask.size());
        if(mask.empty() || mask.find_first_not_of("xyzw")!=Str::npos)throw Unsupported{};
        const bool sat=op.size()>4 && op.substr(op.size()-4)=="_sat";
        if(sat)op.resize(op.size()-4);
        const auto u=[&](UINT j){return U(t.at(j+2),mask);};
        const auto f=[&](UINT j){return F(t.at(j+2),mask);};
        Str r,g;bool integral=true;
        if(op=="mov" && !sat)r=u(0);
        else if(op=="movc")r="(("+u(0)+"!=0)?"+u(1)+":"+u(2)+")";
        else if(op=="or" || op=="and" || op=="ishl" || op=="ushr" || op=="iadd" || op=="imul") {
            const auto sym=op=="or"?"|":op=="and"?"&":op=="ishl"?"<<":op=="ushr"?">>":op=="iadd"?"+":"*";
            r="("+u(0)+sym+u(1)+")";
        } else if(op=="imad")r="("+u(0)+"*"+u(1)+"+"+u(2)+")";
        else if(op=="not")r="(~"+u(0)+")";
        else if(op=="umin")r="min("+u(0)+","+u(1)+")";
        else if(op=="firstbit_lo")r="asuint(firstbitlow("+u(0)+"))";
        else if(op=="ftoi")r="asuint((int"+k+")"+f(0)+")";
        else if(op=="ftou")r="((uint"+k+")"+f(0)+")";
        else if(op=="lt" || op=="ge" || op=="uge" || op=="ieq") {
            auto sym=op=="lt"?"<":op=="ieq"?"==":">=";
            auto c=op=="lt" || op=="ge"?f(0)+sym+f(1):u(0)+sym+u(1);
            r="(0u-(uint"+k+")("+c+"))";
        } else if(Starts(op,"ld_structured_")) {
            auto name=t.at(4).substr(0,t.at(4).find('.'));
            auto head=name+"["+U(t.at(2),"x")+"].a[("+U(t.at(3),"x")+">>2)+";
            const auto sw=t.at(4).substr(t.at(4).find('.')+1);
            r="uint"+k+"(";
            for(auto lane:mask){
                const auto component=Str("xyzw").find(sw.at(Str("xyzw").find(lane)));
                r+=head+std::to_string(component)+"],";
            }
            r.back()=')';
        } else if(Starts(op,"resinfo_")){
            const auto index=t.at(3).find('.');
            auto name=t.at(3).substr(0,index);
            const bool array=op.find("array)")!=Str::npos;
            g="uint4 dims=0;"+name+".GetDimensions("+U(t.at(2),"x")+",dims.x,dims.y,"+(array?"dims.z,":"")+"dims.w);\n";
            r=U("dims"+t.at(3).substr(index),mask);
            if(op.find("_uint")==Str::npos)r="asuint((float"+k+")"+r+")";
        } else if(Starts(op,"ld_indexable") || Starts(op,"sample_l_")){
            const auto index=t.at(3).find('.');
            auto name=t.at(3).substr(0,index);
            if(Starts(op,"ld_indexable")) {
                const bool a=op.find("2darray)")!=Str::npos;
                g="uint4 temp=asuint("+name+".Load((int"+(a?"4":"3")+")"+U(t.at(2),a?"xyzw":"xyz")+"));\n";
            } else {
                g="uint4 temp=asuint("+name+".SampleLevel("+t.at(4)+","+F(t.at(2),op.find("cubearray)")!=Str::npos?"xyzw":"xy")+","+F(t.at(5),"x")+"));\n";
            }
            r=U("temp"+t.at(3).substr(index),mask);
        } else {
            integral=false;
            if(op=="mov")r=f(0);
            else if(op=="utof")r="(float"+k+")"+u(0);
            else if(op=="add" || op=="mul" || op=="div"){
                const auto sym=op=="add"?"+":op=="mul"?"*":"/";
                r="("+f(0)+sym+f(1)+")";
            } else if(op=="mad") {
                r="mad("+f(0)+","+f(1)+","+f(2)+")";
            } else if(op=="sqrt" || op=="rsq" || op=="log" || op=="exp" || op=="frc") {
                const Str fn=op=="rsq"?"rsqrt":op=="exp"?"exp2":op=="log"?"log2":op=="frc"?"frac":"sqrt";
                r=fn+"("+f(0)+")";
            } else if(op=="max" || op=="min")r=op+"("+f(0)+","+f(1)+")";
            else if(op=="dp3" || op=="dp4") {
                const Str lanes=op=="dp3"?"xyz":"xyzw";
                r="dot("+F(t.at(2),lanes)+","+F(t.at(3),lanes)+")";
            } else throw Unsupported{};
        }
        if(i==math.relative) {
            // Both the verified dispatch depth and the thread-group
            // depth are one. Bitwise OR with the zero-valued Z lane
            // materialises the rounded world-space position. Unlike a
            // clamp this is an identity for every FP32 representation.
            if(trace==Trace::terms)
                h+="u0[uint2(2,row)]=uint4("+U(t.at(2),"xyz")+",0);"
                   "u0[uint2(3,row)]=uint4("+U(t.at(3).substr(1),"xyz")+",0);\n";
            if(ordered)r="(asfloat("+U(t.at(2),"xyz")+"|vThreadID.z)+"+f(1)+")";
        }
        if(i==math.diffuse && (ordered || trace==Trace::terms))
            h+="float3 angleWeight="+f(0)+",lightColour="+f(1)+";\n";
        if(i==math.diffuse+1){
            if(trace==Trace::terms) {
                h+="uint start=6+5*(cursor&255);"
                   "u0[uint2(start,row)]=uint4(asuint(angleWeight),0);"
                   "u0[uint2(start+1,row)]=uint4(asuint(lightColour),0);"
                   "u0[uint2(start+2,row)]=uint4("+u(1)+",0);"
                   "u0[uint2(start+3,row)]=uint4("+u(2)+",0);\n";
            }
            if(ordered)r="mad(angleWeight*"+f(1)+",lightColour,"+f(2)+")";
        }
        if(ordered && i==pair.first)h+="float3 mx="+f(0)+",my="+f(1)+";\n";
        if(ordered && i==pair.second)r="(mx*"+f(0)+")*my";
        if(sat)r="saturate("+r+")";
        if(!integral){
            g+="float"+k+" value="+r+";\n";
            r="asuint(value)";
        }
        h+="{"+g+writeTo+"="+r+";}\n";
        if(trace==Trace::terms) {
            if(i==math.relative)h+="u0[uint2(4,row)]=uint4("+writeTo+",0);\n";
            if(i==math.relative+1)h+="u0[uint2(5,row)]=uint4("+writeTo+",0,0,0);seen=1;\n";
            if(i==math.diffuse+1)h+="u0[uint2(start+4,row)]=uint4("+writeTo+",0);++cursor;\n";
            continue;
        }
        if(trace==Trace::off)continue;
        const auto kind=Operation(op);
        const bool projection=i>begin && i<end;
        if(!kind || (trace==Trace::projection && !projection))continue;
        if(trace==Trace::lighting && !(kind<=4 || kind==7 || kind==8 || kind==9 ||
           kind==11 || kind==13 || i==pair.second))continue;
        unsigned lanes=0;
        for(const auto ch:mask)lanes|=1u<<Str("xyzw").find(ch);
        h+="{uint4 grab=0;grab."+mask+"="+writeTo+";uint address=2+2*(cursor&4095);\n";
        h+="u0[uint2(address,row)]=uint4("+std::to_string(i+1)+","+std::to_string(lanes)+","+
           std::to_string(kind)+",0);u0[uint2(address+1,row)]=grab;++cursor;}\n";
    }
    return h+"}\n";
}
bool Reflection(D3D12_SHADER_BYTECODE original,D3D12_SHADER_BYTECODE candidate) noexcept {
    ComPtr<ID3D11ShaderReflection> a,b;
    if(FAILED(D3DReflect(original.pShaderBytecode,original.BytecodeLength,IID_PPV_ARGS(&a))) ||
       FAILED(D3DReflect(candidate.pShaderBytecode,candidate.BytecodeLength,IID_PPV_ARGS(&b))))return false;
    D3D11_SHADER_DESC da{},db{};
    UINT x=0,y=0,z=0;
    if(FAILED(a->GetDesc(&da)) || FAILED(b->GetDesc(&db)) || da.Version!=db.Version ||
       da.BoundResources!=db.BoundResources || da.ConstantBuffers!=db.ConstantBuffers ||
       b->GetThreadGroupSize(&x,&y,&z)!=256 || x!=16 || y!=16 || z!=1)return false;
    for(UINT i=0;i<da.BoundResources;++i) {
        D3D11_SHADER_INPUT_BIND_DESC u{};
        if(FAILED(a->GetResourceBindingDesc(i,&u)))return false;
        bool found=false;
        for(UINT j=0;j<db.BoundResources && !found;++j) {
            D3D11_SHADER_INPUT_BIND_DESC v{};
            if(FAILED(b->GetResourceBindingDesc(j,&v)))return false;
            if(v.Type!=u.Type || u.BindPoint!=v.BindPoint)continue;
            if(v.BindCount!=u.BindCount || v.ReturnType!=u.ReturnType || v.Dimension!=u.Dimension ||
               v.NumSamples!=u.NumSamples)return false;
            if(u.Type==D3D_SIT_CBUFFER) {
                D3D11_SHADER_BUFFER_DESC aa{},bb{};
                if(FAILED(a->GetConstantBufferByName(u.Name)->GetDesc(&aa)) ||
                   FAILED(b->GetConstantBufferByName(v.Name)->GetDesc(&bb)) || aa.Size!=bb.Size)return false;
            }
            found=true;
        }
        if(!found)return false;
    }
    return true;
}

bool Compile(D3D12_SHADER_BYTECODE code,ComPtr<ID3DBlob>& compiled,Stats& s) noexcept {
    const auto& kernel=programs[unsigned(Program::shadow)];
    if(code.BytecodeLength!=kernel.size || !kernel.Matches(code.pShaderBytecode))
        return Fail(s,"material program");
    try {
        ComPtr<ID3DBlob> assembly;
        ComPtr<ID3D11ShaderReflection> ref;
        LIGHT_HR(D3DReflect(code.pShaderBytecode,code.BytecodeLength,IID_PPV_ARGS(&ref)),"material bindings");
        LIGHT_HR(D3DDisassemble(code.pShaderBytecode,code.BytecodeLength,
            D3D_DISASM_PRINT_HEX_LITERALS|D3D_DISASM_DISABLE_DEBUG_INFO,nullptr,&assembly),"material read");
        const auto hlsl=Source(static_cast<const char*>(assembly->GetBufferPointer()),ref.Get());
        LIGHT_HR(D3DCompile(hlsl.data(),hlsl.size(),nullptr,nullptr,nullptr,"main","cs_5_0",
                 D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&compiled,nullptr),"material compile");
        if(!Reflection(code,{compiled->GetBufferPointer(),compiled->GetBufferSize()}))
            return Fail(s,"material layout");
        return true;
    } catch(const std::bad_alloc&) {
        return Fail(s,"material memory",E_OUTOFMEMORY);
    } catch(...) {
        return Fail(s,"material declaration");
    }
}
bool BuildProbe(D3D12_SHADER_BYTECODE code,Trace mode,bool ordered,ComPtr<ID3DBlob>& compiled,Stats& s) noexcept {
    const auto& kernel=programs[unsigned(Program::shadow)];
    if(mode==Trace::off || code.BytecodeLength!=kernel.size || !kernel.Matches(code.pShaderBytecode))
        return Fail(s,"probe program");
    try {
        ComPtr<ID3DBlob> assembly;
        ComPtr<ID3D11ShaderReflection> ref;
        LIGHT_HR(D3DReflect(code.pShaderBytecode,code.BytecodeLength,IID_PPV_ARGS(&ref)),"probe bindings");
        LIGHT_HR(D3DDisassemble(code.pShaderBytecode,code.BytecodeLength,
            D3D_DISASM_PRINT_HEX_LITERALS|D3D_DISASM_DISABLE_DEBUG_INFO,nullptr,&assembly),"probe read");
        const auto hlsl=Source(static_cast<const char*>(assembly->GetBufferPointer()),ref.Get(),mode,ordered);
        LIGHT_HR(D3DCompile(hlsl.data(),hlsl.size(),nullptr,nullptr,nullptr,"main","cs_5_0",
                 D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&compiled,nullptr),"probe compile");
        return true;
    } catch(...) {
        return Fail(s,"probe declaration");
    }
}
} // namespace material
