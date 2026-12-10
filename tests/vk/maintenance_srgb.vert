#version 450
/* Instance i covers pixel column i of a 4x1 target, carrying its vertex attributes flat. */
layout(location = 0) in vec4 a;
layout(location = 1) in vec4 b;
layout(location = 2) in vec4 n;
layout(location = 0) flat out vec4 oa;
layout(location = 1) flat out vec4 ob;
layout(location = 2) flat out vec4 on;
void main()
{
    vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    float x0 = -1.0 + 0.5 * float(gl_InstanceIndex);
    gl_Position = vec4(x0 + uv.x * 0.25, uv.y * 2.0 - 1.0, 0.0, 1.0);
    oa = a;
    ob = b;
    on = n;
}
