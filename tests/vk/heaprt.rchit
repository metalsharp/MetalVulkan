#version 460
#extension GL_EXT_ray_tracing : require
layout(std140, set = 0, binding = 0) uniform Hit { uint base; };  // data in the shader record
layout(location = 0) rayPayloadInEXT uint p;
void main()
{
    p = base + uint(gl_InstanceCustomIndexEXT);
}
