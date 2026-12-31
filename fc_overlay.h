// Shared free-camera code: where the settings panel shows. Header-only; 32- and 64-bit; needs gdi32.lib (Direct3D
// is loaded at run time, nothing to link).
//
// The panel is painted with GDI by a paint callback (fc_panel.h, or a game's own), then shown one of two ways:
//   in the game's frame   a hook on the swap chain's Present draws the painted picture into the game's own image just
//                         before it goes to the screen, so it shows in exclusive fullscreen too. Needs a Direct3D 11
//                         or 12 game (12: fc_overlay_d3d12.h); checked at the first frame the game presents to its
//                         window. Vulkan games use fc_overlay_vk.h's layer instead (it sets O.vulkan), which copies the same picture in.
//   own window            an owned popup over the game window's top-left: layered (220/255 opaque), click-through,
//                         never takes focus. Shows in windowed / borderless mode only. Used when the game doesn't
//                         present through Direct3D 11 / 12 or Vulkan (Direct3D 9) or with PanelInFrame=0.
// Both are driven from the game thread: surfaceUpdate once a frame, surfaceRedraw when the content changed. The game's
// own message pump dispatches the window's paint messages; the Present hook runs on the game's render thread and only
// copies the last painted picture. The hook is only in place while the panel shows (see setHook).
#pragma once
#include "fc_log.h"
#include "fc_settings.h"
#include "fc_overlay_d3d12.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>

