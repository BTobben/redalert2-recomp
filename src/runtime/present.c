/*
 * The presenter: our own window, showing the game's picture through Direct3D 11.
 *
 * The game keeps running exactly as it does headless (host.c): its display is
 * virtual (no mode change, the primary is a system-memory surface the host
 * owns) and its windows are real but invisible. This window is the only thing
 * the player sees. Each vsync it copies the primary (host_frame), uploads it to
 * a texture and draws it letterboxed into the client area through a scaling
 * shader; it maps the player's mouse back into game coordinates and posts it
 * to whichever game window is under it, and passes keys to the game's focus.
 * SimCity 2000's frontend has the same shape; the shader and device code are
 * Gunman's present_d3d.c. docs/presenter.md has the reasoning.
 *
 *   F11, Alt+Enter   borderless fullscreen on the window's monitor
 *   F12              scaling: sharp-bilinear (default), smooth, CRT, nearest, integer
 *   F10, right-click on the bars   the settings menu (scaling, bars,
 *                    fullscreen, the game's resolution, battle info); kept in ra2.ini
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <windowsx.h>
#include <d3d11.h>
#include <dxgi.h>
#include <ctype.h>
#include <limits.h>
#include "supersampling.h"
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "battleinfo.h"
#include "battle_zoom.h"
#include "input.h"
#include "present.h"
#include "hdvox.h"
#include "mods.h"
#include "recomp_target.h"

int host_frame_overlay(uint32_t* base, uint32_t* ov, int maxw, int maxh, int* w, int* h,
                       int* dx, int* dy, int* dw, int* dh);   /* host.c: 1x base + 2x overlay */
HCURSOR host_menu_cursor(void);   /* host.c: the game's cursor, NULL while it draws its own */
HWND host_game_focus(void);       /* host.c: under Wine, the window the game gave the focus */
long host_frame_count(void);      /* host.c: blits into the primary so far */
int  host_under_wine(void);       /* host.c */

static const char* const k_mode_names[] = { "sharp", "smooth", "crt", "nearest", "integer" };
#define NMODES 5

typedef HRESULT (WINAPI *compile_fn)(LPCVOID, SIZE_T, LPCSTR, const void*, void*, LPCSTR, LPCSTR,
                                     UINT, UINT, ID3DBlob**, ID3DBlob**);

static const char k_hlsl[] =
"Texture2D t0 : register(t0);\n"
"SamplerState s_lin : register(s0);\n"
"SamplerState s_pt : register(s1);\n"
"cbuffer C : register(b0) { float2 src; float2 dst; int mode; int samples; int p1; int p2; float2 world; float2 cropPos; float2 cropSize; float2 picture; float4 hud; float2 cap; float2 pad; float4 jitter[4]; };\n"
"struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
"V vs(uint id : SV_VertexID) {\n"
"  V o; float2 p = float2((id << 1) & 2, id & 2);\n"
"  o.pos = float4(p * float2(2, -2) + float2(-1, 1), 0, 1); o.uv = p; return o;\n"
"}\n"
"float3 sharp(float2 uv, float2 displayScale) {\n"                       /* sharp-bilinear */
"  float2 scale = max(displayScale, 1.0);\n"
"  float2 texel = uv * src, fl = floor(texel), c = frac(texel) - 0.5;\n"
"  float2 range = 0.5 - 0.5 / scale;\n"
"  float2 f = (c - clamp(c, -range, range)) * scale + 0.5;\n"
"  return t0.Sample(s_lin, (fl + f) / src).rgb;\n"
"}\n"
"float3 crt(float2 uv, float2 px, float2 displayScale) {\n"
"  float k = saturate((displayScale.y - 1.5) / 1.5);\n"  /* scanlines fade in from 1.5x to 3x (moire below) */
"  float3 col = sharp(uv, displayScale);\n"
"  float d = frac(uv.y * src.y) - 0.5;\n"
"  float beam = lerp(1.0, exp(-d * d * 8.0) * 1.6, k);\n"
"  uint m = (uint)px.x % 3u;\n"
"  float3 mask = m == 0u ? float3(1.25, 0.87, 0.87) : m == 1u ? float3(0.87, 1.25, 0.87)\n"
"                                                  : float3(0.87, 0.87, 1.25);\n"
"  return col * beam * lerp(float3(1, 1, 1), mask, k);\n"
"}\n"
"float3 blur(float2 uv) {\n"   /* the bars: a soft, dark copy of the picture, from its ~32-wide mip (#38) */
"  float l = log2(max(src.x / 32.0, 1.0));\n"
"  float2 t = exp2(l) / src;\n"                       /* one texel of that mip */
"  float3 c = t0.SampleLevel(s_lin, uv + float2(-0.5, -0.5) * t, l).rgb\n"   /* 4 bilinear taps: a 3x3 tent; */
"           + t0.SampleLevel(s_lin, uv + float2( 0.5, -0.5) * t, l).rgb\n"   /* no loop, Wine's compiler */
"           + t0.SampleLevel(s_lin, uv + float2(-0.5,  0.5) * t, l).rgb\n"   /* won't unroll one */
"           + t0.SampleLevel(s_lin, uv + float2( 0.5,  0.5) * t, l).rgb;\n"
"  return c * 0.25 * 0.35;\n"
"}\n"
"float4 ps(V i) : SV_Target {\n"
"  float3 c;\n"
"  if (mode == 5) return float4(blur(i.uv), 1);\n"
"  float2 uv = i.uv, from = float2(0,0), area = float2(1,1);\n"
"  float2 at = float2(0,0), extent = float2(1,1);\n"
"  if (uv.x < world.x && uv.y < world.y) {\n"
"    from = cropPos; area = cropSize; extent = world;\n"
"  } else if (hud.z > 0) {\n"
"    if (uv.x >= world.x) {\n"
"      from.x = hud.x; area = float2(1 - hud.x, hud.z);\n"
"      at.x = world.x; extent.x = 1 - world.x;\n"
"    } else {\n"
"      from.y = hud.y; area.y = 1 - hud.y; at.y = world.y; extent.y = 1 - world.y;\n"
"      if (uv.x < world.x - cap.x) { area.x = hud.w - cap.y; extent.x = world.x - cap.x; }\n"
"      else { from.x = hud.x - cap.y; area.x = cap.y; at.x = world.x - cap.x; extent.x = cap.x; }\n"
"    }\n"
"  }\n"
"  float2 halfTexel = 0.5 / src;\n"
"  float2 lo = from + halfTexel, hi = from + area - halfTexel;\n"
"  uv = clamp(from + (uv - at) * area / extent, lo, hi);\n"
"  float2 zoomScale = extent / area;\n"
"  float2 displayScale = dst * zoomScale / src;\n"
"  float2 pictureScale = dst * zoomScale / picture;\n"
"  if (samples > 1 && i.uv.x < world.x && i.uv.y < world.y) {\n"
"    float2 step = 1.0 / (zoomScale * dst);\n"
"    float4 sum = float4(0,0,0,0);\n"
"    for (int j = 0; j < samples; ++j) {\n"
"      float2 offset = (j & 1) != 0 ? jitter[j / 2].zw : jitter[j / 2].xy;\n"
"      float4 tap = t0.SampleLevel(s_pt, clamp(uv + offset * step, lo, hi), 0);\n"
"      sum += float4(mode == 6 ? tap.rgb * tap.a : tap.rgb, tap.a);\n"
"    }\n"
"    if (mode == 6) return float4(sum.rgb / max(sum.a, 0.00001), sum.a / samples);\n"
"    return float4(sum.rgb / samples, 1);\n"
"  }\n"
"  if (pictureScale.x < 1.0 || pictureScale.y < 1.0) {\n"
"    if (mode == 6) return t0.Sample(s_lin, uv);\n"
"    float2 step = max(0.5 / displayScale - 0.5, 0) / src;\n"
"    float3 sum = t0.Sample(s_lin, clamp(uv + float2(-step.x, -step.y), lo, hi)).rgb\n"
"               + t0.Sample(s_lin, clamp(uv + float2( step.x, -step.y), lo, hi)).rgb\n"
"               + t0.Sample(s_lin, clamp(uv + float2(-step.x,  step.y), lo, hi)).rgb\n"
"               + t0.Sample(s_lin, clamp(uv + float2( step.x,  step.y), lo, hi)).rgb;\n"
"    return float4(sum * 0.25, 1);\n"
"  }\n"
"  if (mode == 6) return t0.Sample(s_pt, uv);\n"    /* HD overlay: point, keep alpha */
"  if (mode == 0) c = sharp(uv, displayScale);\n"
"  else if (mode == 1) c = t0.Sample(s_lin, uv).rgb;\n"
"  else if (mode == 2) c = crt(uv, i.pos.xy, displayScale);\n"
"  else c = t0.Sample(s_pt, uv).rgb;\n"
"  return float4(saturate(c), 1);\n"
"}\n";

typedef struct {
    float src[2], dst[2];
    int mode, samples, padding[2];
    float world[2], crop_pos[2], crop_size[2], picture[2];
    float hud[4], cap[2], hud_padding[2];
    float jitter[RENDER_SAMPLE_MAX][2];
} present_constants;

static struct {
    HWND hwnd;
    ID3D11Device* dev;
    ID3D11DeviceContext* ctx;
    IDXGISwapChain* sc;
    ID3D11RenderTargetView* rtv;
    ID3D11VertexShader* vs;
    ID3D11PixelShader* ps;
    ID3D11SamplerState* samp[2];
    ID3D11Buffer* cb;
    ID3D11Texture2D* tex;
    ID3D11ShaderResourceView* srv;      /* the picture, full size only */
    ID3D11ShaderResourceView* srv_mips; /* all its mips, for the bars' blur */
    int tw, th;                 /* texture size */
    int cw, ch;                 /* swap chain size */
    ID3D11BlendState* blend;    /* alpha blend for the HD overlay */
    ID3D11Texture2D* ov_tex;    /* the 2x HD overlay */
    ID3D11ShaderResourceView* ov_srv;
    int ow, oh;
} d;

static int g_mode;                       /* index into k_mode_names */
static int g_bars = 1;                   /* the bars beside a letterboxed picture: 0 black, 1 blurred */
/* Modern controls (docs/modern-controls.md). The window procedure
 * latches what the game's hooks need from the real mouse messages: */
static volatile LONG g_modern_controls;  /* opt-in battlefield semantics */
static volatile LONG g_modern_left_double_click_at;    /* tick of a battlefield double-click */
static volatile LONG g_modern_left_double_click_shift; /* ... made with Shift held */
static volatile LONG g_modern_shift_box_select;        /* Shift held during the left press */
static volatile LONG g_modern_shift_box_dragged;       /* the left press became a drag */
static POINT g_modern_left_press;        /* client point of the left press (window thread only) */
/* and the game thread's own state, for the click being handled: */
static int g_modern_skip_selection_clear; /* the click adds to the selection */
static int g_modern_type_select;         /* the click selects every visible unit of its type */
static int g_modern_box_shift;           /* the box-selection clear was skipped for Shift */
static int g_modern_box_mode;            /* what the box walk's Select() does: MODERN_BOX_* */
static int g_modern_box_objects, g_modern_box_unselected; /* counted by the dry run */
static int g_modern_right_click;         /* set while a routed right-up is resolved */
static int g_modern_right_gesture;       /* right-down is awaiting click vs. drag */
static int g_modern_right_pending;       /* synthetic left-up sent, native right-down next */
static int g_modern_right_drag;          /* native right-drag camera pan is active */
static int g_modern_suppress_left_release;   /* the handoff release must not issue a click */
static int g_modern_suppress_right_deselect; /* a pan release must not clear selection */
static POINT g_modern_right_origin;      /* screen point of the right press */
static volatile LONG g_controls_forced = -1;   /* --controls: wins over ra2.ini */
static volatile LONG g_modern_middle_pan;      /* the next right-down is a middle-drag's: pan at once */
static volatile LONG g_attack_move_request;    /* ATTACK_MOVE_ARM / _CANCEL, taken on the game thread */
static int g_attack_move_eat_right;      /* a right press cancelled attack-move: its release too */
static volatile LONG g_gw = 800, g_gh = 600;   /* the game's picture, last frame */
static RECT g_dst;                       /* where it is drawn in the client area */
static int g_cut_at, g_cut_w;            /* a menu's black band left out, in game x (cut_menu_band) */
#define SIDEBAR_W BATTLE_SIDEBAR_W
#define UI_BAR_H BATTLE_BAR_H
static volatile LONG zoom_percent = 150;
#ifdef RA2_TARGET_GAME
static battle_hud g_hud;                /* latest displayed HUD, on the window thread */
static battle_crop g_world_crop;          /* latest displayed crop, on the window thread */
static int g_crop_percent;
static volatile LONG g_display_samples;
static POINT g_zoom_anchor = {-1, -1};
static DECLSPEC_ALIGN(8) volatile LONG64 g_radar_crop, g_scroll_point;
static void zoom_constants(present_constants *constants, int w, int h);
static int rendered_sidebar_height(int height);
#else
static POINT ui_to_game(POINT p);
static volatile LONG g_ui_drawn = 1;
#endif
static void forward_mouse(UINT m, WPARAM w, int x, int y);
static int g_fullscreen;
static RECT g_windowed;                  /* the window's rect before fullscreen */
static HWND g_capture_target;            /* the game window a held button went to */
static HWND g_present_hwnd;              /* this window, for present_real_mouse */
#define WM_BATTLE_ZOOM (WM_APP + 0x41)
#define WM_REAL_MOUSE (WM_APP + 0x10)    /* + (message - WM_MOUSEFIRST): lParam is a screen point */
static POINT g_capture_off;              /* game point -> that window's client */
static int g_selftest;                   /* --selftest-input: no window, the real cursor left alone */

/* ---- attack-move (docs/modern-controls.md) --------------------------------
 * Both games have one: the order Yuri's Revenge's command bar button gives
 * (UICmnds.cpp; 'attack_move_arm' in run_lift.py). Arming it sets a flag the
 * game reads when the next click turns into an order, and a Move becomes
 * mission AttackMove. Modern controls put it on a key; the arming itself runs
 * on the game thread, from the battlefield mouse hook. */
enum { ATTACK_MOVE_ARM = 1, ATTACK_MOVE_CANCEL = 2 };

int ra2_modern_controls(void);

static int attack_move_armed(void) {
    return *(volatile uint8_t*)(uintptr_t)RA2_ATTACK_MOVE_FLAG_VA != 0;
}

/* A key-down in Modern controls, from the presenter or a script: 1 if it was
 * taken. The attack-move key arms, Esc cancels (and still reaches the game). */
int ra2_modern_key(int vk, int repeat) {
    if (!ra2_modern_controls() || host_menu_cursor()) return 0;    /* not in a battle */
    if (input_key_is(KEY_ATTACKMOVE, vk)) {
        if (!repeat) {
            InterlockedExchange(&g_attack_move_request, ATTACK_MOVE_ARM);
            fprintf(stderr, "[modern] attack-move key 0x%X\n", vk);
        }
        return 1;
    }
    if (vk == VK_ESCAPE && attack_move_armed()) InterlockedExchange(&g_attack_move_request, ATTACK_MOVE_CANCEL);
    return 0;
}

/* The game thread's half, from the battlefield mouse hook: what the key asked. */
int ra2_modern_attack_move_request(void) {
    int r = (int)InterlockedExchange(&g_attack_move_request, 0);
    if (r == ATTACK_MOVE_CANCEL) fprintf(stderr, "[modern] attack-move cancelled\n");
    return r;
}

void present_force_controls(const char* name) {
    InterlockedExchange(&g_controls_forced, !_stricmp(name, "modern"));
    InterlockedExchange(&g_modern_controls, g_controls_forced);
}

