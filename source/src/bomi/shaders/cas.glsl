// Contrast Adaptive Sharpening for bomi (after AMD FidelityFX CAS, simplified).
// mpv user shader (//!HOOK format): runs at output resolution, after the scaler.
//!HOOK SCALED
//!BIND HOOKED
//!DESC bomi CAS sharpening (0.5)

#define CAS_SHARPNESS 0.5

vec4 hook() {
    vec3 b = HOOKED_texOff(vec2( 0.0, -1.0)).rgb;
    vec3 d = HOOKED_texOff(vec2(-1.0,  0.0)).rgb;
    vec4 e4 = HOOKED_texOff(vec2(0.0, 0.0));
    vec3 e = e4.rgb;
    vec3 f = HOOKED_texOff(vec2( 1.0,  0.0)).rgb;
    vec3 h = HOOKED_texOff(vec2( 0.0,  1.0)).rgb;
    vec3 mn = min(min(min(d, e), min(f, b)), h);
    vec3 mx = max(max(max(d, e), max(f, b)), h);
    vec3 amp = sqrt(clamp(min(mn, 2.0 - mx) / max(mx, vec3(1e-5)), 0.0, 1.0));
    vec3 w = -amp / mix(8.0, 5.0, CAS_SHARPNESS);
    vec3 c = ((b + d + f + h) * w + e) / (1.0 + 4.0 * w);
    return vec4(clamp(c, 0.0, 1.0), e4.a);
}
