Texture2D<float4> src:register(t0);
RWTexture2D<float4> dst:register(u0);
cbuffer Params : register(b0) { uint2 extent; };
float4 rounded(float4 v){
#ifdef ROUND16
    uint4 bits=asuint(v);
    float4 r=asfloat((bits+0x1000u)&0xffffe000u);
    float4 denorm=sign(v)*floor(abs(v)*16777216.0+0.5)/16777216.0;
    return abs(v)<0.00006103515625?denorm:clamp(r,-65504.0,65504.0);
#else
    return v;
#endif
}
// For 2n-1 to n, the overlap lengths are i/n, 1 and (n-1-i)/n.
float3 weights(uint i,uint l){
    if(!(l&1)) return float3(.5,.5,0);
    uint n=(l+1)>>1;
    return float3(i,n,n-1-i)/float(l);
}
float4 row(int2 p,float3 w){
    float4 r=src[p+int2(1,0)]*w.y;
    if(w.x>0)r+=src[p]*w.x;
    if(w.z>0)r+=src[p+int2(2,0)]*w.z;
    return r;
}
[numthreads(16,8,1)]
void main(uint3 id:SV_DispatchThreadID){
    uint2 s=extent;
    if(any(id.xy>=((s+1)>>1)))return;
    int2 p=int2(id.xy*2);
    if(((s.x|s.y)&1)==0){
        precise float4 t=.25*(src[p]+src[p+int2(1,0)]+src[p+int2(0,1)]+src[p+1]);dst[id.xy]=rounded(t);
        return;
    }
    p-=int2(s&1);
    float3 x=weights(id.x,s.x),y=weights(id.y,s.y);
    float4 r=row(p+int2(0,1),x)*y.y;
    if(y.x>0)r+=row(p,x)*y.x;
    if(y.z>0)r+=row(p+int2(0,2),x)*y.z;
    dst[id.xy]=rounded(float4(r.rgb,1));
}
