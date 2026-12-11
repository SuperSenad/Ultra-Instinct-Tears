#version 450
// [UIT 0492] Any other shader with the same names (not the tonemap: only two of its constants): left unchanged.
layout(location = 0) in vec4 in_attr0;
layout(location = 0) out vec4 out_attr0;
layout(set = 0, binding = 0, std140) uniform support_buffer_t { vec4 data[87]; } support_buffer;
layout(set = 0, binding = 1, std140) uniform fp_c1_t { vec4 _m0[4096]; } fp_c1;
layout(set = 0, binding = 2, std140) uniform fp_c3_t { vec4 _m0[4096]; } fp_c3;
layout(set = 0, binding = 3) uniform sampler2D fp_t_tcb_8;
layout(set = 0, binding = 4) uniform sampler2D fp_t_tcb_A;
void main() {
    vec3 x = texture(fp_t_tcb_8, in_attr0.xy).rgb + texture(fp_t_tcb_A, in_attr0.xy).rgb * fp_c1._m0[0].x;
    out_attr0 = vec4(x * 0.2989 * fp_c3._m0[1].y + support_buffer.data[0].x, 1.0);
    out_attr0.x = clamp(out_attr0.x, 0.0, 1.0);
}