namespace fc {

typedef void (*SurfacePaint)(HDC dc, int w, int h);   // paints the whole w x h panel, background included

// ------------------------------------------------------------------ in-frame route (Direct3D 11 / 12 Present hook)
namespace ov {

enum Status : LONG { NotInstalled, Installing, Waiting, Drawing, Unavailable };
constexpr float kAlpha = 220.0f / 255.0f;   // same as the window route
// No Direct3D 11 / 12 (or Vulkan) frame for the game window after both of these: own window instead. Counting the game's
// updates too means a stall (a level loading: no updates, no frames) doesn't use up the wait (Dying Light gave up after
// one 9 s load stall, before the game had drawn a frame).
constexpr DWORD kWaitMs = 3000;
constexpr LONG kWaitUpdates = 120;          // surfaceUpdate calls (about one a game frame)

typedef HRESULT(STDMETHODCALLTYPE* PresentFn)(IDXGISwapChain*, UINT, UINT);
typedef HRESULT(STDMETHODCALLTYPE* Present1Fn)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

struct State {
    volatile LONG status = NotInstalled;
    DWORD waitSince = 0;
    LONG waitUpdates = 0;                              // surfaceUpdate calls while Waiting
    bool vulkan = false;                               // fc_overlay_vk.h's layer draws instead of the Present hook
    PresentFn present = nullptr;
    Present1Fn present1 = nullptr;
    void **slot = nullptr, **slot1 = nullptr;          // where the swap chains' method table holds Present / Present1
    bool hooked = false;                               // game thread only
    volatile LONG again = 0;                           // hooked again: the swap chain may be another one at the same address
    CRITICAL_SECTION cs;
    // shared, under cs (game thread writes, render thread reads)
    HWND volatile game = nullptr;
    bool show = false;
    int x = 0, y = 0, w = 0, h = 0, cw = 1, ch = 1;   // panel rect and the game's client size, client pixels
    unsigned* pix = nullptr;                           // painted picture, BGRX top-down, pw x ph
    int pw = 0, ph = 0;
    unsigned version = 0;
    // render thread only
    ID3D11Device* dev = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11InputLayout* il = nullptr;
    ID3D11Buffer* vb = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11RasterizerState* rast = nullptr;
    ID3D11DepthStencilState* depth = nullptr;
    ID3D11SamplerState* samp = nullptr;
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    int tw = 0, th = 0;
    unsigned texVersion = 0;
    int errors = 0;
};
inline State O;

template <class T> inline void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

inline void releaseAll() {
    rel(O.srv); rel(O.tex); rel(O.samp); rel(O.depth); rel(O.rast); rel(O.blend); rel(O.vb); rel(O.il);
    rel(O.ps); rel(O.vs); rel(O.dev);
    O.tw = O.th = 0;
    O.texVersion = 0;
}

inline void giveUp(const char* why) {
    LONG was = InterlockedExchange(&O.status, Unavailable);
    if (was != Unavailable) logf("settings panel: not drawn in the game's frame (%s); it uses its own window", why);
}

inline const char kHlsl[] =
    "Texture2D t : register(t0); SamplerState s : register(s0);\n"
    "struct V { float4 p : SV_POSITION; float2 u : TEXCOORD0; };\n"
    "V vs(float2 p : POSITION, float2 u : TEXCOORD0) { V o; o.p = float4(p, 0, 1); o.u = u; return o; }\n"
    "float4 ps(V i) : SV_TARGET { return float4(t.Sample(s, i.u).zyx, ALPHA); }\n";   // texture holds GDI's BGRX

// Shaders, states and the vertex buffer on the game's device. Render thread.
inline bool create(ID3D11Device* dev) {
    wchar_t path[MAX_PATH];
    GetSystemDirectoryW(path, MAX_PATH);
    wcscat_s(path, L"\\d3dcompiler_47.dll");
    static HMODULE dc = LoadLibraryW(path);
    pD3DCompile compile = dc ? (pD3DCompile)GetProcAddress(dc, "D3DCompile") : nullptr;
    if (!compile) { logf("settings panel: d3dcompiler_47.dll not found"); return false; }
    bool level9 = dev->GetFeatureLevel() < D3D_FEATURE_LEVEL_10_0;
    char alpha[32];
    snprintf(alpha, sizeof alpha, "%.4f", kAlpha);
    D3D_SHADER_MACRO defs[] = {{"ALPHA", alpha}, {nullptr, nullptr}};
    ID3DBlob *vsb = nullptr, *psb = nullptr, *err = nullptr;
    HRESULT hr = compile(kHlsl, sizeof kHlsl - 1, "panel", defs, nullptr, "vs", level9 ? "vs_4_0_level_9_1" : "vs_4_0",
                         0, 0, &vsb, &err);
    if (SUCCEEDED(hr)) {
        rel(err);
        hr = compile(kHlsl, sizeof kHlsl - 1, "panel", defs, nullptr, "ps", level9 ? "ps_4_0_level_9_1" : "ps_4_0", 0,
                     0, &psb, &err);
    }
    if (FAILED(hr)) {
        logf("settings panel: shader compile failed 0x%08lX %s", (unsigned long)hr,
             err ? (const char*)err->GetBufferPointer() : "");
        rel(err); rel(vsb); rel(psb);
        return false;
    }
    bool ok = SUCCEEDED(dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &O.vs)) &&
              SUCCEEDED(dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &O.ps));
    D3D11_INPUT_ELEMENT_DESC el[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    ok = ok && SUCCEEDED(dev->CreateInputLayout(el, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), &O.il));
    rel(vsb); rel(psb);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 4 * 4 * sizeof(float);
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &O.vb));
    D3D11_BLEND_DESC bl = {};
    bl.RenderTarget[0].BlendEnable = TRUE;
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;      // the back buffer's own alpha is kept
    bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ok = ok && SUCCEEDED(dev->CreateBlendState(&bl, &O.blend));
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    ok = ok && SUCCEEDED(dev->CreateRasterizerState(&rd, &O.rast));
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = dd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
    dd.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dd.BackFace = dd.FrontFace;
    ok = ok && SUCCEEDED(dev->CreateDepthStencilState(&dd, &O.depth));
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ok = ok && SUCCEEDED(dev->CreateSamplerState(&sd, &O.samp));
    if (!ok) logf("settings panel: creating Direct3D 11 resources failed");
    return ok;
}

