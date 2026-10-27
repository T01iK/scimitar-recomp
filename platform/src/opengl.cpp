// OpenGL, CGL and GLU imports, passed to the host's legacy OpenGL 2.1 (which
// accepts the game's ARB programs, see tests/gl). Guest pointers become host
// pointers (guest memory is host memory), except where GL takes an offset into
// a bound buffer object instead of a pointer (vertex attributes and indices
// with a VBO/IBO bound, pixel transfers with a PBO bound). Mapped buffers get a
// guest copy, written back on unmap. ARB vertex programs that read
// "vertex.attrib[N].secondary" (cgc 2.2 output) lose the meaningless suffix,
// which Apple's parser rejects.
#define GL_SILENCE_DEPRECATION
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <OpenGL/glu.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include "scimitar/guest_heap.h"
#include "scimitar/imports.h"
#include "scimitar/runtime.h"

namespace scimitar::imports {

namespace {

const void* P(Context& c, uint32_t a) { return a ? c.mem->ptr(a) : nullptr; }
void* W(Context& c, uint32_t a) { return a ? c.mem->ptr(a) : nullptr; }
GLfloat F(Context& c, int i) { return arg_f32(c, i); }
GLboolean B(Context& c, int i) { return (GLboolean)(arg32(c, i) & 0xff); }

// The buffers bound to each target, tracked in glBindBuffer(ARB) and
// glDeleteBuffersARB rather than asked with glGetIntegerv on every draw and
// attribute pointer (Apple's GL makes that query expensive). One context,
// driven by the render thread.
GLuint g_array_buffer = 0, g_element_buffer = 0, g_pack_buffer = 0, g_unpack_buffer = 0;
GLuint* buffer_slot(GLenum target) {
    switch (target) {
    case GL_ARRAY_BUFFER: return &g_array_buffer;
    case GL_ELEMENT_ARRAY_BUFFER: return &g_element_buffer;
    case GL_PIXEL_PACK_BUFFER: return &g_pack_buffer;
    case GL_PIXEL_UNPACK_BUFFER: return &g_unpack_buffer;
    default: return nullptr;
    }
}
bool bound(GLenum binding) {
    switch (binding) {
    case GL_ARRAY_BUFFER_BINDING: return g_array_buffer != 0;
    case GL_ELEMENT_ARRAY_BUFFER_BINDING: return g_element_buffer != 0;
    case GL_PIXEL_PACK_BUFFER_BINDING: return g_pack_buffer != 0;
    case GL_PIXEL_UNPACK_BUFFER_BINDING: return g_unpack_buffer != 0;
    }
    GLint b = 0;
    glGetIntegerv(binding, &b);
    return b != 0;
}
// A pointer argument that is a buffer offset when `binding` has a buffer.
const void* PO(Context& c, uint32_t a, GLenum binding) {
    return bound(binding) ? (const void*)(uintptr_t)a : P(c, a);
}

// With SCIMITAR_TRACE_GL: counts of what the game does, printed by
// gl_trace_frame() (the shell calls it when presenting), and program errors.
bool g_trace = std::getenv("SCIMITAR_TRACE_GL") != nullptr;
std::atomic<uint64_t> g_draws{0}, g_clears{0}, g_tex{0}, g_programs{0}, g_program_errors{0}, g_fbo_binds{0};
// With SCIMITAR_TRACE_GL_FRAME=N every GL call of frame N is printed with its
// first argument words.
const uint64_t g_log_frame = std::getenv("SCIMITAR_TRACE_GL_FRAME") ? std::strtoull(std::getenv("SCIMITAR_TRACE_GL_FRAME"), nullptr, 0) : 0;
std::atomic<bool> g_log{false};
void log_call(const char* name, Context& c, int nargs) {
    if (!g_log.load(std::memory_order_relaxed)) return;
    std::fprintf(stderr, "  %s(", name + 4);
    for (int i = 0; i < nargs; i++) std::fprintf(stderr, "%s0x%x", i ? ", " : "", arg32(c, i));
    std::fprintf(stderr, ")\n");
}

// Mapped buffers: (target, host pointer) -> guest copy.
struct Mapping {
    void* host;
    uint32_t guest, size;
    GLenum access;
};
std::mutex g_map_lock;
std::map<GLenum, Mapping> g_maps;

// Shadow samplers. 9,282 of the forge fragment programs read texture units 9
// and 10 as SHADOW2D, and the engine sometimes leaves a colour texture bound
// there. NVIDIA's GL of the time compared against it; Apple's samples zero
// ("wrong sampler type (Depth)"), which reads as fully shadowed. So for each
// draw, a shadow unit whose bound texture is not a depth texture gets a 1x1
// depth texture of 1.0 (lit) instead. Tracked: each unit's 2D texture, which
// textures are depth textures, each fragment program's shadow units. All of it
// on the render thread, which owns the context.
GLenum g_unit = 0;                        // active unit, 0-based
GLuint g_bound[32] = {};                  // GL_TEXTURE_2D per unit
std::map<GLuint, bool> g_depth_texture;   // texture -> has a depth format
std::map<GLuint, uint32_t> g_shadow_units;  // fragment program -> unit mask
GLuint g_fragment_program = 0;
GLuint g_lit_shadow = 0;                  // the 1x1 depth texture

bool is_depth_format(GLint f) {
    return f == GL_DEPTH_COMPONENT || f == GL_DEPTH_COMPONENT16 || f == GL_DEPTH_COMPONENT24 ||
           f == GL_DEPTH_COMPONENT32 || f == GL_DEPTH24_STENCIL8_EXT;
}

uint32_t shadow_units(const std::string& text) {
    uint32_t mask = 0;
    for (size_t p = text.find("SHADOW2D"); p != std::string::npos; p = text.find("SHADOW2D", p + 1)) {
        const size_t open = text.rfind("texture[", p);
        if (open != std::string::npos && p - open < 24) {
            const int unit = std::atoi(text.c_str() + open + 8);
            if (unit >= 0 && unit < 32) mask |= 1u << unit;
        }
    }
    return mask;
}

// Runs `draw` with lit depth textures on shadow units that lack one.
template <typename F> void draw_with_shadow_fallback(F draw) {
    const auto it = g_shadow_units.find(g_fragment_program);
    uint32_t swap = 0;
    if (it != g_shadow_units.end())
        for (uint32_t m = it->second; m; m &= m - 1) {
            const int u = __builtin_ctz(m);
            const auto d = g_depth_texture.find(g_bound[u]);
            if (d == g_depth_texture.end() || !d->second) swap |= 1u << u;
        }
    if (!swap) return draw();
    if (!g_lit_shadow) {
        glGenTextures(1, &g_lit_shadow);
        glActiveTexture(GL_TEXTURE0 + g_unit);
        glBindTexture(GL_TEXTURE_2D, g_lit_shadow);
        const GLfloat one = 1.0f;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 1, 1, 0, GL_DEPTH_COMPONENT, GL_FLOAT, &one);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_R_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        glBindTexture(GL_TEXTURE_2D, g_bound[g_unit]);
    }
    for (uint32_t m = swap; m; m &= m - 1) {
        glActiveTexture(GL_TEXTURE0 + __builtin_ctz(m));
        glBindTexture(GL_TEXTURE_2D, g_lit_shadow);
    }
    draw();
    for (uint32_t m = swap; m; m &= m - 1) {
        glActiveTexture(GL_TEXTURE0 + __builtin_ctz(m));
        glBindTexture(GL_TEXTURE_2D, g_bound[__builtin_ctz(m)]);
    }
    glActiveTexture(GL_TEXTURE0 + g_unit);
}

}  // namespace

