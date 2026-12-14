#version 460
// Resolves to the largest of the samples, which no fixed function resolve of a UNORM image does.
layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInputMS samples;
layout(location = 0) out vec4 color;
void main()
{
    color = vec4(0.0);
    for (int i = 0; i < 4; i++) color = max(color, subpassLoad(samples, i));
}