// The game's pipeline state that drawing the panel changes, saved before and put back after.
struct Saved {
    UINT nScissor, nView;
    D3D11_RECT scissor[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    D3D11_VIEWPORT view[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    ID3D11RasterizerState* rast;
    ID3D11BlendState* blend;
    FLOAT blendFactor[4];
    UINT sampleMask, stencilRef;
    ID3D11DepthStencilState* depth;
    ID3D11ShaderResourceView* srv;
    ID3D11SamplerState* samp;
    ID3D11PixelShader* ps;
    ID3D11VertexShader* vs;
    ID3D11GeometryShader* gs;
    ID3D11HullShader* hs;
    ID3D11DomainShader* ds;
    UINT nPsI, nVsI, nGsI, nHsI, nDsI;
    ID3D11ClassInstance *psI[256], *vsI[256], *gsI[256], *hsI[256], *dsI[256];
    D3D11_PRIMITIVE_TOPOLOGY topo;
    ID3D11Buffer *ib, *vb;
    DXGI_FORMAT ibFormat;
    UINT ibOffset, vbStride, vbOffset;
    ID3D11InputLayout* il;
    ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    ID3D11DepthStencilView* dsv;
};

inline void save(ID3D11DeviceContext* c, Saved& s) {
    s.nScissor = s.nView = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    c->RSGetScissorRects(&s.nScissor, s.scissor);
    c->RSGetViewports(&s.nView, s.view);
    c->RSGetState(&s.rast);
    c->OMGetBlendState(&s.blend, s.blendFactor, &s.sampleMask);
    c->OMGetDepthStencilState(&s.depth, &s.stencilRef);
    c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, s.rtv, &s.dsv);
    c->PSGetShaderResources(0, 1, &s.srv);
    c->PSGetSamplers(0, 1, &s.samp);
    s.nPsI = s.nVsI = s.nGsI = s.nHsI = s.nDsI = 256;
    c->PSGetShader(&s.ps, s.psI, &s.nPsI);
    c->VSGetShader(&s.vs, s.vsI, &s.nVsI);
    c->GSGetShader(&s.gs, s.gsI, &s.nGsI);
    c->HSGetShader(&s.hs, s.hsI, &s.nHsI);
    c->DSGetShader(&s.ds, s.dsI, &s.nDsI);
    c->IAGetPrimitiveTopology(&s.topo);
    c->IAGetIndexBuffer(&s.ib, &s.ibFormat, &s.ibOffset);
    c->IAGetVertexBuffers(0, 1, &s.vb, &s.vbStride, &s.vbOffset);
    c->IAGetInputLayout(&s.il);
}

inline void restore(ID3D11DeviceContext* c, Saved& s) {
    c->RSSetScissorRects(s.nScissor, s.scissor);
    c->RSSetViewports(s.nView, s.view);
    c->RSSetState(s.rast); rel(s.rast);
    c->OMSetBlendState(s.blend, s.blendFactor, s.sampleMask); rel(s.blend);
    c->OMSetDepthStencilState(s.depth, s.stencilRef); rel(s.depth);
    UINT n = 0;                                          // bind back as many targets as were bound
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; i++) if (s.rtv[i]) n = i + 1;
    c->OMSetRenderTargets(n, s.rtv, s.dsv);
    for (auto*& r : s.rtv) rel(r);
    rel(s.dsv);
    c->PSSetShaderResources(0, 1, &s.srv); rel(s.srv);
    c->PSSetSamplers(0, 1, &s.samp); rel(s.samp);
    auto relI = [](ID3D11ClassInstance** a, UINT n) { for (UINT i = 0; i < n; i++) if (a[i]) a[i]->Release(); };
    c->PSSetShader(s.ps, s.psI, s.nPsI); rel(s.ps); relI(s.psI, s.nPsI);
    c->VSSetShader(s.vs, s.vsI, s.nVsI); rel(s.vs); relI(s.vsI, s.nVsI);
    c->GSSetShader(s.gs, s.gsI, s.nGsI); rel(s.gs); relI(s.gsI, s.nGsI);
    c->HSSetShader(s.hs, s.hsI, s.nHsI); rel(s.hs); relI(s.hsI, s.nHsI);
    c->DSSetShader(s.ds, s.dsI, s.nDsI); rel(s.ds); relI(s.dsI, s.nDsI);
    c->IASetPrimitiveTopology(s.topo);
    c->IASetIndexBuffer(s.ib, s.ibFormat, s.ibOffset); rel(s.ib);
    c->IASetVertexBuffers(0, 1, &s.vb, &s.vbStride, &s.vbOffset); rel(s.vb);
    c->IASetInputLayout(s.il); rel(s.il);
}