#define V0(N) void imp_##N(Context& c) { log_call(__func__, c, 0); N(); shim_return(c, 0); }
#define V1(N) void imp_##N(Context& c) { log_call(__func__, c, 1); N(arg32(c, 0)); shim_return(c, 0); }
#define V2(N) void imp_##N(Context& c) { log_call(__func__, c, 2); N(arg32(c, 0), arg32(c, 1)); shim_return(c, 0); }
#define V3(N) void imp_##N(Context& c) { log_call(__func__, c, 3); N(arg32(c, 0), arg32(c, 1), arg32(c, 2)); shim_return(c, 0); }
#define V4(N) void imp_##N(Context& c) { log_call(__func__, c, 4); N(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3)); shim_return(c, 0); }
#define V5(N) void imp_##N(Context& c) { log_call(__func__, c, 5); N(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4)); shim_return(c, 0); }
// (GLsizei n, GLuint* ids) in or out
#define VNP(N) void imp_##N(Context& c) { log_call(__func__, c, 2); N((GLsizei)arg32(c, 0), (GLuint*)W(c, arg32(c, 1))); shim_return(c, 0); }

V1(glBegin) V2(glBeginQuery)
V2(glBindRenderbufferEXT)
V1(glBlendEquation) V2(glBlendFunc) V1(glClearStencil) V1(glCullFace)
V1(glDepthFunc) V1(glDisable) V1(glDisableVertexAttribArray) V1(glEnable)
V1(glEnableVertexAttribArray) V0(glEnd) V1(glEndQuery) V0(glFlush) V4(glFramebufferRenderbufferEXT)
V5(glFramebufferTexture2DEXT) V1(glFrontFace) V0(glLoadIdentity) V1(glMatrixMode) V2(glPixelStorei)
V2(glPolygonMode) V0(glPopAttrib) V0(glPopMatrix) V1(glPushAttrib) V0(glPushMatrix)
V1(glReadBuffer) V4(glRenderbufferStorageEXT) V5(glRenderbufferStorageMultisampleEXT)
V3(glStencilFunc) V1(glStencilMask) V3(glStencilOp) V3(glTexParameteri)
VNP(glDeleteFramebuffersEXT) VNP(glDeleteProgramsARB) VNP(glDeleteQueries)
VNP(glDeleteRenderbuffersEXT) VNP(glDeleteTextures) VNP(glGenBuffersARB) VNP(glGenFramebuffersEXT)
VNP(glGenProgramsARB) VNP(glGenQueries) VNP(glGenRenderbuffersEXT) VNP(glGenTextures)
#undef V0
#undef V1
#undef V2
#undef V3
#undef V4
#undef V5
#undef VNP

