#version 450
layout(location = 0) flat in vec4 ia;
layout(location = 1) flat in vec4 ib;
layout(location = 2) flat in vec4 in_;
layout(location = 0) out vec4 oa;
layout(location = 1) out vec4 ob;
layout(location = 2) out vec4 on;
void main() { oa = ia; ob = ib; on = in_; }
