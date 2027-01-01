Texture2D tex0 : register(t0);
Texture2D tex_bg : register(t1);
Texture2D tex_cap : register(t2);
Texture2D tex_hist : register(t3);
Texture2D tex1 : register(t4);
SamplerState smp0 : register(s0);
cbuffer CB : register(b0) { float4 map0; float4 map1; float4 rect; float4 fbox; float4 fprm; float4 hrect; float4 uv0; float4 uv1; float4 lod; };
float nits_to_pq(float nits) {
  float y = lod.w > 0.5 ? max(nits / 10000.0, 0.0) : saturate(nits / 10000.0);
  if (y <= 0.0) return 0.0;
  float ym = pow(y, 0.1593017578125);
  return pow((0.8359375 + 18.8515625 * ym) / (1.0 + 18.6875 * ym), 78.84375);
}
float pq_to_nits(float pq) {
  float p = max(pq, 0.0);
  if (p <= 0.0) return 0.0;
  float pm = pow(p, 1.0 / 78.84375);
  float num = max(pm - 0.8359375, 0.0);
  if (num <= 0.0) return 0.0;
  float den = 18.8515625 - 18.6875 * pm;
  if (den <= 0.0) return 3.4028234e38;
  return min(pow(max(num / den, 0.0), 1.0 / 0.1593017578125) * 10000.0, 3.4028234e38);
}
float3 to20(float3 c) {
  return float3(dot(c,float3(0.627403896,0.329283038,0.043313066)),
                dot(c,float3(0.069097289,0.919540395,0.011362316)),
                dot(c,float3(0.016391439,0.088013308,0.895595253)));
}
float3 to709(float3 c) {
  return float3(dot(c,float3(1.660491002,-0.587641139,-0.072849863)),
                dot(c,float3(-0.124550475,1.132899897,-0.008349423)),
                dot(c,float3(-0.018150763,-0.100578898,1.118729661)));
}
float3 to_ictcp(float3 r) {
  r = max(r, 0.0);
  float3 lms = float3(dot(r,float3(0.412109375,0.523925781,0.063964844)),
                      dot(r,float3(0.166748047,0.720458984,0.112792969)),
                      dot(r,float3(0.024169922,0.075439453,0.900390625)));
  float3 lp = float3(nits_to_pq(lms.x), nits_to_pq(lms.y), nits_to_pq(lms.z));
  return float3(0.5*lp.x+0.5*lp.y,
                1.61376953125*lp.x-3.323486328125*lp.y+1.709716796875*lp.z,
                4.378173828125*lp.x-4.24560546875*lp.y-0.132568359375*lp.z);
}
float3 from_ictcp(float3 ic) {
  float3 lp = saturate(float3(ic.x+0.008609037*ic.y+0.111029625*ic.z,
                              ic.x-0.008609037*ic.y-0.111029625*ic.z,
                              ic.x+0.560031336*ic.y-0.320627175*ic.z));
  float3 lms = float3(pq_to_nits(lp.x), pq_to_nits(lp.y), pq_to_nits(lp.z));
  return float3(dot(lms,float3(3.436606694,-2.50645212,0.06984542)),
                dot(lms,float3(-0.79132956,1.98360045,-0.19227090)),
                dot(lms,float3(-0.02594990,-0.09891371,1.12486361)));
}
float3 input20(float3 sampleRGB) {
  return lod.w > 0.5 ? clamp(sampleRGB * 128.0, -3.4028234e38, 3.4028234e38)
                     : max(to20(sampleRGB) * 80.0, 0.0);
}
float3 adjust20(float3 c20) {
  float p_n = map0.x, t_n = map0.y;
  float bias = clamp(map0.z, 0.005, 0.995), boost = max(map0.w, 0.0);
  float y = dot(c20, float3(0.2627, 0.6780, 0.0593));
  if (y <= 0.0) return lod.w > 0.5 ? c20 : float3(0,0,0);
  float y_out = y, dp = 0.0;
  {
    float P = nits_to_pq(p_n), T = nits_to_pq(t_n), x = nits_to_pq(y), y_pq = x;
    if (t_n > p_n) {
      float u = clamp(x / P, 0.0, 1.0);
      y_pq = x + (T - P) * (u / (((1.0/bias)-2.0)*(1.0-u)+1.0));
    } else if (x <= P) {
      float k = 1.0/bias - 2.0, A = T*k, Q = P + (T+x)*k, C = x*(k+1.0);
      float u = (2.0*C) / max(Q + sqrt(max(Q*Q - 4.0*A*C, 0.0)), 1e-6);
      y_pq = T * clamp(u, 0.0, 1.0);
    } else y_pq = max(x - (P - T), 0.0);
    dp = y_pq - x; y_out = pq_to_nits(y_pq);
  }
  float3 original = clamp(c20 * min(y_out / y, 3.4028234e38), -3.4028234e38, 3.4028234e38);
  float3 bounded = clamp(original, 0.0, 10000.0);
  float3 m = bounded;
  if (boost > 0.0 && dp > 0.0) {
    float3 ic = to_ictcp(m); float g = 1.0 + boost * 4.0 * dp; ic.yz *= g;
    float3 er = max(from_ictcp(ic), 0.0);
    float3 weights = float3(0.2627, 0.6780, 0.0593);
    float ey = dot(er, weights);
    if (ey > 0.0) m = min(er * (dot(m, weights) / ey), 10000.0);
  }
  return lod.w < 0.5 ? m : original + (m - bounded);
}

