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
#include <atomic>
#include <chrono>
#include <pl/memory/Hook.hpp>

// Draw-call finder for Minecraft 1.26.71.1 arm64 only
namespace {
using SwapFn = EGLBoolean (*)(EGLDisplay, EGLSurface);
SwapFn origSwap = nullptr;
void* gles = nullptr;
bool patched = false;
std::atomic<int> count{0}, total{0}, step{115};
template <class T> T gl(const char* n) { return reinterpret_cast<T>(dlsym(gles, n)); }

thread_local int depth = 0;

bool skip() {
    if (depth) return false;  // already counted by an outer wrapper
    int i = count++;
    return total > 0 && i == total - step;
}

#define DRAW_HOOK(NAME, PARAMS, ARGS)                       \
    template <int N> struct H_##NAME {                      \
        static inline void(*orig) PARAMS = nullptr;         \
        static void mine PARAMS {                           \
            if (skip()) return;                             \
            depth++; orig ARGS; depth--;                    \
        }                                                   \
    };
DRAW_HOOK(Arrays, (GLenum m, GLint f, GLsizei n), (m, f, n))
DRAW_HOOK(Elements, (GLenum m, GLsizei n, GLenum t, const void* p), (m, n, t, p))
DRAW_HOOK(ArraysI, (GLenum m, GLint f, GLsizei n, GLsizei c), (m, f, n, c))
DRAW_HOOK(ElementsI, (GLenum m, GLsizei n, GLenum t, const void* p, GLsizei c), (m, n, t, p, c))

template <template <int> class H> void hookBoth(void* egl, const char* name) {
    void* first = dlsym(gles, name);
    void* second = nullptr;
    using GetProc = void* (*)(const char*);
    if (auto get = reinterpret_cast<GetProc>(dlsym(egl, "eglGetProcAddress"))) second = get(name);
    if (first)
        pl::memory::hook(first, reinterpret_cast<void*>(&H<0>::mine),
                         reinterpret_cast<void**>(&H<0>::orig));
    if (second && second != first)
        pl::memory::hook(second, reinterpret_cast<void*>(&H<1>::mine),
                         reinterpret_cast<void**>(&H<1>::orig));
}

void hookDraws() {
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    hookBoth<H_Arrays>(egl, "glDrawArrays");
    hookBoth<H_Elements>(egl, "glDrawElements");
    hookBoth<H_ArraysI>(egl, "glDrawArraysInstanced");
    hookBoth<H_ElementsI>(egl, "glDrawElementsInstanced");
    patched = true;
}

void box(int x, int y, float r, float g, float b) {
    gl<decltype(&glScissor)>("glScissor")(x, y, 40, 40);
    gl<decltype(&glClearColor)>("glClearColor")(r, g, b, 1);
    gl<decltype(&glClear)>("glClear")(GL_COLOR_BUFFER_BIT);
}

EGLBoolean mySwap(EGLDisplay d, EGLSurface s) {
    static int frames = 0;
    if (!patched && ++frames > 120) hookDraws();

    // Move to the next draw call every 2 seconds (115..160, counted from the end)
    using Clock = std::chrono::steady_clock;
    static auto last = Clock::now();
    if (Clock::now() - last > std::chrono::seconds(2)) {
        step = step >= 160 ? 115 : step + 1;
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

    // Total draws per frame: yellow = hundreds, blue = tens
    for (int i = 0; i < total / 100 && i < 20; i++) box(200 + i * 50, 620, 1, 1, 0);
    for (int i = 0; i < total / 10 % 10; i++) box(200 + i * 50, 560, 0, 0.4f, 1);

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
