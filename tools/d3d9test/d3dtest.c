/* A small 32-bit Windows program that draws with Direct3D 9, to test the runtime's graphics path without the game.
 *
 * What it does: makes a window and a device the way Unity does (shader model 3, D24S8, no fixed-function drawing),
 * fills textures through LockRect (also compressed ones and mipmaps), draws into a render texture and to the screen,
 * reads pixels back and compares them with what they must be, presents a few frames. One line per check on stdout;
 * exit code = number of failures. Built by build.sh (no C library); the runtime runs it like the game's exe. */
#define CINTERFACE
#include <windows.h>
#include <d3d9.h>

#define IMP(t) __declspec(dllimport) t __stdcall
IMP(void) ExitProcess(UINT);
IMP(HMODULE) LoadLibraryA(LPCSTR);
IMP(void *) GetProcAddress(HMODULE, LPCSTR);
IMP(HANDLE) GetStdHandle(DWORD);
IMP(BOOL) WriteFile(HANDLE, LPCVOID, DWORD, DWORD *, void *);
IMP(HANDLE) CreateFileA(LPCSTR, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
IMP(BOOL) CloseHandle(HANDLE);
IMP(HMODULE) GetModuleHandleA(LPCSTR);
IMP(DWORD) GetTickCount(void);
typedef LONG(__stdcall *WNDPROC_)(HWND, UINT, UINT, LONG);
typedef struct { UINT style; WNDPROC_ proc; int x1, x2; HMODULE inst; HANDLE icon, cursor, brush; LPCWSTR menu, name; } WC;
typedef struct { HWND h; UINT m; UINT w; LONG l; DWORD t; POINT p; } MSG_;
IMP(WORD) RegisterClassW(const WC *);
IMP(HWND) CreateWindowExW(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HANDLE, HMODULE, void *);
IMP(LONG) DefWindowProcW(HWND, UINT, UINT, LONG);
IMP(BOOL) ShowWindow(HWND, int);
IMP(BOOL) PeekMessageW(MSG_ *, HWND, UINT, UINT, UINT);
IMP(LONG) DispatchMessageW(const MSG_ *);

int _fltused;
void *memset(void *d, int v, size_t n) { BYTE *p = d; while (n--) *p++ = (BYTE)v; return d; }
void *memcpy(void *d, const void *s, size_t n) { BYTE *p = d; const BYTE *q = s; while (n--) *p++ = *q++; return d; }

static HANDLE out;
static int fails;
static void put(const char *s) { DWORD n = 0, w; while (s[n]) n++; WriteFile(out, s, n, &w, 0); }
static void hex(DWORD v) { char b[12]; for (int i = 0; i < 8; i++) b[i] = "0123456789abcdef"[v >> (28 - 4 * i) & 15]; b[8] = 0; put(b); }
static void check(const char *name, int ok, DWORD got) {
    put(ok ? "ok    " : "FAIL  "); put(name); put("  "); hex(got); put("\n");
    if (!ok) fails++;
}
#define HR(name, call) do { HRESULT r_ = (call); check(name, r_ >= 0, (DWORD)r_); } while (0)

static LONG __stdcall proc(HWND h, UINT m, UINT w, LONG l) { return DefWindowProcW(h, m, w, l); }

static const DWORD vs[] = {0xFFFE0300,
    0x0200001F, 0x80000000, 0x900F0000,                         /* dcl_position v0 */
    0x0200001F, 0x80000005, 0x900F0001,                         /* dcl_texcoord v1 */
    0x0200001F, 0x80000000, 0xE00F0000,                         /* dcl_position o0 */
    0x0200001F, 0x80000005, 0xE00F0001,                         /* dcl_texcoord o1 */
    0x03000005, 0x800F0000, 0x90E40000, 0xA0E40000,             /* mul r0, v0, c0  (scale) */
    0x03000002, 0xE00F0000, 0x80E40000, 0xA0E40001,             /* add o0, r0, c1  (offset) */
    0x02000001, 0xE00F0001, 0x90E40001,                         /* mov o1, v1 */
    0x0000FFFF};
static const DWORD ps[] = {0xFFFF0300,
    0x0200001F, 0x80000005, 0x90030000,                         /* dcl_texcoord v0.xy */
    0x0200001F, 0x90000000, 0xA00F0800,                         /* dcl_2d s0 */
    0x03000042, 0x800F0000, 0x90E40000, 0xA0E40800,             /* texld r0, v0, s0 */
    0x03000005, 0x800F0800, 0x80E40000, 0xA0E40000,             /* mul oC0, r0, c0 */
    0x0000FFFF};

typedef struct { float x, y, z, w, u, v; } V;
static IDirect3DDevice9 *dev;
static IDirect3DVertexBuffer9 *vb;
static IDirect3DIndexBuffer9 *ib;

static void quad(float sx, float sy, float ox, float oy, float r, float g, float b, float a) {
    float c0[4] = {sx, sy, 1, 1}, c1[4] = {ox, oy, 0, 0}, p0[4] = {r, g, b, a};
    dev->lpVtbl->SetVertexShaderConstantF(dev, 0, c0, 1);
    dev->lpVtbl->SetVertexShaderConstantF(dev, 1, c1, 1);
    dev->lpVtbl->SetPixelShaderConstantF(dev, 0, p0, 1);
    HRESULT h = dev->lpVtbl->DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2);
    if (h < 0) check("DrawIndexedPrimitive", 0, h);
}
static DWORD pixel(IDirect3DSurface9 *s, int x, int y) {           /* s: a system-memory copy */
    D3DLOCKED_RECT l;
    RECT r = {x, y, x + 1, y + 1};
    if (s->lpVtbl->LockRect(s, &l, &r, D3DLOCK_READONLY) < 0) return 0xDEAD0001;
    DWORD v = *(DWORD *)l.pBits;
    s->lpVtbl->UnlockRect(s);
    return v;
}
static int near_(DWORD a, DWORD b, int tol) {
    for (int i = 0; i < 32; i += 8) { int d = (int)(a >> i & 255) - (int)(b >> i & 255); if (d < -tol || d > tol) return 0; }
    return 1;
}
static void expect(const char *name, IDirect3DSurface9 *s, int x, int y, DWORD want) {
    DWORD got = pixel(s, x, y);
    check(name, near_(got, want, 2), got);
}