/* A test aid: in a scripted run, log the damage the player's side deals
 * (ObjectClass::ReceiveDamage's attacking house), so a playtest can tell an
 * attack-move that fought on the way from a move that did not. */
void ra2_hit_logged(uint32_t victim, uint32_t house, uint32_t player, uint32_t mission) {
    static volatile LONG n[33];             /* per attacker mission; the last for any other */
    if (!input_scripted() || !house || house != player) return;
    LONG k = InterlockedIncrement(&n[mission < 32 ? mission : 32]);
    if (k <= 3 || k % 50 == 0)
        fprintf(stderr, "[hit] the player's side hit object %08X: attacker mission %d (%ld)\n", victim,
                (int)mission, k);
}

/* ---- Direct3D 11 --------------------------------------------------------- */

static int d3d_init(HWND hw) {
    DXGI_SWAP_CHAIN_DESC sd = {0};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hw;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_10_0;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &fl, 1,
                                               D3D11_SDK_VERSION, &sd, &d.sc, &d.dev, NULL, &d.ctx);
    if (FAILED(hr))       /* no usable GPU: WARP is still a Direct3D pipeline */
        hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, &fl, 1,
                                           D3D11_SDK_VERSION, &sd, &d.sc, &d.dev, NULL, &d.ctx);
    if (FAILED(hr)) { fprintf(stderr, "[present] no Direct3D 11 device: 0x%08lX\n", hr); return 0; }
    IDXGIFactory* f = NULL;     /* Alt+Enter is ours (borderless), not DXGI's exclusive mode */
    if (SUCCEEDED(IDXGISwapChain_GetParent(d.sc, &IID_IDXGIFactory, (void**)&f))) {
        IDXGIFactory_MakeWindowAssociation(f, hw, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        IDXGIFactory_Release(f);
    }
    HMODULE dc = LoadLibraryA("d3dcompiler_47.dll");
    compile_fn compile = dc ? (compile_fn)GetProcAddress(dc, "D3DCompile") : NULL;
    ID3DBlob *vb = NULL, *pb = NULL, *err = NULL;
    if (!compile) { fprintf(stderr, "[present] d3dcompiler_47.dll missing\n"); return 0; }
    hr = compile(k_hlsl, sizeof k_hlsl - 1, "present", NULL, NULL, "vs", "vs_4_0", 0, 0, &vb, &err);
    if (SUCCEEDED(hr))
        hr = compile(k_hlsl, sizeof k_hlsl - 1, "present", NULL, NULL, "ps", "ps_4_0", 0, 0, &pb, &err);
    if (FAILED(hr)) {
        fprintf(stderr, "[present] shader: %s\n", err ? (const char*)ID3D10Blob_GetBufferPointer(err) : "?");
        return 0;
    }
    ID3D11Device_CreateVertexShader(d.dev, ID3D10Blob_GetBufferPointer(vb), ID3D10Blob_GetBufferSize(vb), NULL, &d.vs);
    ID3D11Device_CreatePixelShader(d.dev, ID3D10Blob_GetBufferPointer(pb), ID3D10Blob_GetBufferSize(pb), NULL, &d.ps);
    ID3D10Blob_Release(vb);
    ID3D10Blob_Release(pb);
    D3D11_SAMPLER_DESC s = {0};
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    ID3D11Device_CreateSamplerState(d.dev, &s, &d.samp[0]);
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    ID3D11Device_CreateSamplerState(d.dev, &s, &d.samp[1]);
    D3D11_BLEND_DESC bl = {0};                           /* over the 1x base: src.a, 1-src.a */
    bl.RenderTarget[0].BlendEnable = TRUE;
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11Device_CreateBlendState(d.dev, &bl, &d.blend);
    D3D11_BUFFER_DESC b = {0};
    b.ByteWidth = sizeof(present_constants);
    b.Usage = D3D11_USAGE_DEFAULT;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Device_CreateBuffer(d.dev, &b, NULL, &d.cb);
    d.hwnd = hw;
    return 1;
}

/* Where a gw x gh picture goes in a cw x ch client area: centred, aspect kept,
 * and for "integer" a whole multiple (at least 1x). */
static RECT fit(int cw, int ch, int gw, int gh, int integer) {
    RECT r;
    int w, h;
    int k = cw / gw < ch / gh ? cw / gw : ch / gh;
    if (integer && k > 0) {
        w = gw * k, h = gh * k;
    } else if ((long long)cw * gh > (long long)ch * gw) {
        h = ch, w = (int)((long long)ch * gw / gh);
    } else {
        w = cw, h = (int)((long long)cw * gh / gw);
    }
    r.left = (cw - w) / 2, r.top = (ch - h) / 2;
    r.right = r.left + w, r.bottom = r.top + h;
    return r;
}

