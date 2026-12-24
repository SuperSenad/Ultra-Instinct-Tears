#version 450
// [UIT 0583] the light of the armor viewer: the same numbers as draw_rows in launcher/armor3d.cpp; change both
layout(location = 0) in vec3 n;
layout(location = 1) in vec4 t;
layout(location = 2) in vec2 uv;
layout(set = 2, binding = 0) uniform sampler2D albedo;
layout(set = 2, binding = 1) uniform sampler2D bump;
layout(set = 2, binding = 2) uniform sampler2D gloss;
layout(set = 2, binding = 3) uniform sampler2D shade;
layout(set = 3, binding = 0) uniform U { vec4 r0, r1, r2, how; };   // how: has a bump map, is skin, is cut out, how bright its color is
layout(location = 0) out vec4 o;
void main() {
    vec4 al = texture(albedo, uv);
    if (how.z > 0.5 && al.a < 0.5) discard;
    al.rgb *= how.w;
    vec3 N = normalize(n);
    if (how.x > 0.5) {
        vec2 q = texture(bump, uv).xy * 2.0 - 1.0039;
        float nz = sqrt(max(1.0 - dot(q, q), 0.0));
        N = t.xyz * q.x + cross(n, t.xyz) * (t.w < 0.0 ? -1.0 : 1.0) * q.y + N * nz;
    }
    vec3 c = normalize(vec3(dot(r0.xyz, N), dot(r1.xyz, N), dot(r2.xyz, N)));
    if (c.z < 0.0 && !gl_FrontFacing) c = -c;                            // the inside of cloth
    float ao = 0.5 + 0.5 * texture(shade, uv).x, sp = how.y > 0.5 ? 0.0 : texture(gloss, uv).x;
    const vec3 L = vec3(-0.42, 0.62, 0.66);
    float lit = smoothstep(-0.06, 0.22, dot(c, L)) * ao, up = 0.5 + 0.5 * c.y;
    float rim = 1.0 - max(c.z, 0.0);
    rim = rim * rim * rim * (0.25 + 0.75 * lit) * 0.32;
    float hd = max(dot(c, normalize(L + vec3(0, 0, 1))), 0.0), gl = sp * smoothstep(0.93, 0.995, hd) * lit * 0.16;
    const vec3 key = vec3(1.52, 1.46, 1.34), sky = vec3(0.80, 0.86, 0.97), ground = vec3(0.52, 0.49, 0.48);
    vec3 v = al.rgb * (mix(ground, sky, up) * ao + key * lit) + (al.rgb * 0.6 + 0.05) * rim + gl * (0.35 + 0.65 * al.rgb) * key;
    v = clamp(v, 0.0, 1.0);
    o = vec4(mix(1.055 * pow(v, vec3(1.0 / 2.4)) - 0.055, v * 12.92, lessThanEqual(v, vec3(0.0031308))), 1.0);
}