/* managed textures of many kinds, filled with noise, not used by any draw for 40 frames (DXVK then drops its copy in
 * system memory, patch 15_evict), then read back: every level and face must still hold what was written */
static DWORD noise(DWORD *r) { *r ^= *r << 13; *r ^= *r >> 17; *r ^= *r << 5; return *r; }
static int block(DWORD f) { return f == D3DFMT_DXT1 || f == D3DFMT_DXT5; }
static void managed(int check_) {
    static const struct { DWORD f; WORD bits, w, h, levels, cube; const char *n; } K[] = {
        {D3DFMT_A8R8G8B8, 32, 64, 64, 7, 0, "A8R8G8B8 64x64"}, {D3DFMT_X8R8G8B8, 32, 1280, 720, 11, 0, "X8R8G8B8 1280x720"}, {D3DFMT_A8R8G8B8, 32, 710, 57, 10, 0, "A8R8G8B8 710x57"},
        {D3DFMT_A8R8G8B8, 32, 483, 332, 1, 0, "A8R8G8B8 483x332"}, {D3DFMT_A8, 8, 64, 64, 1, 0, "A8 64x64"}, {D3DFMT_A8, 8, 128, 128, 8, 0, "A8 128x128"},
        {D3DFMT_L8, 8, 100, 30, 1, 0, "L8 100x30"}, {51, 16, 256, 64, 1, 0, "A8L8 256x64"}, {D3DFMT_R5G6B5, 16, 33, 65, 1, 0, "R5G6B5 33x65"}, {D3DFMT_A4R4G4B4, 16, 64, 32, 6, 0, "A4R4G4B4 64x32"},
        {D3DFMT_DXT1, 4, 2048, 2048, 12, 0, "DXT1 2048x2048"}, {D3DFMT_DXT5, 8, 1024, 1024, 11, 0, "DXT5 1024x1024"}, {D3DFMT_DXT5, 8, 700, 800, 1, 0, "DXT5 700x800"},
        {D3DFMT_DXT5, 8, 512, 256, 10, 0, "DXT5 512x256"}, {D3DFMT_A8R8G8B8, 32, 1, 1, 1, 1, "cube A8R8G8B8 1"}, {D3DFMT_DXT5, 8, 128, 128, 8, 1, "cube DXT5 128"}, {D3DFMT_A8R8G8B8, 32, 16, 16, 5, 1, "cube A8R8G8B8 16"},
        {D3DFMT_A16B16G16R16, 64, 40, 40, 1, 0, "A16B16G16R16 40x40"}, {113, 64, 32, 32, 6, 0, "A16B16G16R16F 32x32"}};
    static void *t[sizeof K / sizeof *K];
    for (int i = 0; i < (int)(sizeof K / sizeof *K); i++) {
        if (!check_) {
            HRESULT r = K[i].cube ? dev->lpVtbl->CreateCubeTexture(dev, K[i].w, K[i].levels, 0, K[i].f, D3DPOOL_MANAGED, (IDirect3DCubeTexture9 **)&t[i], 0)
                                  : dev->lpVtbl->CreateTexture(dev, K[i].w, K[i].h, K[i].levels, 0, K[i].f, D3DPOOL_MANAGED, (IDirect3DTexture9 **)&t[i], 0);
            if (r < 0) { check(K[i].n, 0, r); t[i] = 0; }
        }
        if (!t[i]) continue;
        DWORD rnd = 77u + i, bad = 0;
        for (int face = 0; face < (K[i].cube ? 6 : 1); face++) for (int l = 0; l < K[i].levels; l++) {
            D3DLOCKED_RECT lr;
            HRESULT r = K[i].cube ? ((IDirect3DCubeTexture9 *)t[i])->lpVtbl->LockRect((IDirect3DCubeTexture9 *)t[i], face, l, &lr, 0, check_ ? D3DLOCK_READONLY : 0)
                                  : ((IDirect3DTexture9 *)t[i])->lpVtbl->LockRect((IDirect3DTexture9 *)t[i], l, &lr, 0, check_ ? D3DLOCK_READONLY : 0);
            if (r < 0) { check(K[i].n, 0, r); return; }
            int w = K[i].w >> l ? K[i].w >> l : 1, h = K[i].h >> l ? K[i].h >> l : 1;
            int row = block(K[i].f) ? (w + 3) / 4 * K[i].bits * 2 : w * K[i].bits / 8, rows = block(K[i].f) ? (h + 3) / 4 : h;
            for (int y = 0; y < rows; y++) for (int x = 0; x < row; x++) {
                BYTE b = (BYTE)noise(&rnd), *p = (BYTE *)lr.pBits + y * lr.Pitch + x;
                if (K[i].f == 113) b &= 0x3F;                                             /* no NaN */
                if (!check_) *p = b; else if (*p != b && !(K[i].f == D3DFMT_X8R8G8B8 && x % 4 == 3) && !bad) bad = 0x80000000u | face << 24 | l << 16 | y;
            }
            if (K[i].cube) ((IDirect3DCubeTexture9 *)t[i])->lpVtbl->UnlockRect((IDirect3DCubeTexture9 *)t[i], face, l);
            else ((IDirect3DTexture9 *)t[i])->lpVtbl->UnlockRect((IDirect3DTexture9 *)t[i], l);
        }
        if (check_) check(K[i].n, !bad, bad);
    }
}