static void draw(const uint32_t* frame, int gw, int gh,
                 const uint32_t* ov, int ow, int oh, int odx, int ody, int odw, int odh) {
    RECT cr;
    GetClientRect(d.hwnd, &cr);
    int cw = cr.right > 0 ? cr.right : 1, ch = cr.bottom > 0 ? cr.bottom : 1;
    if (!d.tex || d.tw != gw || d.th != gh) {
        if (d.srv) ID3D11ShaderResourceView_Release(d.srv);
        if (d.srv_mips) ID3D11ShaderResourceView_Release(d.srv_mips);
        if (d.tex) ID3D11Texture2D_Release(d.tex);
        /* A full mip chain, so the bars can blur from a tiny copy (#38). BGRA,
         * not BGRX: mip generation needs a render-target format. */
        D3D11_TEXTURE2D_DESC td = {0};
        td.Width = gw; td.Height = gh; td.MipLevels = 0; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ID3D11Device_CreateTexture2D(d.dev, &td, NULL, &d.tex);
        D3D11_SHADER_RESOURCE_VIEW_DESC sv = {0};
        sv.Format = td.Format; sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sv.Texture2D.MipLevels = 1;                     /* the picture itself samples mip 0 only */
        ID3D11Device_CreateShaderResourceView(d.dev, (ID3D11Resource*)d.tex, &sv, &d.srv);
        ID3D11Device_CreateShaderResourceView(d.dev, (ID3D11Resource*)d.tex, NULL, &d.srv_mips);
        d.tw = gw, d.th = gh;
        fprintf(stderr, "[present] picture %dx%d\n", gw, gh);
    }
    ID3D11DeviceContext_UpdateSubresource(d.ctx, (ID3D11Resource*)d.tex, 0, NULL, frame, gw * 4, 0);
    if (!d.rtv || cw != d.cw || ch != d.ch) {
        if (d.rtv) { ID3D11RenderTargetView_Release(d.rtv); d.rtv = NULL; }
        ID3D11DeviceContext_OMSetRenderTargets(d.ctx, 0, NULL, NULL);
        if (FAILED(IDXGISwapChain_ResizeBuffers(d.sc, 0, cw, ch, DXGI_FORMAT_UNKNOWN, 0))) return;
        ID3D11Texture2D* back = NULL;
        IDXGISwapChain_GetBuffer(d.sc, 0, &IID_ID3D11Texture2D, (void**)&back);
        ID3D11Device_CreateRenderTargetView(d.dev, (ID3D11Resource*)back, NULL, &d.rtv);
        ID3D11Texture2D_Release(back);
        d.cw = cw, d.ch = ch;
    }
    RECT r = fit(cw, ch, gw, gh, g_mode == 4);
    g_dst = r;
    present_constants c = {
        { (float)gw, (float)gh }, { (float)(r.right - r.left), (float)(r.bottom - r.top) },
        g_mode == 4 ? 3 : g_mode };
    c.picture[0] = (float)gw;
    c.picture[1] = (float)gh;
#ifdef RA2_TARGET_GAME
    zoom_constants(&c, gw, gh);
#endif
    ID3D11DeviceContext_UpdateSubresource(d.ctx, (ID3D11Resource*)d.cb, 0, NULL, &c, 0, 0);
    static const float black[4] = { 0, 0, 0, 1 };
    ID3D11DeviceContext_ClearRenderTargetView(d.ctx, d.rtv, black);
    ID3D11DeviceContext_OMSetRenderTargets(d.ctx, 1, &d.rtv, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(d.ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(d.ctx, d.vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(d.ctx, d.ps, NULL, 0);
    ID3D11DeviceContext_PSSetShaderResources(d.ctx, 0, 1, &d.srv);
    ID3D11DeviceContext_PSSetSamplers(d.ctx, 0, 2, d.samp);
    ID3D11DeviceContext_PSSetConstantBuffers(d.ctx, 0, 1, &d.cb);
    /* The bars: the 4:3 menus in a 16:9 window leave two, and a soft dark copy
     * of the picture stretched over the whole client reads as a frame where
     * black reads as a hole. Drawn first; the picture goes on top. */
    if (g_bars && (r.left > 0 || r.top > 0)) {
        present_constants cb = {
            { (float)gw, (float)gh }, { (float)cw, (float)ch }, 5 };
        D3D11_VIEWPORT full = { 0, 0, (float)cw, (float)ch, 0, 1 };
        ID3D11DeviceContext_UpdateSubresource(d.ctx, (ID3D11Resource*)d.cb, 0, NULL, &cb, 0, 0);
        ID3D11DeviceContext_RSSetViewports(d.ctx, 1, &full);
        ID3D11DeviceContext_GenerateMips(d.ctx, d.srv_mips);
        ID3D11DeviceContext_PSSetShaderResources(d.ctx, 0, 1, &d.srv_mips);
        ID3D11DeviceContext_Draw(d.ctx, 3, 0);
        ID3D11DeviceContext_PSSetShaderResources(d.ctx, 0, 1, &d.srv);
        ID3D11DeviceContext_UpdateSubresource(d.ctx, (ID3D11Resource*)d.cb, 0, NULL, &c, 0, 0);
    }
    D3D11_VIEWPORT vp = { (float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top), 0, 1 };
    ID3D11DeviceContext_RSSetViewports(d.ctx, 1, &vp);
    ID3D11DeviceContext_Draw(d.ctx, 3, 0);
    /* The HD overlay: the units' 2x pixels, blended over the scaled 1x picture
     * in the same rect (docs/voxels.md). Point-sampled (mode 6, keeps alpha). */
    if (ov) {
        if (!d.ov_tex || d.ow != ow || d.oh != oh) {
            if (d.ov_srv) ID3D11ShaderResourceView_Release(d.ov_srv);
            if (d.ov_tex) ID3D11Texture2D_Release(d.ov_tex);
            D3D11_TEXTURE2D_DESC td = {0};
            td.Width = ow; td.Height = oh; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ID3D11Device_CreateTexture2D(d.dev, &td, NULL, &d.ov_tex);
            ID3D11Device_CreateShaderResourceView(d.dev, (ID3D11Resource*)d.ov_tex, NULL, &d.ov_srv);
            d.ow = ow, d.oh = oh;
            odx = ody = 0, odw = ow, odh = oh;       /* a new texture: upload all of it */
        }
        if (odw > 0 && odh > 0) {
            D3D11_BOX box = { odx, ody, 0, odx + odw, ody + odh, 1 };
            ID3D11DeviceContext_UpdateSubresource(d.ctx, (ID3D11Resource*)d.ov_tex, 0, &box,
                                                  ov + (size_t)ody * ow + odx, ow * 4, 0);
        }
        present_constants co = c;
        co.src[0] = (float)ow; co.src[1] = (float)oh; co.mode = 6;
        ID3D11DeviceContext_UpdateSubresource(d.ctx, (ID3D11Resource*)d.cb, 0, NULL, &co, 0, 0);
        ID3D11DeviceContext_PSSetShaderResources(d.ctx, 0, 1, &d.ov_srv);
        ID3D11DeviceContext_OMSetBlendState(d.ctx, d.blend, NULL, 0xFFFFFFFFu);
        ID3D11DeviceContext_Draw(d.ctx, 3, 0);        /* same viewport as the base */
        ID3D11DeviceContext_OMSetBlendState(d.ctx, NULL, NULL, 0xFFFFFFFFu);
    }
    IDXGISwapChain_Present(d.sc, 1, 0);               /* vsync paces this thread */
}

/* ---- input ---------------------------------------------------------------- */

/* A client point of this window in game coordinates, clamped to the picture:
 * in the letterbox bars the cursor sits on the picture's edge, which is where
 * the game's edge scrolling expects a player at the screen's edge. */
static POINT to_picture(int x, int y) {
    POINT p;
    int rw = g_dst.right - g_dst.left, rh = g_dst.bottom - g_dst.top;
    if (rw <= 0 || rh <= 0) { p.x = p.y = 0; return p; }
    p.x = (LONG)((2LL * (x - g_dst.left) + 1) * g_gw / (2LL * rw));
    p.y = (LONG)((2LL * (y - g_dst.top) + 1) * g_gh / (2LL * rh));
    if (p.x < 0) p.x = 0;
    if (p.y < 0) p.y = 0;
    if (p.x >= g_gw) p.x = g_gw - 1;
    if (p.y >= g_gh) p.y = g_gh - 1;
    return p;
}

#ifdef RA2_TARGET_GAME
/* The crop and last pointer are each published atomically to the simulation. */
static LONG64 pack_zoom(int a, int b, int c, int e) {
    return (LONG64)((uint64_t)(uint16_t)a | (uint64_t)(uint16_t)b << 16 |
                    (uint64_t)(uint16_t)c << 32 | (uint64_t)(uint16_t)e << 48);
}

static void publish_zoom(volatile LONG64 *slot, LONG64 value) {
    // The presenter is the sole writer; use the 64-bit CAS available on x86.
    LONG64 previous = InterlockedCompareExchange64(slot, 0, 0);
    InterlockedCompareExchange64(slot, value, previous);
}

void ra2_radar_viewport(int *center_x, int *center_y, int *width, int *height) {
    uint64_t value = (uint64_t)InterlockedCompareExchange64(&g_radar_crop, 0, 0);
    if (!value || host_menu_cursor()) return;
    int w = (uint16_t)(value >> 32), h = (uint16_t)(value >> 48);
    *center_x += (uint16_t)value + w / 2 - *width / 2;
    *center_y += (uint16_t)(value >> 16) + h / 2 - *height / 2;
    *width = w;
    *height = h;
}

void ra2_edge_scroll_pointer(int *x, int *y) {
    uint64_t value = (uint64_t)InterlockedCompareExchange64(&g_scroll_point, 0, 0);
    if (!value || host_menu_cursor() || *x != (uint16_t)(value >> 32) || *y != (uint16_t)(value >> 48))
        return;
    *x = (uint16_t)value;
    *y = (uint16_t)(value >> 16);
}

static int zoom_battle_active(void) {
    return !g_cut_w && !host_menu_cursor();
}

static int in_world(POINT p) {
    return p.x >= 0 && p.y >= 0 && p.x < g_hud.view.w && p.y < g_hud.view.h;
}

static int zoom_pointer(HWND window, POINT *result) {
    POINT client;
    if (!window || !GetCursorPos(&client) || !ScreenToClient(window, &client) ||
        !PtInRect(&g_dst, client) || !zoom_battle_active()) return 0;
    *result = to_picture(client.x, client.y);
    return in_world(*result);
}
#endif

static POINT to_game(int x, int y) {
    POINT p = to_picture(x, y);
#ifdef RA2_TARGET_GAME
    LONG64 edge_point = 0;
    if (g_hud.sidebar_h && zoom_battle_active()) {
        POINT raw = p;
        int x = p.x, y = p.y;
        battle_hud_to_game(g_hud, g_world_crop, &x, &y);
        p = (POINT){x, y};
        if (in_world(raw))
            edge_point = pack_zoom(battle_map_pixel(raw.x, g_hud.view.w, g_hud.world.w),
                                   battle_map_pixel(raw.y, g_hud.view.h, g_hud.world.h), p.x, p.y);
    }
    publish_zoom(&g_scroll_point, edge_point);
#endif
    if (g_cut_w && p.x >= g_cut_at) p.x += g_cut_w;
#ifdef RA2_TARGET_GAME
    return p;
#else
    return ui_to_game(p);
#endif
}

#ifdef RA2_TARGET_GAME
static void zoom_constants(present_constants *constants, int w, int h) {
    static int visible;
    if (!zoom_battle_active() || w <= SIDEBAR_W + UI_BAR_H || h <= UI_BAR_H) {
        if (visible) {
            publish_zoom(&g_radar_crop, 0);
            publish_zoom(&g_scroll_point, 0);
        }
        visible = 0;
        return;
    }
    battle_hud hud = battle_hud_layout(w, h, rendered_sidebar_height(h));
    int percent = (int)zoom_percent;
    int same_world = hud.world.w == g_hud.world.w && hud.world.h == g_hud.world.h;
    int same_view = hud.view.w == g_hud.view.w && hud.view.h == g_hud.view.h;
    if (!visible || !same_world || !same_view || percent != g_crop_percent) {
        battle_crop previous = same_world ? g_world_crop : hud.world;
        g_hud = hud;
        g_crop_percent = percent;
        double fx = 0.5, fy = 0.5;
        if (visible && same_world && same_view && in_world(g_zoom_anchor)) {
            fx = (g_zoom_anchor.x + 0.5) / hud.view.w;
            fy = (g_zoom_anchor.y + 0.5) / hud.view.h;
        }
        double ax = previous.x + fx * previous.w, ay = previous.y + fy * previous.h;
        g_world_crop = battle_zoom_crop(hud.world.w, hud.world.h, hud.view.w, hud.view.h, percent, ax, ay, fx, fy);
        LONG64 radar = g_world_crop.w != hud.world.w || g_world_crop.h != hud.world.h
            ? pack_zoom(g_world_crop.x, g_world_crop.y, g_world_crop.w, g_world_crop.h) : 0;
        g_zoom_anchor = (POINT){-1, -1};
        publish_zoom(&g_radar_crop, radar);
        publish_zoom(&g_scroll_point, 0);
        POINT client;
        if (!g_capture_target && !GetCapture() && GetForegroundWindow() == d.hwnd &&
            GetCursorPos(&client) && ScreenToClient(d.hwnd, &client) && PtInRect(&g_dst, client)) {
            WPARAM buttons = ((GetKeyState(VK_SHIFT) < 0) ? MK_SHIFT : 0)
                           | ((GetKeyState(VK_CONTROL) < 0) ? MK_CONTROL : 0);
            forward_mouse(WM_MOUSEMOVE, buttons, client.x, client.y);
        }
    }
    visible = 1;
    int samples = (int)InterlockedCompareExchange(&g_display_samples, 0, 0);
    if (samples > 1) {
        constants->samples = samples;
        for (int i = 0; i < samples; ++i)
            render_sample_offset(samples, i, &constants->jitter[i][0], &constants->jitter[i][1]);
    }
    if (percent > 100 || hud.sidebar_h != h || samples > 1) {
        constants->world[0] = (float)hud.view.w / w;
        constants->world[1] = (float)hud.view.h / h;
        constants->crop_pos[0] = (float)g_world_crop.x / w;
        constants->crop_pos[1] = (float)g_world_crop.y / h;
        constants->crop_size[0] = (float)g_world_crop.w / w;
        constants->crop_size[1] = (float)g_world_crop.h / h;
        if (hud.sidebar_h != h) {
            constants->hud[0] = (float)hud.world.w / w;
            constants->hud[1] = (float)hud.world.h / h;
            constants->hud[2] = (float)hud.sidebar_h / h;
            constants->hud[3] = (float)hud.bar_source_w / w;
            constants->cap[0] = (float)hud.bar_cap_w / w;
            constants->cap[1] = (float)BATTLE_BAR_H / w;
        }
    }
}
#endif

/* The deepest visible game window at a game point, and the point in its client
 * coordinates. A static control passes its clicks to the dialog under it, as
 * Windows does (HTTRANSPARENT): the campaign screen's emblems are statics. */
/* Search state for target_at: every visible window of the game's thread,
 * deepest wins. The main menu's dialog is not a direct child of the main
 * window, so asking the main window which child is under the point found
 * nothing and the click went to the main window. */
static struct { POINT real; HWND best; int best_depth; } g_hit;

static int depth_of(HWND h) {
    int n = 0;
    while ((h = GetParent(h)) != NULL && n < 32) n++;
    return n;
}

static BOOL CALLBACK hit_child(HWND h, LPARAM unused) {
    RECT r;
    char cls[16] = "";
    (void)unused;
    if (!IsWindowVisible(h) || !IsWindowEnabled(h) || !GetWindowRect(h, &r) || !PtInRect(&r, g_hit.real))
        return TRUE;
    GetClassNameA(h, cls, sizeof cls);
    if (!_stricmp(cls, "Static")) return TRUE;
    int dep = depth_of(h);
    if (dep >= g_hit.best_depth) g_hit.best = h, g_hit.best_depth = dep;
    return TRUE;
}

static BOOL CALLBACK hit_top(HWND h, LPARAM unused) {
    hit_child(h, unused);
    EnumChildWindows(h, hit_child, 0);
    return TRUE;
}

/* This thread is DPI aware and the game's windows are not: asked from here,
 * their rectangles come back in physical pixels (2x at 200%) and no button
 * contained the point. So the hit test runs in the game windows' own,
 * unaware, context. */
typedef void* (WINAPI *set_dpi_ctx_t)(void*);
static set_dpi_ctx_t g_set_dpi_ctx;

static HWND target_at(POINT gp, POINT* local) {
    void* was = g_set_dpi_ctx ? g_set_dpi_ctx((void*)(intptr_t)-1) : NULL;   /* DPI_AWARENESS_CONTEXT_UNAWARE */
    HWND t = NULL;
    POINT o = { 0, 0 };
    if (!g_input_hwnd) goto done;
    ClientToScreen(g_input_hwnd, &o);              /* the virtual screen's (0,0), really */
    g_hit.real.x = gp.x + o.x, g_hit.real.y = gp.y + o.y;
    /* A window holding the capture gets the mouse wherever it is, as on
     * Windows: an open combo list takes it and commits only on a press sent
     * to it, so a press posted to the row beneath never chose anything. */
    GUITHREADINFO gti = { sizeof gti };
    DWORD tid = GetWindowThreadProcessId(g_input_hwnd, NULL);
    if (GetGUIThreadInfo(tid, &gti) && gti.hwndCapture) {
        t = gti.hwndCapture;
    } else {
        g_hit.best = NULL, g_hit.best_depth = -1;
        EnumThreadWindows(tid, hit_top, 0);
        t = g_hit.best ? g_hit.best : g_input_hwnd;
    }
    *local = g_hit.real;
    ScreenToClient(t, local);
done:
    if (was) g_set_dpi_ctx(was);
    return t;
}

/* The game's menus in a battle (the pause menu and the screens it opens) are
 * laid out for the screen's height: the art at the left, as wide as makes a
 * 4:3 picture with the 168-pixel sidebar, and the sidebar at the right edge.
 * On a wider screen the band between them is black (issue 12). The presenter
 * leaves that band out, so the menu shows as 4:3 with bars like the main
 * menu, and a click right of the cut moves back across it. */

static BOOL CALLBACK find_dialog(HWND h, LPARAM found) {
    char cls[8] = "";
    if (h == g_input_hwnd || !IsWindowVisible(h)) return TRUE;
    GetClassNameA(h, cls, sizeof cls);
    if (strcmp(cls, "#32770")) return TRUE;
    *(int*)found = 1;
    return FALSE;
}

/* Cut the band out of a w x h picture at scale s (2 for the HD picture) in
 * place; the picture's new width. Between one menu and the next (the pause
 * menu opening a screen) no dialog is up for a few frames; the cut stays for
 * up to a second after the last one while the band is still black, so the
 * menu doesn't flash full width. */
static int cols_black(const uint32_t* f, int w, int h, int s, int x0, int x1) {
    for (int y = 0; y < h * s; y++)
        for (int x = x0 * s; x < x1 * s; x++)
            if (f[(size_t)y * w * s + x] & 0xFFFFFF) return 0;
    return 1;
}

static int band_black(const uint32_t* f, int w, int h, int s, int keep) {
    return cols_black(f, w, h, s, keep - SIDEBAR_W, w - SIDEBAR_W);
}

/* A battle's menu starts at the left edge, its art there in both games. Red
 * Alert 2 also shows its main menus at the game's size, an 800-wide dialog
 * centred with black at the left edge: cutting those moved them off centre,
 * and where one reached past the cut (1920x1080 and below) sliced it. */
static int menu_at_left_edge(const uint32_t* f, int w, int h, int s) {
    return !cols_black(f, w, h, s, 0, 32);
}

static int cut_menu_band(uint32_t* f, int w, int h, int s) {
    static DWORD last_dialog;
    int keep = h * 4 / 3, found = 0;
    if (w > keep && g_input_hwnd)      /* the battle's menus are children of the main window */
        EnumChildWindows(g_input_hwnd, find_dialog, (LPARAM)&found);
    if (found) found = menu_at_left_edge(f, w, h, s), last_dialog = GetTickCount();
    else if (w > keep && g_cut_w && GetTickCount() - last_dialog < 1000)
        found = band_black(f, w, h, s, keep);
    if (!found) { g_cut_w = 0; return w; }
    g_cut_at = keep - SIDEBAR_W, g_cut_w = w - keep;
    for (int y = 0; y < h * s; y++) {
        uint32_t* row = f + (size_t)y * keep * s;
        const uint32_t* src = f + (size_t)y * w * s;
        memmove(row, src, (size_t)g_cut_at * s * 4);
        memmove(row + g_cut_at * s, src + (w - SIDEBAR_W) * s, (size_t)SIDEBAR_W * s * 4);
    }
    return keep;
}

/* UI scale (docs/presenter.md). The lift asks ra2_ui_sidebar_h() for the
 * sidebar's height when a battle lays it out (run_lift.py UI_SCALE_SITES); at
 * a scale of 2 or 3 it answers a half or a third of the screen, less the
 * radar, so the sidebar sits in the top of its strip. The presenter then
 * draws that part of the strip s times larger beside the 1:1 battlefield. The
 * scale a battle was laid out with is kept apart from the setting, which
 * applies from the next battle, and the picture is composed only at that
 * battle's height, in the battle (the game drawing its cursor), with no menu
 * band cut. A scale is used only where the sidebar keeps at least the 600
 * lines it has at 800x600. */
#ifdef RA2_TARGET_GAME
static volatile LONG g_ui_reference;
static volatile LONG g_sidebar_layout;

int32_t ra2_ui_sidebar_h(int32_t h) {
    int screen = h + BATTLE_RADAR_H;
    if (screen < 600 || screen > 4096) return h;
    int reference = (int)InterlockedCompareExchange(&g_ui_reference, 0, 0);
    int logical = battle_ui_height(screen, reference);
    InterlockedExchange(&g_sidebar_layout, (LONG)((unsigned)screen << 16 | (unsigned)logical));
    return logical - BATTLE_RADAR_H;
}

int32_t ra2_ui_view_h(int32_t h) { return h; }

static int rendered_sidebar_height(int height) {
    unsigned layout = (unsigned)InterlockedCompareExchange(&g_sidebar_layout, 0, 0);
    return (int)(layout >> 16) == height ? (int)(layout & 65535) : height;
}
#else
#define UI_RADAR_H BATTLE_RADAR_H
#define UI_MIN_H 600
static volatile LONG g_ui_scale = 1;     /* the setting: 1, 2 or 3 */
static volatile LONG g_ui_live = 1;      /* the scale the battle's sidebar was laid out with */
static volatile LONG g_ui_live_h;        /* ... and the screen height it was laid out for */
static uint32_t* g_ui_buf;

static int ui_fits(int h, int s) { return s > 1 && h / s >= UI_MIN_H; }

/* The bar under the battlefield (the Options and Diplomacy tabs) is the
 * bottom 32 lines, left of the sidebar. The lift asks ra2_ui_view_h() for the
 * tactical view's height (run_lift.py UI_VIEW_SITES): in a UI-scaled battle
 * it is 32 * (s - 1) lines shorter, and ui_compose draws the left 1/s of the
 * bar s times larger in the room that frees. The scale is the battle's where
 * its sidebar was laid out at this height, else the setting's: Yuri's Revenge
 * sets the view after the sidebar, Red Alert 2 once at start, before it. */
static volatile LONG g_ui_view_logged;

static int ui_setting(void) {
    const char* env = getenv("RA2_UI_SCALE");   /* headless (tools/playtest.py): no ra2.ini read */
    return env && (atoi(env) == 2 || atoi(env) == 3) ? atoi(env) : (int)g_ui_scale;
}

int32_t ra2_ui_view_h(int32_t h) {
    int screen = h + UI_BAR_H, s = screen == g_ui_live_h ? (int)g_ui_live : ui_setting();
    if (!ui_fits(screen, s)) return h;
    if (InterlockedExchange(&g_ui_view_logged, screen * 4 + s) != screen * 4 + s)   /* called each frame */
        fprintf(stderr, "[present] UI scale %dx: view %d lines of %d, bar %d\n", s, h - UI_BAR_H * (s - 1), h,
                UI_BAR_H * s);
    return h - UI_BAR_H * (s - 1);
}

int32_t ra2_ui_sidebar_h(int32_t h) {
    int s = ui_setting(), screen = h + UI_RADAR_H;
    InterlockedExchange(&g_ui_live_h, screen);
    if (!ui_fits(screen, s)) { InterlockedExchange(&g_ui_live, 1); return h; }
    InterlockedExchange(&g_ui_live, s);
    fprintf(stderr, "[present] UI scale %dx: sidebar %d lines of %d\n", s, screen / s - UI_RADAR_H, h);
    return screen / s - UI_RADAR_H;
}

/* The w x h picture with its sidebar strip's top 1/s drawn s times larger, and
 * the bar's left 1/s s times larger in the bottom 32 * s lines, in g_ui_buf;
 * the new width, or w (and the picture unchanged) where it doesn't apply. */
static int ui_compose(const uint32_t* f, int w, int h, const uint32_t** out) {
    int s = (int)g_ui_live, base = w - SIDEBAR_W, ow = base + SIDEBAR_W * s, bar = h - UI_BAR_H * s;
    *out = f;
    InterlockedExchange(&g_ui_drawn, 1);
    if (s < 2 || h != g_ui_live_h || g_cut_w || host_menu_cursor() || base <= 0 || ow > 4096) return w;
    if (!g_ui_buf && !(g_ui_buf = (uint32_t*)malloc((size_t)4096 * 2160 * 4))) return w;
    for (int y = 0; y < h; y++) {
        uint32_t* row = g_ui_buf + (size_t)y * ow;
        const uint32_t* src = f + (size_t)(y / s) * w + base;
        if (y < bar)
            memcpy(row, f + (size_t)y * w, (size_t)base * 4);
        else {                               /* the bar: its source rows are the bottom 32 */
            const uint32_t* b = f + (size_t)(h - UI_BAR_H + (y - bar) / s) * w;
            for (int x = 0; x < base; x++) row[x] = b[x / s];
        }
        for (int x = 0; x < SIDEBAR_W * s; x++) row[base + x] = src[x / s];
    }
    *out = g_ui_buf;
    InterlockedExchange(&g_ui_drawn, s);
    return ow;
}
#endif

/* Transform the transparent HD layer the same way as the legacy picture.
 * Keep the original layer intact for the next partial update. */
static const uint32_t* overlay_with_ui(const uint32_t* in, int original, int width, int height, int n) {
    static uint32_t *buffer;
    static size_t capacity;
    const int stride = width * n, source_stride = original * n, rows = height * n;
    const size_t count = (size_t)stride * rows;
    if (count > capacity) {
        uint32_t *larger = (uint32_t*)realloc(buffer, count * sizeof *buffer);
        if (!larger) return NULL;
        buffer = larger;
        capacity = count;
    }
#ifndef RA2_TARGET_GAME
    const int ui = (int)g_ui_drawn;
#endif
    for (int y = 0; y < rows; ++y) {
        uint32_t *out = buffer + (size_t)y * stride;
        const uint32_t *row = in + (size_t)y * source_stride;
        if (g_cut_w) {
            const size_t left = (size_t)g_cut_at * n;
            memcpy(out, row, left * sizeof *out);
            memcpy(out + left, row + (original - SIDEBAR_W) * n, (stride - left) * sizeof *out);
#ifndef RA2_TARGET_GAME
        } else if (ui > 1) {
            const int base = (original - SIDEBAR_W) * n;
            const int bar = (height - UI_BAR_H * ui) * n;
            if (y < bar) memcpy(out, row, (size_t)base * sizeof *out);
            else {
                const int src_y = (height - UI_BAR_H) * n + (y - bar) / ui;
                const uint32_t *bar_row = in + (size_t)src_y * source_stride;
                for (int x = 0; x < base; ++x) out[x] = bar_row[x / ui];
            }
            const uint32_t *side = in + (size_t)(y / ui) * source_stride + base;
            for (int x = base; x < stride; ++x) out[x] = side[(x - base) / ui];
#endif
        } else {
            return NULL;
        }
    }
    return buffer;
}

#ifndef RA2_TARGET_GAME
static POINT ui_to_game(POINT p) {
    int s = (int)g_ui_drawn, base = (int)g_gw - SIDEBAR_W * s, bar = (int)g_gh - UI_BAR_H * s;
    if (s > 1 && p.x >= base) p.x = base + (p.x - base) / s, p.y /= s;
    else if (s > 1 && p.y >= bar) p.x /= s, p.y = (int)g_gh - UI_BAR_H + (p.y - bar) / s;
    return p;
}

/* The game width that, with the UI scale's wider sidebar, makes a picture w
 * wide: a resolution picked from the menu is the size on screen. */
static int ui_game_w(int w, int h) { return ui_fits(h, (int)g_ui_scale) ? w - SIDEBAR_W * ((int)g_ui_scale - 1) : w; }
#else
static int ui_game_w(int w, int h) { (void)h; return w; }
#endif

static void forward_mouse(UINT m, WPARAM w, int x, int y) {
    POINT gp = to_game(x, y), local;
    HWND t;
    input_live_cursor(gp.x, gp.y);
    input_live_buttons((int)(w & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)));
    if (g_capture_target) {                        /* a held button: the window it went down on */
        t = g_capture_target;
        local.x = gp.x - g_capture_off.x, local.y = gp.y - g_capture_off.y;
    } else {
        t = target_at(gp, &local);
    }
    if (!t) return;
    if (m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN) {
        g_capture_target = t;
        g_capture_off.x = gp.x - local.x, g_capture_off.y = gp.y - local.y;
    }
    /* Posted from here, aware, to an unaware window, Windows scales the
     * point by 1/scale: at 125% a combo's arrow click landed left of the
     * arrow and list rows drifted. Posted unaware, it arrives as sent. */
    void* was = g_set_dpi_ctx ? g_set_dpi_ctx((void*)(intptr_t)-1) : NULL;   /* DPI_AWARENESS_CONTEXT_UNAWARE */
    input_post_mouse(t, m, w, MAKELPARAM(local.x, local.y));
    if (was) g_set_dpi_ctx(was);
    if (m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN) {
        char cls[32] = "";
        GetClassNameA(t, cls, sizeof cls);
        fprintf(stderr, "[present] click at game %ld,%ld -> %s %p (id %d) at %ld,%ld\n", gp.x, gp.y, cls,
                (void*)t, GetDlgCtrlID(t), local.x, local.y);
    }
    if ((m == WM_LBUTTONUP || m == WM_RBUTTONUP || m == WM_MBUTTONUP) &&
        !(w & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)))
        g_capture_target = NULL;
}

static int forward_menu_wheel(HWND window, WPARAM flags, LPARAM screen_point) {
    HWND combo = host_open_combo();
    if (combo) return PostMessageA(combo, WM_RECOMP_MENU_WHEEL, flags, screen_point) != 0;
    POINT point = {GET_X_LPARAM(screen_point), GET_Y_LPARAM(screen_point)}, local;
    if (!host_menu_cursor() || !ScreenToClient(window, &point) || !PtInRect(&g_dst, point)) return 0;
    HWND target = target_at(to_game(point.x, point.y), &local);
    if (!target) return 0;
    return PostMessageA(target, WM_RECOMP_MENU_WHEEL, flags, screen_point) != 0;
}

/* Keys go where the game's own thread has its keyboard focus: the main window
 * in a game, an edit box in a dialog. */
static void forward_key(UINT m, WPARAM w, LPARAM l) {
    GUITHREADINFO gti = { sizeof gti };
    HWND t = g_input_hwnd;
    if (host_game_focus())                         /* under Wine, where the game asked for it */
        t = host_game_focus();
    else if (GetGUIThreadInfo(GetWindowThreadProcessId(g_input_hwnd, NULL), &gti) && gti.hwndFocus)
        t = gti.hwndFocus;
    if (t) {
#ifdef RA2_TARGET_GAME
        if (m == WM_MOUSEWHEEL) input_post_mouse(t, m, w, l);
        else
#endif
            PostMessageA(t, m, w, l);
    }
    if (g_selftest && (m == WM_KEYDOWN || m == WM_KEYUP))
        fprintf(stderr, "[input] key %s 0x%X posted to the game (%p)\n", m == WM_KEYDOWN ? "down" : "up",
                (unsigned)w, (void*)t);
}

/* ---- cursor lock ----------------------------------------------------------
 * In a battle the mouse stays on the picture (ClipCursor), so edge scrolling
 * works at the screen's edge on a wide screen and a second monitor, and a
 * click near the edge cannot land on the desktop. It lets go while the game
 * shows its menus (the Windows cursor), the settings menu is open, the window
 * is inactive (Alt-Tab) or minimised, and on exit, and takes the mouse again
 * when it comes back. [present] cursorlock=auto (on in Modern controls, off in
 * Classic), on or off. A self-test logs what it would clip and never takes the
 * machine's real mouse. */
static int g_cursor_lock = -1;           /* -1 auto, 0 off, 1 on */
static int g_active, g_iconic, g_in_settings, g_closing;
static int g_clipped;
static RECT g_clip;

static int cursor_lock_on(void) { return g_cursor_lock < 0 ? ra2_modern_controls() : g_cursor_lock; }

static void update_clip(HWND hw) {
    const char* why = g_closing ? "exit" : !cursor_lock_on() ? "off" : g_in_settings ? "settings"
                    : !g_active ? "focus lost" : g_iconic ? "minimised" : host_menu_cursor() ? "menus" : NULL;
    if (!why && g_dst.right > g_dst.left && g_dst.bottom > g_dst.top) {
        POINT a = { g_dst.left, g_dst.top }, b = { g_dst.right, g_dst.bottom };
        RECT want, now;
        if (hw) ClientToScreen(hw, &a), ClientToScreen(hw, &b);
        SetRect(&want, a.x, a.y, b.x, b.y);
        if (!g_clipped || !EqualRect(&want, &g_clip))
            fprintf(stderr, "[input] cursor clip %ld,%ld,%ld,%ld\n", want.left, want.top, want.right, want.bottom);
        g_clip = want, g_clipped = 1;
        /* Windows drops a clip on its own (another window's ClipCursor, a
         * desktop switch): put it back while it should hold. */
        if (!g_selftest && (!GetClipCursor(&now) || !EqualRect(&now, &want))) ClipCursor(&want);
    } else if (why && g_clipped) {
        fprintf(stderr, "[input] cursor released (%s)\n", why);
        g_clipped = 0;
        if (!g_selftest) ClipCursor(NULL);
    }
}

/* ---- middle-drag pan -------------------------------------------------------
 * Modern controls, in a battle: the middle button held and moved is the
 * game's own right-drag scroll. It goes to the game as a right-down at the
 * press point, once the mouse has moved past the Windows drag distance, then
 * moves with the right button held, then a right-up; the battlefield hook
 * (ra2_modern_mouse_message) starts the native pan at once for that
 * right-down instead of taking it as a click. A plain middle click sends
 * nothing, as before. */
static struct { int down, panning; POINT at; } g_mpan;

static int middle_pan(UINT m, WPARAM w, int x, int y) {
    WPARAM rw = (w & ~(WPARAM)MK_MBUTTON) | MK_RBUTTON;
    if (m == WM_MBUTTONDOWN) {
        if (!ra2_modern_controls() || host_menu_cursor() || (w & (MK_LBUTTON | MK_RBUTTON))) return 0;
        g_mpan.down = 1, g_mpan.panning = 0, g_mpan.at.x = x, g_mpan.at.y = y;
        return 1;
    }
    if (!g_mpan.down) return 0;
    if (m == WM_MOUSEMOVE && (w & MK_MBUTTON)) {
        if (!g_mpan.panning) {
            if (abs(x - g_mpan.at.x) < GetSystemMetrics(SM_CXDRAG) &&
                abs(y - g_mpan.at.y) < GetSystemMetrics(SM_CYDRAG)) {
                forward_mouse(WM_MOUSEMOVE, w & ~(WPARAM)MK_MBUTTON, x, y);
                return 1;
            }
            POINT gp = to_game(g_mpan.at.x, g_mpan.at.y);
            fprintf(stderr, "[input] middle-drag: the game's right-drag from %ld,%ld\n", gp.x, gp.y);
            g_mpan.panning = 1;
            InterlockedExchange(&g_modern_middle_pan, 1);
            forward_mouse(WM_RBUTTONDOWN, rw, g_mpan.at.x, g_mpan.at.y);
        }
        forward_mouse(WM_MOUSEMOVE, rw, x, y);
        return 1;
    }
    if (m == WM_MBUTTONUP) {
        if (g_mpan.panning) forward_mouse(WM_RBUTTONUP, w & ~(WPARAM)(MK_MBUTTON | MK_RBUTTON), x, y);
        else fprintf(stderr, "[input] middle click: nothing sent\n");
        g_mpan.down = g_mpan.panning = 0;
        return 1;
    }
    return 0;                               /* another button meanwhile: as it is */
}

static void set_fullscreen(HWND hw, int on) {
    if (on == g_fullscreen) return;
    if (on) {
        MONITORINFO mi = { sizeof mi };
        GetWindowRect(hw, &g_windowed);
        GetMonitorInfoA(MonitorFromWindow(hw, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongA(hw, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(hw, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED);
    } else {
        SetWindowLongA(hw, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(hw, NULL, g_windowed.left, g_windowed.top, g_windowed.right - g_windowed.left,
                     g_windowed.bottom - g_windowed.top, SWP_FRAMECHANGED | SWP_NOZORDER);
    }
    g_fullscreen = on;
    fprintf(stderr, "[present] %s\n", on ? "fullscreen" : "windowed");
}

/* ---- settings ---------------------------------------------------------------
 * Kept in ra2.ini beside ra2.exe: [present] scale, bars, fullscreen and the
 * window's rect. The game's own settings stay in its RA2MD.INI. */
static char g_ini[MAX_PATH];
static void set_zoom(int percent) {
    if (percent < 100 || percent > 200 || percent == zoom_percent) return;
#ifdef RA2_TARGET_GAME
    if (!zoom_pointer(g_present_hwnd, &g_zoom_anchor)) g_zoom_anchor = (POINT){-1, -1};
#endif
    InterlockedExchange(&zoom_percent, percent);
}

static void settings_path(void) {
    char* slash;
    GetModuleFileNameA(NULL, g_ini, MAX_PATH);
    slash = strrchr(g_ini, '\\');
    strcpy_s(slash ? slash + 1 : g_ini, MAX_PATH - (slash ? (slash + 1 - g_ini) : 0), "ra2.ini");
}

/* HD vehicles are off by default under Wine (CrossOver on a Mac): there they
 * cost about a quarter of the frame rate (62.5 frames a second without, 47
 * with, a skirmish at 1352x845) and drew artifacts (docs/voxels.md). Their
 * setting there is a key of its own, so a ra2.ini that a run before this
 * saved with hdvoxels=1 does not turn them back on, and Windows keeps its
 * default. */
static const char* hdvox_key(void) {
    return host_under_wine() ? "hdvoxels_wine" : "hdvoxels";
}

static void settings_save(HWND hw) {
    char v[64];
    char zoom[8];
    snprintf(zoom, sizeof zoom, "%ld", zoom_percent);
    WritePrivateProfileStringA("present", "battlezoom", zoom, g_ini);
    WritePrivateProfileStringA("present", "scale", k_mode_names[g_mode], g_ini);
    WritePrivateProfileStringA("present", "bars", g_bars ? "blur" : "black", g_ini);
    WritePrivateProfileStringA("present", "fullscreen", g_fullscreen ? "1" : "0", g_ini);
    WritePrivateProfileStringA("present", "controls",
        InterlockedCompareExchange(&g_modern_controls, 0, 0) ? "modern" : "classic", g_ini);
    WritePrivateProfileStringA("present", "cursorlock", g_cursor_lock < 0 ? "auto" : g_cursor_lock ? "on" : "off", g_ini);
    {
        char hv[8];
        _snprintf(hv, sizeof hv - 1, "%d", ra2_vox_hd_show ? ra2_vox_scale() : 0), hv[sizeof hv - 1] = 0;
        WritePrivateProfileStringA("present", hdvox_key(), hv, g_ini);   /* 0 off, 2 or 3 the scale */
        WritePrivateProfileStringA("present", "hdvox_aa", ra2_vox_aa ? "1" : "0", g_ini);   /* 1x-smooth overlay */
#ifdef RA2_TARGET_GAME
        snprintf(hv, sizeof hv, "%d", 1 << render_sample_index((int)InterlockedCompareExchange(&g_display_samples, 0, 0)));
        WritePrivateProfileStringA("present", "supersampling", hv, g_ini);
        snprintf(hv, sizeof hv, "%ld", InterlockedCompareExchange(&g_ui_reference, 0, 0));
#else
        snprintf(hv, sizeof hv, "%ld", g_ui_scale);
#endif
        WritePrivateProfileStringA("present", "uiscale", hv, g_ini);
    }
    WritePrivateProfileStringA("present", "healthbars", battleinfo_bars_name(ra2_healthbars), g_ini);
    WritePrivateProfileStringA("present", "buildinfo", ra2_buildinfo ? "1" : "0", g_ini);
    if (hw && !g_fullscreen && !IsIconic(hw)) {
        RECT r;
        GetWindowRect(hw, &r);
        _snprintf(v, sizeof v - 1, "%ld,%ld,%ld,%ld", r.left, r.top, r.right - r.left, r.bottom - r.top);
        v[sizeof v - 1] = 0;
        WritePrivateProfileStringA("present", "window", v, g_ini);
    }
}

#include "resolutions.h"
#define OPT_W ((volatile int32_t*)(uintptr_t)RA2_OPT_W_VA)
#define OPT_H ((volatile int32_t*)(uintptr_t)RA2_OPT_H_VA)
static int opt_ok(void) { return res_plausible(*OPT_W, *OPT_H); }

static int separate_shell_mode(void) {
#ifdef RA2_TARGET_GAME
    return *(volatile uint8_t*)(uintptr_t)0xA40D0Bu != 0; /* [Video] AllowModeToggle */
#else
    return 1;
#endif
}
#ifdef RA2_TARGET_GAME
/* Queue both dimensions together; the simulation consumes them at its next
 * frame or when returning from the pause dialog. */
static volatile LONG pending_battle_resolution;
#endif

uint32_t ra2_zoom_size(uint32_t w, uint32_t h) {
#ifdef RA2_TARGET_GAME
    uint32_t size = InterlockedExchange(&pending_battle_resolution, 0);
    if (size) {
        w = size >> 16;
        h = size & 0xFFFF;
        *OPT_W = w;
        *OPT_H = h;
    }
    return w << 16 | h;
#else
    return battlefield_size(w, h, zoom_percent);
#endif
}

static void request_game_resolution(int w, int h) {
#ifdef RA2_TARGET_GAME
    if (separate_shell_mode()) {
        InterlockedExchange(&pending_battle_resolution, (LONG)((uint32_t)w << 16 | (unsigned)h));
        return;
    }
#endif
    *OPT_W = w;
    *OPT_H = h;
}

static int g_res_changed;                 /* set_game_resolution ran in this menu */

static int g_resolution_mode;
static void store_resolution(const char *path, int w, int h, int mode) {
    char v[32];
    snprintf(v, sizeof v, "%d", w); WritePrivateProfileStringA("Video", "ScreenWidth", v, path);
    snprintf(v, sizeof v, "%d", h); WritePrivateProfileStringA("Video", "ScreenHeight", v, path);
    format_resolution_preference(v, sizeof v, w, h, mode);
    WritePrivateProfileStringA("Video", "RecompAutoSize", v, path);
    g_resolution_mode = mode;
}

static void set_game_resolution(int w, int h) {
    char path[MAX_PATH];
    GetFullPathNameA(RA2_INI_NAME, MAX_PATH, path, NULL);
    store_resolution(path, w, h, 0);
    if (opt_ok()) request_game_resolution(w, h);
    g_res_changed = 1;
    fprintf(stderr, "[present] game resolution %dx%d\n", w, h);
}

static int modest_system(void) {
    SYSTEM_INFO cpu; GetSystemInfo(&cpu);
    MEMORYSTATUSEX mem = {0}; mem.dwLength = sizeof mem;
    return cpu.dwNumberOfProcessors <= 2 ||
           (GlobalMemoryStatusEx(&mem) && mem.ullTotalPhys <= 4096ULL*1024*1024);
}

/* The presenter uses the default DXGI adapter. Shared system memory alone is
 * insufficient to select the more expensive 2x vehicle overlay by default. */
static int default_hd_voxels(void) {
    if (modest_system()) return 0;
    IDXGIFactory *factory = NULL;
    if (FAILED(CreateDXGIFactory(&IID_IDXGIFactory, (void **)&factory))) return 0;
    IDXGIAdapter *adapter = NULL;
    DXGI_ADAPTER_DESC desc = {0};
    int hd = 0;
    if (SUCCEEDED(IDXGIFactory_EnumAdapters(factory, 0, &adapter))) {
        if (SUCCEEDED(IDXGIAdapter_GetDesc(adapter, &desc)))
            hd = desc.DedicatedVideoMemory >= 1024ULL*1024*1024;
        IDXGIAdapter_Release(adapter);
    }
    IDXGIFactory_Release(factory);
    return hd;
}

/* The Windows presenter enumerates virtual modes up to 4K. The stock
 * game menu ignores modes over 1024x768 unless this flag is enabled. */
static void enable_high_res_modes(const char *path) {
    char value[8];
    GetPrivateProfileStringA("Video", "AllowHiResModes", "", value, sizeof value, path);
    if (_stricmp(value, "yes"))
        WritePrivateProfileStringA("Video", "AllowHiResModes", "yes", path);
}

/* Read the physical mode of the monitor used by the presenter's window. */
static int monitor_resolution(HWND window, int *w, int *h) {
    HMONITOR mon = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
    if (!window) {
        char pos[64]; int x, y, ww, wh;
        GetPrivateProfileStringA("present", "window", "", pos, sizeof pos, g_ini);
        if (sscanf(pos, "%d,%d,%d,%d", &x, &y, &ww, &wh) == 4 && ww > 200 && wh > 150) {
            RECT rect = { x, y, x + ww, y + wh };
            mon = MonitorFromRect(&rect, MONITOR_DEFAULTTOPRIMARY);
        }
    }
    MONITORINFOEXA info = {0}; info.cbSize = sizeof info;
    DEVMODEA dm = {0}; dm.dmSize = sizeof dm;
    if (!GetMonitorInfoA(mon, (MONITORINFO *)&info) || !EnumDisplaySettingsA(info.szDevice, ENUM_CURRENT_SETTINGS, &dm)) return 0;
    *w = dm.dmPelsWidth;
    *h = dm.dmPelsHeight;
    return 1;
}

static void detect_resolution(HWND window, int mode) {
    char path[MAX_PATH], last[32];
    DWORD length = GetFullPathNameA(RA2_INI_NAME, MAX_PATH, path, NULL);
    if (!length || length >= MAX_PATH) return;
    if (!window) enable_high_res_modes(path);
    int w = GetPrivateProfileIntA("Video", "ScreenWidth", 0, path);
    int h = GetPrivateProfileIntA("Video", "ScreenHeight", 0, path);
    GetPrivateProfileStringA("Video", "RecompAutoSize", "", last, sizeof last, path);
    if (!window) mode = resolution_preference(last, w, h);
    if (mode == RES_LEGACY_SUPERSAMPLE) {
#ifdef RA2_TARGET_GAME
        InterlockedCompareExchange(&g_display_samples, 2, 0);
#endif
        mode = res_plausible(w, h) ? RES_CURRENT : RES_NATIVE;
    }
    if (!mode) return;
    int dw, dh, rw, rh;
    if (!monitor_resolution(window, &dw, &dh)) return;
    if (mode == RES_AUTOMATIC) {
        if (!recommended_resolution(dw, dh, modest_system(), &rw, &rh)) return;
    } else if (!display_render_size(dw, dh, 1, &rw, &rh)) return;
    rw = ui_game_w(rw, rh);
    char size[32];
    format_resolution_preference(size, sizeof size, rw, rh, mode);
    if (w != rw || h != rh || strcmp(last, size)) store_resolution(path, rw, rh, mode);
    g_resolution_mode = mode;
    if (window && opt_ok()) { request_game_resolution(rw, rh); g_res_changed = w != rw || h != rh; }
    fprintf(stderr, "[display] monitor %dx%d: battlefield %dx%d, profile %d\n", dw, dh, rw, rh, mode);
}

void present_set_game_resolution(int w, int h) { set_game_resolution(w, h); }

enum { ID_SCALE = 100, ID_BARS = 200, ID_FULL = 300, ID_RES = 400, ID_AUTO = 496, ID_HDVOX = 500,
       ID_MOD = 600, ID_CONTROLS = 700, ID_CURSOR_LOCK = 710, ID_UI = 800,
       ID_BARS_MODE = 900, ID_BUILDINFO = 910, ID_SAMPLING = 980 };
#define MAX_MENU_MODS 64

enum { SET_DISPLAY_FILTER, SET_DISPLAY_UI_SCALE, SET_DISPLAY_VOXELS, SET_DISPLAY_RESOLUTION, SET_DISPLAY_SAMPLING };

int ra2_display_filter(void) { return g_mode; }
void ra2_set_display_filter(int index) {
    if (g_present_hwnd) SendMessageA(g_present_hwnd,WM_APP+0x40,SET_DISPLAY_FILTER,index);
}
#ifdef RA2_TARGET_GAME
int ra2_display_ui_scaling(void) { return 1; }
int ra2_display_sampling_supported(void) { return 1; }
int ra2_display_sampling(void) {
    return render_sample_index((int)InterlockedCompareExchange(&g_display_samples, 0, 0));
}
void ra2_set_display_sampling(int index) {
    if (g_present_hwnd) SendMessageA(g_present_hwnd, WM_APP+0x40, SET_DISPLAY_SAMPLING, index);
}
int ra2_display_ui_scale(void) {
    return battle_ui_option_index((int)InterlockedCompareExchange(&g_ui_reference, 0, 0));
}
void ra2_set_display_ui_scale(int index) {
    if (g_present_hwnd) SendMessageA(g_present_hwnd, WM_APP+0x40, SET_DISPLAY_UI_SCALE, index);
}
#endif

int ra2_display_live(void) { return separate_shell_mode(); }
int ra2_display_voxels(void) { return ra2_vox_mode(); }
int ra2_display_resolution(void) {
    int w = *OPT_W, h = *OPT_H;
#ifdef RA2_TARGET_GAME
    uint32_t pending = InterlockedCompareExchange(&pending_battle_resolution, 0, 0);
    if (pending) { w = pending >> 16; h = pending & 0xFFFF; }
#endif
    return display_resolution_index(w, h, g_resolution_mode);
}
void ra2_set_display_voxels(int index) {
    if (g_present_hwnd) SendMessageA(g_present_hwnd,WM_APP+0x40,SET_DISPLAY_VOXELS,index);
}
void ra2_set_display_resolution(int index) {
    if (g_present_hwnd) SendMessageA(g_present_hwnd,WM_APP+0x40,SET_DISPLAY_RESOLUTION,index);
}

static void settings_menu(HWND hw) {             /* at the mouse */
    POINT at;
    HMENU m = CreatePopupMenu(), sc = CreatePopupMenu(), bars = CreatePopupMenu(), res = CreatePopupMenu();
    HMENU mods = CreatePopupMenu();
    HMENU controls = CreatePopupMenu();
    HMENU hd = CreatePopupMenu();
    HMENU ui = CreatePopupMenu();
    HMENU info = CreatePopupMenu(), bars_mode = CreatePopupMenu();
    static char mod_names[MAX_MENU_MODS][128];
    int nmods = mods_list(mod_names, MAX_MENU_MODS);
    static const char* const scale_label[NMODES] = { "Sharp (default)", "Smooth", "CRT", "Nearest", "Integer" };
    char lbl[32], key[16];
    for (int i = 0; i < NMODES; i++)
        AppendMenuA(sc, MF_STRING | (i == g_mode ? MF_CHECKED : 0), ID_SCALE + i, scale_label[i]);
    AppendMenuA(bars, MF_STRING | (g_bars ? MF_CHECKED : 0), ID_BARS + 1, "Blurred");
    AppendMenuA(bars, MF_STRING | (!g_bars ? MF_CHECKED : 0), ID_BARS + 0, "Black");
    AppendMenuA(res, MF_STRING | (g_resolution_mode == RES_AUTOMATIC ? MF_CHECKED : 0), ID_AUTO, "Automatic (recommended)");
    int dw, dh, rw, rh;
    if (monitor_resolution(hw, &dw, &dh) && display_render_size(dw, dh, 1, &rw, &rh)) {
        snprintf(lbl, sizeof lbl, "Display (%d x %d)", rw, rh);
        AppendMenuA(res, MF_STRING | (g_resolution_mode == RES_NATIVE ? MF_CHECKED : 0), ID_AUTO + 1, lbl);
    }
    for (int i = 0; i < NRES; i++) {
        _snprintf(lbl, sizeof lbl - 1, "%d x %d", k_res[i][0], k_res[i][1]), lbl[sizeof lbl - 1] = 0;
        AppendMenuA(res, MF_STRING | (!g_resolution_mode && opt_ok() && *OPT_W == ui_game_w(k_res[i][0], k_res[i][1]) &&
                                      *OPT_H == k_res[i][1] ? MF_CHECKED : 0),
                    ID_RES + i, lbl);
    }
    input_key_to_name(input_key(KEY_SCALING), key, sizeof key);
    _snprintf(lbl, sizeof lbl - 1, "Scaling\t%s", key), lbl[sizeof lbl - 1] = 0;
    AppendMenuA(m, MF_POPUP, (UINT_PTR)sc, lbl);
    AppendMenuA(m, MF_POPUP, (UINT_PTR)bars, "Bars beside the picture");
    input_key_to_name(input_key(KEY_FULLSCREEN), key, sizeof key);
    _snprintf(lbl, sizeof lbl - 1, "Fullscreen\t%s", key), lbl[sizeof lbl - 1] = 0;
    AppendMenuA(m, MF_STRING | (g_fullscreen ? MF_CHECKED : 0), ID_FULL, lbl);
    {
        int mode = ra2_vox_mode();
        AppendMenuA(hd, MF_STRING | (mode == 0 ? MF_CHECKED : 0), ID_HDVOX, "Off");
        AppendMenuA(hd, MF_STRING | (mode == 1 ? MF_CHECKED : 0), ID_HDVOX + 1, "On, 2x");
        AppendMenuA(hd, MF_STRING | (mode == 2 ? MF_CHECKED : 0), ID_HDVOX + 2, "On, 3x (sharper, slower)");
        AppendMenuA(hd, MF_STRING | (mode == 3 ? MF_CHECKED : 0), ID_HDVOX + 3, "On, 1x smooth (antialiased)");
        AppendMenuA(m, MF_POPUP, (UINT_PTR)hd, "HD vehicles (voxels)");
    }
    AppendMenuA(controls, MF_STRING | (InterlockedCompareExchange(&g_modern_controls, 0, 0) ? 0 : MF_CHECKED),
                ID_CONTROLS, "Classic");
    AppendMenuA(controls, MF_STRING | (InterlockedCompareExchange(&g_modern_controls, 0, 0) ? MF_CHECKED : 0),
                ID_CONTROLS + 1, "Modern");
    AppendMenuA(controls, MF_SEPARATOR, 0, NULL);
    AppendMenuA(controls, MF_STRING | (cursor_lock_on() ? MF_CHECKED : 0), ID_CURSOR_LOCK,
                "Keep the mouse in the picture in battle");
    AppendMenuA(m, MF_POPUP, (UINT_PTR)controls, "Controls");
#ifdef RA2_TARGET_GAME
    for (int i = 0; i < RA2_UI_SCALE_CHOICES; ++i)
        AppendMenuA(ui, MF_STRING | (ra2_display_ui_scale() == i ? MF_CHECKED : 0), ID_UI + i,
                    battle_ui_options[i].label);
    AppendMenuA(m, MF_POPUP, (UINT_PTR)ui, "UI scale");
    HMENU sampling = CreatePopupMenu();
    for (int i = 0; i < RENDER_SAMPLE_CHOICES; ++i)
        AppendMenuA(sampling, MF_STRING | (ra2_display_sampling() == i ? MF_CHECKED : 0),
                    ID_SAMPLING + i, render_sample_labels[i]);
    AppendMenuA(m, MF_POPUP, (UINT_PTR)sampling, "Supersampling");
#else
    AppendMenuA(ui, MF_STRING | (g_ui_scale == 1 ? MF_CHECKED : 0), ID_UI + 1, "Off");
    AppendMenuA(ui, MF_STRING | (g_ui_scale == 2 ? MF_CHECKED : 0), ID_UI + 2, "2x (game resolution 1200 lines or more)");
    AppendMenuA(ui, MF_STRING | (g_ui_scale == 3 ? MF_CHECKED : 0), ID_UI + 3, "3x (1800 lines or more)");
    AppendMenuA(m, MF_POPUP, (UINT_PTR)ui, "UI scale, the sidebar (next battle)");
#endif
    {   /* battleinfo.c */
        static const char* const bars_label[3] = { "When selected (original)", "When damaged", "Always" };
        for (int i = 0; i < 3; i++)
            AppendMenuA(bars_mode, MF_STRING | (ra2_healthbars == i ? MF_CHECKED : 0), ID_BARS_MODE + i, bars_label[i]);
        AppendMenuA(info, MF_POPUP, (UINT_PTR)bars_mode, "Health bars");
        AppendMenuA(info, MF_STRING | (ra2_buildinfo ? MF_CHECKED : 0), ID_BUILDINFO, "Build % and build time on the sidebar");
        AppendMenuA(m, MF_POPUP, (UINT_PTR)info, "Battle info");
    }
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
#ifdef RA2_TARGET_GAME
    const char *res_title = separate_shell_mode() ? "Game resolution" : "Game resolution (restart to apply)";
#else
    const char *res_title = "Game resolution (next battle)";
#endif
    AppendMenuA(m, MF_POPUP, (UINT_PTR)res, res_title);
    /* the mods in mods\<game>: choosing one restarts the game with it (mods.c) */
    AppendMenuA(mods, MF_STRING | (!mods_active()[0] ? MF_CHECKED : 0), ID_MOD, "None (the game as it shipped)");
    for (int i = 0; i < nmods; i++)
        AppendMenuA(mods, MF_STRING | (!_stricmp(mods_active(), mod_names[i]) ? MF_CHECKED : 0), ID_MOD + 1 + i, mod_names[i]);
    if (!nmods) AppendMenuA(mods, MF_STRING | MF_GRAYED, 0, "(put mods in the mods folder: mods\\README.md)");
    AppendMenuA(m, MF_POPUP, (UINT_PTR)mods, "Mod (restarts the game)");
    GetCursorPos(&at);
    g_res_changed = 0;
    g_in_settings = 1;                                        /* the menu needs the whole screen */
    update_clip(hw);
    int cmd = g_selftest ? 0 : TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, hw, NULL);
    if (g_selftest) fprintf(stderr, "[input] settings menu (self-test: not shown)\n");
    g_in_settings = 0;
    DestroyMenu(m);                                          /* and its submenus */
    if (cmd >= ID_SCALE && cmd < ID_SCALE + NMODES) g_mode = cmd - ID_SCALE;
    else if (cmd == ID_BARS || cmd == ID_BARS + 1) g_bars = cmd - ID_BARS;
    else if (cmd == ID_FULL) set_fullscreen(hw, !g_fullscreen);
    else if (cmd >= ID_HDVOX && cmd <= ID_HDVOX + 3) ra2_vox_set_mode(cmd - ID_HDVOX);
    else if (cmd == ID_CONTROLS || cmd == ID_CONTROLS + 1)
        InterlockedExchange(&g_modern_controls, cmd - ID_CONTROLS);
    else if (cmd == ID_CURSOR_LOCK) g_cursor_lock = !cursor_lock_on();
    else if (cmd >= ID_BARS_MODE && cmd < ID_BARS_MODE + 3) ra2_healthbars = cmd - ID_BARS_MODE;
    else if (cmd == ID_BUILDINFO) ra2_buildinfo = !ra2_buildinfo;
#ifdef RA2_TARGET_GAME
    else if (cmd >= ID_UI && cmd < ID_UI + RA2_UI_SCALE_CHOICES)
        InterlockedExchange(&g_ui_reference, battle_ui_options[cmd - ID_UI].height);
    else if (cmd >= ID_SAMPLING && cmd < ID_SAMPLING + RENDER_SAMPLE_CHOICES)
        InterlockedExchange(&g_display_samples, 1 << (cmd - ID_SAMPLING));
#else
    else if (cmd >= ID_UI + 1 && cmd <= ID_UI + 3) {
        /* the picture keeps its size on screen: the game is made narrower
         * by what the wider sidebar adds, or wider by what it gave back */
        int shown = opt_ok() ? *OPT_W + (*OPT_W - ui_game_w(*OPT_W, *OPT_H)) : 0;
        InterlockedExchange(&g_ui_scale, cmd - ID_UI);
        if (shown) set_game_resolution(ui_game_w(shown, *OPT_H), *OPT_H);
    }
#endif
    else if (cmd >= ID_AUTO && cmd <= ID_AUTO + 1) detect_resolution(hw, cmd - ID_AUTO + RES_AUTOMATIC);
    else if (cmd >= ID_RES && cmd < ID_RES + NRES)       /* the size on screen, with the UI scale's sidebar */
        set_game_resolution(ui_game_w(k_res[cmd - ID_RES][0], k_res[cmd - ID_RES][1]), k_res[cmd - ID_RES][1]);
    else if (cmd >= ID_MOD && cmd <= ID_MOD + nmods) {
        const char* name = cmd == ID_MOD ? "" : mod_names[cmd - ID_MOD - 1];
        char ask[256];
        _snprintf(ask, sizeof ask - 1, "Restart with %s? A game in progress is lost.", name[0] ? name : "no mod"), ask[sizeof ask - 1] = 0;
        if (_stricmp(name, mods_active()) && MessageBoxA(hw, ask, RA2_TITLE " (recomp)", MB_YESNO | MB_ICONQUESTION) == IDYES) {
            settings_save(hw);
            mods_restart_with(name);
        }
        return;
    }
    if (cmd) settings_save(hw);
#ifdef RA2_TARGET_GAME
    if (g_res_changed && !separate_shell_mode() && MessageBoxA(hw, "Red Alert 2 changes resolution on a restart. Restart now? A game in progress is lost.",
                                     RA2_TITLE " (recomp)", MB_YESNO | MB_ICONQUESTION) == IDYES)
        mods_restart_with(mods_active());       /* the same mod, the same arguments */
#endif
    update_clip(hw);
}

static DWORD WINAPI quit_soon(LPVOID unused) {
    (void)unused;
    Sleep(5000);                 /* the game had its chance to save its settings and go */
    ExitProcess(0);
    return 0;
}

/* Who shows the cursor changes when the game captures or releases the mouse
 * (a battle starts or ends), without the mouse moving: WM_SETCURSOR alone
 * would leave the menus' arrow over the battlefield, beside the game's own,
 * until the player moved. */
static void update_cursor(HWND hw) {
    static HCURSOR was = (HCURSOR)-1;
    HCURSOR c = host_menu_cursor();
    POINT p;
    if (c == was) return;
    fprintf(stderr, "[present] cursor: %s\n", c ? "the game's Windows cursor (menus)" : "drawn by the game");
    was = c;
    if (GetCursorPos(&p) && WindowFromPoint(p) == hw &&
        SendMessageA(hw, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y)) == HTCLIENT)
        SetCursor(c);
}

/* The presenter's own keys ([keys] settings, fullscreen, scaling): 1 if vk
 * was one. Rebound to an ordinary key they arrive as WM_KEYDOWN; F10 comes as
 * a system key. */
static int presenter_key(HWND hw, int vk) {
    if (input_key_is(KEY_SETTINGS, vk)) { settings_menu(hw); return 1; }
    if (input_key_is(KEY_FULLSCREEN, vk)) { set_fullscreen(hw, !g_fullscreen); settings_save(hw); return 1; }
    if (input_key_is(KEY_SCALING, vk)) {
        g_mode = (g_mode + 1) % NMODES;
        fprintf(stderr, "[present] scaling: %s\n", k_mode_names[g_mode]);
        settings_save(hw);
        return 1;
    }
    return 0;
}

static int presenter_key_bound(int vk) {
    return input_key_is(KEY_SETTINGS, vk) || input_key_is(KEY_FULLSCREEN, vk) || input_key_is(KEY_SCALING, vk);
}

#ifdef RA2_TARGET_GAME
static int battlefield_wheel(HWND window, WPARAM flags, LPARAM screen_point) {
    static int remainder;
    POINT point = {GET_X_LPARAM(screen_point), GET_Y_LPARAM(screen_point)};
    if (!window || !zoom_battle_active() || !ScreenToClient(window, &point) ||
        !PtInRect(&g_dst, point) || !in_world(to_picture(point.x, point.y))) {
        remainder = 0;
        return 0;
    }
    int previous = zoom_percent;
    remainder += GET_WHEEL_DELTA_WPARAM(flags);
    int zoom = previous + 25 * (remainder / WHEEL_DELTA);
    remainder %= WHEEL_DELTA;
    if (zoom < 100) zoom = 100;
    if (zoom > 200) zoom = 200;
    if (zoom != previous) {
        set_zoom(zoom);
        g_zoom_anchor = to_picture(point.x, point.y);
        settings_save(window);
    }
    return 1;
}
#endif

static LRESULT CALLBACK wndproc(HWND hw, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
#ifdef RA2_TARGET_GAME
    case WM_BATTLE_ZOOM:
        if (zoom_battle_active()) {
            int before = zoom_percent;
            set_zoom(before + (w ? 25 : -25));
            if (zoom_percent != before) settings_save(hw);
        }
        return 0;
#endif
    case WM_APP+0x40:
        switch (w) {
        case SET_DISPLAY_FILTER:
            if (l >= 0 && l < NMODES) g_mode = (int)l;
            break;
#ifdef RA2_TARGET_GAME
        case SET_DISPLAY_UI_SCALE:
            if (l >= 0 && l < RA2_UI_SCALE_CHOICES) InterlockedExchange(&g_ui_reference, battle_ui_options[l].height);
            break;
        case SET_DISPLAY_SAMPLING:
            if (l >= 0 && l < RENDER_SAMPLE_CHOICES) InterlockedExchange(&g_display_samples, 1 << l);
            break;
#endif
        case SET_DISPLAY_VOXELS: ra2_vox_set_mode((int)l); break;
        case SET_DISPLAY_RESOLUTION:
            if (l > RES_CURRENT && l < RES_PRESET_START) detect_resolution(hw, (int)l);
            else if (l >= RES_PRESET_START && l < NRES + RES_PRESET_START) {
                int i = (int)l - RES_PRESET_START;
                set_game_resolution(ui_game_w(k_res[i][0], k_res[i][1]), k_res[i][1]);
            }
            break;
        }
        settings_save(hw);
        return 0;
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP:
        /* A right-click on the bars, outside the picture, opens the settings;
         * on the picture it is the game's (deselect, scroll). */
        if ((m == WM_RBUTTONDOWN || m == WM_RBUTTONUP) && !g_capture_target) {
            POINT p = { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
            if (!PtInRect(&g_dst, p)) {
                if (m == WM_RBUTTONUP) settings_menu(hw);
                return 0;
            }
        }
        if (m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN) SetCapture(hw);
        if ((m == WM_LBUTTONUP || m == WM_RBUTTONUP || m == WM_MBUTTONUP) &&
            !(w & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)))
            ReleaseCapture();
        int modern_controls = InterlockedCompareExchange(&g_modern_controls, 0, 0);
        if (m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK) {
            InterlockedExchange(&g_modern_shift_box_select,
                modern_controls && (w & MK_SHIFT) != 0);
            InterlockedExchange(&g_modern_shift_box_dragged, 0);
            g_modern_left_press.x = GET_X_LPARAM(l), g_modern_left_press.y = GET_Y_LPARAM(l);
        } else if (modern_controls && m == WM_MOUSEMOVE && (w & MK_LBUTTON)) {
            if (w & MK_SHIFT)
                InterlockedExchange(&g_modern_shift_box_select, 1);
            /* A wobble during a click is not a drag: only past the Windows
             * drag distance does the press become a box selection. */
            if (abs(GET_X_LPARAM(l) - g_modern_left_press.x) >= GetSystemMetrics(SM_CXDRAG) ||
                abs(GET_Y_LPARAM(l) - g_modern_left_press.y) >= GetSystemMetrics(SM_CYDRAG))
                InterlockedExchange(&g_modern_shift_box_dragged, 1);
        } else if (modern_controls && m == WM_LBUTTONUP) {
            if (w & MK_SHIFT) InterlockedExchange(&g_modern_shift_box_select, 1);
        }

        if (m == WM_LBUTTONDBLCLK && modern_controls) {
            POINT p = { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
            if (PtInRect(&g_dst, p)) {
                InterlockedExchange(&g_modern_left_double_click_at, (LONG)GetTickCount());
                InterlockedExchange(&g_modern_left_double_click_shift, (w & MK_SHIFT) != 0);
            }
        }
        if (middle_pan(m, w, GET_X_LPARAM(l), GET_Y_LPARAM(l))) return 0;
        forward_mouse(m == WM_LBUTTONDBLCLK ? WM_LBUTTONDOWN : m == WM_RBUTTONDBLCLK ? WM_RBUTTONDOWN : m,
                      w, GET_X_LPARAM(l), GET_Y_LPARAM(l));
        return 0;
#ifdef RA2_TARGET_GAME
    case WM_REAL_MOUSE + (WM_MOUSEWHEEL - WM_MOUSEFIRST):
        m = WM_MOUSEWHEEL;
        /* fall through */
#endif
    case WM_MOUSEWHEEL:
        if (hw && forward_menu_wheel(hw, w, l)) return 0;
#ifdef RA2_TARGET_GAME
        if (battlefield_wheel(hw, w, l)) return 0;
#endif
        forward_key(m, w, l);
        return 0;
    case WM_XBUTTONDOWN: case WM_XBUTTONUP: case WM_XBUTTONDBLCLK: {
        /* Mouse 4 and 5 send the key [keys] mouse4= / mouse5= name, through
         * the same path as the keyboard's (attack-move, the presenter's keys). */
        int id = HIWORD(w) == XBUTTON1 ? KEY_MOUSE4 : KEY_MOUSE5, vk = input_key(id);
        if (vk) {
            LPARAM kl = 1 | (LPARAM)MapVirtualKeyA(vk, MAPVK_VK_TO_VSC) << 16;
            if (m != WM_XBUTTONUP)
                fprintf(stderr, "[input] mouse%d -> key 0x%X\n", id == KEY_MOUSE4 ? 4 : 5, vk);
            wndproc(hw, m == WM_XBUTTONUP ? WM_KEYUP : WM_KEYDOWN, vk, m == WM_XBUTTONUP ? kl | 0xC0000000 : kl);
        }
        return TRUE;
    }
    case WM_REAL_MOUSE + (WM_MOUSEMOVE - WM_MOUSEFIRST): case WM_REAL_MOUSE + (WM_LBUTTONDOWN - WM_MOUSEFIRST):
    case WM_REAL_MOUSE + (WM_LBUTTONUP - WM_MOUSEFIRST): case WM_REAL_MOUSE + (WM_LBUTTONDBLCLK - WM_MOUSEFIRST):
    case WM_REAL_MOUSE + (WM_RBUTTONDOWN - WM_MOUSEFIRST): case WM_REAL_MOUSE + (WM_RBUTTONUP - WM_MOUSEFIRST):
    case WM_REAL_MOUSE + (WM_RBUTTONDBLCLK - WM_MOUSEFIRST): case WM_REAL_MOUSE + (WM_MBUTTONDOWN - WM_MOUSEFIRST):
    case WM_REAL_MOUSE + (WM_MBUTTONUP - WM_MOUSEFIRST): case WM_REAL_MOUSE + (WM_XBUTTONDOWN - WM_MOUSEFIRST):
    case WM_REAL_MOUSE + (WM_XBUTTONUP - WM_MOUSEFIRST): case WM_REAL_MOUSE + (WM_XBUTTONDBLCLK - WM_MOUSEFIRST): {
        POINT p = { GET_X_LPARAM(l), GET_Y_LPARAM(l) };   /* present_real_mouse: a screen point */
        ScreenToClient(hw, &p);
        return wndproc(hw, WM_MOUSEFIRST + (m - WM_REAL_MOUSE), w, MAKELPARAM(p.x, p.y));
    }
    case WM_SETCURSOR:
        /* In a battle the game draws its own; in the menus, the Windows
         * cursor it set (update_cursor). */
        if (LOWORD(l) == HTCLIENT) { SetCursor(host_menu_cursor()); return TRUE; }
        break;
    case WM_SYSKEYDOWN:
        if (w == VK_RETURN) { set_fullscreen(hw, !g_fullscreen); settings_save(hw); return 0; }
        if (presenter_key(hw, (int)w)) return 0;
        forward_key(m, w, l);
        return 0;
    case WM_KEYDOWN:
        if (ra2_modern_key((int)w, (l & 0x40000000) != 0)) return 0;
        if (presenter_key(hw, (int)w)) return 0;
        forward_key(m, w, l);
        return 0;
    case WM_CHAR: case WM_SYSCHAR:
        /* The game's own loops TranslateMessage the key-down forwarded
         * above into its character: forwarded too, every letter came twice. */
        return 0;
    case WM_KEYUP: case WM_SYSKEYUP:
        if (presenter_key_bound((int)w)) return 0;
        if (m == WM_KEYUP && input_key_is(KEY_ATTACKMOVE, (int)w) && ra2_modern_controls() && !host_menu_cursor())
            return 0;                       /* its key-down was taken (ra2_modern_key) */
        forward_key(m, w, l);
        return 0;
    case WM_ACTIVATE:                       /* Alt-Tab, a click elsewhere: the mouse goes free */
        g_active = LOWORD(w) != WA_INACTIVE;
        update_clip(hw);
        break;
    case WM_SIZE:
        g_iconic = w == SIZE_MINIMIZED;
        update_clip(hw);
        break;
    case WM_CLOSE:
        g_closing = 1;
        update_clip(hw);
        settings_save(hw);
        if (g_input_hwnd) PostMessageA(g_input_hwnd, WM_CLOSE, 0, 0);
        CloseHandle(CreateThread(NULL, 0, quit_soon, NULL, 0, NULL));
        return 0;
    }
    return hw ? DefWindowProcA(hw, m, w, l) : 0;     /* no window: the self-test */
}

/* RA2_FRAME_STATS=1: every 2 s, how many pictures the presenter showed, what
 * the copy out of the primary and the draw (upload, shader, Present) took,
 * and how many frames the game itself ran, so a slow picture says whether
 * the game or the presenter is slow. */
static void frame_stats(LARGE_INTEGER t0, LARGE_INTEGER t1, LARGE_INTEGER t2) {
    static int on = -1, n;
    static LARGE_INTEGER hz, start;
    static long long copy, drawn;
    static uint32_t game0;
    if (on < 0) on = getenv("RA2_FRAME_STATS") != NULL, QueryPerformanceFrequency(&hz), start = t0;
    if (!on) return;
    uint32_t game = *(volatile uint32_t*)(uintptr_t)RA2_GAME_FRAME_VA;
    copy += t1.QuadPart - t0.QuadPart, drawn += t2.QuadPart - t1.QuadPart, n++;
    if (t2.QuadPart - start.QuadPart < 2 * hz.QuadPart) return;
    double s = (double)(t2.QuadPart - start.QuadPart) / hz.QuadPart;
    /* the game's count starts again with each game: none counted across that */
    fprintf(stderr, "[present] %.1f pictures/s (copy %.1f ms, draw %.1f ms), game %.1f frames/s\n", n / s,
            1000.0 * copy / hz.QuadPart / n, 1000.0 * drawn / hz.QuadPart / n, game >= game0 ? (game - game0) / s : 0.0);
    game0 = game, start = t2, copy = drawn = 0, n = 0;
}


static DWORD WINAPI present_thread(LPVOID arg) {
    /* On the heap, not in the exe's image: two of these made it end above
     * 0x77000000, where Windows puts the 32-bit ntdll.dll, and Windows then
     * refused to start it ("The subsystem needed to support the image type is
     * not present", #30). */
    uint32_t* frame = (uint32_t*)malloc((size_t)4096 * 2160 * 4);
    uint32_t* ovbuf = (uint32_t*)malloc((size_t)4096 * 2160 * 4);   /* the 2x HD overlay (host_frame_overlay) */
    int fullscreen = (int)(intptr_t)arg;
    if (!frame || !ovbuf) return 0;
    timeBeginPeriod(1);              /* timeGetTime and Sleep(1) below in milliseconds */
    /* Per-monitor DPI aware, this thread only. Unaware, Windows stretched the
     * window's pixels by the display scale (2x at 200%) after our shader had
     * scaled them, and sharp-bilinear came out blurred. The game's own windows
     * stay unaware: nothing about how the game sees its screen changes. */
    {
        g_set_dpi_ctx = (set_dpi_ctx_t)GetProcAddress(GetModuleHandleA("user32.dll"),
                                                      "SetThreadDpiAwarenessContext");
        if (g_set_dpi_ctx) g_set_dpi_ctx((void*)(intptr_t)-4);   /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
    }
    WNDCLASSA wc = {0};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hIcon = LoadIconA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(1));
    wc.lpszClassName = "RA2Presenter";
    RegisterClassA(&wc);

    /* 4:3 at 85% of the work area's height: sharp-bilinear keeps whole texels
     * crisp at any scale, so there is no need to stop at a whole multiple (which
     * on a 1080p screen is 1x, a small window). */
    RECT wa, r = { 0, 0, 0, 0 };
    char saved[64] = "";
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    GetPrivateProfileStringA("present", "window", "", saved, sizeof saved, g_ini);
    if (!strcmp(saved, "center720")) {
        // Fit a 16:9 capture client inside the work area, including its frame.
        RECT border = {0};
        AdjustWindowRect(&border, WS_OVERLAPPEDWINDOW, FALSE);
        int width = wa.right - wa.left - (border.right - border.left);
        int height = wa.bottom - wa.top - (border.bottom - border.top);
        int unit = width / 16 < height / 9 ? width / 16 : height / 9;
        if (unit > 80) unit = 80;
        if (unit < 1) unit = 1;
        r.right = unit * 16;
        r.bottom = unit * 9;
    } else {
        r.bottom = (wa.bottom - wa.top) * 85 / 100;
        r.right = r.bottom * 4 / 3;
    }
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    int wx = wa.left + ((wa.right - wa.left) - ww) / 2, wy = wa.top + ((wa.bottom - wa.top) - wh) / 2;
    {
        int sx, sy, sw, sh;
        if (sscanf(saved, "%d,%d,%d,%d", &sx, &sy, &sw, &sh) == 4 && sw > 200 && sh > 150) {
            RECT want = { sx, sy, sx + sw, sy + sh };
            if (MonitorFromRect(&want, MONITOR_DEFAULTTONULL))           /* still on a screen */
                wx = sx, wy = sy, ww = sw, wh = sh;
        }
    }
    HWND hw = CreateWindowExA(0, "RA2Presenter", RA2_TITLE " (recomp)", WS_OVERLAPPEDWINDOW,
                              wx, wy, ww, wh, NULL, NULL, wc.hInstance, NULL);
    g_present_hwnd = hw;
    if (hw && mods_active()[0]) {                 /* the mod playing, in the title */
        char title[256];
        _snprintf(title, sizeof title - 1, RA2_TITLE " (recomp) - %s", mods_active()), title[sizeof title - 1] = 0;
        SetWindowTextA(hw, title);
    }
    if (!hw || !d3d_init(hw)) {
        fprintf(stderr, "[present] could not start; run with --classic for the original display\n");
        ExitProcess(5);
    }
    ShowWindow(hw, SW_SHOW);
    SetForegroundWindow(hw);
    if (fullscreen) set_fullscreen(hw, 1);
    GetClientRect(hw, &r);
    fprintf(stderr, "[present] Direct3D 11 presenter, %ldx%ld window, scaling %s (F12), fullscreen F11, settings F10\n",
            r.right, r.bottom, k_mode_names[g_mode]);
    for (;;) {
        MSG msg;
        int gw, gh;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        update_cursor(hw);
        update_clip(hw);                   /* a battle starting or ending, the window moved */
        /* The copy holds the primary's lock (4.6 ms at 1352x845 on a Mac), and
         * the game waits on that lock to draw: copying as fast as the loop ran
         * (97 a second, where vsync did not hold it back) kept the game at half
         * its speed. So a copy is made when the game has blitted a new frame,
         * and at least every 33 ms besides, for what Bink writes straight into
         * the primary (movies). */
        {
            static long seen = -1;
            static DWORD last;
            long n = host_frame_count();
            /* timeGetTime, not GetTickCount: that moves in 15 and 16 ms steps,
             * so after a 15 one "since < 16" held the picture to the next step,
             * 31 ms, and the 33 ms of a menu became 47 (21 pictures a second,
             * not 30). This thread's timeBeginPeriod(1) makes it milliseconds. */
            DWORD since = timeGetTime() - last;
            /* a battle copies into its frame surface more than once a frame:
             * at most one picture per 16 ms, a display's refresh */
            if ((n == seen && since < 33) || since < 16) { Sleep(1); continue; }
            seen = n, last = timeGetTime();
        }
        LARGE_INTEGER t0, t1, t2;
        QueryPerformanceCounter(&t0);
        int dx, dy, dw, dh;
        int hd = host_frame_overlay(frame, ovbuf, 4096, 2160, &gw, &gh, &dx, &dy, &dw, &dh);
        if (hd < 0) {                              /* locked: the last picture stays */
            Sleep(1);
            continue;
        }
        int full = gw;
        const uint32_t* pic = frame;
        gw = cut_menu_band(frame, gw, gh, 1);
#ifndef RA2_TARGET_GAME
        gw = ui_compose(frame, gw, gh, &pic);
#endif
        InterlockedExchange(&g_gw, gw);
        InterlockedExchange(&g_gh, gh);
        QueryPerformanceCounter(&t1);
        if (!hd) {
            draw(pic, gw, gh, NULL, 0, 0, 0, 0, 0, 0);
        } else if (gw != full) {
            const uint32_t *mapped = overlay_with_ui(ovbuf, full, gw, gh, hd);
            if (mapped) draw(pic, gw, gh, mapped, hd * gw, hd * gh, 0, 0, hd * gw, hd * gh);
            else draw(pic, gw, gh, NULL, 0, 0, 0, 0, 0, 0);
        } else {
            draw(pic, gw, gh, ovbuf, hd * gw, hd * gh, dx, dy, dw, dh);
        }
        QueryPerformanceCounter(&t2);
        frame_stats(t0, t1, t2);
    }
}

#ifdef RA2_TARGET_GAME
int present_zoom_step(int step) {
    HWND window = g_present_hwnd;
    return window && !host_menu_cursor() && PostMessageA(window, WM_BATTLE_ZOOM, step > 0, 0);
}
#endif

void present_real_mouse(UINT m, WPARAM w, POINT screen) {
    if (g_present_hwnd) PostMessageA(g_present_hwnd, WM_REAL_MOUSE + (m - WM_MOUSEFIRST), w, MAKELPARAM(screen.x, screen.y));
}

/* --selftest-input S (input.c): S seconds into a scripted run, in a battle,
 * the messages a player's mouse and keyboard send go through the window
 * procedure, with no window: the picture 2x in a wider client area, as on a
 * wide screen. What the presenter forwards reaches the game as in play; the
 * cursor lock only logs what it would clip. tools/playtest.py's
 * input-selftest reads the lines (docs/presenter.md). */
static void st_mouse(UINT m, WPARAM w, int x, int y, int ms) {
    wndproc(NULL, m, w, MAKELPARAM(x, y));
    Sleep(ms);
}

void present_selftest_input(void) {
    int gw, gh;
    input_mode(&gw, &gh);
    g_selftest = 1;
    input_selftest_live(1);
    InterlockedExchange(&g_gw, gw);
    InterlockedExchange(&g_gh, gh);
    SetRect(&g_dst, 160, 0, 160 + 2 * gw, 2 * gh);
    int cx = (g_dst.left + g_dst.right) / 2, cy = (g_dst.top + g_dst.bottom) / 2;
    fprintf(stderr, "[selftest] picture %dx%d drawn at %ld,%ld,%ld,%ld; controls %s, cursor lock %s\n", gw, gh,
            g_dst.left, g_dst.top, g_dst.right, g_dst.bottom, ra2_modern_controls() ? "modern" : "classic",
            cursor_lock_on() ? "on" : "off");

    /* The cursor lock: taken, given up on focus loss, minimise and the
     * settings menu, and taken again after each. */
    wndproc(NULL, WM_ACTIVATE, WA_ACTIVE, 0);
    wndproc(NULL, WM_ACTIVATE, WA_INACTIVE, 0);
    wndproc(NULL, WM_ACTIVATE, WA_ACTIVE, 0);
    wndproc(NULL, WM_SIZE, SIZE_MINIMIZED, 0);
    wndproc(NULL, WM_SIZE, SIZE_RESTORED, 0);
    wndproc(NULL, input_key(KEY_SETTINGS) == VK_F10 ? WM_SYSKEYDOWN : WM_KEYDOWN, input_key(KEY_SETTINGS), 1);

    /* Middle-drag: a right-drag scroll in the game, 100 game pixels right,
     * held a second; then a plain middle click, which sends nothing. */
    st_mouse(WM_MOUSEMOVE, 0, cx, cy, 200);
    st_mouse(WM_MBUTTONDOWN, MK_MBUTTON, cx, cy, 100);
    for (int k = 1; k <= 10; k++) st_mouse(WM_MOUSEMOVE, MK_MBUTTON, cx + 20 * k, cy, 60);
    Sleep(1000);
    st_mouse(WM_MBUTTONUP, 0, cx + 200, cy, 500);
    st_mouse(WM_MOUSEMOVE, 0, cx, cy, 200);
    st_mouse(WM_MBUTTONDOWN, MK_MBUTTON, cx, cy, 150);
    st_mouse(WM_MBUTTONUP, 0, cx, cy, 500);

    /* Mouse 4 and 5: the keys [keys] (or --bind) gives them. */
    st_mouse(WM_XBUTTONDOWN, MAKEWPARAM(MK_XBUTTON1, XBUTTON1), cx, cy, 150);
    st_mouse(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), cx, cy, 500);
    st_mouse(WM_XBUTTONDOWN, MAKEWPARAM(MK_XBUTTON2, XBUTTON2), cx, cy, 150);
    st_mouse(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON2), cx, cy, 500);

    wndproc(NULL, WM_ACTIVATE, WA_INACTIVE, 0);
    input_selftest_live(0);
    fprintf(stderr, "[selftest] done\n");
}

