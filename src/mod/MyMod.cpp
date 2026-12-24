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

#define GLFN(X) X(glGetIntegerv) X(glGetBooleanv) X(glIsEnabled) X(glEnable) X(glDisable) \
 X(glViewport) X(glColorMask) X(glBindFramebuffer) X(glActiveTexture) X(glBindTexture) \
 X(glBindSampler) X(glGenTextures) X(glTexImage2D) X(glTexParameteri) X(glCopyTexSubImage2D) \
 X(glCreateShader) X(glShaderSource) X(glCompileShader) X(glCreateProgram) X(glAttachShader) \
 X(glLinkProgram) X(glGetProgramiv) X(glUseProgram) X(glGetUniformLocation) X(glUniform2f) \
 X(glGenVertexArrays) X(glBindVertexArray) X(glDrawArrays) X(glBlendFuncSeparate) \
 X(glBlendEquationSeparate)

namespace {
#define DECL(n) decltype(&::n) p_##n = nullptr;
GLFN(DECL)

using SwapFn = EGLBoolean (*)(EGLDisplay, EGLSurface);
SwapFn origSwap = nullptr;
GLuint prog = 0, tex = 0, vao = 0;
GLint uSize = -1;
decltype(&::eglQuerySurface) p_query = nullptr;
decltype(&::eglGetCurrentContext) p_current = nullptr;
int texW = 0, texH = 0;
EGLContext ctx = EGL_NO_CONTEXT;

const char* VS = R"(#version 300 es
out vec2 uv;
void main(){ uv = vec2(gl_VertexID & 1, gl_VertexID >> 1);
 gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0); })";

const char* FS = R"(#version 300 es
precision highp float;
uniform sampler2D t; uniform vec2 size;
in vec2 uv; out vec4 o;
void main(){
 vec3 c = vec3(0.0); float sum = 0.0;
 for(int x=-4;x<=4;x++) for(int y=-4;y<=4;y++){
  float w = exp(-float(x*x+y*y)/10.0);
  c += texture(t, uv + vec2(x,y)*5.0/size).rgb * w; sum += w; }
 c /= sum;
 vec2 p = uv*size - size*0.5;
 float r = size.y*0.5;
 float d = length(vec2(max(abs(p.x)-(size.x*0.5-r),0.0), p.y)) - r;
 float a = 1.0 - smoothstep(-1.0, 0.5, d);
 float rim = smoothstep(-4.0, -1.5, d) * (0.25 + 0.5*abs(uv.y-0.5)*2.0);
 c = mix(c, vec3(1.0), 0.12 + rim);
 o = vec4(c, a); })";

GLuint shader(GLenum type, const char* src) {
    GLuint s = p_glCreateShader(type);
    p_glShaderSource(s, 1, &src, nullptr);
    p_glCompileShader(s);
    return s;
}

void drawGlass(int W, int H) {
    int s = H / 270; if (s < 1) s = 1;
    int w = 202 * s, h = 22 * s, x = (W - w) / 2, y = 3 * s / 2;

    GLint prg, va, act, tx, smp, dfb, rfb, vp[4], sRGB, dRGB, sA, dA, eRGB, eA;
    GLboolean mask[4];
    p_glGetIntegerv(GL_CURRENT_PROGRAM, &prg);
    p_glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &va);
    p_glGetIntegerv(GL_ACTIVE_TEXTURE, &act);
    p_glActiveTexture(GL_TEXTURE0);
    p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &tx);
    p_glGetIntegerv(GL_SAMPLER_BINDING, &smp);
    p_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &dfb);
    p_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb);
    p_glGetIntegerv(GL_VIEWPORT, vp);
    p_glGetIntegerv(GL_BLEND_SRC_RGB, &sRGB);
    p_glGetIntegerv(GL_BLEND_DST_RGB, &dRGB);
    p_glGetIntegerv(GL_BLEND_SRC_ALPHA, &sA);
    p_glGetIntegerv(GL_BLEND_DST_ALPHA, &dA);
    p_glGetIntegerv(GL_BLEND_EQUATION_RGB, &eRGB);
    p_glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eA);
    p_glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    const GLenum caps[] = {GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_STENCIL_TEST, GL_SCISSOR_TEST};
    GLboolean on[5];
    for (int i = 0; i < 5; i++) on[i] = p_glIsEnabled(caps[i]);

    if (!prog) {
        prog = p_glCreateProgram();
        p_glAttachShader(prog, shader(GL_VERTEX_SHADER, VS));
        p_glAttachShader(prog, shader(GL_FRAGMENT_SHADER, FS));
        p_glLinkProgram(prog);
        uSize = p_glGetUniformLocation(prog, "size");
        p_glGenVertexArrays(1, &vao);
        p_glGenTextures(1, &tex);
    }
    GLint ok = 0;
    p_glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (ok) {
        p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
        p_glBindTexture(GL_TEXTURE_2D, tex);
        if (w != texW || h != texH) {
            p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            texW = w; texH = h;
        }
        p_glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, x, y, w, h);
        p_glBindSampler(0, 0);
        for (int i = 1; i < 5; i++) p_glDisable(caps[i]);
        p_glEnable(GL_BLEND);
        p_glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        p_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        p_glColorMask(1, 1, 1, 1);
        p_glViewport(x, y, w, h);
        p_glUseProgram(prog);
        p_glUniform2f(uSize, (float)w, (float)h);
        p_glBindVertexArray(vao);
        p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    for (int i = 0; i < 5; i++) { if (on[i]) p_glEnable(caps[i]); else p_glDisable(caps[i]); }
    p_glBlendEquationSeparate(eRGB, eA);
    p_glBlendFuncSeparate(sRGB, dRGB, sA, dA);
    p_glColorMask(mask[0], mask[1], mask[2], mask[3]);
    p_glViewport(vp[0], vp[1], vp[2], vp[3]);
    p_glUseProgram(prg);
    p_glBindVertexArray(va);
    p_glBindTexture(GL_TEXTURE_2D, tx);
    p_glBindSampler(0, smp);
    p_glActiveTexture(act);
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dfb);
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER, rfb);
}

EGLBoolean mySwap(EGLDisplay d, EGLSurface surf) {
    EGLint W = 0, H = 0;
    p_query(d, surf, EGL_WIDTH, &W);
    p_query(d, surf, EGL_HEIGHT, &H);
    EGLContext now = p_current();
    if (now != ctx) { ctx = now; prog = 0; texW = texH = 0; }
    if (now != EGL_NO_CONTEXT && W > H) drawGlass(W, H);
    return origSwap(d, surf);
}

__attribute__((constructor)) void installSwapHook() {
    void* gles = dlopen("libGLESv3.so", RTLD_NOW);
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    if (!gles || !egl) return;
#define LOAD(n) p_##n = reinterpret_cast<decltype(p_##n)>(dlsym(gles, #n)); if (!p_##n) return;
    GLFN(LOAD)
    p_query = reinterpret_cast<decltype(p_query)>(dlsym(egl, "eglQuerySurface"));
    p_current = reinterpret_cast<decltype(p_current)>(dlsym(egl, "eglGetCurrentContext"));
    if (!p_query || !p_current) return;
    if (void* target = dlsym(egl, "eglSwapBuffers"))
        pl::memory::hook(target, reinterpret_cast<void*>(&mySwap),
                         reinterpret_cast<void**>(&origSwap));
}
}