RWBuffer<uint> bins : register(u0);
float4 readPixel(uint2 pos) {
  float4 s = tex0.Load(int3(pos, 0));
  float a = saturate(s.a);
  float3 rgb = input20(a > 0.0 ? s.rgb : float3(0,0,0));
  if (map0.x > 0.0 && map0.x != map0.y) rgb = adjust20(rgb);
  return float4(rgb, a);
}
uint scopeMix(uint col, uint row) {
  uint h = col * 0x9E3779B9u + row * 0x85EBCA6Bu;
  h ^= h >> 16;
  h *= 0x7FEB352Du;
  h ^= h >> 15;
  h *= 0x846CA68Bu;
  return h ^ (h >> 16);
}
// Keep in sync with ScopeAxis::pixel.
uint scopePixel(uint i, uint n, uint m, uint fraction, uint seed) {
  uint stride = n / m, rem = n % m;
  if (rem == 0u) return i * stride + ((fraction * stride) >> 16);
  uint span = n - m;
  uint drop = (seed >> 16) % (min(span, 0xffffffffu / m) + 1u);
  uint limit = min(drop, span - drop);
  uint f = seed & 65535u;
  uint phase = f * (n >> 16) + ((f * (n & 65535u)) >> 16);
  uint offset = (phase + n - i * drop % n + ((fraction * (limit + 1u)) >> 16)) % n;
  return i * stride + (i * rem + offset) / m;
}
#ifdef HISTOGRAM
groupshared uint localBins[3072];
#endif
void accumulatePixel(uint2 id) {
  if (any(id.xy >= uint2(rect.xy))) return;
  uint2 sampleId = id.xy + uint2(rect.zw);
  uint2 sourceSize = uint2(fbox.xy), sampleSize = uint2(fbox.zw);
  uint4 bounds = uint4(hrect);
  uint2 pos = sampleId;
  if (any(sourceSize != sampleSize)) {
    uint h = scopeMix(sampleId.x, sampleId.y);
    pos.x = scopePixel(sampleId.x, sourceSize.x, sampleSize.x, h & 65535u, scopeMix(sampleId.y, 726u));
    pos.y = scopePixel(sampleId.y, sourceSize.y, sampleSize.y, h >> 16, scopeMix(pos.x, 1726u));
  }
  if (any(pos < bounds.xy) || any(pos >= bounds.zw)) return;
  float4 value = readPixel(pos - uint2(fprm.xy));
  float3 rgb = value.rgb;
  float a = value.a;
  uint col = (pos.x * 1024u) / sourceSize.x;
  [unroll] for (uint c = 0; c < 3; ++c) {
    float pq = saturate(nits_to_pq(rgb[c] * a));
    #ifdef HISTOGRAM
    uint binIndex = min(1023u, uint(pq * 1024.0));
    InterlockedAdd(localBins[c * 1024u + binIndex], 1u);
    #else
    uint code = uint(pq * 1020.0);
    if (code == 1020u) code = 1023u;
    InterlockedAdd(bins[(c * 1024u + code) * 1024u + col], 1u);
    #endif
  }
}
[numthreads(16,8,1)]
void main(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex) {
  #ifdef HISTOGRAM
  for (uint i = lane; i < 3072u; i += 128u) localBins[i] = 0;
  GroupMemoryBarrierWithGroupSync();
  for (uint i = 0; i < 8u; ++i) accumulatePixel(uint2((id.x / 16u) * 128u + id.x % 16u + i * 16u, id.y));
  GroupMemoryBarrierWithGroupSync();
  for (uint i = lane; i < 3072u; i += 128u)
    if (localBins[i]) InterlockedAdd(bins[i], localBins[i]);
  #else
  accumulatePixel(id.xy);
  #endif
}
