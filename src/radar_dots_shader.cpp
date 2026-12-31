// One dot is twelve vertices: the quad's two triangles, then its height line as
// two more, so one draw keeps the stock order quad, line, quad, line. b0, b2,
// t0 and s0 are the stock renderer's own bindings.
#include "radar_dots_shader.h"

namespace crew::radar {
namespace {
constexpr char kShaders[]=R"hlsl(
cbuffer System:register(b0){float4 cam[36];}
cbuffer User:register(b2){float4 colour;}
Texture2D<float4> icon:register(t0);
SamplerState icons:register(s0);
struct Dot{float4 r0:ROW0;float4 r1:ROW1;float4 r2:ROW2;float4 extra:EXTRA;};
struct Point{float4 at:SV_Position;float3 uv:TEXCOORD0;float fade:FADE;};
// The stock vertex shaders' own chain of dot products.
void Project(float3 world,out precise float4 at,out float fade){
 float4 w=float4(world,1);
 precise float4 v=float4(dot(w,cam[0]),dot(w,cam[1]),dot(w,cam[2]),1);
 at=float4(dot(v,cam[8]),dot(v,cam[9]),dot(v,cam[10]),dot(v,cam[11]));
 float3 eye=world-float3(cam[4].w,cam[5].w,cam[6].w);
 fade=1-(sqrt(dot(eye,eye))*cam[35].z+cam[35].w);
}
float2 Pixel(float4 at,float2 size){
 float2 p=float2(at.x/at.w*.5+.5,.5-at.y/at.w*.5)*size;
 return round(p*256)/256;
}
Point vertex(Dot d,uint id:SV_VertexID){
 static const uint corners[6]={0,1,2,2,1,3};
 uint c=corners[id%6];
 Point o;
 if(id<6){
  float h=abs(d.extra.y);
  precise float4 p=float4(c&1?-h:h,c&2?h:-h,0,1);
  precise float3 w=float3(dot(p,d.r0),dot(p,d.r1),dot(p,d.r2));
  Project(w,o.at,o.fade);
  float2 t=float2(c&1?0:.25,c&2?.25:0);
  o.uv=float3(d.extra.y<0?float2(.25+t.x,.25-t.y):t,1);
  return o;
 }
 float4 a,b;float fa,fb;
 Project(float3(d.r0.w,d.r1.w,0),a,fa);
 Project(float3(d.r0.w,d.extra.x,0),b,fb);
 float2 size=abs(d.extra.zw),pa=Pixel(a,size),pb=Pixel(b,size);
 float2 corner;float along;
 if(d.extra.w>0){
  // MultisampleEnable off: the diamond-exit rule, whole pixels. The line is
  // upright on screen, so it stays in one column and leaves one diamond a row.
  float column=ceil(pa.x)-1,off=abs(pa.x-(column+.5));
  bool down=pb.y>pa.y;
  float top=down?ceil(pa.y-1+off):ceil(pb.y-off);
  float bottom=down?ceil(pb.y-1+off):ceil(pa.y-off);
  bottom=max(top,bottom);
  corner=float2(column+(c&1?0:1),c&2?bottom:top);
  along=pa.y==pb.y?0:(corner.y-pa.y)/(pb.y-pa.y);
 }else{
  float2 way=pb-pa;float n=length(way);
  float2 side=n>0?float2(way.y,-way.x)/n*.7:0;
  along=c&2?1:0;
  corner=(c&2?pb:pa)+(c&1?-side:side);
 }
 float w=lerp(a.w,b.w,along);
 o.at=float4((corner.x/size.x*2-1)*w,(1-corner.y/size.y*2)*w,lerp(a.z,b.z,along),w);
 o.uv=0;o.fade=lerp(fa,fb,along);
 return o;
}
float4 pixel(Point i):SV_Target{
 float4 texel=icon.Sample(icons,i.uv.xy);
 float4 c=(i.uv.z>.5?texel:1)*colour;
 return float4(c.rgb,saturate(i.fade)*saturate(c.a));
}
)hlsl";

bool Compile(const char* entry,const char* profile,dxbc::Code& out) noexcept {
#ifdef EDF6_EMBED_DXBC
    return dxbc::Get("radar_dots",entry,profile,out);
#else
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    return SUCCEEDED(D3DCompile(kShaders,sizeof(kShaders)-1,"radar_dots",nullptr,nullptr,entry,profile,dxbc::kFlags,0,&out,&errors));
#endif
}
}
bool Shaders(dxbc::Code& vertex,dxbc::Code& pixel) noexcept {
    return Compile("vertex","vs_5_0",vertex) && Compile("pixel","ps_5_0",pixel);
}
}  // namespace crew::radar
