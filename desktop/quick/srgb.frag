#version 440
layout(location=0) in vec2 qt_TexCoord0;
layout(location=0) out vec4 fragColor;
layout(std140,binding=0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float white;
    float displayP3;
    float gamma;
};
layout(binding=1) uniform sampler2D source;
void main() {
    vec4 c = texture(source, qt_TexCoord0);
    vec3 s = c.rgb / max(c.a, 0.00001);
    vec3 rgb = gamma > 0.0 ? pow(max(s, 0.0),vec3(gamma)) : mix(s/12.92, pow((s+0.055)/1.055,vec3(2.4)), greaterThan(s,vec3(0.04045)));
    if (displayP3 > 0.5) {
        // The original card sheet is tagged Display P3 with an sRGB transfer.
        rgb = mat3(1.22494018, -0.04205695, -0.01963755,
                  -0.22494018,  1.04205695, -0.07863605,
                   0.0,         0.0,         1.09827360) * rgb;
    }
    fragColor = vec4(rgb * (white/80.0) * c.a, c.a) * qt_Opacity;
}
