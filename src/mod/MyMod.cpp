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
#include <chrono>
#include <cstring>
#include <pl/memory/Hook.hpp>

// Draw-call finder for Minecraft 1.26.71.1 arm64 only
namespace {
using SwapFn = EGLBoolean (*)(EGLDisplay, EGLSurface);
SwapFn origSwap = nullptr;
decltype(&::glDrawArrays) oArrays = nullptr;
decltype(&::glDrawElements) oElements = nullptr;
decltype(&::glDrawArraysInstanced) oArraysI = nullptr;
decltype(&::glDrawElementsInstanced) oElementsI = nullptr;
void* gles = nullptr;
bool patched = false;
std::atomic<int> count{0}, total{0}, step{1};
template <class T> T gl(const char* n) { return reinterpret_cast<T>(dlsym(gles, n)); }

bool skip() {
    int i = count++;
    return total > 0 && i == total - step;
}
void GL_APIENTRY myArrays(GLenum m, GLint f, GLsizei n) { if (!skip()) oArrays(m, f, n); }
void GL_APIENTRY myElements(GLenum m, GLsizei n, GLenum t, const void* p) { if (!skip()) oElements(m, n, t, p); }
void GL_APIENTRY myArraysI(GLenum m, GLint f, GLsizei n, GLsizei c) { if (!skip()) oArraysI(m, f, n, c); }
void GL_APIENTRY myElementsI(GLenum m, GLsizei n, GLenum t, const void* p, GLsizei c) { if (!skip()) oElementsI(m, n, t, p, c); }

int findGame(dl_phdr_info* info, size_t, void* out) {
    if (!info->dlpi_name || !std::strstr(info->dlpi_name, "libminecraftpe.so")) return 0;
    *static_cast<uintptr_t*>(out) = info->dlpi_addr;
    return 1;
}

template <class T> void swapPointer(uintptr_t at, T mine, T* orig) {
    auto* slot = reinterpret_cast<T*>(at);
    if (!*slot) return;
    const uintptr_t page = sysconf(_SC_PAGESIZE);
    if (mprotect(reinterpret_cast<void*>(at & ~(page - 1)), page, PROT_READ | PROT_WRITE) != 0) return;
    *orig = *slot;
    *slot = mine;
}

void patchGame() {
    uintptr_t base = 0;
    if (!dl_iterate_phdr(findGame, &base)) return;
    swapPointer(base + 0x14096590, &myArrays, &oArrays);
    swapPointer(base + 0x14096768, &myElements, &oElements);
    swapPointer(base + 0x14415a80, &myArraysI, &oArraysI);
    swapPointer(base + 0x14415a78, &myElementsI, &oElementsI);
    patched = oElements || oElementsI;
}

void box(int x, int y, float r, float g, float b) {
    gl<decltype(&glScissor)>("glScissor")(x, y, 40, 40);
    gl<decltype(&glClearColor)>("glClearColor")(r, g, b, 1);
    gl<decltype(&glClear)>("glClear")(GL_COLOR_BUFFER_BIT);
}

EGLBoolean mySwap(EGLDisplay d, EGLSurface s) {
    static int frames = 0;
    if (!patched && ++frames > 120) { patchGame(); frames = 0; }

    // Move to the next draw call every 2 seconds (1..60, counted from the end)
    using Clock = std::chrono::steady_clock;
    static auto last = Clock::now();
    if (Clock::now() - last > std::chrono::seconds(2)) {
        step = step % 60 + 1;
        last = Clock::now();
    }
    total = count.exchange(0);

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

    // Red = tens, white = ones. A purple box means no draw call was caught.
    if (total == 0) box(200, 500, 1, 0, 1);
    for (int i = 0; i < step / 10; i++) box(200 + i * 50, 450, 1, 0, 0);
    for (int i = 0; i < step % 10; i++) box(200 + i * 50, 390, 1, 1, 1);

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