void imp_glBindFramebufferEXT(Context& c) { log_call(__func__, c, 4);
    g_fbo_binds++;
    glBindFramebufferEXT(arg32(c, 0), arg32(c, 1));
    shim_return(c, 0);
}
void imp_glClear(Context& c) { log_call(__func__, c, 4);
    g_clears++;
    glClear(arg32(c, 0));
    shim_return(c, 0);
}
void imp_glDrawArrays(Context& c) { log_call(__func__, c, 4);
    g_draws++;
    draw_with_shadow_fallback([&] { glDrawArrays(arg32(c, 0), arg32(c, 1), arg32(c, 2)); });
    shim_return(c, 0);
}
void imp_glBindBuffer(Context& c) { log_call(__func__, c, 2);
    if (GLuint* slot = buffer_slot(arg32(c, 0))) *slot = arg32(c, 1);
    glBindBuffer(arg32(c, 0), arg32(c, 1));
    shim_return(c, 0);
}
void imp_glBindBufferARB(Context& c) { log_call(__func__, c, 2);
    if (GLuint* slot = buffer_slot(arg32(c, 0))) *slot = arg32(c, 1);
    glBindBufferARB(arg32(c, 0), arg32(c, 1));
    shim_return(c, 0);
}
// Deleting a bound buffer unbinds it.
void imp_glDeleteBuffersARB(Context& c) { log_call(__func__, c, 2);
    const GLsizei n = (GLsizei)arg32(c, 0);
    const GLuint* ids = (const GLuint*)W(c, arg32(c, 1));
    for (GLsizei k = 0; k < n && ids; k++)
        for (GLuint* slot : {&g_array_buffer, &g_element_buffer, &g_pack_buffer, &g_unpack_buffer})
            if (*slot == ids[k]) *slot = 0;
    glDeleteBuffersARB(n, ids);
    shim_return(c, 0);
}
void imp_glActiveTexture(Context& c) { log_call(__func__, c, 1);
    g_unit = (arg32(c, 0) - GL_TEXTURE0) & 31;
    glActiveTexture(arg32(c, 0));
    shim_return(c, 0);
}
void imp_glBindTexture(Context& c) { log_call(__func__, c, 2);
    if (arg32(c, 0) == GL_TEXTURE_2D) g_bound[g_unit] = arg32(c, 1);
    glBindTexture(arg32(c, 0), arg32(c, 1));
    shim_return(c, 0);
}
void imp_glBindProgramARB(Context& c) { log_call(__func__, c, 2);
    if (arg32(c, 0) == GL_FRAGMENT_PROGRAM_ARB) g_fragment_program = arg32(c, 1);
    glBindProgramARB(arg32(c, 0), arg32(c, 1));
    shim_return(c, 0);
}
void imp_glViewport(Context& c) {
    log_call(__func__, c, 4);
    static std::atomic<int> empty{0};
    if (g_trace && (!arg32(c, 2) || !arg32(c, 3)) && empty++ == 0) {
        std::fprintf(stderr, "gl: empty viewport\n");
        print_guest_backtrace(c);
    }
    glViewport(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3));
    shim_return(c, 0);
}
void imp_glAlphaFunc(Context& c) { log_call(__func__, c, 4); glAlphaFunc(arg32(c, 0), F(c, 1)); shim_return(c, 0); }
void imp_glBlendColor(Context& c) { log_call(__func__, c, 4); glBlendColor(F(c, 0), F(c, 1), F(c, 2), F(c, 3)); shim_return(c, 0); }
void imp_glClearColor(Context& c) { log_call(__func__, c, 4); glClearColor(F(c, 0), F(c, 1), F(c, 2), F(c, 3)); shim_return(c, 0); }
void imp_glClearDepth(Context& c) { log_call(__func__, c, 4); glClearDepth(arg_f64(c, 0)); shim_return(c, 0); }
void imp_glDepthRange(Context& c) { log_call(__func__, c, 4); glDepthRange(arg_f64(c, 0), arg_f64(c, 2)); shim_return(c, 0); }
void imp_glColorMask(Context& c) { log_call(__func__, c, 4); glColorMask(B(c, 0), B(c, 1), B(c, 2), B(c, 3)); shim_return(c, 0); }
void imp_glDepthMask(Context& c) { log_call(__func__, c, 4); glDepthMask(B(c, 0)); shim_return(c, 0); }
void imp_glPolygonOffset(Context& c) { log_call(__func__, c, 4); glPolygonOffset(F(c, 0), F(c, 1)); shim_return(c, 0); }
void imp_glRotatef(Context& c) { log_call(__func__, c, 4); glRotatef(F(c, 0), F(c, 1), F(c, 2), F(c, 3)); shim_return(c, 0); }
void imp_glTranslatef(Context& c) { log_call(__func__, c, 4); glTranslatef(F(c, 0), F(c, 1), F(c, 2)); shim_return(c, 0); }
void imp_glVertex3f(Context& c) { log_call(__func__, c, 4); glVertex3f(F(c, 0), F(c, 1), F(c, 2)); shim_return(c, 0); }
void imp_glTexCoord2f(Context& c) { log_call(__func__, c, 4); glTexCoord2f(F(c, 0), F(c, 1)); shim_return(c, 0); }
void imp_glTexEnvf(Context& c) { log_call(__func__, c, 4); glTexEnvf(arg32(c, 0), arg32(c, 1), F(c, 2)); shim_return(c, 0); }
void imp_glTexParameterfv(Context& c) { log_call(__func__, c, 4);
    glTexParameterfv(arg32(c, 0), arg32(c, 1), (const GLfloat*)P(c, arg32(c, 2)));
    shim_return(c, 0);
}
void imp_glGetError(Context& c) { log_call(__func__, c, 4); shim_return(c, glGetError()); }
void imp_glGetBooleanv(Context& c) { log_call(__func__, c, 4); glGetBooleanv(arg32(c, 0), (GLboolean*)W(c, arg32(c, 1))); shim_return(c, 0); }
void imp_glGetFloatv(Context& c) { log_call(__func__, c, 4); glGetFloatv(arg32(c, 0), (GLfloat*)W(c, arg32(c, 1))); shim_return(c, 0); }
void imp_glGetIntegerv(Context& c) { log_call(__func__, c, 4); glGetIntegerv(arg32(c, 0), (GLint*)W(c, arg32(c, 1))); shim_return(c, 0); }
void imp_glGetQueryObjectiv(Context& c) { log_call(__func__, c, 4);
    glGetQueryObjectiv(arg32(c, 0), arg32(c, 1), (GLint*)W(c, arg32(c, 2)));
    shim_return(c, 0);
}
void imp_glCheckFramebufferStatusEXT(Context& c) { log_call(__func__, c, 4); shim_return(c, glCheckFramebufferStatusEXT(arg32(c, 0))); }
// glBlitFramebufferEXT(srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter)
void imp_glBlitFramebufferEXT(Context& c) { log_call(__func__, c, 4);
    glBlitFramebufferEXT(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5),
                         arg32(c, 6), arg32(c, 7), arg32(c, 8), arg32(c, 9));
    shim_return(c, 0);
}

