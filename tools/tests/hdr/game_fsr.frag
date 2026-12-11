#version 450
// [UIT 0492] A stand-in shaped like the game's translated FSR 1 pass (not the game's code): FSR's two reciprocal
// constants as bit tricks fed by 0..1 clamps (which must stay), its texture fp_t_tcb_8, and per-channel output clamps
// (which HDR turns into max(x, 0)). tools/tests/test_hdr_spv.py.
layout(location = 0) in vec4 in_attr0;
layout(location = 0) out vec4 out_attr0;
layout(set = 0, binding = 0) uniform sampler2D fp_t_tcb_8;
float rcp_approx(float x) { return uintBitsToFloat(0x7ef07ebbu - floatBitsToUint(x)); }
float rsq_approx(float x) { return uintBitsToFloat(0x7ef19fffu - (floatBitsToUint(x) >> 1)); }
void main() {
    vec3 c = texture(fp_t_tcb_8, in_attr0.xy).rgb;
    float wgt = rcp_approx(clamp(c.g, 0.0, 1.0) + 0.5) * rsq_approx(clamp(c.r * 2.0, 0.0, 1.0) + 0.25);
    c *= wgt;
    out_attr0.x = clamp(c.r, 0.0, 1.0);
    out_attr0.y = clamp(c.g, 0.0, 1.0);
    out_attr0.z = clamp(c.b, 0.0, 1.0);
    out_attr0.w = 1.0;
}
