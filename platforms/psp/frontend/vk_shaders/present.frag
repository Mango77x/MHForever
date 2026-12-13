#version 450
layout(location = 0) in vec2 v_uv;
layout(set = 0, binding = 0) uniform sampler2D u_tex;
layout(push_constant) uniform Present {
    vec2 uv_max;
    float alpha;
} p;
layout(location = 0) out vec4 o_color;
void main() {
    vec4 c = texture(u_tex, v_uv);
    // The picture is opaque; the overlay is premultiplied and fades in.
    o_color = p.alpha < 0.0 ? vec4(c.rgb, 1.0) : c * p.alpha;
}
