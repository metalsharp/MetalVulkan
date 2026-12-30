#version 460
layout(location = 0) in vec2 pos;
layout(location = 1) in float one;      // of a format with more components
layout(location = 2) in uint whole;     // likewise
layout(location = 3) in vec2 two;       // of a format with four
layout(location = 0) out vec4 color;
void main()
{
    gl_Position = vec4(pos, 0.0, 1.0);
    color = vec4(one, float(whole) / 255.0, two);
}