void start(void) {
    out = GetStdHandle((DWORD)-11);
    static WC wc;
    wc.proc = proc; wc.inst = GetModuleHandleA(0); wc.name = L"UnityWndClass";
    RegisterClassW(&wc);
    HWND w = CreateWindowExW(0, L"UnityWndClass", L"d3dtest", 0x10CF0000, 0, 0, 640, 360, 0, 0, wc.inst, 0);
    check("CreateWindowEx", w != 0, (DWORD)w);
    ShowWindow(w, 5);
    HMODULE lib = LoadLibraryA("d3d9.dll");
    check("LoadLibrary d3d9.dll", lib != 0, (DWORD)lib);
    IDirect3D9 *(__stdcall *create)(UINT) = (void *)GetProcAddress(lib, "Direct3DCreate9");
    check("GetProcAddress Direct3DCreate9", create != 0, (DWORD)create);
    IDirect3D9 *d = create ? create(D3D_SDK_VERSION) : 0;
    check("Direct3DCreate9", d != 0, (DWORD)d);
    if (!d) ExitProcess(99);
    static D3DADAPTER_IDENTIFIER9 id;
    HR("GetAdapterIdentifier", d->lpVtbl->GetAdapterIdentifier(d, 0, 0, &id));
    put("      "); put(id.Description); put(" / "); put(id.Driver); put("\n");
    D3DDISPLAYMODE dm;
    HR("GetAdapterDisplayMode", d->lpVtbl->GetAdapterDisplayMode(d, 0, &dm));
    put("      "); hex(dm.Width); put(" x "); hex(dm.Height); put(" format "); hex(dm.Format); put("\n");
    UINT modes = d->lpVtbl->GetAdapterModeCount(d, 0, D3DFMT_X8R8G8B8);
    check("GetAdapterModeCount", modes > 0, modes);
    static D3DCAPS9 caps;
    HR("GetDeviceCaps", d->lpVtbl->GetDeviceCaps(d, 0, D3DDEVTYPE_HAL, &caps));
    check("shader model 3", caps.VertexShaderVersion >= 0xFFFE0300 && caps.PixelShaderVersion >= 0xFFFF0300, caps.PixelShaderVersion);
    check("max texture size", caps.MaxTextureWidth >= 4096, caps.MaxTextureWidth);
    static const struct { DWORD f, usage, type; const char *n; } F[] = {
        {D3DFMT_A8R8G8B8, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, "RT A8R8G8B8"}, {113, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, "RT A16B16G16R16F"},
        {114, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, "RT R32F"}, {111, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE, "RT R16F"},
        {MAKEFOURCC('N','U','L','L'), D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, "NULL render target"},
        {MAKEFOURCC('I','N','T','Z'), D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, "INTZ depth texture"},
        {MAKEFOURCC('D','F','2','4'), D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, "DF24 depth texture"},
        {MAKEFOURCC('D','F','1','6'), D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, "DF16 depth texture"},
        {D3DFMT_D24S8, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, "D24S8 texture"}, {D3DFMT_D16, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, "D16 texture"},
        {D3DFMT_DXT1, 0, D3DRTYPE_TEXTURE, "DXT1"}, {D3DFMT_DXT5, 0, D3DRTYPE_TEXTURE, "DXT5"}, {D3DFMT_A8, 0, D3DRTYPE_TEXTURE, "A8"},
        {D3DFMT_L8, 0, D3DRTYPE_TEXTURE, "L8"}, {D3DFMT_A8R8G8B8, D3DUSAGE_QUERY_SRGBREAD, D3DRTYPE_TEXTURE, "sRGB read"},
        {D3DFMT_A8R8G8B8, D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_SRGBWRITE, D3DRTYPE_TEXTURE, "sRGB write"}};
    put("formats:");
    for (int i = 0; i < (int)(sizeof F / sizeof *F); i++) {
        HRESULT r = d->lpVtbl->CheckDeviceFormat(d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, F[i].usage, F[i].type, F[i].f);
        put(r == 0 ? " +" : " -"); put(F[i].n);
    }
    put("\n");

    D3DPRESENT_PARAMETERS pp;
    memset(&pp, 0, sizeof pp);
    pp.BackBufferWidth = 640; pp.BackBufferHeight = 360; pp.BackBufferFormat = D3DFMT_A8R8G8B8; pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = w; pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8; pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    HRESULT r = d->lpVtbl->CreateDevice(d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_PUREDEVICE, &pp, &dev);
    check("CreateDevice", r >= 0 && dev, r);
    if (r < 0 || !dev) ExitProcess(98);

    IDirect3DVertexDeclaration9 *decl;
    static const D3DVERTEXELEMENT9 el[] = {{0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITION, 0}, {0, 16, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0}, D3DDECL_END()};
    HR("CreateVertexDeclaration", dev->lpVtbl->CreateVertexDeclaration(dev, el, &decl));
    IDirect3DVertexShader9 *v;
    IDirect3DPixelShader9 *p;
    HR("CreateVertexShader", dev->lpVtbl->CreateVertexShader(dev, vs, &v));
    HR("CreatePixelShader", dev->lpVtbl->CreatePixelShader(dev, ps, &p));
    HR("CreateVertexBuffer (dynamic)", dev->lpVtbl->CreateVertexBuffer(dev, 4 * sizeof(V), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &vb, 0));
    HR("CreateIndexBuffer", dev->lpVtbl->CreateIndexBuffer(dev, 12, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, 0));
    void *m = 0;
    HR("Lock vertices", vb->lpVtbl->Lock(vb, 0, 0, &m, D3DLOCK_DISCARD));
    static const V q[4] = {{-1, 1, 0.5f, 1, 0, 0}, {1, 1, 0.5f, 1, 1, 0}, {-1, -1, 0.5f, 1, 0, 1}, {1, -1, 0.5f, 1, 1, 1}};
    if (m) memcpy(m, q, sizeof q);
    HR("Unlock vertices", vb->lpVtbl->Unlock(vb));
    m = 0;
    HR("Lock indices", ib->lpVtbl->Lock(ib, 0, 0, &m, 0));
    static const WORD ix[6] = {0, 1, 2, 2, 1, 3};
    if (m) memcpy(m, ix, sizeof ix);
    HR("Unlock indices", ib->lpVtbl->Unlock(ib));

    /* a 64x64 texture, managed, 7 levels: left half red, right half blue; top-left 8x8 white */
    IDirect3DTexture9 *tex;
    HR("CreateTexture (managed, mipmaps)", dev->lpVtbl->CreateTexture(dev, 64, 64, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, 0));
    for (UINT l = 0; l < tex->lpVtbl->GetLevelCount(tex); l++) {
        D3DLOCKED_RECT lr;
        int n = 64 >> l;
        if (tex->lpVtbl->LockRect(tex, l, &lr, 0, 0) < 0) { check("LockRect level", 0, l); break; }
        for (int y = 0; y < n; y++) for (int x = 0; x < n; x++)
            ((DWORD *)((BYTE *)lr.pBits + y * lr.Pitch))[x] = l == 0 && x < 8 && y < 8 ? 0xFFFFFFFF : x < n / 2 ? 0xFFFF0000 : 0xFF0000FF;
        tex->lpVtbl->UnlockRect(tex, l);
    }
    /* a compressed one: every block solid green (DXT1) */
    IDirect3DTexture9 *dxt;
    HR("CreateTexture DXT1", dev->lpVtbl->CreateTexture(dev, 32, 32, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &dxt, 0));
    {
        D3DLOCKED_RECT lr;
        HR("LockRect DXT1", dxt->lpVtbl->LockRect(dxt, 0, &lr, 0, 0));
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
            DWORD *b = (DWORD *)((BYTE *)lr.pBits + y * lr.Pitch) + 2 * x;
            b[0] = 0x07E0; b[1] = 0;
        }
        dxt->lpVtbl->UnlockRect(dxt, 0);
    }
    /* system memory -> default pool */
    IDirect3DTexture9 *st, *def;
    HR("CreateTexture (system memory)", dev->lpVtbl->CreateTexture(dev, 16, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &st, 0));
    HR("CreateTexture (default)", dev->lpVtbl->CreateTexture(dev, 16, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &def, 0));
    {
        D3DLOCKED_RECT lr;
        HR("LockRect system memory", st->lpVtbl->LockRect(st, 0, &lr, 0, 0));
        for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) ((DWORD *)((BYTE *)lr.pBits + y * lr.Pitch))[x] = 0xFFFFFF00;
        st->lpVtbl->UnlockRect(st, 0);
    }
    HR("UpdateTexture", dev->lpVtbl->UpdateTexture(dev, (IDirect3DBaseTexture9 *)st, (IDirect3DBaseTexture9 *)def));

    IDirect3DTexture9 *rt;
    IDirect3DSurface9 *rts, *bb, *sys, *sysbb;
    HR("CreateTexture (render target)", dev->lpVtbl->CreateTexture(dev, 256, 256, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rt, 0));
    HR("GetSurfaceLevel", rt->lpVtbl->GetSurfaceLevel(rt, 0, &rts));
    HR("GetBackBuffer", dev->lpVtbl->GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb));
    HR("CreateOffscreenPlainSurface", dev->lpVtbl->CreateOffscreenPlainSurface(dev, 256, 256, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, 0));
    HR("CreateOffscreenPlainSurface (screen)", dev->lpVtbl->CreateOffscreenPlainSurface(dev, 640, 360, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sysbb, 0));
    IDirect3DSurface9 *ds;
    HR("GetDepthStencilSurface", dev->lpVtbl->GetDepthStencilSurface(dev, &ds));
    IDirect3DQuery9 *occ = 0, *ev = 0;
    HR("CreateQuery occlusion", dev->lpVtbl->CreateQuery(dev, D3DQUERYTYPE_OCCLUSION, &occ));
    HR("CreateQuery event", dev->lpVtbl->CreateQuery(dev, D3DQUERYTYPE_EVENT, &ev));

    managed(0);
    DWORD t0 = GetTickCount();
    for (int frame = 0; frame < 8; frame++) {
        MSG_ msg;
        while (PeekMessageW(&msg, 0, 0, 0, 1)) DispatchMessageW(&msg);
        HRESULT b = dev->lpVtbl->BeginScene(dev);
        if (b < 0) check("BeginScene", 0, b);
        dev->lpVtbl->SetVertexDeclaration(dev, decl);
        dev->lpVtbl->SetVertexShader(dev, v);
        dev->lpVtbl->SetPixelShader(dev, p);
        dev->lpVtbl->SetStreamSource(dev, 0, vb, 0, sizeof(V));
        dev->lpVtbl->SetIndices(dev, ib);
        dev->lpVtbl->SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
        dev->lpVtbl->SetRenderState(dev, D3DRS_ZENABLE, FALSE);
        dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        dev->lpVtbl->SetSamplerState(dev, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        /* into the render texture: background, then the picture in the left half */
        dev->lpVtbl->SetDepthStencilSurface(dev, 0);
        dev->lpVtbl->SetRenderTarget(dev, 0, rts);
        dev->lpVtbl->Clear(dev, 0, 0, D3DCLEAR_TARGET, 0xFF204060, 1.0f, 0);
        dev->lpVtbl->SetTexture(dev, 0, (IDirect3DBaseTexture9 *)tex);
        if (occ) occ->lpVtbl->Issue(occ, D3DISSUE_BEGIN);
        quad(0.5f, 1, -0.5f, 0, 1, 1, 1, 1);
        if (occ) occ->lpVtbl->Issue(occ, D3DISSUE_END);
        /* to the screen: the render texture left, green (DXT1) top right, yellow blended half bottom right */
        dev->lpVtbl->SetRenderTarget(dev, 0, bb);
        dev->lpVtbl->SetDepthStencilSurface(dev, ds);
        dev->lpVtbl->Clear(dev, 0, 0, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0xFF000000, 1.0f, 0);
        dev->lpVtbl->SetTexture(dev, 0, (IDirect3DBaseTexture9 *)rt);
        quad(0.5f, 1, -0.5f, 0, 1, 1, 1, 1);
        dev->lpVtbl->SetTexture(dev, 0, (IDirect3DBaseTexture9 *)dxt);
        quad(0.5f, 0.5f, 0.5f, 0.5f, 1, 1, 1, 1);
        dev->lpVtbl->SetTexture(dev, 0, (IDirect3DBaseTexture9 *)def);
        dev->lpVtbl->SetRenderState(dev, D3DRS_ALPHABLENDENABLE, TRUE);
        dev->lpVtbl->SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        dev->lpVtbl->SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        quad(0.5f, 0.5f, 0.5f, -0.5f, 1, 1, 1, 0.5f);
        dev->lpVtbl->SetRenderState(dev, D3DRS_ALPHABLENDENABLE, FALSE);
        dev->lpVtbl->EndScene(dev);
        if (ev) ev->lpVtbl->Issue(ev, D3DISSUE_END);
        if (frame == 0) {
            HR("GetRenderTargetData (texture)", dev->lpVtbl->GetRenderTargetData(dev, rts, sys));
            HR("GetRenderTargetData (screen)", dev->lpVtbl->GetRenderTargetData(dev, bb, sysbb));
            expect("texture: background", sys, 200, 128, 0xFF204060);
            expect("texture: white corner", sys, 4, 8, 0xFFFFFFFF);
            expect("texture: red half", sys, 30, 200, 0xFFFF0000);
            expect("texture: blue half", sys, 100, 200, 0xFF0000FF);
            expect("screen: background of the texture", sysbb, 280, 180, 0xFF204060);
            expect("screen: red", sysbb, 40, 300, 0xFFFF0000);
            expect("screen: DXT1 green", sysbb, 480, 90, 0xFF00FF00);
            check("screen: yellow at half", near_(pixel(sysbb, 480, 270) & 0xFFFFFF, 0x808000, 2), pixel(sysbb, 480, 270));
            DWORD n = 0;
            HRESULT o = 1;
            for (int i = 0; i < 100000 && occ && (o = occ->lpVtbl->GetData(occ, &n, 4, D3DGETDATA_FLUSH)) == 1; i++) {}
            check("occlusion query counts 256x256/2 pixels", o == 0 && n == 32768, n);
            for (int i = 0; i < 100000 && ev && (o = ev->lpVtbl->GetData(ev, 0, 0, D3DGETDATA_FLUSH)) == 1; i++) {}
            check("event query", o == 0, o);
        }
        r = dev->lpVtbl->Present(dev, 0, 0, 0, 0);
        if (frame == 0 || r < 0) check("Present", r >= 0, r);
    }
    put("      8 frames in ms: "); hex(GetTickCount() - t0); put("\n");
    HR("TestCooperativeLevel", dev->lpVtbl->TestCooperativeLevel(dev));
    for (int i = 0; i < 40; i++) dev->lpVtbl->Present(dev, 0, 0, 0, 0);
    put("managed textures after 40 frames:\n");
    managed(1);
    managed(1);
    /* another size, like the game's settings menu: default-pool things go first */
    rts->lpVtbl->Release(rts); rt->lpVtbl->Release(rt); bb->lpVtbl->Release(bb); ds->lpVtbl->Release(ds); def->lpVtbl->Release(def);
    dev->lpVtbl->SetStreamSource(dev, 0, 0, 0, 0); dev->lpVtbl->SetTexture(dev, 0, 0); vb->lpVtbl->Release(vb);
    if (occ) occ->lpVtbl->Release(occ);
    if (ev) ev->lpVtbl->Release(ev);
    pp.BackBufferWidth = 800; pp.BackBufferHeight = 450;
    HR("Reset to 800x450", dev->lpVtbl->Reset(dev, &pp));
    HR("GetBackBuffer", dev->lpVtbl->GetBackBuffer(dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb));
    D3DSURFACE_DESC sd;
    HR("GetDesc", bb->lpVtbl->GetDesc(bb, &sd));
    check("new size", sd.Width == 800 && sd.Height == 450, sd.Width << 16 | sd.Height);
    put(fails ? "RESULT: failures " : "RESULT: all good "); hex(fails); put("\n");
    ExitProcess(fails);
}
