#version 450
// needed.c gives each pipeline a value of its own. Long enough that Metal takes a while over it.
layout(constant_id = 0) const uint seed = 1u;
layout(location = 0) out uint o;
layout(push_constant) uniform P { float t; };
float noise(vec3 p)
{
    float r = 0.0;
    for (int i = 0; i < 6; i++)
    {
        p = fract(p * vec3(0.1031, 0.1030, 0.0973)) + dot(p, p.yzx + 33.33);
        r += sin(p.x * float(i + 1)) * cos(p.y) + sqrt(abs(p.z)) * exp2(-abs(p.x)) + atan(p.y, p.z + 2.0);
        if (r > 1000.0) { p = cross(p, vec3(r, 1.0, t)); r = log2(abs(r) + 1.0); }
        else { p += pow(abs(p), vec3(1.7 + t)); }
    }
    return r;
}
void main()
{
    vec3 p = vec3(gl_FragCoord.xy, float(seed & 0xffffu)) * 0.01;
    float a = noise(p) + noise(p.yzx * 2.0) * noise(p.zxy * 3.0) + noise(p * p) - noise(p + t);
    a += noise(p * a) * noise(p - a) + noise(normalize(p + 0.1) * a);
    // Always the seed: t is never this large, and the compiler can't know it.
    o = t > 1e9 ? floatBitsToUint(a) : seed;
}
