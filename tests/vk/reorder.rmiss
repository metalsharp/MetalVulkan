#version 460
#extension GL_EXT_ray_tracing : require
struct Payload { uint who; uint value; uint anyhit; uint extra; uint kind; float t; };
layout(location = 0) rayPayloadInEXT Payload p;
layout(shaderRecordEXT, std430) buffer Record { uint v; } record;
void main()
{
    p.who = 2u;
    p.value = record.v;
    p.extra = gl_IncomingRayFlagsEXT;
    p.kind = floatBitsToUint(gl_WorldRayOriginEXT.y);
    p.t = gl_RayTmaxEXT;
}
