#version 450
/* The last "count" corners of the triangle are at infinity (kind 0), very far (kind 1) or where they belong (kind 2). */
layout(push_constant) uniform P { vec4 color; } p;
void main()
{
    const vec2 corners[3] = vec2[](vec2(0.1, 0.1), vec2(0.4, 0.1), vec2(0.1, 0.4));
    int kind = int(p.color.x * 255.0 + 0.5), count = int(p.color.y * 255.0 + 0.5);
    gl_Position = vec4(0.0, 0.0, 0.0, uintBitsToFloat(0xff800000u));
    if (kind == 1)
        gl_Position.w = -3e38;
    if (kind == 2 || gl_VertexIndex < 3 - count)
        gl_Position = vec4(corners[gl_VertexIndex], 0.5, 1.0);
}
