// Shared free-camera code: the settings panel drawn into a Direct3D 12 game's frame. Used by fc_overlay.h's Present hook;
// nothing to link and nothing for a game to call.
//
// Direct3D 12 has no "current" context to draw with: work goes to the command queue the swap chain was made on, just
// before the present. DXGI doesn't hand that queue out, so findQueue() looks for it in the swap chain's own object,
// recognised by its method table (compared with a queue made for the purpose on the same device).
// The picture is read by the pixel shader straight from an upload buffer, so no textures or descriptors of the game's are
// involved, and a command list of our own leaves the game's state alone.
// All of it runs on the thread the game presents from.
#pragma once
#include "fc_log.h"
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <math.h>
#include <stdint.h>

namespace fc {
namespace d12 {

constexpr int kSlots = 4;              // frames the graphics card may still be working on
constexpr DWORD kSlotWaitMs = 200;

struct Slot {
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12Resource* buf = nullptr;     // the picture, pw x ph pixels, BGRX
    UINT64 size = 0;
    unsigned version = 0;
    UINT64 fence = 0;                  // done once the fence reaches this
};
struct State {
    ID3D12Device* dev = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    IDXGISwapChain* sc = nullptr;      // the one `queue` belongs to (compared only, no reference kept)
    ID3D12RootSignature* root = nullptr;
    ID3D12PipelineState* pso = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    ID3D12DescriptorHeap* rtvs = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    UINT64 fenceValue = 0;
    HANDLE event = nullptr;
    Slot slot[kSlots];
    int next = 0;
};
inline State D;

template <class T> inline void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

inline bool waitSlot(Slot& s, DWORD ms) {
    if (!D.fence || D.fence->GetCompletedValue() >= s.fence) return true;
    ResetEvent(D.event);
    if (FAILED(D.fence->SetEventOnCompletion(s.fence, D.event))) return false;
    WaitForSingleObject(D.event, ms);
    return D.fence->GetCompletedValue() >= s.fence;
}

inline void releaseAll() {
    for (Slot& s : D.slot) {
        if (!waitSlot(s, 1000)) { s.alloc = nullptr; s.buf = nullptr; }   // still in use: left alone
        rel(s.alloc); rel(s.buf);
        s = Slot();
    }
    rel(D.list); rel(D.pso); rel(D.root); rel(D.rtvs); rel(D.fence); rel(D.queue); rel(D.dev);
    if (D.event) CloseHandle(D.event);
    D = State();
}

// Reads one pointer; false if the memory can't be read. Windows does the reading, so a bad address is never a fault: some
// games (Cyberpunk 2077) have a vectored exception handler that ends the game at any fault, before a __except is asked.
inline bool peek(const void* at, void** out) {
    SIZE_T n = 0;
    return ReadProcessMemory(GetCurrentProcess(), at, out, sizeof *out, &n) && n == sizeof *out;
}

// The direct queue the swap chain presents on, with a reference, or null.
inline ID3D12CommandQueue* findQueue(IDXGISwapChain* sc, ID3D12Device* dev) {
    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue* probe = nullptr;
    if (FAILED(dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&probe))) return nullptr;
    void* table = *(void**)probe;
    probe->Release();
    for (size_t i = 1; i < 0x400; i++) {
        void *p, *t;
        if (!peek((void**)sc + i, &p)) break;
        if (!p || ((uintptr_t)p & (sizeof(void*) - 1)) || !peek(p, &t) || t != table) continue;
        auto q = (ID3D12CommandQueue*)p;
        ID3D12Device* qdev = nullptr;
        bool ok = q->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT &&
                  SUCCEEDED(q->GetDevice(__uuidof(ID3D12Device), (void**)&qdev)) && qdev == dev;
        rel(qdev);
        if (!ok) continue;
        q->AddRef();
        logf("settings panel: Direct3D 12 queue %p (swap chain +0x%x)", p, (unsigned)(i * sizeof(void*)));
        return q;
    }
    return nullptr;
}

// c0: x0 y0 x1 y1 in clip space; c1: left, top (back-buffer pixels), picture pixels per back-buffer pixel in x and y;
// size: the picture's width and height. Bilinear, as the Direct3D 11 route's sampler.
inline const char kHlsl[] =
    "cbuffer C : register(b0) { float4 r; float4 o; uint2 size; };\n"
    "ByteAddressBuffer pic : register(t0);\n"
    "float4 vs(uint i : SV_VertexID) : SV_POSITION { return float4(i & 1 ? r.z : r.x, i & 2 ? r.w : r.y, 0, 1); }\n"
    "float3 px(int2 p) { p = clamp(p, 0, int2(size) - 1); uint c = pic.Load((p.y * size.x + p.x) * 4);\n"
    "  return float3((c >> 16) & 255, (c >> 8) & 255, c & 255) / 255.0; }\n"
    "float4 ps(float4 p : SV_POSITION) : SV_TARGET { float2 t = (p.xy - o.xy) * o.zw - 0.5; int2 i = int2(floor(t));\n"
    "  float2 f = t - i; return float4(lerp(lerp(px(i), px(i + int2(1, 0)), f.x),\n"
    "  lerp(px(i + int2(0, 1)), px(i + int2(1, 1)), f.x), f.y), ALPHA); }\n";
struct Constants { float r[4], o[4]; UINT size[2]; };

inline bool failed(const char* what, HRESULT hr) {
    if (SUCCEEDED(hr)) return false;
    logf("settings panel: Direct3D 12 %s failed 0x%08lX", what, (unsigned long)hr);
    return true;
}

// Everything that doesn't depend on the swap chain. D.dev and D.queue are set.
inline bool create() {
    auto serialize = (PFN_D3D12_SERIALIZE_ROOT_SIGNATURE)GetProcAddress(GetModuleHandleW(L"d3d12.dll"),
                                                                         "D3D12SerializeRootSignature");
    if (!serialize) { logf("settings panel: d3d12.dll not found"); return false; }
    D3D12_ROOT_PARAMETER rp[2] = {};
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[0].Constants.Num32BitValues = sizeof(Constants) / 4;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    rp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rs = {2, rp, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ID3DBlob *blob = nullptr, *err = nullptr;
    HRESULT hr = serialize(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err);
    rel(err);
    if (SUCCEEDED(hr))
        hr = D.dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature),
                                        (void**)&D.root);
    rel(blob);
    if (failed("root signature", hr)) return false;
    D3D12_DESCRIPTOR_HEAP_DESC hd = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kSlots, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    if (failed("descriptor heap", D.dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&D.rtvs)) ||
        failed("fence", D.dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&D.fence)))
        return false;
    for (Slot& s : D.slot)
        if (failed("allocator", D.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                              __uuidof(ID3D12CommandAllocator), (void**)&s.alloc)))
            return false;
    if (failed("command list", D.dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, D.slot[0].alloc, nullptr,
                                                        __uuidof(ID3D12GraphicsCommandList), (void**)&D.list)))
        return false;
    D.list->Close();
    D.event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    return D.event != nullptr;
}

