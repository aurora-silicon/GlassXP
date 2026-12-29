#version 450

/*
 * Native G15C hardware fragment shader for Glass9x.
 *
 * Interpolates smooth perspective-correct v_color via linked VIT coefficient
 * registers and stores RGBA8_UNORM directly into the 32x32 8B/sample native
 * imageblock (RT0 offset 0).
 */
layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 out_color;

void main() {
    out_color = v_color;
}
