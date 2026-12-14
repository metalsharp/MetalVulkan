#version 460
// A different color for each sample.
layout(location = 0) out vec4 color;
void main() { color = vec4(gl_SampleID == 1 ? 1.0 : 0.0, gl_SampleID == 2 ? 0.5 : 0.1, 0.25 * gl_SampleID, 1.0); }
