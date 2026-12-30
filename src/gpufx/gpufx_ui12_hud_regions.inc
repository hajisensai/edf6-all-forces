// The verified solid HUD vertex program is POSITION -> world -> view ->
// projection. Compute conservative bounds from the very same captured GPU
// bytes. A band owns a stable subsequence, never a reordered collection.
// Unknown, non-finite or near-plane-crossing bounds expand to full-screen.
// Transparent and fully clipped strips still get a real draw.
static_assert(limit==384 && pitch==1536 && band==256);
// Header rows contain the counters and compact D3D11 indirect dispatch
// and draw args for up to 32 bands. Each band then owns its bitset,
// commands, and the ordered list of occupied 16x16 cells.
constexpr UINT planWidth=128,headerRows=3,controlRows=46,cellRows=64;
constexpr UINT planRows=controlRows+cellRows,planBytes=planWidth*4;
static_assert(planWidth*cellRows==512*16 && planWidth==32*4 && planRows==110);
constexpr UINT commandWords=14,maskRows=4;
// Text keeps each draw's independent constants in the first 64 rows.
// The rest of the same buffer holds the variable-length 28-byte streams.
constexpr UINT maxText=64,textStart=maxText*pitch,textLimit=(limit*pitch-textStart)/28;
struct TextRange {UINT offset,count,pad[2];};
static_assert(sizeof(TextRange)==16 && textStart==98304 && (textStart%16)==0);
static_assert(planBytes%512==0 && commandWords*limit==(controlRows-maskRows)*planWidth);
constexpr char planShader[]=R"(
ByteAddressBuffer source:register(t0);
RWTexture2D<uint> plan:register(u0);
cbuffer Parameters:register(b0) {
 uint width,height,jobs,kind;
 uint2 address,unused;
 float4 viewport;
 int4 clipRect;
}
cbuffer TextRuns:register(b1){uint4 ranges[64];}
groupshared uint present[384],bits[512],broad[384],prefix[512];
void streamInfo(uint id,out uint at,out uint vertices,out uint stride) {
 if(kind==2){uint2 slice=ranges[min(id,63u)].xy;at=slice.x;vertices=slice.y;stride=28;}
 else {
  bool marker=kind==1;
  at=id*1536+1280;
  vertices=(marker && (id&1))?2:4;
  stride=(marker && !(id&1))?20:12;
 }
}
float4 read4(uint p){return asfloat(source.Load4(p));}
float3 transform(float4 p,float4 x,float4 y,float4 z){return float3(dot(p,x),dot(p,y),dot(p,z));}
// Propagate absolute dot-product magnitudes through all three transforms.
// The interval includes FMA/non-FMA rounding and the 1/256-pixel grid.
bool project(uint row,out float4 bounds) {
 uint origin=row*1536;
 float4 world0=read4(origin+768),world1=read4(origin+784),world2=read4(origin+800);
 float4 view0=read4(origin),view1=read4(origin+16),view2=read4(origin+32);
 float4 proj0=read4(origin+128),proj1=read4(origin+144),projW=read4(origin+176);
 bounds=float4(1e10,1e10,-1e10,-1e10);
 // Textured radar quads use the very same clip-space transform as
 // solid strips. Each marker's second draw is a two-vertex native line.
 uint at,vertices,stride;
 streamInfo(row,at,vertices,stride);
 [loop]for(uint i=0;i<vertices;++i) {
  float4 position4=float4(asfloat(source.Load3(at+stride*i)),1);
  float4 world=float4(transform(position4,world0,world1,world2),1);
  float4 view=float4(transform(world,view0,view1,view2),1);
  float3 projected=transform(view,proj0,proj1,projW);
  float4 magW=float4(transform(abs(position4),abs(world0),abs(world1),abs(world2)),1);
  float4 magV=float4(transform(magW,abs(view0),abs(view1),abs(view2)),1);
  float3 magnitude=transform(magV,abs(proj0),abs(proj1),abs(projW));
  if(!all(isfinite(projected)) || !all(isfinite(magnitude)) || projected.z<1e-4 ||
     magnitude.z>projected.z*1024 || any(magnitude>1e20))return false;
  float2 normalized=projected.xy/projected.z;
  float2 pixel=viewport.xy+viewport.zw*(.5+normalized*float2(.5,-.5));
  float2 margin=2.0+ceil(1.525879e-5*viewport.zw*(magnitude.xy+abs(normalized)*magnitude.z)/projected.z);
  if(any(abs(pixel)>1000000) || any(margin>256) || !all(isfinite(margin)))return false;
  bounds.xy=min(bounds.xy,pixel-margin);
  bounds.zw=max(bounds.zw,pixel+margin);
 }
 return true;
}
uint2 location(uint offset){uint lo=address.x+offset;return uint2(lo,address.y+(lo<address.x));}
void storeWord(uint idx,uint value){plan[uint2(idx&127,idx>>7)]=value;}
void storeAddress(uint idx,uint offset){
 uint2 a=location(offset);storeWord(idx,a.x);storeWord(idx+1,a.y);
}
[numthreads(384,1,1)] void main(uint thread:SV_GroupIndex,uint3 group:SV_GroupID) {
 uint band=group.x,y=band*256,bottom=min(height,y+256);
 uint base=(3+band*110)*128;
 for(uint i=thread;i<512;i+=384)bits[i]=0;
 GroupMemoryBarrierWithGroupSync();
 bool active=false,full=false;
 if(thread<jobs) {
  float4 bounds;full=!project(thread,bounds);
  if(full)bounds=float4(0,0,width,height);
  int2 from=max(clipRect.xy,int2(floor(bounds.xy)));
  int2 to=min(clipRect.zw,int2(ceil(bounds.zw)));
  if(any(from>=to)) {
   // D3D12 still receives the original strip; raster clipping decides.
   active=band==0;
  } else {
   int top=max(from.y,(int)y),end=min(to.y,(int)bottom);
   if(top<end) {
    active=true;
    uint low=(uint(top)-y)>>4,high=(uint(end)-1-y)>>4;
    uint mask=((1u<<(high-low+1))-1u)<<low;
    for(uint x=uint(from.x)>>4;x<=(uint(to.x-1)>>4);++x)InterlockedOr(bits[x],mask);
   }
  }
 }
 present[thread]=active; broad[thread]=full;
 GroupMemoryBarrierWithGroupSync();
 if(!thread) {
  uint count=0,uncertain=0,occupied=0;
  // One bounded ordered scan per band. No atomic append changes blending.
  for(uint k=0;k<jobs;++k) {
   if(present[k]){present[k]=count++;uncertain+=broad[k];}
   else present[k]=0xffffffff;
  }
  for(uint x=0;x<((width+15)>>4);++x){prefix[x]=occupied;occupied+=countbits(bits[x]);}
  // Zero occupied cells => no bridge threads or return primitives.
  uint di=128+band*4,draw=256+band*4;
  storeWord(di,occupied);storeWord(di+1,1);storeWord(di+2,1);storeWord(di+3,0);
  storeWord(draw,6);storeWord(draw+1,occupied);storeWord(draw+2,0);storeWord(draw+3,0);
  storeWord(band*4,count);storeWord(band*4+1,occupied);
  storeWord(band*4+2,uncertain);storeWord(band*4+3,jobs);
 }
 GroupMemoryBarrierWithGroupSync();
 for(uint j=thread;j<512;j+=384) {
  uint v=bits[j];storeWord(base+j,v);
  if(v) {
   uint dst=base+46*128+prefix[j];
   while(v) {
    storeWord(dst++,j|(firstbitlow(v)<<9));
    v&=v-1;
   }
  }
 }
 bool radar=kind==1;
 if(thread>=jobs || (!radar && !active))return;
 // Solid runs compact into one indirect stream. Mixed runs keep their
 // original PSO/texture at each slot. An inactive slot submits no draw.
 uint idx=base+512+(radar?thread:present[thread])*14,row=thread*1536;
 uint at,vertices,stride;
 streamInfo(thread,at,vertices,stride);
 storeAddress(idx,row);storeAddress(idx+2,row+768);storeAddress(idx+4,row+1024);
 storeAddress(idx+6,at);storeWord(idx+8,vertices*stride);storeWord(idx+9,stride);
 storeWord(idx+10,vertices);storeWord(idx+11,active?1:0);storeWord(idx+12,0);storeWord(idx+13,0);
})";
constexpr char sparseImport[]=R"(
Texture2D<uint4> payload:register(t0);
ByteAddressBuffer columns:register(t1);
float4 main(float4 pos:SV_Position,uint sampleId:SV_SampleIndex):SV_Target {
 uint2 p=uint2(pos.xy);
 if(!(columns.Load((p.x>>4)*4)&(1u<<(p.y>>4))))discard;
 uint q=payload.Load(int3(p.x*2+(sampleId>>2),p.y,0))[sampleId&3];
 return float4(q&255,(q>>8)&255,(q>>16)&255,q>>24)/255.0;
})";
constexpr char sparseExport[]=R"(
Texture2DMS<float4,8> image:register(t0);
ByteAddressBuffer columns:register(t1);
uint pack(float4 c) {
 uint4 v=uint4(round(saturate(c)*255));return v.x|(v.y<<8)|(v.z<<16)|(v.w<<24);
}
uint4 main(float4 pos:SV_Position):SV_Target {
 uint2 p=uint2(pos.xy);
 uint base=(p.x&1)*4;p.x>>=1;
 if(!(columns.Load((p.x>>4)*4)&(1u<<(p.y>>4))))discard;
 return uint4(pack(image.Load(p,base)),pack(image.Load(p,base+1)),
              pack(image.Load(p,base+2)),pack(image.Load(p,base+3)));
})";
constexpr char sparseReturn[]=R"(
Texture2D<uint4> payload:register(t0);
Texture2D<uint> plan:register(t1);
float4 main(float4 pos:SV_Position,uint sampleId:SV_SampleIndex):SV_Target {
 uint2 p=uint2(pos.xy);
 uint column=p.x>>4,band=p.y>>8;
 uint selected=plan.Load(int3(column&127,3+band*110+(column>>7),0));
 if(!(selected&(1u<<((p.y&255)>>4))))discard;
 uint q=payload.Load(int3(p.x*2+(sampleId>>2),p.y&255,0))[sampleId&3];
 return float4(q&255,(q>>8)&255,(q>>16)&255,q>>24)/255.0;
})";

// Both transports draw exactly the same cell set. For the RGBA packing
// pass a viewport twice as wide covers the two words per screen pixel.
constexpr char cellVertex[]=R"(
#ifdef HOST
Texture2D<uint> plan:register(t0);
cbuffer Slice:register(b0){uint row,width,height,padding;}
#else
ByteAddressBuffer columns:register(t1);
cbuffer Extent:register(b3){uint width,height;}
#endif
float4 main(uint i:SV_VertexID,uint n:SV_InstanceID):SV_Position {
#ifdef HOST
 uint cell=plan.Load(int3(n&127,3+(row>>8)*110+46+(n>>7),0));
#else
 uint cell=columns.Load(46*512+n*4);
#endif
 uint2 corner=uint2(i==1||i==3||i==4,i==2||i==4||i==5);
 uint2 px=min((uint2(cell&511,cell>>9)+corner)*16,uint2(width,height));
 return float4(float2(px)/float2(width,height)*float2(2,-2)+float2(-1,1),0,1);
})";
