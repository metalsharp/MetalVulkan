#version 460
#extension GL_EXT_ray_tracing : require
layout(std430, set = 0, binding = 0) readonly buffer Miss { uint m; };  // heap, index in the shader record
layout(location = 0) rayPayloadInEXT uint p;
void main()
{
    p = m;
}