// ---- buffers ----
// glBufferDataARB(target, GLsizeiptrARB size, const void* data, usage): sizes are 32 bits
void imp_glBufferDataARB(Context& c) { log_call(__func__, c, 4);
    glBufferDataARB(arg32(c, 0), (GLsizeiptrARB)arg32(c, 1), P(c, arg32(c, 2)), arg32(c, 3));
    shim_return(c, 0);
}
void imp_glBufferSubData(Context& c) { log_call(__func__, c, 4);
    glBufferSubData(arg32(c, 0), (GLintptr)arg32(c, 1), (GLsizeiptr)arg32(c, 2), P(c, arg32(c, 3)));
    shim_return(c, 0);
}
// void* glMapBufferARB(target, access) -> a guest copy of the mapped range
void imp_glMapBufferARB(Context& c) { log_call(__func__, c, 4);
    const GLenum target = arg32(c, 0), access = arg32(c, 1);
    GLint size = 0;
    glGetBufferParameterivARB(target, GL_BUFFER_SIZE_ARB, &size);
    void* host = glMapBufferARB(target, access);
    if (!host || size <= 0) return shim_return(c, 0);
    const uint32_t g = heap::alloc(*c.mem, (uint32_t)size, 64);
    if (access != GL_WRITE_ONLY_ARB) std::memcpy(c.mem->ptr(g), host, (size_t)size);
    std::lock_guard<std::mutex> l(g_map_lock);
    g_maps[target] = {host, g, (uint32_t)size, access};
    shim_return(c, g);
}
void imp_glUnmapBufferARB(Context& c) { log_call(__func__, c, 4);
    const GLenum target = arg32(c, 0);
    Mapping m{};
    {
        std::lock_guard<std::mutex> l(g_map_lock);
        auto it = g_maps.find(target);
        if (it != g_maps.end()) m = it->second, g_maps.erase(it);
    }
    if (m.host && m.access != GL_READ_ONLY_ARB) std::memcpy(m.host, c.mem->ptr(m.guest), m.size);
    const GLboolean r = glUnmapBufferARB(target);
    heap::release(*c.mem, m.guest);
    shim_return(c, r);
}

