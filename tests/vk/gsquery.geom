#version 460
#extension GL_EXT_ray_query : require
// Each primitive traces a ray and stores what it hit, plus 1000, into a buffer and an image.
layout(triangles) in;
layout(points, max_vertices = 1) out;
layout(set = 0, binding = 0) uniform accelerationStructureEXT scene;
layout(set = 0, binding = 1, r32ui) uniform writeonly uimage2D image;
layout(set = 0, binding = 2, std430) writeonly buffer Results { uint results[]; };
void main()
{
    ivec2 at = ivec2(gl_PrimitiveIDIn % 256, gl_PrimitiveIDIn / 256);
    // The scene is one triangle over x + y < 256.
    rayQueryEXT query;
    rayQueryInitializeEXT(query, scene, gl_RayFlagsNoOpaqueEXT, 0xff, vec3(vec2(at) + 0.25, 1.0), 0.0, vec3(0.0, 0.0, -1.0), 2.0);
    uint hits = 0;
    while (rayQueryProceedEXT(query))
        if (rayQueryGetIntersectionTypeEXT(query, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            rayQueryConfirmIntersectionEXT(query);
            hits++;
        }
    imageStore(image, at, uvec4(1000 + hits));
    results[gl_PrimitiveIDIn] = 1000 + hits;
    gl_Position = vec4(0.0);
    gl_PointSize = 1.0;
}
