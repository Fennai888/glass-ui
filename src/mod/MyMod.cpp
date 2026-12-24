#include "mod/MyMod.h"

#include <filesystem>

#include <pl/Mod.hpp>

namespace clange_me {

ClangeMeMod &ClangeMeMod::instance() {
    static ClangeMeMod instance;
    return instance;
}

ClangeMeMod::ClangeMeMod() : mSelf(*ll::mod::NativeMod::current()) {}

bool ClangeMeMod::load() {
    auto &self = getSelf();
    self.getLogger().debug("Loading...");

    std::error_code ec;
    std::filesystem::create_directories(self.getDataDir(), ec);
    if (ec) {
        self.getLogger().error("Failed to create data directory {}: {}", self.getDataDir().string(),
                               ec.message());
        return false;
    }

    std::filesystem::create_directories(self.getConfigDir(), ec);
    if (ec) {
        self.getLogger().error("Failed to create config directory {}: {}",
                               self.getConfigDir().string(), ec.message());
        return false;
    }

    mConfigFile.emplace();
    if (!mConfigFile->load()) {
        self.getLogger().warn("Failed to load typed config");
        return false;
    }
    mConfig = mConfigFile->value();

    self.getLogger().info("Loaded {} from {}", self.getName(), self.getModDir().string());
    return true;
}

bool ClangeMeMod::enable() {
    auto &self = getSelf();
    self.getLogger().debug("Enabling...");
    if (!mConfig.enabled) {
        self.getLogger().info("clange_me is disabled by config");
        return true;
    }

    self.getLogger().info("Config message: {}", mConfig.message);
    return true;
}

bool ClangeMeMod::disable() {
    getSelf().getLogger().debug("Disabling...");
    // Undo enable-time state here.
    return true;
}

bool ClangeMeMod::unload() {
    getSelf().getLogger().debug("Unloading...");
    // Release load-time resources here.
    mConfigFile.reset();
    return true;
}

} // namespace clange_me
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <atomic>
#include <cstring>
#include <pl/memory/Hook.hpp>

// Probe for Minecraft 1.26.71.1 arm64 only
namespace {
using SwapFn = EGLBoolean (*)(EGLDisplay, EGLSurface);
using RenderFn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                               uintptr_t, uintptr_t, uintptr_t, uintptr_t);
SwapFn origSwap = nullptr;
RenderFn origSingle = nullptr, origSlots = nullptr;
std::atomic<int> seenSingle{0}, seenSlots{0};
void* gles = nullptr;
bool tried = false, patched = false;
template <class T> T gl(const char* n) { return reinterpret_cast<T>(dlsym(gles, n)); }

#define ARGS uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f, uintptr_t g, uintptr_t h
uintptr_t mySingle(ARGS) { seenSingle = 30; return origSingle(a, b, c, d, e, f, g, h); }
uintptr_t mySlots(ARGS) { seenSlots = 30; return origSlots(a, b, c, d, e, f, g, h); }

int findGame(dl_phdr_info* info, size_t, void* out) {
    if (!info->dlpi_name || !std::strstr(info->dlpi_name, "libminecraftpe.so")) return 0;
    *static_cast<uintptr_t*>(out) = info->dlpi_addr;
    return 1;
}

bool swapSlot(uintptr_t base, uintptr_t slotRva, uintptr_t funcRva, RenderFn mine, RenderFn* orig) {
    auto* slot = reinterpret_cast<uintptr_t*>(base + slotRva);
    if (*slot != base + funcRva) return false;
    const uintptr_t page = sysconf(_SC_PAGESIZE);
    void* start = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(slot) & ~(page - 1));
    if (mprotect(start, page, PROT_READ | PROT_WRITE) != 0) return false;
    *orig = reinterpret_cast<RenderFn>(*slot);
    *slot = reinterpret_cast<uintptr_t>(mine);
    mprotect(start, page, PROT_READ);
    return true;
}

void patchGame() {
    uintptr_t base = 0;
    if (!dl_iterate_phdr(findGame, &base)) return;
    tried = true;
    bool a = swapSlot(base, 0x13a89f50 + 17 * 8, 0x8dea7d0, mySingle, &origSingle);
    bool b = swapSlot(base, 0x13a8a008 + 17 * 8, 0x8deb2b8, mySlots, &origSlots);
    patched = a && b;
}

void box(int x, float r, float g, float b) {
    gl<decltype(&glScissor)>("glScissor")(x, 300, 120, 120);
    gl<decltype(&glClearColor)>("glClearColor")(r, g, b, 1);
    gl<decltype(&glClear)>("glClear")(GL_COLOR_BUFFER_BIT);
}

EGLBoolean mySwap(EGLDisplay d, EGLSurface s) {
    if (!tried) patchGame();
    GLboolean on = gl<decltype(&glIsEnabled)>("glIsEnabled")(GL_SCISSOR_TEST);
    GLint sc[4], fb;
    GLfloat col[4];
    auto geti = gl<decltype(&glGetIntegerv)>("glGetIntegerv");
    geti(GL_SCISSOR_BOX, sc);
    geti(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    gl<decltype(&glGetFloatv)>("glGetFloatv")(GL_COLOR_CLEAR_VALUE, col);
    auto bind = gl<decltype(&glBindFramebuffer)>("glBindFramebuffer");
    bind(GL_DRAW_FRAMEBUFFER, 0);
    gl<decltype(&glEnable)>("glEnable")(GL_SCISSOR_TEST);

    box(200, patched ? 1.f : 0.f, patched ? 1.f : 0.f, patched ? 1.f : 0.f);  // white = patched
    if (seenSingle > 0) { seenSingle--; box(340, 1, 0, 0); }                 // red
    if (seenSlots > 0) { seenSlots--; box(480, 0, 1, 0); }                   // green

    gl<decltype(&glScissor)>("glScissor")(sc[0], sc[1], sc[2], sc[3]);
    gl<decltype(&glClearColor)>("glClearColor")(col[0], col[1], col[2], col[3]);
    if (!on) gl<decltype(&glDisable)>("glDisable")(GL_SCISSOR_TEST);
    bind(GL_DRAW_FRAMEBUFFER, fb);
    return origSwap(d, s);
}

__attribute__((constructor)) void installSwapHook() {
    gles = dlopen("libGLESv3.so", RTLD_NOW);
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    if (!gles || !egl) return;
    if (void* target = dlsym(egl, "eglSwapBuffers"))
        pl::memory::hook(target, reinterpret_cast<void*>(&mySwap),
                         reinterpret_cast<void**>(&origSwap));
}
}