// ---- drawing ----
// glVertexAttribPointer(index, size, type, normalized, stride, pointer)
void imp_glVertexAttribPointer(Context& c) { log_call(__func__, c, 4);
    glVertexAttribPointer(arg32(c, 0), (GLint)arg32(c, 1), arg32(c, 2), B(c, 3), (GLsizei)arg32(c, 4),
                          PO(c, arg32(c, 5), GL_ARRAY_BUFFER_BINDING));
    shim_return(c, 0);
}
// glDrawElements(mode, count, type, indices)
void imp_glDrawElements(Context& c) { log_call(__func__, c, 4);
    g_draws++;
    const void* indices = PO(c, arg32(c, 3), GL_ELEMENT_ARRAY_BUFFER_BINDING);
    draw_with_shadow_fallback([&] { glDrawElements(arg32(c, 0), (GLsizei)arg32(c, 1), arg32(c, 2), indices); });
    shim_return(c, 0);
}

// ---- programs ----
void imp_glProgramStringARB(Context& c) { log_call(__func__, c, 4);
    const GLenum target = arg32(c, 0), format = arg32(c, 1);
    std::string text((const char*)c.mem->ptr(arg32(c, 3)), arg32(c, 2));
    for (size_t p = text.find("vertex.attrib["); p != std::string::npos; p = text.find("vertex.attrib[", p + 1)) {
        const size_t close = text.find(']', p);
        if (close != std::string::npos && text.compare(close + 1, 10, ".secondary") == 0) text.erase(close + 1, 10);
    }
    glProgramStringARB(target, format, (GLsizei)text.size(), text.data());
    if (target == GL_FRAGMENT_PROGRAM_ARB) {
        if (const uint32_t mask = shadow_units(text)) g_shadow_units[g_fragment_program] = mask;
        else g_shadow_units.erase(g_fragment_program);
    }
    g_programs++;
    if (g_trace) {
        GLint pos = -1;
        glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &pos);
        if (pos != -1) {
            g_program_errors++;
            std::fprintf(stderr, "gl: program rejected at %d: %s\n", pos,
                         (const char*)glGetString(GL_PROGRAM_ERROR_STRING_ARB));
        }
    }
    shim_return(c, 0);
}
// gl{Env,Local}Parameters4fvEXT(target, index, count, const float*)
void imp_glProgramEnvParameters4fvEXT(Context& c) { log_call(__func__, c, 4);
    glProgramEnvParameters4fvEXT(arg32(c, 0), arg32(c, 1), (GLsizei)arg32(c, 2), (const GLfloat*)P(c, arg32(c, 3)));
    shim_return(c, 0);
}
void imp_glProgramLocalParameters4fvEXT(Context& c) { log_call(__func__, c, 4);
    glProgramLocalParameters4fvEXT(arg32(c, 0), arg32(c, 1), (GLsizei)arg32(c, 2), (const GLfloat*)P(c, arg32(c, 3)));
    shim_return(c, 0);
}

