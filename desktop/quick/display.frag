#version 440
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform Params {
    mat4 qt_Matrix;
    float qt_Opacity;
    float hdr;
    vec4 map0;
    vec4 fbox;
    vec4 fprm;
    vec4 config;
    vec4 drawRect;
    vec4 sampleRect;
    vec2 raster;
};
layout(binding = 1) uniform sampler2D source;
layout(binding = 2) uniform sampler2D caption;
layout(binding = 3) uniform sampler2D backdrop;
float sat(float x) { return clamp(x,0.0,1.0); }
vec3 sat(vec3 x) { return clamp(x,0.0,1.0); }

float nits_to_pq(float nits) {
  float y = config.x > .5 ? max(nits/10000.0,0.0) : sat(nits / 10000.0);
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
vec3 to20(vec3 c) {
  return vec3(dot(c,vec3(0.627403896,0.329283038,0.043313066)),
                dot(c,vec3(0.069097289,0.919540395,0.011362316)),
                dot(c,vec3(0.016391439,0.088013308,0.895595253)));
}
vec3 to709(vec3 c) {
  return vec3(dot(c,vec3(1.660491002,-0.587641139,-0.072849863)),
                dot(c,vec3(-0.124550475,1.132899897,-0.008349423)),
                dot(c,vec3(-0.018150763,-0.100578898,1.118729661)));
}
vec3 to_ictcp(vec3 r) {
  r = max(r, 0.0);
  vec3 lms = vec3(dot(r,vec3(0.412109375,0.523925781,0.063964844)),
                      dot(r,vec3(0.166748047,0.720458984,0.112792969)),
                      dot(r,vec3(0.024169922,0.075439453,0.900390625)));
  vec3 lp = vec3(nits_to_pq(lms.x), nits_to_pq(lms.y), nits_to_pq(lms.z));
  return vec3(0.5*lp.x+0.5*lp.y,
                1.61376953125*lp.x-3.323486328125*lp.y+1.709716796875*lp.z,
                4.378173828125*lp.x-4.24560546875*lp.y-0.132568359375*lp.z);
}
vec3 from_ictcp(vec3 ic) {
  vec3 lp = sat(vec3(ic.x+0.008609037*ic.y+0.111029625*ic.z,
                              ic.x-0.008609037*ic.y-0.111029625*ic.z,
                              ic.x+0.560031336*ic.y-0.320627175*ic.z));
  vec3 lms = vec3(pq_to_nits(lp.x), pq_to_nits(lp.y), pq_to_nits(lp.z));
  return vec3(dot(lms,vec3(3.436606694,-2.50645212,0.06984542)),
                dot(lms,vec3(-0.79132956,1.98360045,-0.19227090)),
                dot(lms,vec3(-0.02594990,-0.09891371,1.12486361)));
}
vec3 adjust20(vec3 c20) {
  float p_n = map0.x, t_n = map0.y;
  float bias = clamp(map0.z, 0.005, 0.995), boost = max(map0.w, 0.0);
  float y = dot(c20, vec3(0.2627, 0.6780, 0.0593));
  if (y <= 0.0) return config.x > .5 ? c20 : vec3(0,0,0);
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
  vec3 original = clamp(c20 * min(y_out / y, 3.4028234e38), -3.4028234e38, 3.4028234e38);
  vec3 bounded = clamp(original, 0.0, 10000.0);
  vec3 m = bounded;
  if (boost > 0.0 && dp > 0.0) {
    vec3 ic = to_ictcp(m); float g = 1.0 + boost * 4.0 * dp; ic.yz *= g;
    vec3 er = max(from_ictcp(ic), 0.0);
    vec3 weights = vec3(0.2627, 0.6780, 0.0593);
    float ey = dot(er, weights);
    if (ey > 0.0) m = min(er * (dot(m, weights) / ey), 10000.0);
  }
  return config.x > .5 ? original + (m - bounded) : m;
}

// Each logical level rounds up. Clamp to valid texel centers before
// converting to physical UV so the sampler never sees allocation padding.
vec4 tap(vec2 center, vec2 size, vec2 allocated, float level) {
    vec2 pos = clamp(center, vec2(.5), size - .5);
    return textureLod(source, pos / allocated, level);
}
vec2 areaTap(vec2 mid, vec2 span) {
    vec2 edge = floor(mid + .5);
    return edge - .5 + clamp((mid - edge) / span + .5, 0., 1.);
}
vec4 previewSample(vec2 uv) {
    vec2 footprint = fwidth(uv) * raster;
    float lod = log2(max(1., max(footprint.x, footprint.y)));
    float level = 0., current = 0., blend = 0.;
    vec2 size = raster;
    // Same level bounds and late crossfade as select_trilinear_levels().
    for (int i = 0; i < 8; ++i) {
        if (max(size.x, size.y) <= 64.) break;
        vec2 next = ceil(size * .5);
        float upper = log2(max(raster.x / next.x, raster.y / next.y));
        if (upper > lod + 1e-6) {
            blend = smoothstep(.75, 1., (lod - current) / (upper - current));
            break;
        }
        size = next;
        current = upper;
        level += 1.;
    }
    vec2 allocated = vec2(textureSize(source, int(level)));
    footprint = fwidth(uv) * size;
    vec4 c;
    if (max(footprint.x, footprint.y) <= 1.00001) {
        c = tap(uv * size, size, allocated, level);
    } else {
        vec2 span = clamp(footprint, 1., 2.) * .5;
        vec2 a = areaTap(uv * size - span * .5, span);
        vec2 b = areaTap(uv * size + span * .5, span);
        c = .25 * (tap(a, size, allocated, level) + tap(b, size, allocated, level)
            + tap(vec2(a.x,b.y), size, allocated, level) + tap(vec2(b.x,a.y), size, allocated, level));
    }
    if (blend > 1e-5) {
        vec2 next = ceil(size * .5);
        vec4 other = tap(uv * next, next, max(floor(allocated * .5), 1.), level + 1.);
        c = mix(c, other, blend);
    }
    return c;
}
// Sample only the caption strip at a finer mip. A single trilinear tap
// interpolates adjacent glyph strokes again after mip generation.
vec2 captionCoverage(vec2 uv) {
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    if (uv.y < 0.0) return vec2(0.0);
    float footprint = abs(dx.x) * float(textureSize(caption, 0).x);
    if (footprint <= 2.0) return textureLod(caption, uv, 0.0).rg;
    int n = footprint <= 4.0 ? 2 : 4;
    float lod = max(0.0, log2(footprint / (2.0 * float(n))));
    vec2 sum = vec2(0.0);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            vec2 offset = (vec2(x,y) + 0.5) / float(n) - 0.5;
            sum += textureLod(caption, uv + offset.x * dx + offset.y * dy, lod).rg;
        }
    return sum / float(n*n);
}
void main() {
    vec2 uv = drawRect.xy + qt_TexCoord0 * drawRect.zw;
    vec2 st = (uv - fbox.xy) / fbox.zw;
    vec4 pixel = raster.x > 0. ? previewSample(st) : texture(source, (st - sampleRect.xy) / sampleRect.zw);
    pixel.rgb = pixel.a > 0. ? pixel.rgb / pixel.a : vec3(0.);
    vec3 raw20 = config.x > .5 ? clamp(pixel.rgb*128.0, -3.4028234e38, 3.4028234e38) : max(to20(pixel.rgb)*80.0,0.0);
    vec3 rgb = config.x > .5 ? to709(raw20)/80.0 : pixel.rgb;
    if (map0.x > 0.0 && map0.y != map0.x) rgb = to709(adjust20(raw20))/80.0;
    if (config.y > 0.0) {
        bool square = fprm.x == 0.0;
        bool inBar = square && fbox.w < 1.0 && uv.y >= fbox.w;
        float v = square ? (uv.y-(inBar ? 1.0-fbox.w : 0.0))/fbox.w : uv.y;
        vec3 bg = to709(texture(backdrop,vec2(uv.x,v)).rgb)*(203.0/80.0);
        // The quad already clips the outer edges of Bar and Overlay. A second
        // coverage ramp there leaks the backdrop at fractional display scales.
        float a = 1.0;
        if (square && fbox.w < 1.0) {
            // Only the internal photo/bar boundary needs fractional coverage.
            a = sat(.5 + (fbox.w - uv.y) / max(fwidth(uv.y), 1e-7));
        }
        if (!square) {
            vec2 q = (abs(uv-fbox.xy-fbox.zw*.5)-fbox.zw*.5)*vec2(config.y,1.0)+fprm.x;
            float d = length(max(q,0.0)) + min(max(q.x,q.y),0.0) - fprm.x;
            float dist = max(d,0.0)/max(fprm.y,0.002);
            if(fprm.y>0.0) bg *= pow(sat(1.0-.5*config.z*exp(-dist*(.8+.35*dist))),2.4);
            a = sat(.5 - d/max(length(vec2(dFdx(d),dFdy(d))),1e-7));
        }
        rgb = mix(bg,rgb,pixel.a*a);
        float t=1.0-(1.0-uv.y)*fprm.w;
        vec2 coverage=captionCoverage(vec2(uv.x,t));
        rgb=mix(rgb*(1.0-coverage.g),vec3(fprm.z),coverage.r);
    } else rgb*=pixel.a;
    if (hdr < 0.5) {
        rgb = max(rgb * (80.0 / 203.0), 0.0);
        float peak = max(max(rgb.r,rgb.g),rgb.b);
        if (peak > 0.75) rgb *= (1.0 - 0.0625 / (peak - 0.5)) / peak;
        rgb = mix(12.92*rgb, 1.055*pow(rgb,vec3(1.0/2.4))-0.055, greaterThan(rgb,vec3(0.0031308)));
    }
    fragColor = vec4(rgb, 1.0) * qt_Opacity;
}
