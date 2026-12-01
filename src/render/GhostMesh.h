#pragma once

#include <cstddef>
#include <cstdint>

namespace tsukuyomi::ghostmesh {
bool resolve();
void drawFrame(void* lrp, void* ctx);
void releaseOnRenderThread();
void shutdown();
void report();

bool ready();
bool borrow(void* lrp, void* ctx, void*& tess, void*& bt);
const void* cacheAir();
void beginBlocks(void* tess);
void endBlocks(void* tess);
void tessellate(void* bt, void* tess, const void* block, const std::int32_t pos[3]);
std::size_t vertexCount(const void* tess);
}
