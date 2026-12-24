#version 450
// [UIT 0583] the armor viewer: see launcher/armor3d.cpp (render3), which draws the same picture on the processor
layout(location = 0) in vec3 p;
layout(location = 1) in vec3 n;
layout(location = 2) in vec4 t;
layout(location = 3) in vec2 uv;
layout(set = 1, binding = 0) uniform U { vec4 r0, r1, r2, mid, proj; };   // the three rows of the turn; proj: x and y scale, distance, near
layout(location = 0) out vec3 on;
layout(location = 1) out vec4 ot;
layout(location = 2) out vec2 ouv;
void main() {
    vec3 q = p - mid.xyz;
    float z = proj.z - dot(r2.xyz, q);
    gl_Position = vec4(dot(r0.xyz, q) * proj.x, dot(r1.xyz, q) * proj.y, z - proj.w, z);
    on = n, ot = t, ouv = uv;
}