// ---- textures and pixels (pointers are offsets with a pixel buffer bound) ----
#define UNPACK(k) PO(c, arg32(c, k), GL_PIXEL_UNPACK_BUFFER_BINDING)
void imp_glTexImage1D(Context& c) { log_call(__func__, c, 4);
    glTexImage1D(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5), arg32(c, 6), UNPACK(7));
    shim_return(c, 0);
}
void imp_glTexImage2D(Context& c) { log_call(__func__, c, 4);
    g_tex++;
    if (arg32(c, 0) == GL_TEXTURE_2D && arg32(c, 1) == 0) g_depth_texture[g_bound[g_unit]] = is_depth_format((GLint)arg32(c, 2));
    glTexImage2D(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5), arg32(c, 6),
                 arg32(c, 7), UNPACK(8));
    shim_return(c, 0);
}
void imp_glTexImage3D(Context& c) { log_call(__func__, c, 4);
    glTexImage3D(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5), arg32(c, 6),
                 arg32(c, 7), arg32(c, 8), UNPACK(9));
    shim_return(c, 0);
}
void imp_glTexSubImage1D(Context& c) { log_call(__func__, c, 4);
    glTexSubImage1D(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5), UNPACK(6));
    shim_return(c, 0);
}
void imp_glTexSubImage2D(Context& c) { log_call(__func__, c, 4);
    glTexSubImage2D(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5), arg32(c, 6),
                    arg32(c, 7), UNPACK(8));
    shim_return(c, 0);
}
void imp_glTexSubImage3D(Context& c) { log_call(__func__, c, 4);
    glTexSubImage3D(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5), arg32(c, 6),
                    arg32(c, 7), arg32(c, 8), arg32(c, 9), UNPACK(10));
    shim_return(c, 0);
}
void imp_glCompressedTexImage1DARB(Context& c) { log_call(__func__, c, 4);
    glCompressedTexImage1DARB(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5), UNPACK(6));
    shim_return(c, 0);
}
void imp_glCompressedTexImage2DARB(Context& c) { log_call(__func__, c, 4);
    g_tex++;
    glCompressedTexImage2DARB(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5),
                              arg32(c, 6), UNPACK(7));
    shim_return(c, 0);
}
void imp_glCompressedTexImage3DARB(Context& c) { log_call(__func__, c, 4);
    glCompressedTexImage3DARB(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5),
                              arg32(c, 6), arg32(c, 7), UNPACK(8));
    shim_return(c, 0);
}
void imp_glCompressedTexSubImage1DARB(Context& c) { log_call(__func__, c, 4);
    glCompressedTexSubImage1DARB(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5), UNPACK(6));
    shim_return(c, 0);
}
void imp_glCompressedTexSubImage2DARB(Context& c) { log_call(__func__, c, 4);
    glCompressedTexSubImage2DARB(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5),
                                 arg32(c, 6), arg32(c, 7), UNPACK(8));
    shim_return(c, 0);
}
void imp_glCompressedTexSubImage3DARB(Context& c) { log_call(__func__, c, 4);
    glCompressedTexSubImage3DARB(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5),
                                 arg32(c, 6), arg32(c, 7), arg32(c, 8), arg32(c, 9), UNPACK(10));
    shim_return(c, 0);
}
#undef UNPACK
// glReadPixels(x, y, w, h, format, type, pixels): an offset with a pack buffer bound
void imp_glReadPixels(Context& c) { log_call(__func__, c, 4);
    glReadPixels(arg32(c, 0), arg32(c, 1), arg32(c, 2), arg32(c, 3), arg32(c, 4), arg32(c, 5),
                 bound(GL_PIXEL_PACK_BUFFER_BINDING) ? (void*)(uintptr_t)arg32(c, 6) : W(c, arg32(c, 6)));
    shim_return(c, 0);
}

