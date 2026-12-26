#version 450
// The in-game menu's blurred background (as the OpenGL renderer's kBlurVertex): a rectangle over the whole viewport
// (a triangle strip of four) that maps a part of its texture, row 0 at the top.
layout(push_constant) uniform Blur {
    vec2 uv_off;   // the part of the texture drawn: from here
    vec2 uv_scale; // this much of it
    vec2 dir;      // one texel along the blur (0: none, the picture shrunk)
    float dim;     // the colour multiplied by this
} p;
layout(location = 0) out vec2 v_uv;
void main() {
    vec2 corner = vec2(float(gl_VertexIndex & 1), float(gl_VertexIndex >> 1));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    v_uv = p.uv_off + corner * p.uv_scale;
}