// The pipeline for a back-buffer format. Render-thread only; old one released once nothing uses it.
inline bool pipeline(DXGI_FORMAT format, float alpha) {
    if (D.pso && D.format == format) return true;
    for (Slot& s : D.slot) if (!waitSlot(s, 1000)) return false;
    rel(D.pso);
    wchar_t path[MAX_PATH];
    GetSystemDirectoryW(path, MAX_PATH);
    wcscat_s(path, L"\\d3dcompiler_47.dll");
    static HMODULE dc = LoadLibraryW(path);
    pD3DCompile compile = dc ? (pD3DCompile)GetProcAddress(dc, "D3DCompile") : nullptr;
    if (!compile) { logf("settings panel: d3dcompiler_47.dll not found"); return false; }
    char a[32];
    snprintf(a, sizeof a, "%.4f", alpha);
    D3D_SHADER_MACRO defs[] = {{"ALPHA", a}, {nullptr, nullptr}};
    ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr;
    HRESULT hr = compile(kHlsl, sizeof kHlsl - 1, "panel", defs, nullptr, "vs", "vs_5_0", 0, 0, &vs, &err);
    if (SUCCEEDED(hr)) {
        rel(err);
        hr = compile(kHlsl, sizeof kHlsl - 1, "panel", defs, nullptr, "ps", "ps_5_0", 0, 0, &ps, &err);
    }
    if (FAILED(hr)) logf("settings panel: %s", err ? (const char*)err->GetBufferPointer() : "no message");
    rel(err);
    if (SUCCEEDED(hr)) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = D.root;
        pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        D3D12_RENDER_TARGET_BLEND_DESC& b = pd.BlendState.RenderTarget[0];
        b.BlendEnable = TRUE;
        b.SrcBlend = D3D12_BLEND_SRC_ALPHA;
        b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
        b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.SrcBlendAlpha = D3D12_BLEND_ZERO;              // the back buffer's own alpha is kept
        b.DestBlendAlpha = D3D12_BLEND_ONE;
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = 0xFFFFFFFF;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = format;
        pd.SampleDesc.Count = 1;
        hr = D.dev->CreateGraphicsPipelineState(&pd, __uuidof(ID3D12PipelineState), (void**)&D.pso);
    }
    rel(vs); rel(ps);
    D.format = format;
    return !failed("pipeline", hr);
}