// ---- GLU ----
void imp_gluPerspective(Context& c) { log_call(__func__, c, 4);
    gluPerspective(arg_f64(c, 0), arg_f64(c, 2), arg_f64(c, 4), arg_f64(c, 6));
    shim_return(c, 0);
}
void imp_gluErrorString(Context& c) { log_call(__func__, c, 4);
    static std::map<uint32_t, uint32_t> strings;
    static std::mutex m;
    std::lock_guard<std::mutex> l(m);
    uint32_t& s = strings[arg32(c, 0)];
    if (!s) {
        const char* t = (const char*)gluErrorString(arg32(c, 0));
        const std::string v = t ? t : "unknown error";
        s = heap::alloc(*c.mem, (uint32_t)v.size() + 1);
        std::memcpy(c.mem->ptr(s), v.c_str(), v.size() + 1);
    }
    shim_return(c, s);
}

// ---- CGL: guest handles for host contexts and pixel formats ----
namespace {
std::mutex g_cgl_lock;
std::map<uint32_t, void*> g_cgl;  // guest handle -> CGLContextObj or CGLPixelFormatObj
uint32_t g_next_cgl = 0x0c610001;
uint32_t cgl_handle(void* p) {
    std::lock_guard<std::mutex> l(g_cgl_lock);
    for (const auto& [h, v] : g_cgl)
        if (v == p) return h;
    g_cgl[g_next_cgl] = p;
    return g_next_cgl++;
}
void* cgl_object(uint32_t h) {
    std::lock_guard<std::mutex> l(g_cgl_lock);
    auto it = g_cgl.find(h);
    return it == g_cgl.end() ? nullptr : it->second;
}
}  // namespace

// CGLPixelFormatObj CGLGetPixelFormat(CGLContextObj): a guest handle; 0 (the
// current context) means the calling thread's context.
void imp_CGLGetPixelFormat(Context& c) { log_call(__func__, c, 4);
    CGLContextObj ctx = arg32(c, 0) ? (CGLContextObj)cgl_object(arg32(c, 0)) : CGLGetCurrentContext();
    shim_return(c, ctx ? cgl_handle(CGLGetPixelFormat(ctx)) : 0);
}
// CGLError CGLCreateContext(CGLPixelFormatObj, CGLContextObj share, CGLContextObj* out)
void imp_CGLCreateContext(Context& c) { log_call(__func__, c, 4);
    CGLPixelFormatObj pf = (CGLPixelFormatObj)cgl_object(arg32(c, 0));
    CGLContextObj share = arg32(c, 1) ? (CGLContextObj)cgl_object(arg32(c, 1)) : nullptr;
    CGLContextObj ctx = nullptr;
    const CGLError e = CGLCreateContext(pf, share, &ctx);
    if (e == kCGLNoError) c.mem->write<uint32_t>(arg32(c, 2), cgl_handle(ctx));
    shim_return(c, (uint32_t)e);
}
void imp_CGLSetCurrentContext(Context& c) { log_call(__func__, c, 4);
    shim_return(c, (uint32_t)CGLSetCurrentContext(arg32(c, 0) ? (CGLContextObj)cgl_object(arg32(c, 0)) : nullptr));
}
void imp_CGLReleaseContext(Context& c) { log_call(__func__, c, 4);
    if (void* ctx = cgl_object(arg32(c, 0))) CGLReleaseContext((CGLContextObj)ctx);
    shim_return(c, 0);
}

}  // namespace scimitar::imports

