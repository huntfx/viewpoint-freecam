// Shared free-camera code: the settings panel drawn into a Vulkan game's frame. Header-only; 32- and 64-bit; nothing
// to link (no Vulkan SDK needed: the few Vulkan types used are declared below). Include it in a Vulkan game's camera
// only (it exports the layer's entry point), and call fc::vk::arm(game, module) from DllMain, before the game makes its
// Vulkan instance.
//
// How: the camera DLL becomes a Vulkan layer in the game's own process. arm() writes a layer manifest (JSON) naming
// this DLL to %LOCALAPPDATA%\viewpoint-freecam\vulkan\<Game>\ and adds that folder and the layer to VK_ADD_LAYER_PATH /
// VK_INSTANCE_LAYERS in the process's environment, which the Vulkan loader reads when the game makes its instance.
// Nothing is registered system-wide and nothing goes into the game's folder. The layer
//   - adds TRANSFER_DST to the usage of the game's swapchain images (if the surface allows it; PanelInFrame=1 only), and
//   - in vkQueuePresentKHR copies the painted panel (fc_overlay.h's picture) into the image being presented: a command
//     buffer on the presenting queue waits for the game's semaphores, copies, and signals one the present waits for.
// It's a copy, not a blend, so the panel is opaque here. 8-bit and 10-bit sRGB swapchains only; anything else (HDR,
// floating point) gives up, and the panel then uses its own window (fc_overlay.h).
#pragma once
#include "fc_overlay.h"
#include <stdint.h>

