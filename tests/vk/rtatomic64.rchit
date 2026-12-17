#version 460
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_EXT_shader_atomic_int64 : require
layout(std430, set = 0, binding = 1) buffer Counters { uint64_t counters[4]; uint inserted; uint wrong; };
layout(std430, set = 0, binding = 2) buffer Seen { uint seen[]; };
struct Inner { uint index[2]; vec3 weight[2]; uint count; };
struct Payload { vec3 origin; Inner inner; };
layout(location = 0) rayPayloadInEXT Payload p;
void main()
{
    atomicAdd(seen[1u * 16384u + uint(atomicAdd(counters[1], 0x100000001ul))], 1u);
    p.inner = Inner(uint[2](p.inner.index[1], p.inner.index[0]), vec3[2](p.inner.weight[1], p.inner.weight[0] + 100.0), p.inner.count + 1u);
}