namespace scimitar {

void gl_frame_presented(uint64_t frame) {
    // Apple's multithreaded GL engine moves the driver's work (state validation,
    // command encoding) off the render thread, which spends about a third of
    // its time there otherwise. SCIMITAR_GL_MP=0 leaves it off.
    static bool mp_done = false;
    if (!mp_done) {
        mp_done = true;
        const char* mp = std::getenv("SCIMITAR_GL_MP");
        if (!(mp && mp[0] == '0'))
            if (CGLContextObj ctx = CGLGetCurrentContext()) {
                const CGLError e = CGLEnable(ctx, kCGLCEMPEngine);
                if (std::getenv("SCIMITAR_VERBOSE")) std::fprintf(stderr, "gl: multithreaded engine %s\n", e ? "unavailable" : "on");
            }
    }
    imports::g_log = imports::g_log_frame && frame + 1 == imports::g_log_frame;
    if (imports::g_log_frame && frame == imports::g_log_frame) std::fprintf(stderr, "gl: end of frame %llu\n", (unsigned long long)frame);
}

void gl_trace_frame() {
    if (!imports::g_trace) return;
    std::fprintf(stderr, "gl: %llu draws, %llu clears, %llu texture uploads, %llu framebuffer binds, %llu programs "
                         "(%llu rejected), error now 0x%x\n",
                 (unsigned long long)imports::g_draws.load(), (unsigned long long)imports::g_clears.load(),
                 (unsigned long long)imports::g_tex.load(), (unsigned long long)imports::g_fbo_binds.load(),
                 (unsigned long long)imports::g_programs.load(), (unsigned long long)imports::g_program_errors.load(),
                 glGetError());
}

namespace {
using namespace imports;
#define S(N) {"_" #N, imp_##N},
const ImportShim kGL[] = {
    S(glActiveTexture) S(glBegin) S(glBeginQuery) S(glBindBuffer) S(glBindBufferARB)
    S(glBindFramebufferEXT) S(glBindProgramARB) S(glBindRenderbufferEXT) S(glBindTexture)
    S(glBlendEquation) S(glBlendFunc) S(glClear) S(glClearStencil) S(glCullFace) S(glDepthFunc)
    S(glDisable) S(glDisableVertexAttribArray) S(glDrawArrays) S(glEnable) S(glEnableVertexAttribArray)
    S(glEnd) S(glEndQuery) S(glFlush) S(glFramebufferRenderbufferEXT) S(glFramebufferTexture2DEXT)
    S(glFrontFace) S(glLoadIdentity) S(glMatrixMode) S(glPixelStorei) S(glPolygonMode) S(glPopAttrib)
    S(glPopMatrix) S(glPushAttrib) S(glPushMatrix) S(glReadBuffer) S(glRenderbufferStorageEXT)
    S(glRenderbufferStorageMultisampleEXT) S(glStencilFunc) S(glStencilMask) S(glStencilOp)
    S(glTexParameteri) S(glViewport) S(glDeleteBuffersARB) S(glDeleteFramebuffersEXT)
    S(glDeleteProgramsARB) S(glDeleteQueries) S(glDeleteRenderbuffersEXT) S(glDeleteTextures)
    S(glGenBuffersARB) S(glGenFramebuffersEXT) S(glGenProgramsARB) S(glGenQueries)
    S(glGenRenderbuffersEXT) S(glGenTextures) S(glAlphaFunc) S(glBlendColor) S(glClearColor)
    S(glClearDepth) S(glDepthRange) S(glColorMask) S(glDepthMask) S(glPolygonOffset) S(glRotatef)
    S(glTranslatef) S(glVertex3f) S(glTexCoord2f) S(glTexEnvf) S(glTexParameterfv) S(glGetError)
    S(glGetBooleanv) S(glGetFloatv) S(glGetIntegerv) S(glGetQueryObjectiv) S(glCheckFramebufferStatusEXT)
    S(glBlitFramebufferEXT) S(glBufferDataARB) S(glBufferSubData) S(glMapBufferARB) S(glUnmapBufferARB)
    S(glVertexAttribPointer) S(glDrawElements) S(glProgramStringARB) S(glProgramEnvParameters4fvEXT)
    S(glProgramLocalParameters4fvEXT) S(glTexImage1D) S(glTexImage2D) S(glTexImage3D) S(glTexSubImage1D)
    S(glTexSubImage2D) S(glTexSubImage3D) S(glCompressedTexImage1DARB) S(glCompressedTexImage2DARB)
    S(glCompressedTexImage3DARB) S(glCompressedTexSubImage1DARB) S(glCompressedTexSubImage2DARB)
    S(glCompressedTexSubImage3DARB) S(glReadPixels) S(gluPerspective) S(gluErrorString)
    S(CGLGetPixelFormat) S(CGLCreateContext) S(CGLSetCurrentContext) S(CGLReleaseContext)
};
#undef S
SCIMITAR_REGISTER_SHIMS(kGL);
}  // namespace
}  // namespace scimitar
