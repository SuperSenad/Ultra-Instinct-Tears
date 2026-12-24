// [UIT 0583] see armorgpu.h. The picture is drawn into a texture of its own and read back, so it does not matter what the launcher
// itself draws with (Direct3D, OpenGL or the processor).
#include "armorgpu.h"
#include "armor_spv.h"
#include <string.h>

namespace ut {

bool ArmorGpu::open() {
    if (dev) return true;
    dev = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, false, "vulkan");
    if (!dev) { SDL_strlcpy(why, SDL_GetError(), sizeof why); return false; }
    auto shader = [&](const uint32_t *p, size_t n, SDL_GPUShaderStage st, int samplers) {
        SDL_GPUShaderCreateInfo i = {};
        i.code = (const Uint8 *)p, i.code_size = n, i.entrypoint = "main", i.format = SDL_GPU_SHADERFORMAT_SPIRV, i.stage = st;
        i.num_samplers = samplers, i.num_uniform_buffers = 1;
        return SDL_CreateGPUShader(dev, &i);
    };
    SDL_GPUShader *vs = shader(kArmorVert, sizeof kArmorVert, SDL_GPU_SHADERSTAGE_VERTEX, 0), *fs = shader(kArmorFrag, sizeof kArmorFrag, SDL_GPU_SHADERSTAGE_FRAGMENT, 4);
    for (SDL_GPUTextureFormat f : {SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTUREFORMAT_D24_UNORM})
        if (depth_fmt == SDL_GPU_TEXTUREFORMAT_INVALID && SDL_GPUTextureSupportsFormat(dev, f, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) depth_fmt = f;
    for (SDL_GPUSampleCount s : {SDL_GPU_SAMPLECOUNT_4, SDL_GPU_SAMPLECOUNT_8})
        if (SDL_GPUTextureSupportsSampleCount(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, s) && SDL_GPUTextureSupportsSampleCount(dev, depth_fmt, s)) samples = s;
    SDL_GPUVertexBufferDescription vb = {};
    vb.pitch = sizeof(Vert3), vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    SDL_GPUVertexAttribute at[4] = {{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0}, {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 12},
                                    {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 24}, {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 40}};
    static_assert(sizeof(Vert3) == 48, "the layout above");
    SDL_GPUColorTargetDescription ct = {};
    ct.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUGraphicsPipelineCreateInfo p = {};
    p.vertex_shader = vs, p.fragment_shader = fs;
    p.vertex_input_state.vertex_buffer_descriptions = &vb, p.vertex_input_state.num_vertex_buffers = 1;
    p.vertex_input_state.vertex_attributes = at, p.vertex_input_state.num_vertex_attributes = 4;
    p.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    p.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL, p.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    p.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE, p.rasterizer_state.enable_depth_clip = true;
    p.multisample_state.sample_count = samples;
    p.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS, p.depth_stencil_state.enable_depth_test = p.depth_stencil_state.enable_depth_write = true;
    p.target_info.color_target_descriptions = &ct, p.target_info.num_color_targets = 1;
    p.target_info.depth_stencil_format = depth_fmt, p.target_info.has_depth_stencil_target = true;
    if (vs && fs && depth_fmt != SDL_GPU_TEXTUREFORMAT_INVALID) pipe = SDL_CreateGPUGraphicsPipeline(dev, &p);
    if (vs) SDL_ReleaseGPUShader(dev, vs);
    if (fs) SDL_ReleaseGPUShader(dev, fs);
    bool good = pipe != nullptr;
    static const SDL_GPUSamplerAddressMode wrap[3] = {SDL_GPU_SAMPLERADDRESSMODE_REPEAT, SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE};
    for (int i = 0; i < 9 && good; i++) {
        SDL_GPUSamplerCreateInfo s = {};
        s.min_filter = s.mag_filter = SDL_GPU_FILTER_LINEAR, s.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
        s.address_mode_u = wrap[i % 3], s.address_mode_v = wrap[i / 3], s.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        s.max_anisotropy = 8, s.enable_anisotropy = true, s.max_lod = 14;
        good = (samp[i] = SDL_CreateGPUSampler(dev, &s)) != nullptr;
    }
    static const unsigned char px[3][4] = {{255, 255, 255, 255}, {0, 0, 0, 255}, {128, 128, 255, 255}};
    size_t zero = 0;
    for (int i = 0; i < 3 && good; i++) good = (none[i] = upload(px[i], &zero, 1, 1, 1, false)) != nullptr;
    if (!good) { SDL_Log("save editor: the graphics card is not used for the armor viewer: %s", SDL_GetError()); SDL_strlcpy(why, SDL_GetError(), sizeof why); close(); }
    return good;
}

SDL_GPUBuffer *ArmorGpu::buffer(const void *p, size_t n, SDL_GPUBufferUsageFlags use) {
    SDL_GPUBufferCreateInfo b = {};
    b.usage = use, b.size = (Uint32)n;
    SDL_GPUTransferBufferCreateInfo ti = {};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, ti.size = (Uint32)n;
    SDL_GPUBuffer *o = SDL_CreateGPUBuffer(dev, &b);
    SDL_GPUTransferBuffer *t = SDL_CreateGPUTransferBuffer(dev, &ti);
    void *d = o && t ? SDL_MapGPUTransferBuffer(dev, t, false) : nullptr;
    SDL_GPUCommandBuffer *c = d ? SDL_AcquireGPUCommandBuffer(dev) : nullptr;
    if (d) memcpy(d, p, n), SDL_UnmapGPUTransferBuffer(dev, t);
    bool good = false;
    if (c) {
        SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(c);
        SDL_GPUTransferBufferLocation s = {t, 0};
        SDL_GPUBufferRegion r = {o, 0, (Uint32)n};
        SDL_UploadToGPUBuffer(cp, &s, &r, false);
        SDL_EndGPUCopyPass(cp);
        good = SDL_SubmitGPUCommandBuffer(c);
    }
    if (t) SDL_ReleaseGPUTransferBuffer(dev, t);
    if (!good && o) SDL_ReleaseGPUBuffer(dev, o), o = nullptr;
    return o;
}

SDL_GPUTexture *ArmorGpu::upload(const unsigned char *px, const size_t *off, int w, int h, int levels, bool color) {
    SDL_GPUTextureCreateInfo i = {};
    i.type = SDL_GPU_TEXTURETYPE_2D, i.format = color ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    i.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER, i.width = w, i.height = h, i.layer_count_or_depth = 1, i.num_levels = levels, i.sample_count = SDL_GPU_SAMPLECOUNT_1;
    size_t n = off[levels - 1] + (size_t)mini::max(w >> (levels - 1), 1) * mini::max(h >> (levels - 1), 1) * 4;
    SDL_GPUTransferBufferCreateInfo ti = {};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, ti.size = (Uint32)n;
    SDL_GPUTexture *o = SDL_CreateGPUTexture(dev, &i);
    SDL_GPUTransferBuffer *t = SDL_CreateGPUTransferBuffer(dev, &ti);
    void *d = o && t ? SDL_MapGPUTransferBuffer(dev, t, false) : nullptr;
    SDL_GPUCommandBuffer *c = d ? SDL_AcquireGPUCommandBuffer(dev) : nullptr;
    if (d) memcpy(d, px, n), SDL_UnmapGPUTransferBuffer(dev, t);
    bool good = false;
    if (c) {
        SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(c);
        for (int l = 0; l < levels; l++) {
            SDL_GPUTextureTransferInfo s = {};
            s.transfer_buffer = t, s.offset = (Uint32)off[l];
            SDL_GPUTextureRegion r = {};
            r.texture = o, r.mip_level = l, r.w = mini::max(w >> l, 1), r.h = mini::max(h >> l, 1), r.d = 1;
            SDL_UploadToGPUTexture(cp, &s, &r, false);
        }
        SDL_EndGPUCopyPass(cp);
        good = SDL_SubmitGPUCommandBuffer(c);
    }
    if (t) SDL_ReleaseGPUTransferBuffer(dev, t);
    if (!good && o) SDL_ReleaseGPUTexture(dev, o), o = nullptr;
    return o;
}

ArmorGpu::Held *ArmorGpu::hold(const Model3 *m) {
    for (Held *k : held) if (k->m == m) return k;
    mini::vector<Vert3> v;
    mini::vector<uint32_t> ix;
    size_t nv = 0, ni = 0;
    for (const Mesh3 &g : m->mesh) nv += g.v.size(), ni += g.i.size();
    if (!nv || !ni) return nullptr;
    v.reserve(nv), ix.reserve(ni);
    void *mem = SDL_malloc(sizeof(Held));
    if (!mem) return nullptr;
    Held *k = new (mini_place{}, mem) Held;
    for (const Mesh3 &g : m->mesh) {
        Part p;
        p.first = (Uint32)ix.size(), p.count = (Uint32)g.i.size(), p.base = (Sint32)v.size(), p.mat = g.mat;
        for (const Vert3 &x : g.v) v.push_back(x);
        for (uint32_t x : g.i) ix.push_back(x);
        if (p.count) k->part.push_back(p);
    }
    k->m = m, k->moved = m->moved, k->nv = (Uint32)v.size();
    k->vb = buffer(&v[0], v.size() * sizeof(Vert3), SDL_GPU_BUFFERUSAGE_VERTEX), k->ib = buffer(&ix[0], ix.size() * 4, SDL_GPU_BUFFERUSAGE_INDEX);
    held.push_back(k);
    if (!k->vb || !k->ib) { forget(m); return nullptr; }
    return k;
}
SDL_GPUTexture *ArmorGpu::tex(Held *k, int i, bool color) {   // (a dye adds textures to a model that is already here)
    if (i < 0 || i >= (int)k->m->tex.size() || !k->m->tex[i].px) return nullptr;
    mini::vector<SDL_GPUTexture *> &v = color ? k->color : k->plain;
    while ((int)v.size() <= i) v.push_back(nullptr);
    const Tex3 &t = k->m->tex[i];
    if (!v[i]) v[i] = upload(t.px, t.off, t.w, t.h, t.levels, color);
    return v[i];
}
bool ArmorGpu::follow(SDL_GPUCommandBuffer *cb, Held *k) {
    if (k->moved == k->m->moved) return true;
    Uint32 n = k->nv * (Uint32)sizeof(Vert3);
    if (!k->vt) {
        SDL_GPUTransferBufferCreateInfo ti = {};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, ti.size = n;
        k->vt = SDL_CreateGPUTransferBuffer(dev, &ti);
    }
    unsigned char *d = k->vt ? (unsigned char *)SDL_MapGPUTransferBuffer(dev, k->vt, true) : nullptr;
    if (!d) return false;
    size_t at = 0;
    for (const Mesh3 &g : k->m->mesh) if (!g.v.empty()) { memcpy(d + at, &g.v[0], g.v.size() * sizeof(Vert3)); at += g.v.size() * sizeof(Vert3); }
    SDL_UnmapGPUTransferBuffer(dev, k->vt);
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    SDL_GPUTransferBufferLocation s = {k->vt, 0};
    SDL_GPUBufferRegion r = {k->vb, 0, n};
    SDL_UploadToGPUBuffer(cp, &s, &r, true);
    SDL_EndGPUCopyPass(cp);
    k->moved = k->m->moved;
    return true;
}
void ArmorGpu::drop(Held *k) {
    if (k->vb) SDL_ReleaseGPUBuffer(dev, k->vb);
    if (k->ib) SDL_ReleaseGPUBuffer(dev, k->ib);
    if (k->vt) SDL_ReleaseGPUTransferBuffer(dev, k->vt);
    for (SDL_GPUTexture *t : k->color) if (t) SDL_ReleaseGPUTexture(dev, t);
    for (SDL_GPUTexture *t : k->plain) if (t) SDL_ReleaseGPUTexture(dev, t);
    k->~Held();
    SDL_free(k);
}
void ArmorGpu::forget(const Model3 *m) {
    for (size_t i = 0; i < held.size(); i++) if (held[i]->m == m) { drop(held[i]); held.erase(held.begin() + i); return; }
}
void ArmorGpu::drop_target() {
    for (SDL_GPUTexture **t : {&many, &one, &depth}) if (*t) SDL_ReleaseGPUTexture(dev, *t), *t = nullptr;
    if (back) SDL_ReleaseGPUTransferBuffer(dev, back), back = nullptr;
    cw = ch = 0;
}
void ArmorGpu::close() {
    if (!dev) return;
    SDL_WaitForGPUIdle(dev);
    for (Held *k : held) drop(k);
    held.clear();
    drop_target();
    for (auto &t : none) if (t) SDL_ReleaseGPUTexture(dev, t), t = nullptr;
    for (auto &s : samp) if (s) SDL_ReleaseGPUSampler(dev, s), s = nullptr;
    if (pipe) SDL_ReleaseGPUGraphicsPipeline(dev, pipe), pipe = nullptr;
    SDL_DestroyGPUDevice(dev);
    dev = nullptr;
}

bool ArmorGpu::target(int w, int h) {
    if (cw == w && ch == h) return true;
    drop_target();
    SDL_GPUTextureCreateInfo i = {};
    i.type = SDL_GPU_TEXTURETYPE_2D, i.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, i.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    i.width = w, i.height = h, i.layer_count_or_depth = 1, i.num_levels = 1, i.sample_count = SDL_GPU_SAMPLECOUNT_1;
    one = SDL_CreateGPUTexture(dev, &i);
    i.sample_count = samples;
    if (samples != SDL_GPU_SAMPLECOUNT_1) many = SDL_CreateGPUTexture(dev, &i);
    i.format = depth_fmt, i.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    depth = SDL_CreateGPUTexture(dev, &i);
    SDL_GPUTransferBufferCreateInfo ti = {};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, ti.size = (Uint32)w * h * 4;
    back = SDL_CreateGPUTransferBuffer(dev, &ti);
    if (!one || !depth || !back || (samples != SDL_GPU_SAMPLECOUNT_1 && !many)) { drop_target(); return false; }
    cw = w, ch = h;
    return true;
}

bool ArmorGpu::render(const Model3 *const *m, int n, const View3 &v, int w, int h, unsigned char *rgba) {
    if (!dev) return false;
    auto give_up = [&] { SDL_Log("save editor: the armor viewer goes on without the graphics card: %s", SDL_GetError()); SDL_strlcpy(why, SDL_GetError(), sizeof why); close(); return false; };
    Cam3 c;
    if (!camera3(m, n, v, w, h, &c)) { memset(rgba, 0, (size_t)w * h * 4); return true; }
    if (!target(w, h)) return give_up();
    Held *k[16];
    for (int i = 0; i < n && i < 16; i++) {
        k[i] = m[i] && !m[i]->mesh.empty() ? hold(m[i]) : nullptr;
        if (!k[i]) continue;
        for (const Mat3 &x : m[i]->mat) if (!x.hidden) tex(k[i], x.ta, true), tex(k[i], x.tn, false), tex(k[i], x.ts, false), tex(k[i], x.to, false);   // before the pass
    }
    SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(dev);
    if (!cb) return give_up();
    for (int i = 0; i < n && i < 16; i++) if (k[i] && !follow(cb, k[i])) { SDL_CancelGPUCommandBuffer(cb); return give_up(); }
    struct { float r[3][4], mid[4], proj[4]; } vu = {};
    struct { float r[3][4], how[4]; } fu = {};
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) vu.r[i][j] = fu.r[i][j] = c.R[i * 3 + j];
    for (int i = 0; i < 3; i++) vu.mid[i] = c.mid[i];
    vu.proj[0] = 2 * c.fit / w, vu.proj[1] = 2 * c.fit / h, vu.proj[2] = c.dist, vu.proj[3] = c.rad * 0.05f;
    SDL_GPUColorTargetInfo ct = {};
    ct.texture = many ? many : one, ct.load_op = SDL_GPU_LOADOP_CLEAR, ct.store_op = many ? SDL_GPU_STOREOP_RESOLVE : SDL_GPU_STOREOP_STORE, ct.resolve_texture = many ? one : nullptr;
    SDL_GPUDepthStencilTargetInfo dt = {};
    dt.texture = depth, dt.clear_depth = 1, dt.load_op = SDL_GPU_LOADOP_CLEAR, dt.store_op = SDL_GPU_STOREOP_DONT_CARE, dt.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE, dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cb, &ct, 1, &dt);
    if (!rp) { SDL_CancelGPUCommandBuffer(cb); return give_up(); }
    SDL_BindGPUGraphicsPipeline(rp, pipe);
    SDL_PushGPUVertexUniformData(cb, 0, &vu, sizeof vu);
    for (int i = 0; i < n && i < 16; i++) {
        if (!k[i]) continue;
        SDL_GPUBufferBinding vb = {k[i]->vb, 0}, ib = {k[i]->ib, 0};
        SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
        SDL_BindGPUIndexBuffer(rp, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        for (const Part &p : k[i]->part) {
            const Mat3 &x = m[i]->mat[p.mat];
            if (x.hidden) continue;
            SDL_GPUTexture *a = tex(k[i], x.ta, true), *b = tex(k[i], x.tn, false), *s = tex(k[i], x.ts, false), *o = tex(k[i], x.to, false);
            SDL_GPUSampler *sm = samp[mini::min<int>(x.wrap[0], 2) + 3 * mini::min<int>(x.wrap[1], 2)];
            SDL_GPUTextureSamplerBinding t[4] = {{a ? a : none[0], sm}, {b ? b : none[2], sm}, {s ? s : none[1], sm}, {o ? o : none[0], sm}};
            SDL_BindGPUFragmentSamplers(rp, 0, t, 4);
            fu.how[0] = b ? 1.0f : 0.0f, fu.how[1] = x.skin ? 1.0f : 0.0f, fu.how[2] = a && m[i]->tex[x.ta].cutout ? 1.0f : 0.0f, fu.how[3] = x.tint;
            SDL_PushGPUFragmentUniformData(cb, 0, &fu, sizeof fu);
            SDL_DrawGPUIndexedPrimitives(rp, p.count, 1, p.first, p.base, 0);
        }
    }
    SDL_EndGPURenderPass(rp);
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    SDL_GPUTextureRegion r = {};
    r.texture = one, r.w = w, r.h = h, r.d = 1;
    SDL_GPUTextureTransferInfo ti = {};
    ti.transfer_buffer = back;
    SDL_DownloadFromGPUTexture(cp, &r, &ti);
    SDL_EndGPUCopyPass(cp);
    SDL_GPUFence *f = SDL_SubmitGPUCommandBufferAndAcquireFence(cb);
    if (!f) return give_up();
    bool good = SDL_WaitForGPUFences(dev, true, &f, 1);
    SDL_ReleaseGPUFence(dev, f);
    const unsigned char *p = good ? (const unsigned char *)SDL_MapGPUTransferBuffer(dev, back, false) : nullptr;
    if (!p) return give_up();
    memcpy(rgba, p, (size_t)w * h * 4);
    SDL_UnmapGPUTransferBuffer(dev, back);
    for (size_t i = 0, e = (size_t)w * h; i < e; i++) {   // the edges are mixed with nothing: their full color back
        unsigned char *q = rgba + i * 4;
        unsigned x = q[3];
        if (x && x < 255) for (int j = 0; j < 3; j++) q[j] = (unsigned char)mini::min(q[j] * 255u / x, 255u);
    }
    return true;
}

}  // namespace ut