// The same for a Direct3D 12 swap chain. Takes over the reference to `dev`.
inline void onPresent12(IDXGISwapChain* sc, const DXGI_SWAP_CHAIN_DESC& scd, ID3D12Device* dev) {
    if (InterlockedExchange(&O.again, 0)) d12::D.sc = nullptr;   // look its queue up again
    if (!d12::prepare(sc, dev, scd.BufferDesc.Format, kAlpha)) { giveUp("Direct3D 12 setup failed"); return; }
    if (InterlockedCompareExchange(&O.status, Drawing, Waiting) == Waiting)
        logf("settings panel: drawn in the game's frame (Direct3D 12, %ux%u, format %d)", scd.BufferDesc.Width,
             scd.BufferDesc.Height, (int)scd.BufferDesc.Format);
    if (!O.show) return;
    d12::Slot* slot = d12::nextSlot();                   // may wait: not under cs
    if (!slot) return;
    EnterCriticalSection(&O.cs);
    int x = O.x, y = O.y, w = O.w, h = O.h, cw = O.cw, ch = O.ch, pw = O.pw, ph = O.ph;
    bool show = O.show && O.pix && pw > 0 && ph > 0 && d12::upload(*slot, O.pix, pw, ph, O.version);
    LeaveCriticalSection(&O.cs);
    if (!show) return;
    HRESULT hr = d12::draw(sc, *slot, pw, ph, x, y, w, h, cw, ch);
    if (FAILED(hr) && O.errors++ < 5) logf("settings panel: Direct3D 12 drawing failed 0x%08lX", (unsigned long)hr);
}

