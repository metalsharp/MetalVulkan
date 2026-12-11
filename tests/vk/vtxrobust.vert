#version 450
// Location 0 comes from a vertex buffer; locations 1 and 2 have no attribute in the pipeline, which
// VK_EXT_vertex_attribute_robustness lets the shader read, as (0, 0, 0, 0) or (0, 0, 0, 1).
layout(location = 0) in vec2 pos;
layout(location = 1) in vec4 missingFloat;
layout(location = 2) in uvec4 missingUint;
layout(location = 0) out vec4 color;
void main()
{
    gl_Position = vec4(pos, 0.0, 1.0);
    color = vec4(missingFloat.xyz, missingFloat.w) + vec4(missingUint.xyz, 0.0) * 0.25 + vec4(0.0, 0.0, 0.0, missingUint.w == 0u || missingUint.w == 1u ? 0.0 : 0.5);
}