int present_mode_from_name(const char* name) {
    for (int i = 0; i < NMODES; i++)
        if (!_stricmp(name, k_mode_names[i])) return i;
    return -1;
}

void present_start(int mode, int fullscreen) {
    char v[16];
    settings_path();
    /* ra2.ini first; a choice on the command line (mode or fullscreen >= 0) wins. */
    int zoom = GetPrivateProfileIntA("present", "battlezoom", 150, g_ini);
    if (zoom >= 100 && zoom <= 200 && zoom % 25 == 0) zoom_percent = zoom;
    GetPrivateProfileStringA("present", "scale", "sharp", v, sizeof v, g_ini);
    g_mode = present_mode_from_name(v) >= 0 ? present_mode_from_name(v) : 0;
    GetPrivateProfileStringA("present", "bars", "blur", v, sizeof v, g_ini);
    g_bars = _stricmp(v, "black") != 0;
    GetPrivateProfileStringA("present", "controls", "classic", v, sizeof v, g_ini);
    InterlockedExchange(&g_modern_controls, g_controls_forced >= 0 ? g_controls_forced : !_stricmp(v, "modern"));
    GetPrivateProfileStringA("present", "cursorlock", "auto", v, sizeof v, g_ini);
    g_cursor_lock = !_stricmp(v, "on") || !strcmp(v, "1") ? 1 : !_stricmp(v, "off") || !strcmp(v, "0") ? 0 : -1;
    input_keys_load(g_ini);
    if (!battleinfo_cmdline()) {            /* --healthbars or --buildinfo win */
        GetPrivateProfileStringA("present", "healthbars", "selected", v, sizeof v, g_ini);
        ra2_healthbars = battleinfo_bars_from_name(v) >= 0 ? battleinfo_bars_from_name(v) : 0;
        ra2_buildinfo = GetPrivateProfileIntA("present", "buildinfo", 0, g_ini) != 0;
    }
    if (fullscreen < 0) fullscreen = GetPrivateProfileIntA("present", "fullscreen", 1, g_ini);
    if (!ra2_vox_hd_on) {                   /* --hd-voxels forces it; the ini holds 0 off, 2/3 scale */
        int hv = (int)GetPrivateProfileIntA("present", hdvox_key(), -1, g_ini);
        int smooth = 0;
        if (hv == -1) {
            hv = host_under_wine() ? 0 : 2;
            smooth = hv != 0 && !default_hd_voxels();
        }
        if (hv == 1) hv = 2;                /* legacy on = 2x */
        ra2_vox_hd_show = hv > 0;
        if (hv >= 2) ra2_vox_set_scale(hv);
        ra2_vox_aa = ra2_vox_hd_show && GetPrivateProfileIntA("present", "hdvox_aa", smooth, g_ini);
    }
    ra2_vox_hd_on = 1;                      /* on or off, F10 can switch them on (hdvox.h) */
    {
#ifdef RA2_TARGET_GAME
        int samples = GetPrivateProfileIntA("present", "supersampling", 0, g_ini);
        if (samples) InterlockedExchange(&g_display_samples, 1 << render_sample_index(samples));
        int reference = GetPrivateProfileIntA("present", "uiscale", 0, g_ini);
        /* Older Windows builds saved a multiplier. Use the closest preset
         * to the logical height it implied for the user's existing mode. */
        if (reference == 1) reference = -1;
        else if (reference == 2 || reference == 3) {
            int height = GetPrivateProfileIntA("Video", "ScreenHeight", BATTLE_AUTO_UI_HEIGHT, RA2_INI_NAME);
            int old_height = height / reference, distance = INT_MAX;
            reference = BATTLE_AUTO_UI_HEIGHT;
            for (int i = 2; i < RA2_UI_SCALE_CHOICES; ++i) {
                int candidate = battle_ui_options[i].height;
                int difference = abs(old_height - candidate);
                if (difference < distance) reference = candidate, distance = difference;
            }
        }
        if (battle_ui_option_index(reference) >= 0) InterlockedExchange(&g_ui_reference, reference);
#else
        int us = GetPrivateProfileIntA("present", "uiscale", 1, g_ini);
        InterlockedExchange(&g_ui_scale, us == 2 || us == 3 ? us : 1);
#endif
    }
    detect_resolution(NULL, RES_CURRENT);
    if (mode >= 0) g_mode = mode;
    input_live(1);
    CloseHandle(CreateThread(NULL, 0, present_thread, (LPVOID)(intptr_t)fullscreen, 0, NULL));
}

