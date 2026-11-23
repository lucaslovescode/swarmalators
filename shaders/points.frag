#version 430
// Round, anti-aliased dot: coverage from the distance to the quad center.
in vec2 vLocal;
in vec3 vColor;
uniform float uRadius;
out vec4 fragColor;

void main() {
    float a = clamp(uRadius - length(vLocal) + 0.5, 0.0, 1.0);
    if (a <= 0.0) discard;
    fragColor = vec4(vColor, a);
}
