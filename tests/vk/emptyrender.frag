#version 460
// Counts the fragments of each pixel.
layout(push_constant) uniform P { uint width; };
layout(set = 0, binding = 0) buffer Counts { uint counts[]; };
void main()
{
    uvec2 at = uvec2(gl_FragCoord.xy);
    if (at.x < width && at.y < width) atomicAdd(counts[at.y * width + at.x], 1u);
}