/* Whether Modern controls are on, for the lifted hooks that only act then
 * (Queue Five). */
int ra2_modern_controls(void) {
    return InterlockedCompareExchange(&g_modern_controls, 0, 0) != 0;
}

/* Called only from the lifted battlefield message dispatcher. A short right
 * click reuses the game's left-click action resolver. Once the pointer crosses
 * the Windows drag threshold, keep the native right-button path for camera pan. */
uint32_t ra2_modern_mouse_message(uint32_t message, int special_mode_active) {
    /* A middle-drag's right-down (middle_pan): the native pan from the start,
     * before the attack-move cancel and the click/drag split below. */
    int middle = message == WM_RBUTTONDOWN && InterlockedExchange(&g_modern_middle_pan, 0);
    g_modern_right_click = 0;
    if (!InterlockedCompareExchange(&g_modern_controls, 0, 0) || special_mode_active) {
        g_modern_right_gesture = 0;
        g_modern_right_pending = 0;
        g_modern_right_drag = 0;
        g_modern_suppress_left_release = 0;
        g_modern_suppress_right_deselect = 0;
        input_live_map_right_to_left(0);
        return message;
    }
    if (middle) {
        g_modern_right_gesture = 1;
        g_modern_right_drag = 1;
        g_modern_right_pending = 0;
        g_modern_suppress_left_release = 0;
        g_modern_suppress_right_deselect = 0;
        input_live_map_right_to_left(0);
        fprintf(stderr, "[modern] middle-drag pan\n");
        return message;
    }
    /* A right-click while attack-move is armed only cancels it. */
    if (message == WM_RBUTTONDOWN && attack_move_armed()) {
        *(volatile uint8_t*)(uintptr_t)RA2_ATTACK_MOVE_FLAG_VA = 0;
        g_attack_move_eat_right = 1;
        fprintf(stderr, "[modern] attack-move cancelled\n");
        return 0;
    }
    if (message == WM_RBUTTONUP && g_attack_move_eat_right) {
        g_attack_move_eat_right = 0;
        return 0;
    }
    if (message == WM_RBUTTONDOWN) {
        g_modern_right_gesture = 1;
        g_modern_right_pending = 0;
        g_modern_right_drag = 0;
        g_modern_suppress_left_release = 0;
        g_modern_suppress_right_deselect = 0;
        GetCursorPos(&g_modern_right_origin);
        input_live_map_right_to_left(1);
        return WM_LBUTTONDOWN;
    }
    if (message == WM_MOUSEMOVE && g_modern_right_gesture && !g_modern_right_drag) {
        if (g_modern_right_pending) {
            g_modern_right_pending = 0;
            g_modern_right_drag = 1;
            return WM_RBUTTONDOWN;          /* start native pan after the left release was handled */
        }
        POINT point;
        if (GetCursorPos(&point)) {
            int dx = GetSystemMetrics(SM_CXDRAG);
            int dy = GetSystemMetrics(SM_CYDRAG);
            if (dx < 1) dx = 4;
            if (dy < 1) dy = 4;
            if (abs(point.x - g_modern_right_origin.x) >= dx ||
                abs(point.y - g_modern_right_origin.y) >= dy) {
                g_modern_right_pending = 1;
                g_modern_suppress_left_release = 1;
                input_live_map_right_to_left(0);
                return WM_LBUTTONUP;        /* release the synthetic left-down without a click */
            }
        }
        return message;
    }
    if (message == WM_RBUTTONUP && g_modern_right_gesture) {
        int was_pending = g_modern_right_pending;
        int was_drag = g_modern_right_drag;
        g_modern_right_gesture = 0;
        g_modern_right_pending = 0;
        g_modern_right_drag = 0;
        g_modern_suppress_right_deselect = was_drag;
        input_live_map_right_to_left(0);
        if (was_drag) return message;       /* preserve native right-up */
        if (was_pending) return 0;          /* threshold crossed before a native pan could start */
        g_modern_right_click = 1;
        return WM_LBUTTONUP;
    }
    return message;
}

