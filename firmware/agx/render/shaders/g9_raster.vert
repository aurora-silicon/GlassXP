#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

/*
 * Native G15C hardware vertex shader for Glass9x.
 *
 * Pulls clip-space position (vec4) and linear RGBA color (vec4) for
 * gl_VertexIndex (AGX3B hardware SR 0xdd) from a 64-bit GPU vertex buffer
 * address passed in uniform u0..u3 (via VS Ioto stage program), and writes
 * gl_Position + smooth v_color into UVS outputs 0..7.
 */
struct G9Vertex {
    vec4 pos;
    vec4 color;
};

layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer G9VertexBuffer {
    G9Vertex verts[];
};

layout(push_constant, scalar) uniform G9PushConstants {
    G9VertexBuffer vb;
} pc;

layout(location = 0) out vec4 v_color;

void main() {
    G9Vertex v = pc.vb.verts[gl_VertexIndex];
    gl_Position = v.pos;
    v_color = v.color;
}
