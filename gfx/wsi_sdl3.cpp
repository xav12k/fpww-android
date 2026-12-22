// DXVK's window system on SDL3 (replaces src/wsi/sdl2 and src/dxvk/platform/dxvk_sdl2_exts.cpp of dxvk-native).
// What it does: a window handle is the SDL_Window the runtime made (runtime/src/hle_user32.c); surfaces come from
// SDL_Vulkan_CreateSurface, the window's size in pixels is the swap chain's size, and one monitor is reported.
// What it does not do: change display modes or enter fullscreen: the app owns the window.
#include <unistd.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#ifdef __ANDROID__
#include <android/native_window.h>
#endif

#include "src/dxvk/dxvk_platform_exts.h"
#include "src/util/log/log.h"
#include "src/wsi/wsi_mode.h"
#include "src/wsi/wsi_monitor.h"
#include "src/wsi/wsi_presenter.h"
#include "src/wsi/wsi_window.h"

namespace dxvk::wsi {

  static SDL_Window* sdl(HWND h) { return reinterpret_cast<SDL_Window*>(h); }
  static HMONITOR mon() { return reinterpret_cast<HMONITOR>(uintptr_t(1)); }

  void getWindowSize(HWND hWindow, uint32_t* pWidth, uint32_t* pHeight) {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(sdl(hWindow), &w, &h);
    if (pWidth) *pWidth = uint32_t(w);
    if (pHeight) *pHeight = uint32_t(h);
  }
  void resizeWindow(HWND, DxvkWindowState*, uint32_t, uint32_t) { }
  bool setWindowMode(HMONITOR, HWND, const WsiMode*, bool) { return true; }
  bool enterFullscreenMode(HMONITOR, HWND, DxvkWindowState*, bool) { return true; }
  bool leaveFullscreenMode(HWND, DxvkWindowState*) { return true; }
  bool restoreDisplayMode(HMONITOR) { return true; }
  HMONITOR getWindowMonitor(HWND) { return mon(); }
  bool isWindow(HWND hWindow) { return hWindow != nullptr; }

  HMONITOR getDefaultMonitor() { return mon(); }
  HMONITOR enumMonitors(uint32_t index) { return index ? nullptr : mon(); }
  bool getDisplayName(HMONITOR, WCHAR (&Name)[32]) {
    static const char n[] = "\\\\.\\DISPLAY1";
    std::memset(Name, 0, sizeof(Name));
    for (size_t i = 0; n[i]; i++) Name[i] = WCHAR(n[i]);
    return true;
  }
  static void screen(int& w, int& h) {
    const SDL_DisplayMode* m = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
    w = m && m->w > 0 ? m->w : 1280;
    h = m && m->h > 0 ? m->h : 720;
  }
  bool getDesktopCoordinates(HMONITOR, RECT* r) {
    int w, h;
    screen(w, h);
    r->left = r->top = 0; r->right = w; r->bottom = h;
    return true;
  }
  static bool mode(WsiMode* p) {
    int w, h;
    screen(w, h);
    p->width = uint32_t(w); p->height = uint32_t(h);
    p->refreshRate = WsiRational{ 60000, 1000 };
    p->bitsPerPixel = 32;
    p->interlaced = false;
    return true;
  }
  bool getDisplayMode(HMONITOR, uint32_t n, WsiMode* p) { return n == 0 && mode(p); }
  bool getCurrentDisplayMode(HMONITOR, WsiMode* p) { return mode(p); }
  bool getDesktopDisplayMode(HMONITOR, WsiMode* p) { return mode(p); }

#ifdef __ANDROID__
  struct AndroidSurfaceInfo { VkStructureType sType; const void* pNext; VkFlags flags; void* window; };
  typedef VkResult (VKAPI_PTR *PFN_AndroidSurface)(VkInstance, const AndroidSurfaceInfo*, const VkAllocationCallbacks*, VkSurfaceKHR*);

  // the window's ANativeWindow; none while the app is in the background, another one when it comes back
  void* nativeWindowOf(HWND hWindow) {
    return hWindow ? SDL_GetPointerProperty(SDL_GetWindowProperties(sdl(hWindow)), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr) : nullptr;
  }
#else
  // (tests: DXVK_TEST_NOWINDOW=<file>: while the file exists there is no window, afterwards it is another one)
  void* nativeWindowOf(HWND) {
    static const char* f = std::getenv("DXVK_TEST_NOWINDOW");
    static uintptr_t n = 1;
    static bool gone = false;
    if (!f) return nullptr;
    if (access(f, F_OK) == 0) { gone = true; return nullptr; }
    if (gone) { gone = false; n++; }
    return reinterpret_cast<void*>(n);
  }
#endif

  VkResult createSurface(HWND hWindow, const Rc<vk::InstanceFn>& vki, VkSurfaceKHR* pSurface) {
#ifdef __ANDROID__
    // through this instance's own vkCreateAndroidSurfaceKHR: SDL's comes from the system's libvulkan, not from a driver
    // the player chose
    void* nw = nativeWindowOf(hWindow);
    if (!nw) return VK_ERROR_SURFACE_LOST_KHR;
    if (const char* g = std::getenv("DXVK_HWC_SIZE")) {       // buffers at the game's size: the display enlarges them
      int w = 0, h = 0;
      if (std::sscanf(g, "%dx%d", &w, &h) == 2 && w > 0 && h > 0)
        ANativeWindow_setBuffersGeometry(reinterpret_cast<ANativeWindow*>(nw), w, h, 0);
    }
    auto create = reinterpret_cast<PFN_AndroidSurface>(vki->sym("vkCreateAndroidSurfaceKHR"));
    if (!create) return VK_ERROR_EXTENSION_NOT_PRESENT;
    AndroidSurfaceInfo info = { VkStructureType(1000008000), nullptr, 0, nw };
    return create(vki->instance(), &info, nullptr, pSurface);
#endif
    if (SDL_Vulkan_CreateSurface(sdl(hWindow), vki->instance(), nullptr, pSurface)) return VK_SUCCESS;
    Logger::err(str::format("SDL_Vulkan_CreateSurface: ", SDL_GetError()));
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  }

}

namespace dxvk {

  DxvkPlatformExts DxvkPlatformExts::s_instance;
  std::string_view DxvkPlatformExts::getName() { return "SDL3 WSI"; }
  DxvkNameSet DxvkPlatformExts::getInstanceExtensions() {
    Uint32 n = 0;
    if (!SDL_WasInit(SDL_INIT_VIDEO)) SDL_InitSubSystem(SDL_INIT_VIDEO);
    if (!SDL_Vulkan_LoadLibrary(nullptr)) throw DxvkError(str::format("SDL3 WSI: ", SDL_GetError()));
    const char* const* e = SDL_Vulkan_GetInstanceExtensions(&n);
    if (!e) throw DxvkError(str::format("SDL3 WSI: ", SDL_GetError()));
    DxvkNameSet names;
    for (Uint32 i = 0; i < n; i++) names.add(e[i]);
    return names;
  }
  DxvkNameSet DxvkPlatformExts::getDeviceExtensions(uint32_t) { return DxvkNameSet(); }
  void DxvkPlatformExts::initInstanceExtensions() { }
  void DxvkPlatformExts::initDeviceExtensions(const DxvkInstance*) { }

}