/* RadarClass encodes left-button events in the low flag nibble and
 * right-button events in the high nibble. Hover's 0x88 flag is symmetric,
 * so swapping nibbles changes button semantics without turning hover into a
 * click action. */
uint32_t ra2_modern_radar_event_flags(uint32_t flags) {
    if (!InterlockedCompareExchange(&g_modern_controls, 0, 0)) {
        input_live_swap_left_right(0);
        return flags;
    }
    input_live_swap_left_right(input_live_button_state() & (MK_LBUTTON | MK_RBUTTON));
    return ((flags & 0x0Fu) << 4) | ((flags & 0xF0u) >> 4);
}

/* Results of ra2_modern_left_click_action besides the game's own action
 * values. The mouse-up patch in run_lift.py ('action' in MODERN_CONTROLS_TARGETS)
 * tests for these exact values.
 *
 * Action None does not make the mouse-up handler (0x004AB9B0) a no-op: with a
 * selectable, unselected target it still takes the select branch (0x004ABDE1).
 * A click that must not select anything therefore passes None with no target
 * at all, which leaves the handler through its plain exit. */
#define MODERN_CLICK_CLEAR_SELECTION 0xFFFFFFFFu /* clear the selection, then None */
#define MODERN_CLICK_IGNORE          0xFFFFFFFEu /* None with the target dropped */

