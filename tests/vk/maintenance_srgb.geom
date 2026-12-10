#version 450
/* Passes each triangle through, so the vertex stage runs in MoltenVK's mesh pipeline, which fetches attributes itself. */
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) flat in vec4 ia[];
layout(location = 1) flat in vec4 ib[];
layout(location = 2) flat in vec4 in_[];
layout(location = 0) flat out vec4 oa;
layout(location = 1) flat out vec4 ob;
layout(location = 2) flat out vec4 on;
void main()
{
    for (int i = 0; i < 3; i++)
    {
        gl_Position = gl_in[i].gl_Position;
        oa = ia[i];
        ob = ib[i];
        on = in_[i];
        EmitVertex();
    }
    EndPrimitive();
}
