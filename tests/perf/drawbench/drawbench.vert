#version 450
layout(push_constant) uniform Push { vec4 offset; } push;
layout(set = 0, binding = 0) uniform Tint { vec4 tint; } ubo;
layout(location = 0) out vec4 color;
void main()
{
    vec2 corner = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1)) * 0.004;
    gl_Position = vec4(push.offset.xy + corner, 0.0, 1.0);
    color = ubo.tint;
}
