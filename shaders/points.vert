#version 430
// Draws agents straight from the state SSBO: 6 vertices (two triangles) per agent, no vertex
// buffer. Quads instead of GL_POINTS so the dot size never hits a driver point-size cap.
layout(std430, binding = 0) readonly buffer State { vec4 state[]; };  // x, y, θ, ω

uniform vec2 uCam;       // camera (world units)
uniform float uScale;    // px per world unit
uniform vec2 uView;      // canvas size in px
uniform float uRadius;   // dot radius in px

out vec2 vLocal;         // px offset from the dot center
out vec3 vColor;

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

void main() {
    int agent = gl_VertexID / 6;
    int corner = gl_VertexID % 6;
    const vec2 kCorners[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(1, 1),
                                     vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    vec4 s = state[agent];

    // Same mapping as the reference: W/2 + (x - cam) * scale, y down
    float half_ = uRadius + 1.0;  // 1px margin for the anti-aliased edge
    vLocal = kCorners[corner] * half_;
    vec2 px = uView * 0.5 + (s.xy - uCam) * uScale + vLocal;
    gl_Position = vec4(px.x / uView.x * 2.0 - 1.0, 1.0 - px.y / uView.y * 2.0, 0.0, 1.0);

    // hue = θ mod 2π in whole degrees (`h | 0` in the reference)
    float h = floor(mod(s.z, kTau) / kTau * 360.0);
    vColor = hsl2rgb(min(h, 359.0), kSat, kLight);
}