/* The game's Action values the resolver rewrites. */
enum { ACTION_NONE = 0, ACTION_MOVE = 1, ACTION_SELECT = 7, ACTION_TOGGLE_SELECT = 8 };

uint32_t ra2_modern_left_click_action(uint32_t action, uint32_t target,
                                      uint32_t target_vtable, int selected_in_group,
                                      uint32_t selection_count, int special) {
    /* The release that hands a right-drag to the native pan is not a click. */
    if (g_modern_suppress_left_release) {
        g_modern_suppress_left_release = 0;
        return MODERN_CLICK_IGNORE;
    }
    LONG double_click_at = InterlockedExchange(&g_modern_left_double_click_at, 0);
    int double_click = double_click_at &&
        (DWORD)(GetTickCount() - (DWORD)double_click_at) <= GetDoubleClickTime();
    int additive_double_click = InterlockedExchange(&g_modern_left_double_click_shift, 0) &&
        double_click;
    if (!InterlockedCompareExchange(&g_modern_controls, 0, 0) || special)
        return action;

    /* Attack-move armed and a click on the ground: the game's own order, which
     * the armed flag turns into mission AttackMove. On an object the click is
     * an ordinary one; ra2_modern_end_left_up disarms it after either. */
    if (!target && !g_modern_right_click && attack_move_armed()) {
        fprintf(stderr, "[modern] attack-move order (action %u)\n", action);
        return action;
    }

    int selecting = action == ACTION_SELECT || action == ACTION_TOGGLE_SELECT;
    if (g_modern_right_click) {
        /* A routed right-click issues contextual orders only. Select and
         * ToggleSelect would change the selection, and None can too (see
         * MODERN_CLICK_IGNORE). Every other action passes through. */
        return action == ACTION_NONE || selecting ? MODERN_CLICK_IGNORE : action;
    }

    int selectable_unit = target && (target_vtable == RA2_MODERN_UNIT_VTABLE ||
                                     target_vtable == RA2_MODERN_INFANTRY_VTABLE ||
                                     target_vtable == RA2_MODERN_AIRCRAFT_VTABLE);
    if (!double_click && action == ACTION_MOVE && selectable_unit && !selected_in_group &&
        InterlockedCompareExchange(&g_modern_shift_box_select, 0, 0))
        g_modern_skip_selection_clear = 1;

    if (double_click && selectable_unit) {
        /* The game's same-type selection runs once the mouse-up handler has
         * returned (ra2_modern_take_type_select), so its own on-screen and
         * ownership rules apply. Shift keeps the old group while it adds the
         * matching units. */
        g_modern_type_select = 1;
        if (additive_double_click) {
            g_modern_skip_selection_clear = 1;
            return MODERN_CLICK_IGNORE;
        }
        return action == ACTION_MOVE ? ACTION_SELECT : selecting ? action : ACTION_NONE;
    }

    /* Shift on an object that is already selected: the game's own ToggleSelect,
     * which calls only that object's Deselect(). */
    if (target && selected_in_group && InterlockedCompareExchange(&g_modern_shift_box_select, 0, 0))
        return ACTION_TOGGLE_SELECT;

    /* A unit in a multi-unit selection: force the ordinary single-object path,
     * which clears the group before adding the clicked unit back. */
    if (selectable_unit && selected_in_group && selection_count > 1) return ACTION_SELECT;

    /* Open ground: a plain click clears the selection; with Shift, which only
     * ever adds to the selection, it leaves it alone. */
    if (!target) {
        if (selecting) return action;
        return InterlockedCompareExchange(&g_modern_shift_box_select, 0, 0)
            ? MODERN_CLICK_IGNORE : MODERN_CLICK_CLEAR_SELECTION;
    }
    if (action == ACTION_MOVE) return ACTION_SELECT;
    return selecting ? action : ACTION_NONE;
}