// Called from the Present hook (the game's render thread) for every frame of every Direct3D 11 / 12 swap chain.
inline void onPresent(IDXGISwapChain* sc) {
    LONG st = O.status;
    if (st != Waiting && st != Drawing) return;
    HWND game = O.game;
    DXGI_SWAP_CHAIN_DESC scd;
    if (!game || FAILED(sc->GetDesc(&scd)) || GetAncestor(scd.OutputWindow, GA_ROOT) != GetAncestor(game, GA_ROOT))
        return;                                          // some other window's swap chain
    ID3D11Device* dev = nullptr;
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), (void**)&dev)) || !dev) {
        ID3D12Device* dev12 = nullptr;
        if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D12Device), (void**)&dev12)) && dev12) onPresent12(sc, scd, dev12);
        else giveUp("the game window's swap chain isn't Direct3D 11 or 12");
        return;
    }
    if (dev != O.dev) {                                  // first frame, or the game made a new device
        releaseAll();
        O.dev = dev;                                     // keeps the reference GetDevice gave
        if (!create(dev)) { releaseAll(); giveUp("Direct3D 11 setup failed"); return; }
    } else {
        dev->Release();
    }
    if (InterlockedCompareExchange(&O.status, Drawing, Waiting) == Waiting)
        logf("settings panel: drawn in the game's frame (Direct3D 11, %ux%u, format %d)", scd.BufferDesc.Width,
             scd.BufferDesc.Height, (int)scd.BufferDesc.Format);
    ID3D11DeviceContext* ctx = nullptr;
    O.dev->GetImmediateContext(&ctx);
    bool show;
    int x, y, w, h, cw, ch;
    EnterCriticalSection(&O.cs);
    show = O.show && O.pix && O.pw > 0 && O.ph > 0;
    x = O.x; y = O.y; w = O.w; h = O.h; cw = O.cw; ch = O.ch;
    if (show && O.version != O.texVersion) {            // new picture: into the texture
        if (O.pw != O.tw || O.ph != O.th) {
            rel(O.srv); rel(O.tex);
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = O.pw; td.Height = O.ph; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;      // GDI's BGRX bytes; the pixel shader swaps them back
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DYNAMIC;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (SUCCEEDED(O.dev->CreateTexture2D(&td, nullptr, &O.tex)) &&
                SUCCEEDED(O.dev->CreateShaderResourceView(O.tex, nullptr, &O.srv))) { O.tw = O.pw; O.th = O.ph; }
            else { rel(O.srv); rel(O.tex); O.tw = O.th = 0; }
        }
        D3D11_MAPPED_SUBRESOURCE m;
        if (O.tex && SUCCEEDED(ctx->Map(O.tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            for (int r = 0; r < O.ph; r++) memcpy((char*)m.pData + (size_t)r * m.RowPitch, O.pix + (size_t)r * O.pw, O.pw * 4);
            ctx->Unmap(O.tex, 0);
            O.texVersion = O.version;
        }
    }
    LeaveCriticalSection(&O.cs);
    if (!show || !O.srv) { ctx->Release(); return; }
    ID3D11Texture2D* bb = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)) || !bb ||
        FAILED(O.dev->CreateRenderTargetView(bb, nullptr, &rtv))) {
        if (O.errors++ < 5) logf("settings panel: no render target for the back buffer");
        rel(bb); ctx->Release();
        return;
    }
    D3D11_TEXTURE2D_DESC bd;
    bb->GetDesc(&bd);
    bb->Release();
    // client pixels -> back-buffer pixels (the same unless the game renders at another size) -> clip space
    float sx = (float)bd.Width / (cw > 0 ? cw : 1), sy = (float)bd.Height / (ch > 0 ? ch : 1);
    float x0 = floorf(x * sx + 0.5f), y0 = floorf(y * sy + 0.5f);
    float x1 = x0 + floorf(w * sx + 0.5f), y1 = y0 + floorf(h * sy + 0.5f);
    auto nx = [&](float v) { return v / bd.Width * 2 - 1; };
    auto ny = [&](float v) { return 1 - v / bd.Height * 2; };
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx->Map(O.vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        float u1 = (float)w / O.tw, v1 = (float)h / O.th;
        float q[16] = {nx(x0), ny(y0), 0, 0,  nx(x1), ny(y0), u1, 0,  nx(x0), ny(y1), 0, v1,  nx(x1), ny(y1), u1, v1};
        memcpy(m.pData, q, sizeof q);
        ctx->Unmap(O.vb, 0);
    }
    static Saved s;                                      // only the render thread gets here
    save(ctx, s);
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp = {0, 0, (float)bd.Width, (float)bd.Height, 0, 1};
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(O.rast);
    const float bf[4] = {0, 0, 0, 0};
    ctx->OMSetBlendState(O.blend, bf, 0xFFFFFFFF);
    ctx->OMSetDepthStencilState(O.depth, 0);
    UINT stride = 4 * sizeof(float), off = 0;
    ctx->IASetInputLayout(O.il);
    ctx->IASetVertexBuffers(0, 1, &O.vb, &stride, &off);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->VSSetShader(O.vs, nullptr, 0);
    ctx->PSSetShader(O.ps, nullptr, 0);
    ctx->GSSetShader(nullptr, nullptr, 0);
    ctx->HSSetShader(nullptr, nullptr, 0);
    ctx->DSSetShader(nullptr, nullptr, 0);
    ctx->PSSetShaderResources(0, 1, &O.srv);
    ctx->PSSetSamplers(0, 1, &O.samp);
    ctx->Draw(4, 0);
    restore(ctx, s);
    rtv->Release();
    ctx->Release();
}

inline void guardedPresent(IDXGISwapChain* sc) {
    __try { onPresent(sc); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        if (O.errors++ < 5) logf("settings panel: exception 0x%08lX drawing in the game's frame", GetExceptionCode());
        giveUp("exception");
    }
}

