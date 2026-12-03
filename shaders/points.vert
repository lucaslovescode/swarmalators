#version 430
// Draws particles straight from the state SSBO: 6 vertices (two triangles) per particle, no vertex
// buffer. Quads instead of GL_POINTS so the dot size never hits a driver point-size cap.
// uMode 0: the swarm in world space. uMode 1: the (φ, θ) phase plot (addition, user request):
// φ = angle about uCam (the COM) across uRect, θ up, both 0 → 2π.
layout(std430, binding = 0) readonly buffer State { vec4 state[]; };  // x, y, θ, ω
layout(std430, binding = 5) readonly buffer Aux { vec4 aux[]; };      // species, smoothed θ̇, 0, 0

uniform vec2 uCam;       // camera (world units)
uniform float uScale;    // px per world unit
uniform vec2 uView;      // canvas size in px
uniform float uRadius;   // dot radius in px
uniform int uMode;       // 0 world, 1 phase plot
uniform vec4 uRect;      // phase plot rectangle in px (x, y, w, h)
// Look (addition, user request): color 0 = phase hue (the reference), 1 = ω, 2 = smoothed θ̇, both on a
// diverging blue–gray–red scale (value − uFreqCenter) / uFreqScale. Inset plot (uMode 1): 0 = (φ, θ),
// 1 = θ̇ vs ω, 2 = |x − COM| vs ω (radius up to uRMax). Frequency axes span uFreqCenter ± uFreqScale.
uniform int uColorMode;
uniform float uFreqCenter;
uniform float uFreqScale;
uniform int uPlot;
uniform float uRMax;
uniform int uRings;      // two species: species B drawn as rings
uniform float uFrame;    // rotating-frame angle α (view only; addition, user request): the view turns by α

out vec2 vLocal;         // px offset from the dot center
out vec3 vColor;
out float vRing;         // 1: draw as a ring (species B)

const float kTau = 6.28318530717958647692;
const float kSat = 0.85, kLight = 0.62;  // hsl(h 85% 62%)

// CSS hsl() -> rgb
vec3 hsl2rgb(float h, float s, float l) {
    float c = (1.0 - abs(2.0 * l - 1.0)) * s;
    float hp = h / 60.0;
    float x = c * (1.0 - abs(mod(hp, 2.0) - 1.0));
    vec3 rgb;
    if (hp < 1.0) rgb = vec3(c, x, 0.0);
    else if (hp < 2.0) rgb = vec3(x, c, 0.0);
    else if (hp < 3.0) rgb = vec3(0.0, c, x);
    else if (hp < 4.0) rgb = vec3(0.0, x, c);
    else if (hp < 5.0) rgb = vec3(x, 0.0, c);
    else rgb = vec3(c, 0.0, x);
    return rgb + (l - c * 0.5);
}

vec3 diverging(float f) {
    const vec3 mid = vec3(0x8a, 0x90, 0xa6) / 255.0;   // muted gray: visible on the dark background
    const vec3 blue = vec3(0x33, 0x8c, 0xed) / 255.0;  // dataviz diverging pair, dark steps
    const vec3 red = vec3(0xeb, 0x62, 0x63) / 255.0;
    f = clamp(f, -1.0, 1.0);
    return f < 0.0 ? mix(mid, blue, -f) : mix(mid, red, f);
}

void main() {
    int agent = gl_VertexID / 6;
    int corner = gl_VertexID % 6;
    const vec2 kCorners[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(1, 1),
                                     vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    vec4 s = state[agent];

    // Same mapping as the reference: W/2 + (x - cam) * scale, y down
    float half_ = uRadius + 1.0;  // 1px margin for the anti-aliased edge
    vLocal = kCorners[corner] * half_;
    vec2 px;
    float rate = aux[agent].y;
    vRing = (uRings != 0 && aux[agent].x > 0.5) ? 1.0 : 0.0;
    if (uMode == 1) {
        vec2 d = s.xy - uCam;
        vec2 f;  // position in the plot, 0..1 each, y up
        if (uPlot == 1) {
            f = vec2(s.w - uFreqCenter, rate - uFreqCenter) / (2.0 * uFreqScale) + 0.5;
        } else if (uPlot == 2) {
            f = vec2((s.w - uFreqCenter) / (2.0 * uFreqScale) + 0.5, length(d) / uRMax);
        } else {
            float phi = mod(atan(d.y, d.x) - uFrame, kTau);  // as the order parameters, minus the frame angle
            f = vec2(phi, mod(s.z, kTau)) / kTau;
        }
        if (any(lessThan(f, vec2(0.0))) || any(greaterThan(f, vec2(1.0)))) {  // off the axes: not drawn
            gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
            vColor = vec3(0.0);
            return;
        }
        px = uRect.xy + vec2(f.x * uRect.z, (1.0 - f.y) * uRect.w) + vLocal;
    } else {
        vec2 d = s.xy - uCam;
        float c = cos(uFrame), sn = sin(uFrame);
        d = vec2(c * d.x + sn * d.y, -sn * d.x + c * d.y);  // rotate by −α into the rotating frame
        px = uView * 0.5 + d * uScale + vLocal;
    }
    gl_Position = vec4(px.x / uView.x * 2.0 - 1.0, 1.0 - px.y / uView.y * 2.0, 0.0, 1.0);

    // hue = θ mod 2π in whole degrees (`h | 0` in the reference)
    if (uColorMode == 1) {
        vColor = diverging((s.w - uFreqCenter) / uFreqScale);
    } else if (uColorMode == 2) {
        vColor = diverging((rate - uFreqCenter) / uFreqScale);
    } else {
        float h = floor(mod(s.z, kTau) / kTau * 360.0);
        vColor = hsl2rgb(min(h, 359.0), kSat, kLight);
    }
}