namespace fc {
namespace vk {

// ------------------------------------------------------------------ the bits of Vulkan used here
#define FCVK __stdcall
typedef uint64_t H;                                   // non-dispatchable handle
typedef void(FCVK* PFN_void)();
typedef PFN_void(FCVK* PFN_GIPA)(void* instance, const char* name);
typedef PFN_void(FCVK* PFN_GDPA)(void* device, const char* name);
typedef int32_t(FCVK* PFN_SetLoaderData)(void* parent, void* object);

enum : int32_t {
    OK = 0, TIMEOUT = 2, ERR_INIT = -3,
    ST_SUBMIT = 4, ST_MEM_ALLOC = 5, ST_FENCE = 8, ST_SEMAPHORE = 9, ST_BUFFER = 12, ST_POOL = 39, ST_CB_ALLOC = 40,
    ST_CB_BEGIN = 42, ST_IMG_BARRIER = 45, ST_LOADER_INSTANCE = 47, ST_LOADER_DEVICE = 48,
    LINK_INFO = 0, LOADER_DATA_CALLBACK = 1,
    LAYOUT_TRANSFER_DST = 7, LAYOUT_PRESENT = 1000001002,
};
constexpr uint32_t QUEUE_GRAPHICS = 1, QUEUE_COMPUTE = 2, QUEUE_TRANSFER = 4;
constexpr uint32_t USAGE_TRANSFER_SRC = 1, USAGE_TRANSFER_DST = 2;
constexpr uint32_t MEM_HOST_VISIBLE = 2, MEM_HOST_COHERENT = 4;
constexpr uint32_t ACCESS_TRANSFER_WRITE = 0x1000;
constexpr uint32_t STAGE_TRANSFER = 0x1000, STAGE_BOTTOM = 0x2000, STAGE_ALL = 0x10000;
constexpr uint32_t IGNORED = ~0u;

struct Base { int32_t sType; const Base* pNext; };
struct InstanceLink { InstanceLink* pNext; PFN_GIPA nextGIPA; PFN_void nextGPDPA; };
struct InstanceCreateInfoL { int32_t sType; const void* pNext; int32_t function; union { InstanceLink* link; void* p; } u; };
struct DeviceLink { DeviceLink* pNext; PFN_GIPA nextGIPA; PFN_GDPA nextGDPA; };
struct DeviceCreateInfoL { int32_t sType; const void* pNext; int32_t function; union { DeviceLink* link; PFN_SetLoaderData setData; } u; };
struct NegotiateLayer { int32_t sType; void* pNext; uint32_t version; PFN_GIPA gipa; PFN_GDPA gdpa; PFN_void gpdpa; };

struct Extent2 { uint32_t w, h; };
struct SwapchainCreateInfo {
    int32_t sType; const void* pNext; uint32_t flags; H surface; uint32_t minImageCount; int32_t format, colorSpace;
    Extent2 extent; uint32_t arrayLayers, usage; int32_t sharingMode; uint32_t nFamilies; const uint32_t* families;
    int32_t preTransform, compositeAlpha, presentMode; uint32_t clipped; H oldSwapchain;
};
struct SurfaceCaps {
    uint32_t minImages, maxImages; Extent2 cur, minExt, maxExt; uint32_t maxLayers, transforms, curTransform,
        compositeAlpha, usage;
};
struct Win32SurfaceCreateInfo { int32_t sType; const void* pNext; uint32_t flags; HINSTANCE inst; HWND hwnd; };
struct PresentInfo {
    int32_t sType; const void* pNext; uint32_t nWait; const H* wait; uint32_t nSwapchains; const H* swapchains;
    const uint32_t* imageIndices; int32_t* results;
};
struct DeviceQueueInfo2 { int32_t sType; const void* pNext; uint32_t flags, family, index; };
struct QueueFamilyProps { uint32_t flags, count, timestampBits, granularity[3]; };
struct MemType { uint32_t flags, heap; };
struct MemHeap { uint64_t size; uint32_t flags; };
struct MemProps { uint32_t nTypes; MemType types[32]; uint32_t nHeaps; MemHeap heaps[16]; };
struct PoolCreateInfo { int32_t sType; const void* pNext; uint32_t flags, family; };
struct CbAllocInfo { int32_t sType; const void* pNext; H pool; int32_t level; uint32_t count; };
struct CbBeginInfo { int32_t sType; const void* pNext; uint32_t flags; const void* inherit; };
struct FlagsCreateInfo { int32_t sType; const void* pNext; uint32_t flags; };   // fence / semaphore
struct BufferCreateInfo {
    int32_t sType; const void* pNext; uint32_t flags; uint64_t size; uint32_t usage; int32_t sharing; uint32_t nFamilies;
    const uint32_t* families;
};
struct MemReqs { uint64_t size, alignment; uint32_t typeBits; };
struct MemAllocInfo { int32_t sType; const void* pNext; uint64_t size; uint32_t type; };
struct SubRange { uint32_t aspect, baseMip, nMips, baseLayer, nLayers; };
struct ImageBarrier {
    int32_t sType; const void* pNext; uint32_t srcAccess, dstAccess; int32_t oldLayout, newLayout; uint32_t srcFamily,
        dstFamily; H image; SubRange range;
};
struct BufferImageCopy {
    uint64_t offset; uint32_t rowLength, imageHeight; uint32_t aspect, mip, baseLayer, nLayers; int32_t x, y, z;
    uint32_t w, h, d;
};
struct SubmitInfo {
    int32_t sType; const void* pNext; uint32_t nWait; const H* wait; const uint32_t* waitStages; uint32_t nCb;
    void* const* cbs; uint32_t nSignal; const H* signal;
};

// ------------------------------------------------------------------ layer state
constexpr char kLayer[] = "VK_LAYER_viewpoint_freecam_panel";
constexpr int kMaxImages = 16;

struct Inst {
    void* key = nullptr; void* inst = nullptr; PFN_GIPA gipa = nullptr;
    void(FCVK* destroy)(void*, const void*);
    void(FCVK* memProps)(void*, MemProps*);
    void(FCVK* familyProps)(void*, uint32_t*, QueueFamilyProps*);
    int32_t(FCVK* surfaceCaps)(void*, H, SurfaceCaps*);
    int32_t(FCVK* createSurface)(void*, const Win32SurfaceCreateInfo*, const void*, H*);
};
struct Dev {
    void* key = nullptr; void* dev = nullptr; void* phys = nullptr; Inst* in = nullptr; PFN_GDPA gdpa = nullptr;
    PFN_SetLoaderData setData = nullptr;
    MemProps mem;
    uint32_t nFamilies = 0, familyFlags[16];
    void(FCVK* destroy)(void*, const void*);
    void(FCVK* getQueue)(void*, uint32_t, uint32_t, void**);
    void(FCVK* getQueue2)(void*, const DeviceQueueInfo2*, void**);
    int32_t(FCVK* createSwapchain)(void*, const SwapchainCreateInfo*, const void*, H*);
    void(FCVK* destroySwapchain)(void*, H, const void*);
    int32_t(FCVK* swapchainImages)(void*, H, uint32_t*, H*);
    int32_t(FCVK* present)(void*, const PresentInfo*);
    int32_t(FCVK* submit)(void*, uint32_t, const SubmitInfo*, H);
    int32_t(FCVK* createPool)(void*, const PoolCreateInfo*, const void*, H*);
    void(FCVK* destroyPool)(void*, H, const void*);
    int32_t(FCVK* allocCbs)(void*, const CbAllocInfo*, void**);
    int32_t(FCVK* beginCb)(void*, const CbBeginInfo*);
    int32_t(FCVK* endCb)(void*);
    void(FCVK* barrier)(void*, uint32_t, uint32_t, uint32_t, uint32_t, const void*, uint32_t, const void*, uint32_t,
                        const ImageBarrier*);
    void(FCVK* copyToImage)(void*, H, H, int32_t, uint32_t, const BufferImageCopy*);
    int32_t(FCVK* createFence)(void*, const FlagsCreateInfo*, const void*, H*);
    void(FCVK* destroyFence)(void*, H, const void*);
    int32_t(FCVK* waitFences)(void*, uint32_t, const H*, uint32_t, uint64_t);
    int32_t(FCVK* resetFences)(void*, uint32_t, const H*);
    int32_t(FCVK* createSemaphore)(void*, const FlagsCreateInfo*, const void*, H*);
    void(FCVK* destroySemaphore)(void*, H, const void*);
    int32_t(FCVK* createBuffer)(void*, const BufferCreateInfo*, const void*, H*);
    void(FCVK* destroyBuffer)(void*, H, const void*);
    void(FCVK* bufferReqs)(void*, H, MemReqs*);
    int32_t(FCVK* allocMem)(void*, const MemAllocInfo*, const void*, H*);
    void(FCVK* freeMem)(void*, H, const void*);
    int32_t(FCVK* bindBuffer)(void*, H, H, uint64_t);
    int32_t(FCVK* mapMem)(void*, H, uint64_t, uint64_t, uint32_t, void**);
};
struct Slot {   // one per swapchain image
    void* cb = nullptr; H fence = 0, sem = 0, buf = 0, mem = 0; void* map = nullptr; uint64_t size = 0;
    unsigned version = 0; int w = 0, h = 0; bool used = false;
};
struct Swap {
    H sc = 0; Dev* d = nullptr; HWND hwnd = nullptr; int32_t format = 0, colorSpace = 0; Extent2 extent = {};
    const char* why = nullptr;                  // set: the panel can't be drawn into this swapchain
    uint32_t nImages = 0; H images[kMaxImages] = {};
    H pool = 0; uint32_t poolFamily = IGNORED;
    Slot slots[kMaxImages];
};

struct State {
    SRWLOCK lock = SRWLOCK_INIT;
    Inst inst[4]; Dev dev[8]; Swap* swaps[8] = {};
    struct { void* q; uint32_t family; } queues[32] = {};
    struct { H surface; HWND hwnd; } surfaces[16] = {};
    bool loggedInstance = false;
    int errors = 0;
};
inline State L;

inline void* key(void* dispatchable) { return dispatchable ? *(void**)dispatchable : nullptr; }
inline Inst* instOf(void* h) { void* k = key(h); for (auto& i : L.inst) if (k && i.key == k) return &i; return nullptr; }
inline Dev* devOf(void* h) { void* k = key(h); for (auto& d : L.dev) if (k && d.key == k) return &d; return nullptr; }
inline Swap* swapOf(H sc) { for (auto* s : L.swaps) if (s && s->sc == sc) return s; return nullptr; }
inline uint32_t familyOf(void* q) { for (auto& e : L.queues) if (e.q == q) return e.family; return IGNORED; }
inline void addQueue(void* q, uint32_t family) {
    if (!q || familyOf(q) != IGNORED) return;
    for (auto& e : L.queues) if (!e.q) { e.q = q; e.family = family; return; }
}

inline const Base* findChain(const void* ci, int32_t sType, int32_t function) {
    for (const Base* b = ((const Base*)ci)->pNext; b; b = b->pNext)
        if (b->sType == sType && ((const InstanceCreateInfoL*)b)->function == function) return b;
    return nullptr;
}

inline bool formatOk(int32_t f) { return f == 44 || f == 50 || f == 37 || f == 43 || f == 58 || f == 64; }

// GDI's BGRX (as a 32-bit value 0x00RRGGBB) into the swapchain's format, opaque.
inline void convert(const unsigned* s, unsigned* d, size_t n, int32_t f) {
    auto e = [](unsigned c) { return (c << 2) | (c >> 6); };   // 8 -> 10 bits
    for (size_t i = 0; i < n; i++) {
        unsigned v = s[i], r = (v >> 16) & 255, g = (v >> 8) & 255, b = v & 255;
        switch (f) {
        case 44: case 50: d[i] = 0xFF000000u | (r << 16) | (g << 8) | b; break;    // B8G8R8A8 UNORM / SRGB
        case 37: case 43: d[i] = 0xFF000000u | (b << 16) | (g << 8) | r; break;    // R8G8B8A8 UNORM / SRGB
        case 58: d[i] = (3u << 30) | (e(r) << 20) | (e(g) << 10) | e(b); break;     // A2R10G10B10
        case 64: d[i] = (3u << 30) | (e(b) << 20) | (e(g) << 10) | e(r); break;     // A2B10G10R10
        }
    }
}

inline void freeSlot(Dev* d, Slot& s) {
    if (s.fence) { d->waitFences(d->dev, 1, &s.fence, 1, 1000000000ull); d->destroyFence(d->dev, s.fence, nullptr); }
    if (s.sem) d->destroySemaphore(d->dev, s.sem, nullptr);
    if (s.buf) d->destroyBuffer(d->dev, s.buf, nullptr);
    if (s.mem) d->freeMem(d->dev, s.mem, nullptr);   // also unmaps
    s = Slot();
}
inline void freeSwap(Swap* s) {
    for (auto& sl : s->slots) freeSlot(s->d, sl);
    if (s->pool) s->d->destroyPool(s->d->dev, s->pool, nullptr);   // frees its command buffers
    for (auto*& p : L.swaps) if (p == s) p = nullptr;
    delete s;
}

// ------------------------------------------------------------------ drawing (vkQueuePresentKHR, render thread)
inline bool memType(Dev* d, uint32_t bits, uint32_t want, uint32_t* out) {
    for (uint32_t i = 0; i < d->mem.nTypes && i < 32; i++)
        if ((bits & (1u << i)) && (d->mem.types[i].flags & want) == want) { *out = i; return true; }
    return false;
}

inline bool slotReady(Dev* d, Swap* s, Slot& sl, uint64_t need) {
    if (!sl.cb) {
        CbAllocInfo ai = {ST_CB_ALLOC, nullptr, s->pool, 0, 1};
        FlagsCreateInfo fi = {ST_FENCE, nullptr, 1}, si = {ST_SEMAPHORE, nullptr, 0};   // fence starts signalled
        if (d->allocCbs(d->dev, &ai, &sl.cb) != OK) { sl.cb = nullptr; return false; }
        if (d->setData) d->setData(d->dev, sl.cb); else *(void**)sl.cb = key(d->dev);   // the loader's dispatch
        if (d->createFence(d->dev, &fi, nullptr, &sl.fence) != OK || d->createSemaphore(d->dev, &si, nullptr, &sl.sem) != OK)
            return false;
    }
    if (sl.size < need) {
        if (sl.buf) { d->destroyBuffer(d->dev, sl.buf, nullptr); sl.buf = 0; }
        if (sl.mem) { d->freeMem(d->dev, sl.mem, nullptr); sl.mem = 0; sl.map = nullptr; }
        sl.size = 0;
        BufferCreateInfo bi = {ST_BUFFER, nullptr, 0, need, USAGE_TRANSFER_SRC, 0, 0, nullptr};
        MemReqs r;
        uint32_t type;
        if (d->createBuffer(d->dev, &bi, nullptr, &sl.buf) != OK) { sl.buf = 0; return false; }
        d->bufferReqs(d->dev, sl.buf, &r);
        if (!memType(d, r.typeBits, MEM_HOST_VISIBLE | MEM_HOST_COHERENT, &type)) return false;
        MemAllocInfo mi = {ST_MEM_ALLOC, nullptr, r.size, type};
        if (d->allocMem(d->dev, &mi, nullptr, &sl.mem) != OK) { sl.mem = 0; return false; }
        if (d->bindBuffer(d->dev, sl.buf, sl.mem, 0) != OK || d->mapMem(d->dev, sl.mem, 0, ~0ull, 0, &sl.map) != OK)
            return false;
        sl.size = need;
        sl.version = 0;
        sl.w = sl.h = 0;
    }
    return true;
}

// Copies the panel into the image `pi` presents on `q`; true = submitted, and the present must wait for *sem instead
// of the game's semaphores (which the copy waited for).
inline bool draw(void* q, const PresentInfo* pi, H* sem) {
    LONG st = ov::O.status;
    if (st != ov::Waiting && st != ov::Drawing) return false;
    Dev* d = devOf(q);
    HWND game = ov::O.game;
    if (!d || !game) return false;
    Swap* s = nullptr;
    uint32_t idx = 0;
    for (uint32_t i = 0; i < pi->nSwapchains && !s; i++) {
        Swap* c = swapOf(pi->swapchains[i]);
        if (c && (!c->hwnd || GetAncestor(c->hwnd, GA_ROOT) == GetAncestor(game, GA_ROOT))) { s = c; idx = pi->imageIndices[i]; }
    }
    if (!s) return false;
    if (s->why) { ov::giveUp(s->why); return false; }
    uint32_t fam = familyOf(q);
    if (fam == IGNORED || fam >= d->nFamilies ||
        !(d->familyFlags[fam] & (QUEUE_GRAPHICS | QUEUE_COMPUTE | QUEUE_TRANSFER))) {
        ov::giveUp("the game presents on a queue that can't copy");
        return false;
    }
    if (idx >= s->nImages || idx >= (uint32_t)kMaxImages || pi->nWait > 16) return false;
    if (InterlockedCompareExchange(&ov::O.status, ov::Drawing, ov::Waiting) == ov::Waiting)
        logf("settings panel: drawn in the game's frame (Vulkan, %ux%u, format %d, %u images)", s->extent.w,
             s->extent.h, s->format, s->nImages);

    if (s->poolFamily != fam) {
        for (auto& sl : s->slots) freeSlot(d, sl);
        if (s->pool) d->destroyPool(d->dev, s->pool, nullptr);
        s->pool = 0;
        PoolCreateInfo pc = {ST_POOL, nullptr, 2 /* reset command buffer */, fam};
        if (d->createPool(d->dev, &pc, nullptr, &s->pool) != OK) { s->pool = 0; s->poolFamily = IGNORED; ov::giveUp("vkCreateCommandPool failed"); return false; }
        s->poolFamily = fam;
    }

    EnterCriticalSection(&ov::O.cs);
    bool show = ov::O.show && ov::O.pix && ov::O.pw > 0 && ov::O.ph > 0;
    int x = ov::O.x, y = ov::O.y, w = ov::O.pw, h = ov::O.ph, cw = ov::O.cw, ch = ov::O.ch;
    LeaveCriticalSection(&ov::O.cs);
    if (!show) return false;

    Slot& sl = s->slots[idx];
    if (sl.fence) {
        int32_t r = d->waitFences(d->dev, 1, &sl.fence, 1, 100000000ull);   // this image's last copy; long done
        if (r != OK) { if (L.errors++ < 5) logf("settings panel: Vulkan copy still running (%d), frame skipped", r); return false; }
    }
    if (!slotReady(d, s, sl, (uint64_t)w * h * 4)) { ov::giveUp("Vulkan resources for the copy failed"); return false; }
    EnterCriticalSection(&ov::O.cs);
    if (ov::O.pix && ov::O.pw == w && ov::O.ph == h && (sl.version != ov::O.version || sl.w != w || sl.h != h)) {
        convert(ov::O.pix, (unsigned*)sl.map, (size_t)w * h, s->format);
        sl.version = ov::O.version; sl.w = w; sl.h = h;
    }
    LeaveCriticalSection(&ov::O.cs);
    if (sl.w != w || sl.h != h) return false;

    // client pixels -> image pixels: the place scales, the panel itself doesn't (a copy can't)
    float sx = (float)s->extent.w / (cw > 0 ? cw : 1), sy = (float)s->extent.h / (ch > 0 ? ch : 1);
    int x0 = (int)floorf(x * sx + 0.5f), y0 = (int)floorf(y * sy + 0.5f);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    int cx = w < (int)s->extent.w - x0 ? w : (int)s->extent.w - x0;
    int cy = h < (int)s->extent.h - y0 ? h : (int)s->extent.h - y0;
    if (cx <= 0 || cy <= 0) return false;

    CbBeginInfo bi = {ST_CB_BEGIN, nullptr, 1 /* one time */, nullptr};
    if (d->beginCb(sl.cb, &bi) != OK) { ov::giveUp("vkBeginCommandBuffer failed"); return false; }
    ImageBarrier b = {ST_IMG_BARRIER, nullptr, 0, ACCESS_TRANSFER_WRITE, LAYOUT_PRESENT, LAYOUT_TRANSFER_DST, IGNORED,
                      IGNORED, s->images[idx], {1, 0, 1, 0, 1}};
    d->barrier(sl.cb, STAGE_ALL, STAGE_TRANSFER, 0, 0, nullptr, 0, nullptr, 1, &b);
    BufferImageCopy c = {0, (uint32_t)w, 0, 1, 0, 0, 1, x0, y0, 0, (uint32_t)cx, (uint32_t)cy, 1};
    d->copyToImage(sl.cb, sl.buf, s->images[idx], LAYOUT_TRANSFER_DST, 1, &c);
    b.srcAccess = ACCESS_TRANSFER_WRITE; b.dstAccess = 0;
    b.oldLayout = LAYOUT_TRANSFER_DST; b.newLayout = LAYOUT_PRESENT;
    d->barrier(sl.cb, STAGE_TRANSFER, STAGE_BOTTOM, 0, 0, nullptr, 0, nullptr, 1, &b);
    if (d->endCb(sl.cb) != OK) { ov::giveUp("vkEndCommandBuffer failed"); return false; }

    uint32_t stages[16];
    for (uint32_t i = 0; i < pi->nWait; i++) stages[i] = STAGE_ALL;
    SubmitInfo si = {ST_SUBMIT, nullptr, pi->nWait, pi->wait, stages, 1, &sl.cb, 1, &sl.sem};
    d->resetFences(d->dev, 1, &sl.fence);
    int32_t r = d->submit(q, 1, &si, sl.fence);
    if (r != OK) {
        logf("settings panel: vkQueueSubmit failed (%d)", r);
        d->destroyFence(d->dev, sl.fence, nullptr);    // left unsignalled: a fresh, signalled one next time
        FlagsCreateInfo fi = {ST_FENCE, nullptr, 1};
        if (d->createFence(d->dev, &fi, nullptr, &sl.fence) != OK) sl.fence = 0;
        ov::giveUp("vkQueueSubmit failed");
        return false;
    }
    *sem = sl.sem;
    return true;
}

inline bool guardedDraw(void* q, const PresentInfo* pi, H* sem) {
    __try { return draw(q, pi, sem); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        if (L.errors++ < 5) logf("settings panel: exception 0x%08lX drawing in the Vulkan frame", GetExceptionCode());
        ov::giveUp("exception");
        return false;
    }
}

// ------------------------------------------------------------------ the layer's functions
inline int32_t FCVK QueuePresent(void* q, const PresentInfo* pi) {
    AcquireSRWLockExclusive(&L.lock);
    Dev* d = devOf(q);
    auto next = d ? d->present : nullptr;
    H sem = 0;
    bool drew = d && guardedDraw(q, pi, &sem);
    ReleaseSRWLockExclusive(&L.lock);
    if (!next) return -4;   // VK_ERROR_DEVICE_LOST: a device this layer never saw made
    if (!drew) return next(q, pi);
    PresentInfo p = *pi;
    p.nWait = 1;
    p.wait = &sem;
    return next(q, &p);
}

inline int32_t FCVK CreateSwapchain(void* dev, const SwapchainCreateInfo* ci, const void* alloc, H* out) {
    AcquireSRWLockExclusive(&L.lock);
    Dev* d = devOf(dev);
    SwapchainCreateInfo c = *ci;
    bool added = false, allowed = false;
    if (d && K.panelInFrame && d->in && d->in->surfaceCaps) {
        SurfaceCaps caps = {};
        allowed = d->in->surfaceCaps(d->phys, ci->surface, &caps) == OK && (caps.usage & USAGE_TRANSFER_DST);
        if (allowed && !(c.usage & USAGE_TRANSFER_DST)) { c.usage |= USAGE_TRANSFER_DST; added = true; }
    }
    auto next = d ? d->createSwapchain : nullptr;
    ReleaseSRWLockExclusive(&L.lock);
    if (!next) return ERR_INIT;
    int32_t r = next(dev, &c, alloc, out);
    if (r != OK && added) { c.usage = ci->usage; r = next(dev, &c, alloc, out); added = allowed = false; }   // as asked
    if (r != OK) return r;
    AcquireSRWLockExclusive(&L.lock);
    Swap* s = new Swap();
    s->sc = *out; s->d = d; s->format = ci->format; s->colorSpace = ci->colorSpace; s->extent = ci->extent;
    for (auto& e : L.surfaces) if (e.surface == ci->surface) s->hwnd = e.hwnd;
    uint32_t n = kMaxImages;
    if (d->swapchainImages(d->dev, s->sc, &n, s->images) < 0) n = 0;   // VK_INCOMPLETE (5) if more than 16
    s->nImages = n;
    static char why[96];
    if (!K.panelInFrame) s->why = "PanelInFrame=0";
    else if (!allowed) s->why = "the game's surface doesn't allow copying into its images";
    else if (!formatOk(ci->format) || ci->colorSpace != 0) {
        snprintf(why, sizeof why, "Vulkan image format %d / colour space %d not handled", ci->format, ci->colorSpace);
        s->why = why;
    } else if (!n) s->why = "the game's swapchain images weren't readable";
    bool stored = false;
    for (auto*& p : L.swaps) if (!p) { p = s; stored = true; break; }
    if (!stored) { delete s; s = nullptr; }
    else logf("Vulkan swapchain %ux%u, format %d, colour space %d, %u images, usage 0x%x%s%s%s", ci->extent.w,
              ci->extent.h, ci->format, ci->colorSpace, n, c.usage, added ? " (copy-into added)" : "",
              s->why ? ": panel not drawn into it, " : "", s->why ? s->why : "");
    ReleaseSRWLockExclusive(&L.lock);
    return r;
}

inline void FCVK DestroySwapchain(void* dev, H sc, const void* alloc) {
    AcquireSRWLockExclusive(&L.lock);
    Dev* d = devOf(dev);
    if (Swap* s = swapOf(sc)) freeSwap(s);
    auto next = d ? d->destroySwapchain : nullptr;
    ReleaseSRWLockExclusive(&L.lock);
    if (next) next(dev, sc, alloc);
}

inline void FCVK GetDeviceQueue(void* dev, uint32_t family, uint32_t index, void** q) {
    Dev* d = devOf(dev);
    if (!d) return;
    d->getQueue(dev, family, index, q);
    AcquireSRWLockExclusive(&L.lock);
    addQueue(*q, family);
    ReleaseSRWLockExclusive(&L.lock);
}
inline void FCVK GetDeviceQueue2(void* dev, const DeviceQueueInfo2* info, void** q) {
    Dev* d = devOf(dev);
    if (!d || !d->getQueue2) return;
    d->getQueue2(dev, info, q);
    AcquireSRWLockExclusive(&L.lock);
    addQueue(*q, info->family);
    ReleaseSRWLockExclusive(&L.lock);
}

inline void FCVK DestroyDevice(void* dev, const void* alloc) {
    AcquireSRWLockExclusive(&L.lock);
    Dev* d = devOf(dev);
    auto next = d ? d->destroy : nullptr;
    if (d) {
        for (auto* s : L.swaps) if (s && s->d == d) freeSwap(s);
        for (auto& e : L.queues) if (e.q && key(e.q) == d->key) e = {};
        *d = Dev();
    }
    ReleaseSRWLockExclusive(&L.lock);
    if (next) next(dev, alloc);
}

inline PFN_void FCVK GetDeviceProcAddr(void* dev, const char* name);

inline int32_t FCVK CreateDevice(void* phys, const void* ci, const void* alloc, void** out) {
    auto* li = (DeviceCreateInfoL*)findChain(ci, ST_LOADER_DEVICE, LINK_INFO);
    auto* cb = (const DeviceCreateInfoL*)findChain(ci, ST_LOADER_DEVICE, LOADER_DATA_CALLBACK);
    if (!li || !li->u.link) return ERR_INIT;
    PFN_GIPA gipa = li->u.link->nextGIPA;
    PFN_GDPA gdpa = li->u.link->nextGDPA;
    li->u.link = li->u.link->pNext;                      // the next layer down reads its own link
    AcquireSRWLockShared(&L.lock);
    Inst* in = instOf(phys);
    ReleaseSRWLockShared(&L.lock);
    auto create = (int32_t(FCVK*)(void*, const void*, const void*, void**))gipa(in ? in->inst : nullptr, "vkCreateDevice");
    if (!create) return ERR_INIT;
    int32_t r = create(phys, ci, alloc, out);
    if (r != OK) return r;
    AcquireSRWLockExclusive(&L.lock);
    Dev* d = nullptr;
    for (auto& e : L.dev) if (!e.key) { d = &e; break; }
    if (d) {
        *d = Dev();
        d->dev = *out; d->phys = phys; d->in = in; d->gdpa = gdpa; d->setData = cb ? cb->u.setData : nullptr;
#define FCVK_DEV(field, name) *(PFN_void*)&d->field = gdpa(*out, name)
        FCVK_DEV(destroy, "vkDestroyDevice"); FCVK_DEV(getQueue, "vkGetDeviceQueue");
        FCVK_DEV(getQueue2, "vkGetDeviceQueue2"); FCVK_DEV(createSwapchain, "vkCreateSwapchainKHR");
        FCVK_DEV(destroySwapchain, "vkDestroySwapchainKHR"); FCVK_DEV(swapchainImages, "vkGetSwapchainImagesKHR");
        FCVK_DEV(present, "vkQueuePresentKHR"); FCVK_DEV(submit, "vkQueueSubmit");
        FCVK_DEV(createPool, "vkCreateCommandPool"); FCVK_DEV(destroyPool, "vkDestroyCommandPool");
        FCVK_DEV(allocCbs, "vkAllocateCommandBuffers"); FCVK_DEV(beginCb, "vkBeginCommandBuffer");
        FCVK_DEV(endCb, "vkEndCommandBuffer"); FCVK_DEV(barrier, "vkCmdPipelineBarrier");
        FCVK_DEV(copyToImage, "vkCmdCopyBufferToImage"); FCVK_DEV(createFence, "vkCreateFence");
        FCVK_DEV(destroyFence, "vkDestroyFence"); FCVK_DEV(waitFences, "vkWaitForFences");
        FCVK_DEV(resetFences, "vkResetFences"); FCVK_DEV(createSemaphore, "vkCreateSemaphore");
        FCVK_DEV(destroySemaphore, "vkDestroySemaphore"); FCVK_DEV(createBuffer, "vkCreateBuffer");
        FCVK_DEV(destroyBuffer, "vkDestroyBuffer"); FCVK_DEV(bufferReqs, "vkGetBufferMemoryRequirements");
        FCVK_DEV(allocMem, "vkAllocateMemory"); FCVK_DEV(freeMem, "vkFreeMemory");
        FCVK_DEV(bindBuffer, "vkBindBufferMemory"); FCVK_DEV(mapMem, "vkMapMemory");
#undef FCVK_DEV
        d->key = key(*out);
        if (in && in->memProps) in->memProps(phys, &d->mem);
        if (in && in->familyProps) {
            uint32_t n = 0;
            in->familyProps(phys, &n, nullptr);
            QueueFamilyProps fp[16];
            if (n > 16) n = 16;
            in->familyProps(phys, &n, fp);
            d->nFamilies = n;
            for (uint32_t i = 0; i < n; i++) d->familyFlags[i] = fp[i].flags;
        }
        logf("Vulkan device made through the layer (%u queue families)", d->nFamilies);
    } else {
        logf("settings panel: more Vulkan devices than the layer tracks; this one passes through");
    }
    ReleaseSRWLockExclusive(&L.lock);
    return r;
}

inline int32_t FCVK CreateWin32Surface(void* inst, const Win32SurfaceCreateInfo* ci, const void* alloc, H* out) {
    AcquireSRWLockShared(&L.lock);
    Inst* in = instOf(inst);
    auto next = in ? in->createSurface : nullptr;
    ReleaseSRWLockShared(&L.lock);
    if (!next) return ERR_INIT;
    int32_t r = next(inst, ci, alloc, out);
    if (r == OK) {
        AcquireSRWLockExclusive(&L.lock);
        for (auto& e : L.surfaces) if (!e.surface) { e.surface = *out; e.hwnd = ci->hwnd; break; }
        ReleaseSRWLockExclusive(&L.lock);
    }
    return r;
}

inline void FCVK DestroyInstance(void* inst, const void* alloc) {
    AcquireSRWLockExclusive(&L.lock);
    Inst* in = instOf(inst);
    auto next = in ? in->destroy : nullptr;
    if (in) *in = Inst();
    ReleaseSRWLockExclusive(&L.lock);
    if (next) next(inst, alloc);
}

inline int32_t FCVK CreateInstance(const void* ci, const void* alloc, void** out) {
    auto* li = (InstanceCreateInfoL*)findChain(ci, ST_LOADER_INSTANCE, LINK_INFO);
    if (!li || !li->u.link) return ERR_INIT;
    PFN_GIPA gipa = li->u.link->nextGIPA;
    li->u.link = li->u.link->pNext;
    auto create = (int32_t(FCVK*)(const void*, const void*, void**))gipa(nullptr, "vkCreateInstance");
    if (!create) return ERR_INIT;
    int32_t r = create(ci, alloc, out);
    if (r != OK) return r;
    AcquireSRWLockExclusive(&L.lock);
    Inst* in = nullptr;
    for (auto& e : L.inst) if (!e.key) { in = &e; break; }
    if (in) {
        *in = Inst();
        in->inst = *out; in->gipa = gipa;
        *(PFN_void*)&in->destroy = gipa(*out, "vkDestroyInstance");
        *(PFN_void*)&in->memProps = gipa(*out, "vkGetPhysicalDeviceMemoryProperties");
        *(PFN_void*)&in->familyProps = gipa(*out, "vkGetPhysicalDeviceQueueFamilyProperties");
        *(PFN_void*)&in->surfaceCaps = gipa(*out, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        *(PFN_void*)&in->createSurface = gipa(*out, "vkCreateWin32SurfaceKHR");
        in->key = key(*out);
        if (!L.loggedInstance) { L.loggedInstance = true; logf("settings panel: Vulkan layer loaded into the game's instance"); }
    }
    ReleaseSRWLockExclusive(&L.lock);
    return r;
}

// Device functions this layer takes over (from vkGetDeviceProcAddr, and vkGetInstanceProcAddr with an instance).
inline PFN_void deviceHook(const char* name) {
    if (!strcmp(name, "vkQueuePresentKHR")) return (PFN_void)QueuePresent;
    if (!strcmp(name, "vkCreateSwapchainKHR")) return (PFN_void)CreateSwapchain;
    if (!strcmp(name, "vkDestroySwapchainKHR")) return (PFN_void)DestroySwapchain;
    if (!strcmp(name, "vkGetDeviceQueue")) return (PFN_void)GetDeviceQueue;
    if (!strcmp(name, "vkGetDeviceQueue2")) return (PFN_void)GetDeviceQueue2;
    if (!strcmp(name, "vkDestroyDevice")) return (PFN_void)DestroyDevice;
    return nullptr;
}

inline PFN_void FCVK GetDeviceProcAddr(void* dev, const char* name) {
    if (!strcmp(name, "vkGetDeviceProcAddr")) return (PFN_void)GetDeviceProcAddr;
    AcquireSRWLockShared(&L.lock);
    Dev* d = devOf(dev);
    PFN_GDPA next = d ? d->gdpa : nullptr;
    ReleaseSRWLockShared(&L.lock);
    if (!next) return nullptr;
    PFN_void f = next(dev, name);
    PFN_void ours = f ? deviceHook(name) : nullptr;
    return ours ? ours : f;
}

inline PFN_void FCVK GetInstanceProcAddr(void* inst, const char* name) {
    if (!strcmp(name, "vkGetInstanceProcAddr")) return (PFN_void)GetInstanceProcAddr;
    if (!strcmp(name, "vkCreateInstance")) return (PFN_void)CreateInstance;
    if (!strcmp(name, "vkGetDeviceProcAddr")) return (PFN_void)GetDeviceProcAddr;
    if (!strcmp(name, "vkCreateDevice")) return (PFN_void)CreateDevice;
    if (!strcmp(name, "vkDestroyInstance")) return (PFN_void)DestroyInstance;
    AcquireSRWLockShared(&L.lock);
    Inst* in = instOf(inst);
    PFN_GIPA next = in ? in->gipa : nullptr;
    ReleaseSRWLockShared(&L.lock);
    if (!next) return nullptr;
    PFN_void f = next(inst, name);
    if (!f) return nullptr;
    if (!strcmp(name, "vkCreateWin32SurfaceKHR")) return (PFN_void)CreateWin32Surface;
    PFN_void ours = deviceHook(name);
    return ours ? ours : f;
}

// ------------------------------------------------------------------ setup (DllMain)
// True if `self` sits beside the process's exe, as a stand-in DLL does in the game it was installed for. A process
// that only inherited the environment (one the game starts) loads the layer by path from elsewhere: it's left alone.
inline bool besideExe(HMODULE self) {
    wchar_t a[MAX_PATH], b[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, a, MAX_PATH) || !GetModuleFileNameW(self, b, MAX_PATH)) return false;
    wchar_t *sa = wcsrchr(a, L'\\'), *sb = wcsrchr(b, L'\\');
    if (!sa || !sb) return false;
    *sa = *sb = 0;
    return _wcsicmp(a, b) == 0;
}

inline HMODULE g_self = nullptr;

// Writes the layer manifest and points the loader at it for this process (and the ones it starts). DllMain, before
// the game makes its Vulkan instance.
inline void arm(const char* game, HMODULE self) {
    if (!besideExe(self)) return;
    wchar_t dir[MAX_PATH], sub[MAX_PATH], dll[MAX_PATH], file[MAX_PATH];
    // PanelInFrame=0 keeps the layer out altogether (settings aren't loaded yet: read the two files directly, game's
    // own first, as loadSettings does)
    if (envDir(L"APPDATA", L"viewpoint-freecam", dir, MAX_PATH)) {
        swprintf(file, MAX_PATH, L"%s\\%S.ini", dir, game);
        int v = (int)GetPrivateProfileIntW(L"Camera", L"PanelInFrame", -1, file);
        swprintf(file, MAX_PATH, L"%s\\settings.ini", dir);
        if (v < 0) v = (int)GetPrivateProfileIntW(L"Camera", L"PanelInFrame", -1, file);
        if (v == 0) { logf("settings panel: PanelInFrame=0, no Vulkan layer"); return; }
    }
    g_self = self;
    swprintf(sub, MAX_PATH, L"viewpoint-freecam\\vulkan\\%S", game);
    if (!envDir(L"LOCALAPPDATA", sub, dir, MAX_PATH) || !GetModuleFileNameW(self, dll, MAX_PATH)) {
        logf("settings panel: no folder for the Vulkan layer manifest");
        return;
    }
    char path[MAX_PATH * 3], esc[MAX_PATH * 6], json[MAX_PATH * 6 + 1024];
    WideCharToMultiByte(CP_UTF8, 0, dll, -1, path, sizeof path, nullptr, nullptr);
    char* o = esc;
    for (const char* p = path; *p; p++) { if (*p == '\\' || *p == '"') *o++ = '\\'; *o++ = *p; }
    *o = 0;
    int n = snprintf(json, sizeof json,
        "{\n"
        "  \"file_format_version\": \"1.1.2\",\n"
        "  \"layer\": {\n"
        "    \"name\": \"%s\",\n"
        "    \"type\": \"GLOBAL\",\n"
        "    \"library_path\": \"%s\",\n"
        "    \"api_version\": \"1.4.999\",\n"
        "    \"implementation_version\": \"1\",\n"
        "    \"description\": \"viewpoint-freecam settings panel (written by the camera DLL each time the game starts)\",\n"
        "    \"functions\": { \"vkNegotiateLoaderLayerInterfaceVersion\": \"fcvkNegotiate\" }\n"
        "  }\n"
        "}\n", kLayer, esc);
    swprintf(file, MAX_PATH, L"%s\\%S.json", dir, kLayer);
    char old[sizeof json];
    DWORD got = 0;
    HANDLE f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE) { ReadFile(f, old, sizeof old, &got, nullptr); CloseHandle(f); }
    if (got != (DWORD)n || memcmp(old, json, n) != 0) {
        f = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD put = 0;
        bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, json, n, &put, nullptr) && put == (DWORD)n;
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        if (!ok) { logf("settings panel: writing the Vulkan layer manifest failed (%lu)", GetLastError()); return; }
    }
    // VK_ADD_LAYER_PATH: our folder in front of any already set; VK_INSTANCE_LAYERS: our layer added (';' separated)
    static wchar_t cur[8192], val[8192 + MAX_PATH];
    DWORD k = GetEnvironmentVariableW(L"VK_ADD_LAYER_PATH", cur, 8192);
    if (k >= 8192) k = 0;
    cur[k] = 0;
    if (!wcsstr(cur, dir)) {
        swprintf(val, 8192 + MAX_PATH, k ? L"%s;%s" : L"%s", dir, cur);
        SetEnvironmentVariableW(L"VK_ADD_LAYER_PATH", val);
    }
    k = GetEnvironmentVariableW(L"VK_INSTANCE_LAYERS", cur, 8192);
    if (k >= 8192) k = 0;
    cur[k] = 0;
    if (!wcsstr(cur, L"VK_LAYER_viewpoint_freecam_panel")) {
        swprintf(val, 8192 + MAX_PATH, k ? L"%s;%S" : L"%s%S", cur, kLayer);
        SetEnvironmentVariableW(L"VK_INSTANCE_LAYERS", val);
    }
    ov::O.vulkan = true;
    logf("settings panel: Vulkan layer %s set up (manifest in %%LOCALAPPDATA%%\\viewpoint-freecam\\vulkan\\%s)", kLayer, game);
}

}  // namespace vk
}  // namespace fc

// The loader's entry into the layer (named in the manifest). A process the game started that inherited the
// environment gets "no" here, so the layer only ever runs in the game.
extern "C" __declspec(dllexport) int32_t FCVK fcvkNegotiate(fc::vk::NegotiateLayer* p) {
    if (!p || p->sType != 1 || !fc::vk::g_self || p->version < 2) return fc::vk::ERR_INIT;
    p->version = 2;
    p->gipa = fc::vk::GetInstanceProcAddr;
    p->gdpa = fc::vk::GetDeviceProcAddr;
    p->gpdpa = nullptr;
    return fc::vk::OK;
}
#ifndef _WIN64
#pragma comment(linker, "/EXPORT:fcvkNegotiate=_fcvkNegotiate@4")
#endif
