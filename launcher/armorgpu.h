// [UIT 0583] The armor viewer on the graphics card (Vulkan, through SDL's GPU interface): the picture of render3 with smooth edges
// at every moment, in a millisecond or two at any size. Used by the viewer's own thread. Where there is no such card, or anything
// fails, the viewer goes on with render3.
#pragma once
#include "armor3d.h"

namespace ut {

struct ArmorGpu {
    bool open();                                       // false: not here
    bool ok() const { return dev != nullptr; }
    // as render3; false: nothing drawn, and the card is given up
    bool render(const Model3 *const *m, int n, const View3 &v, int w, int h, unsigned char *rgba);
    void forget(const Model3 *m);                      // before a model goes or is loaded anew
    void close();
    char why[120] = "";                               // it is not used: what SDL said
    ~ArmorGpu() { close(); }
private:
    struct Part { Uint32 first = 0, count = 0; Sint32 base = 0; int mat = 0; };
    struct Held { const Model3 *m = nullptr; unsigned moved = 0; Uint32 nv = 0; SDL_GPUTransferBuffer *vt = nullptr; SDL_GPUBuffer *vb = nullptr, *ib = nullptr; mini::vector<Part> part; mini::vector<SDL_GPUTexture *> color, plain; };
    SDL_GPUDevice *dev = nullptr;
    SDL_GPUGraphicsPipeline *pipe = nullptr;
    SDL_GPUSampler *samp[9] = {};
    SDL_GPUTexture *none[3] = {};                      // white, black, and a flat bump
    SDL_GPUTexture *many = nullptr, *one = nullptr, *depth = nullptr;
    SDL_GPUTransferBuffer *back = nullptr;
    SDL_GPUTextureFormat depth_fmt = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUSampleCount samples = SDL_GPU_SAMPLECOUNT_1;
    int cw = 0, ch = 0;
    mini::vector<Held *> held;
    bool target(int w, int h);
    Held *hold(const Model3 *m);
    SDL_GPUTexture *upload(const unsigned char *px, const size_t *off, int w, int h, int levels, bool color);
    SDL_GPUTexture *tex(Held *k, int i, bool color);
    SDL_GPUBuffer *buffer(const void *p, size_t n, SDL_GPUBufferUsageFlags use);
    bool follow(SDL_GPUCommandBuffer *cb, Held *k);    // the vertices as they are now
    void drop(Held *k);
    void drop_target();
};

}  // namespace ut