inline HRESULT STDMETHODCALLTYPE hookPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (!(flags & DXGI_PRESENT_TEST)) guardedPresent(sc);
    return O.present(sc, sync, flags);
}
inline HRESULT STDMETHODCALLTYPE hookPresent1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p) {
    if (!(flags & DXGI_PRESENT_TEST)) guardedPresent(sc);
    return O.present1(sc, sync, flags, p);
}

inline bool patch(void** slot, void* hook, void** orig) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *orig = *slot;
    InterlockedExchangePointer(slot, hook);
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

// Puts the hooks into the swap chains' method table, or takes them out. Game thread.
// They must not stay in while the game makes a swap chain: Steam's overlay then patches the start of whatever function the
// table holds, so it would patch ours as well as the real one behind it, and the two would call each other without end (a
// crash in the panel test, a black screen in Cyberpunk 2077). So they are in only while the panel shows.
inline void setHook(bool on) {
    if (on == O.hooked || !O.slot) return;
    if (on) {
        InterlockedExchange(&O.again, 1);
        O.waitSince = GetTickCount();
        O.waitUpdates = 0;
        if (!patch(O.slot, (void*)hookPresent, (void**)&O.present)) { giveUp("hooking Present failed"); return; }
        if (O.slot1 && !patch(O.slot1, (void*)hookPresent1, (void**)&O.present1)) O.slot1 = nullptr;
        O.hooked = true;
        return;
    }
    // Someone else's hook on top of ours: left in, or theirs would be lost. Hidden, it draws nothing.
    if (*O.slot != (void*)hookPresent || (O.slot1 && *O.slot1 != (void*)hookPresent1)) return;
    void* was;
    if (!patch(O.slot, (void*)O.present, &was)) return;
    if (O.slot1) patch(O.slot1, (void*)O.present1, &was);
    O.hooked = false;
}

// Nvidia Streamline (DLSS frame generation, Reflex) wraps every swap chain in an object of its own, which doesn't hold the
// Direct3D 12 queue. The real one behind it presents every frame, generated ones too: that's the one to hook.
inline IDXGISwapChain* unwrapped(IDXGISwapChain* sc) {   // takes over the reference
    HMODULE sl = GetModuleHandleW(L"sl.interposer.dll");
    auto native = sl ? (int (*)(void*, void**))GetProcAddress(sl, "slGetNativeInterface") : nullptr;
    IDXGISwapChain* real = nullptr;
    if (!native || native(sc, (void**)&real) != 0 || !real) return sc;
    if (real != sc) logf("settings panel: Streamline's swap chain unwrapped");
    sc->Release();                                       // `real` has a reference of its own, also when it is `sc`
    return real;
}

// Finds the swap chain's methods with a throw-away device + swap chain on a hidden window: where Present / Present1 are in
// the shared method table (every swap chain of the process uses it), for setHook. Own thread, so the game doesn't wait
// for the device to be made.
inline DWORD WINAPI installThread(void*) {
    HMODULE d3d = GetModuleHandleW(L"d3d11.dll");
    if (!d3d && GetModuleHandleW(L"d3d12.dll")) {        // a Direct3D 12 game's swap chain has the same method table
        wchar_t path[MAX_PATH];
        GetSystemDirectoryW(path, MAX_PATH);
        wcscat_s(path, L"\\d3d11.dll");
        d3d = LoadLibraryW(path);
    }
    auto createFn = d3d ? (PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN)GetProcAddress(d3d, "D3D11CreateDeviceAndSwapChain") : nullptr;
    if (!createFn) { giveUp("the game hasn't loaded Direct3D 11 or 12"); return 0; }
    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"viewpoint-freecam-d3d";
    RegisterClassW(&wc);
    HWND wnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, wc.hInstance, nullptr);
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferDesc.Width = sd.BufferDesc.Height = 8;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 1;
    sd.OutputWindow = wnd;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    HRESULT hr = E_FAIL;
    const D3D_DRIVER_TYPE types[] = {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP};
    for (D3D_DRIVER_TYPE t : types) {
        hr = createFn(nullptr, t, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, nullptr);
        if (SUCCEEDED(hr)) break;
    }
    bool ok = false;
    if (SUCCEEDED(hr) && sc) {
        sc = unwrapped(sc);
        void** vt = *(void***)sc;
        O.slot = &vt[8];
        IDXGISwapChain1* sc1 = nullptr;
        if (SUCCEEDED(sc->QueryInterface(__uuidof(IDXGISwapChain1), (void**)&sc1)) && sc1) {
            O.slot1 = &(*(void***)sc1)[22];
            sc1->Release();
        }
        ok = true;
        logf("settings panel: Present found (dxgi table %p%s)", vt, O.slot1 ? ", Present1 too" : "");
    }
    rel(sc); rel(dev);
    if (wnd) DestroyWindow(wnd);
    if (!ok) { giveUp("Present not found"); return 0; }
    O.waitSince = GetTickCount();
    InterlockedExchange(&O.status, Waiting);
    return 0;
}

