#version 450
// [UIT 0492] A stand-in shaped like the game's translated tonemap (not the game's code): the translator's resource names
// and dense bindings, and the four constants the recognition looks for. tools/tests/test_hdr_spv.py.
layout(location = 0) in vec4 in_attr0;
layout(location = 0) out vec4 out_attr0;
layout(set = 0, binding = 0, std140) uniform support_buffer_t { vec4 data[87]; } support_buffer;
layout(set = 0, binding = 1, std140) uniform fp_c1_t { vec4 _m0[4096]; } fp_c1;
layout(set = 0, binding = 2, std140) uniform fp_c3_t { vec4 _m0[4096]; } fp_c3;
layout(set = 0, binding = 3) uniform sampler2D fp_t_tcb_8;
layout(set = 0, binding = 4) uniform sampler2D fp_t_tcb_A;
void main() {
    vec3 x = min(texture(fp_t_tcb_8, in_attr0.xy).rgb, vec3(10000.0)) + texture(fp_t_tcb_A, in_attr0.xy).rgb;
    float l = dot(x, vec3(0.2989, 0.5866, 0.1145));
    vec3 c = vec3(1.0) - exp2(x * -1.44269502);
    float d = c.r * 0.6666667 + (c.g + c.b) * fp_c1._m0[0].z - 1.0;
    c = mix(vec3(l), c, fp_c3._m0[0].x + d * support_buffer.data[0].x);
    out_attr0.x = clamp(c.r, 0.0, 1.0);
    out_attr0.y = clamp(c.g, 0.0, 1.0);
    out_attr0.z = clamp(c.b, 0.0, 1.0);
    out_attr0.w = 1.0;
}