/* After the click's mouse-up handler: whether it asked for a same-type
 * selection, which the lifted hook runs before ra2_modern_end_left_up. */
int ra2_modern_take_type_select(void) {
    int type_select = g_modern_type_select;
    g_modern_type_select = 0;
    return type_select;
}

/* The click is done: a selection-clear skip it set and did not use must not
 * leak into a later click. */
void ra2_modern_end_left_up(void) {
    g_modern_skip_selection_clear = 0;
    g_modern_box_shift = 0;
    /* Attack-move lasts one battlefield click, whatever the click did. */
    if (InterlockedCompareExchange(&g_modern_controls, 0, 0))
        *(volatile uint8_t*)(uintptr_t)RA2_ATTACK_MOVE_FLAG_VA = 0;
}

/* The shared selection-clear routine (sub_0048DC90 in Yuri's Revenge): skip it
 * once during a Shift-click or Shift-double-click that adds to the selection,
 * or at the end of a Shift box drag. */
int ra2_modern_preserve_global_selection_clear(void) {
    LONG modern = InterlockedCompareExchange(&g_modern_controls, 0, 0);
    if (g_modern_skip_selection_clear) {
        g_modern_skip_selection_clear = 0;
        if (modern) return 1;
    }
    LONG dragged = InterlockedCompareExchange(&g_modern_shift_box_dragged, 0, 0);
    LONG shifted = dragged
        ? InterlockedExchange(&g_modern_shift_box_select, 0)
        : InterlockedCompareExchange(&g_modern_shift_box_select, 0, 0);
    return modern && dragged && shifted;
}

/* The mouse-up handler's own box-selection and target-object clear calls. */
int ra2_modern_preserve_shift_selection(void) {
    LONG modern = InterlockedCompareExchange(&g_modern_controls, 0, 0);
    LONG latched = InterlockedExchange(&g_modern_shift_box_select, 0);
    if (modern && latched) g_modern_box_shift = 1;
    return modern && latched;
}

/* A Shift box selection adds the boxed units, unless every one of them is
 * selected already: then it removes them. The lifted hooks walk the box twice,
 * a dry run that only counts (ra2_modern_box_object) and then the real one. */
enum { MODERN_BOX_SELECT, MODERN_BOX_COUNT, MODERN_BOX_DESELECT };

int ra2_modern_shift_box_begin(void) {
    int shift = g_modern_box_shift || InterlockedCompareExchange(&g_modern_shift_box_select, 0, 0);
    if (!InterlockedCompareExchange(&g_modern_controls, 0, 0) || !shift) return 0;
    g_modern_box_mode = MODERN_BOX_COUNT;
    g_modern_box_objects = g_modern_box_unselected = 0;
    return 1;
}

void ra2_modern_shift_box_decide(void) {
    g_modern_box_mode = g_modern_box_objects && !g_modern_box_unselected
        ? MODERN_BOX_DESELECT : MODERN_BOX_SELECT;
}

void ra2_modern_shift_box_end(void) {
    g_modern_box_mode = MODERN_BOX_SELECT;
    g_modern_box_shift = 0;
}

/* For each selectable object in the box: 0 skip it, 1 Select() it as the game
 * would, 2 Deselect() it. */
int ra2_modern_box_object(int selected) {
    switch (g_modern_box_mode) {
    case MODERN_BOX_COUNT:
        g_modern_box_objects++;
        if (!selected) g_modern_box_unselected++;
        return 0;
    case MODERN_BOX_DESELECT:
        return selected ? 2 : 0;
    default:
        return 1;
    }
}

int ra2_modern_consume_right_drag_release(void) {
    int consume = g_modern_suppress_right_deselect;
    g_modern_suppress_right_deselect = 0;
    return consume;
}