// Ready to draw into this swap chain? Takes over the reference to `dev`. False = this route can't be used.
inline bool prepare(IDXGISwapChain* sc, ID3D12Device* dev, DXGI_FORMAT format, float alpha) {
    if (dev != D.dev) {                                  // first frame, or the game made a new device
        releaseAll();
        D.dev = dev;
    } else {
        dev->Release();
    }
    if (sc != D.sc) {                                    // first frame, or a new swap chain
        ID3D12CommandQueue* q = findQueue(sc, D.dev);
        if (!q) { logf("settings panel: the swap chain's Direct3D 12 queue wasn't found"); return false; }
        if (D.queue && q != D.queue) for (Slot& s : D.slot) waitSlot(s, 1000);
        rel(D.queue);
        D.queue = q;
        if (!D.list && !create()) return false;
        D.sc = sc;
    }
    return pipeline(format, alpha);
}

// The next slot, once the graphics card is done with it. Null = skip this frame.
inline Slot* nextSlot() {
    Slot& s = D.slot[D.next];
    return waitSlot(s, kSlotWaitMs) ? &s : nullptr;
}

// Copies the picture into the slot if it isn't the one already there.
inline bool upload(Slot& s, const unsigned* pix, int w, int h, unsigned version) {
    UINT64 size = (UINT64)w * h * 4;
    if (s.buf && s.version == version) return true;
    if (!s.buf || s.size < size) {
        rel(s.buf);
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = size;
        rd.Height = rd.DepthOrArraySize = rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(D.dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                  nullptr, __uuidof(ID3D12Resource), (void**)&s.buf))) return false;
        s.size = size;
    }
    D3D12_RANGE none = {0, 0};
    void* to = nullptr;
    if (FAILED(s.buf->Map(0, &none, &to))) return false;
    memcpy(to, pix, (size_t)size);
    s.buf->Unmap(0, nullptr);
    s.version = version;
    return true;
}

// Draws the slot's picture (pw x ph) at x, y, w, h: pixels of a cw x ch client area.
inline HRESULT draw(IDXGISwapChain* sc, Slot& s, int pw, int ph, int x, int y, int w, int h, int cw, int ch) {
    IDXGISwapChain3* sc3 = nullptr;
    HRESULT hr = sc->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&sc3);
    if (FAILED(hr)) return hr;
    ID3D12Resource* bb = nullptr;
    hr = sc->GetBuffer(sc3->GetCurrentBackBufferIndex(), __uuidof(ID3D12Resource), (void**)&bb);
    sc3->Release();
    if (FAILED(hr)) return hr;
    D3D12_RESOURCE_DESC bd = bb->GetDesc();
    float W = (float)bd.Width, H = (float)bd.Height, sx = W / (cw > 0 ? cw : 1), sy = H / (ch > 0 ? ch : 1);
    float x0 = floorf(x * sx + 0.5f), y0 = floorf(y * sy + 0.5f);
    float x1 = x0 + floorf(w * sx + 0.5f), y1 = y0 + floorf(h * sy + 0.5f);
    Constants c = {{x0 / W * 2 - 1, 1 - y0 / H * 2, x1 / W * 2 - 1, 1 - y1 / H * 2},
                   {x0, y0, w / (x1 - x0), h / (y1 - y0)}, {(UINT)pw, (UINT)ph}};
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = D.rtvs->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += (SIZE_T)D.next * D.dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D.dev->CreateRenderTargetView(bb, nullptr, rtv);
    hr = s.alloc->Reset();
    if (SUCCEEDED(hr)) hr = D.list->Reset(s.alloc, D.pso);
    if (SUCCEEDED(hr)) {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = bb;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        D.list->ResourceBarrier(1, &b);
        D3D12_VIEWPORT vp = {0, 0, W, H, 0, 1};
        D3D12_RECT all = {0, 0, (LONG)bd.Width, (LONG)bd.Height};
        D.list->RSSetViewports(1, &vp);
        D.list->RSSetScissorRects(1, &all);
        D.list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        D.list->SetGraphicsRootSignature(D.root);
        D.list->SetGraphicsRoot32BitConstants(0, sizeof c / 4, &c, 0);
        D.list->SetGraphicsRootShaderResourceView(1, s.buf->GetGPUVirtualAddress());
        D.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        D.list->DrawInstanced(4, 1, 0, 0);
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        D.list->ResourceBarrier(1, &b);
        hr = D.list->Close();
    }
    if (SUCCEEDED(hr)) {
        ID3D12CommandList* l[] = {D.list};
        D.queue->ExecuteCommandLists(1, l);
        s.fence = ++D.fenceValue;
        hr = D.queue->Signal(D.fence, s.fence);
        D.next = (D.next + 1) % kSlots;
    }
    bb->Release();                                       // none kept: the game couldn't resize its swap chain otherwise
    return hr;
}

}  // namespace d12
}  // namespace fc
