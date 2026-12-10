#version 460
#extension GL_EXT_ray_tracing : require
struct Payload { uint who; uint value; uint anyhit; uint extra; uint kind; float t; };
layout(location = 0) rayPayloadInEXT Payload p;
layout(shaderRecordEXT, std430) buffer Record { uint v; } record;
void main()
{
    p.who = 1u;
    p.value = record.v;
    p.extra = uint(gl_InstanceCustomIndexEXT) * 16u + uint(gl_PrimitiveID);
    p.kind = gl_HitKindEXT;
    p.t = gl_HitTEXT;
}