inline void install() {
    if (InterlockedCompareExchange(&O.status, Installing, NotInstalled) != NotInstalled) return;
    InitializeCriticalSection(&O.cs);
    if (O.vulkan) {                                      // the Vulkan layer is already in place: wait for its frame
        O.waitSince = GetTickCount();
        InterlockedExchange(&O.status, Waiting);
        return;
    }
    HANDLE t = CreateThread(nullptr, 0, installThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t); else giveUp("no thread");
}

}  // namespace ov

// ------------------------------------------------------------------ the surface (game thread)
struct Surface {
    SurfacePaint paint = nullptr;
    HWND wnd = nullptr, owner = nullptr;   // own-window route
    RECT at = {};
    bool dirty = true;                     // in-frame route: paint again before the next copy
    HDC mem = nullptr;                     // in-frame route: GDI paints into this DIB
    HBITMAP dib = nullptr;
    HGDIOBJ oldBmp = nullptr;
    unsigned* bits = nullptr;
    int dw = 0, dh = 0;
    bool shown = false;                    // in-frame route: shown last frame
};
inline Surface S;

inline void surfaceRedraw() {
    S.dirty = true;
    if (S.wnd && IsWindowVisible(S.wnd)) InvalidateRect(S.wnd, nullptr, FALSE);
}

inline LRESULT CALLBACK surfaceProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        if (S.paint) S.paint(mem, rc.right, rc.bottom);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCHITTEST: return HTTRANSPARENT;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

inline void surfaceHideWindow() { if (S.wnd && IsWindowVisible(S.wnd)) ShowWindow(S.wnd, SW_HIDE); }

// In-frame route: paints into the DIB when needed and hands the picture and its place to the Present hook.
inline void surfaceToFrame(HWND game, bool show, int x, int y, int w, int h) {
    RECT cr;
    GetClientRect(game, &cr);
    if (show && !S.shown) S.dirty = true;               // rows may have changed while hidden
    S.shown = show;
    if (show && (S.dirty || w != S.dw || h != S.dh)) {
        if (w != S.dw || h != S.dh || !S.mem) {
            if (S.mem) { SelectObject(S.mem, S.oldBmp); DeleteObject(S.dib); DeleteDC(S.mem); S.mem = nullptr; }
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof bi.bmiHeader;
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h;                  // top-down
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            void* bits = nullptr;
            S.dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!S.dib) return;
            S.mem = CreateCompatibleDC(nullptr);
            S.oldBmp = SelectObject(S.mem, S.dib);
            S.bits = (unsigned*)bits;
            S.dw = w; S.dh = h;
        }
        if (S.paint) S.paint(S.mem, w, h);
        GdiFlush();
        S.dirty = false;
        EnterCriticalSection(&ov::O.cs);
        if (ov::O.pw != w || ov::O.ph != h) {
            free(ov::O.pix);
            ov::O.pix = (unsigned*)malloc((size_t)w * h * 4);
            ov::O.pw = ov::O.pix ? w : 0;
            ov::O.ph = ov::O.pix ? h : 0;
        }
        if (ov::O.pix) memcpy(ov::O.pix, S.bits, (size_t)w * h * 4);
        ov::O.version++;
        LeaveCriticalSection(&ov::O.cs);
    }
    EnterCriticalSection(&ov::O.cs);
    ov::O.show = show;
    ov::O.x = x; ov::O.y = y; ov::O.w = w; ov::O.h = h;
    ov::O.cw = cr.right; ov::O.ch = cr.bottom;
    LeaveCriticalSection(&ov::O.cs);
}

