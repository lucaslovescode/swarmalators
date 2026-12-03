#version 430
// Round, anti-aliased dot: coverage from the distance to the quad center.
in vec2 vLocal;
in vec3 vColor;
in float vRing;  // species B in two-species mode: a ring, hollow inside 55% of the radius
uniform float uRadius;
out vec4 fragColor;

void main() {
    float r = length(vLocal);
    float a = clamp(uRadius - r + 0.5, 0.0, 1.0);
    if (vRing > 0.5) a *= clamp(r - 0.55 * uRadius + 0.5, 0.0, 1.0);
    if (a <= 0.0) discard;
    fragColor = vec4(vColor, a);
}
