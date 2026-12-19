#version 450
layout(location = 0) in vec4 color;
layout(set = 0, binding = 1) uniform sampler2D tex;
layout(location = 0) out vec4 outColor;
void main() { outColor = color * texture(tex, vec2(0.5)); }