// Shows the panel (w x h, painted by `paint`) at (x, y) in `game`'s client area, or hides it (show = false). Game
// thread, once a frame.
inline void surfaceUpdate(HWND game, bool show, int x, int y, int w, int h, SurfacePaint paint) {
    S.paint = paint;
    show = show && game && !IsIconic(game) && w > 0 && h > 0;
    LONG st = ov::O.status;
    if (K.panelInFrame && game && (show || ov::O.vulkan) && st == ov::NotInstalled) { ov::install(); st = ov::O.status; }
    if (st == ov::Waiting || st == ov::Drawing || ov::O.hooked) {
        ov::setHook(show && K.panelInFrame && st != ov::Unavailable);
        st = ov::O.status;
    }
    if (st == ov::Waiting && (show || ov::O.vulkan) && ++ov::O.waitUpdates > ov::kWaitUpdates && GetTickCount() - ov::O.waitSince > ov::kWaitMs)
        ov::giveUp(ov::O.vulkan ? "no Vulkan frame for the game window" : "no Direct3D 11 / 12 frame for the game window"),
            st = ov::O.status;
    bool frame = K.panelInFrame && st == ov::Drawing;
    bool waiting = K.panelInFrame && (st == ov::Installing || st == ov::Waiting);
    if (st == ov::Waiting || st == ov::Drawing) {        // the Vulkan layer needs the window even while hidden
        ov::O.game = game;
        surfaceToFrame(game, show && frame, x, y, w, h);
    }
    if (!show || frame || waiting) { surfaceHideWindow(); return; }
    if (S.wnd && S.owner != game) { DestroyWindow(S.wnd); S.wnd = nullptr; }   // game made a new window
    if (!S.wnd) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = surfaceProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"FreecamPanel";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        S.wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"FreecamPanel",
                                L"viewpoint-freecam", WS_POPUP, 0, 0, 10, 10, game, nullptr, wc.hInstance, nullptr);
        if (!S.wnd) { logf("settings panel: CreateWindowEx failed (%lu)", GetLastError()); return; }
        S.owner = game;
        S.at = {};
        SetLayeredWindowAttributes(S.wnd, 0, 220, LWA_ALPHA);
        logf("settings panel window %p created", S.wnd);
    }
    POINT o = {x, y};
    ClientToScreen(game, &o);
    RECT at = {o.x, o.y, o.x + w, o.y + h};
    // A game that raises its own window (after Alt+Tab) can leave the panel behind it. Normally the panel is the next window up.
    static DWORD looked;
    bool behind = false;
    if (GetTickCount() != looked) {
        looked = GetTickCount();
        HWND h = game;
        for (int i = 0; i < 2000 && h && h != S.wnd; i++) h = GetWindow(h, GW_HWNDPREV);
        behind = h != S.wnd;
        static bool said;
        if (behind && !said) { said = true; logf("settings panel: was behind the game, raised (said once)"); }
    }
    if (behind || memcmp(&at, &S.at, sizeof at) != 0 || !IsWindowVisible(S.wnd)) {
        S.at = at;
        bool top = (GetWindowLongW(game, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        SetWindowPos(S.wnd, top ? HWND_TOPMOST : HWND_TOP, at.left, at.top, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(S.wnd, nullptr, FALSE);
    }
}

}  // namespace fc
