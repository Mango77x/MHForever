#version 450
// A rectangle over the whole viewport (a triangle strip of four), its texture's row 0 at the top.
layout(push_constant) uniform Present {
    vec2 uv_max;  // the part of the texture shown
    float alpha;  // overlay: how far it has faded in; the picture: < 0, drawn opaque
} p;
layout(location = 0) out vec2 v_uv;
void main() {
    vec2 corner = vec2(float(gl_VertexIndex & 1), float(gl_VertexIndex >> 1));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    v_uv = corner * p.uv_max;
}
