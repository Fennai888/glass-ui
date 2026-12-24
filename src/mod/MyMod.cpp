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
#include <pl/memory/Hook.hpp>

namespace {
using SwapFn = EGLBoolean (*)(EGLDisplay, EGLSurface);
SwapFn origSwap = nullptr;
void* gles = nullptr;
template <class T> T gl(const char* n) { return reinterpret_cast<T>(dlsym(gles, n)); }

EGLBoolean mySwap(EGLDisplay d, EGLSurface s) {
    GLboolean on = gl<decltype(&glIsEnabled)>("glIsEnabled")(GL_SCISSOR_TEST);
    GLint box[4], fb;
    GLfloat col[4];
    GLboolean mask[4];
    auto geti = gl<decltype(&glGetIntegerv)>("glGetIntegerv");
    geti(GL_SCISSOR_BOX, box);
    geti(GL_DRAW_FRAMEBUFFER_BINDING, &fb);
    gl<decltype(&glGetFloatv)>("glGetFloatv")(GL_COLOR_CLEAR_VALUE, col);
    gl<decltype(&glGetBooleanv)>("glGetBooleanv")(GL_COLOR_WRITEMASK, mask);

    auto bind = gl<decltype(&glBindFramebuffer)>("glBindFramebuffer");
    auto scissor = gl<decltype(&glScissor)>("glScissor");
    auto color = gl<decltype(&glClearColor)>("glClearColor");
    auto cmask = gl<decltype(&glColorMask)>("glColorMask");
    bind(GL_DRAW_FRAMEBUFFER, 0);
    gl<decltype(&glEnable)>("glEnable")(GL_SCISSOR_TEST);
    scissor(200, 200, 300, 150);
    cmask(1, 1, 1, 1);
    color(1, 0, 0, 1);
    gl<decltype(&glClear)>("glClear")(GL_COLOR_BUFFER_BIT);

    color(col[0], col[1], col[2], col[3]);
    cmask(mask[0], mask[1], mask[2], mask[3]);
    scissor(box[0], box[1], box[2], box[3]);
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
