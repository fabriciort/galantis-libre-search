#pragma once

// Only the optional overlay_probe binary can bypass effects or use GL queries.
#ifdef GALANTIS_SEARCH_GPU_PROBE
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#endif

namespace probe {
#ifdef GALANTIS_SEARCH_GPU_PROBE
inline const bool noContent = std::getenv("GG_NO_CONTENT_BLUR");
inline const bool noGlass = std::getenv("GG_NO_GLASS");

class Timer {
    struct Pair {
        unsigned long long tick;
        GLuint ids[2]{};
    };
    std::deque<Pair> pending;
    EGLContext context = EGL_NO_CONTEXT;
    Pair current{};
    PFNGLQUERYCOUNTEREXTPROC mark = nullptr;
    PFNGLGETQUERYOBJECTUI64VEXTPROC read = nullptr;

    void poll() {
        GLint disjoint = 0;
        glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
        while (!pending.empty()) {
            auto& p = pending.front();
            GLuint ready = 0;
            glGetQueryObjectuiv(p.ids[1], GL_QUERY_RESULT_AVAILABLE, &ready);
            if (!disjoint && !ready) break;
            if (!disjoint) {
                GLuint64 a, b;
                read(p.ids[0], GL_QUERY_RESULT, &a);
                read(p.ids[1], GL_QUERY_RESULT, &b);
                if (b >= a)
                    std::fprintf(stderr, "GG_GPU %llu %llu %llu\n", p.tick,
                                 (unsigned long long)a, (unsigned long long)b);
            }
            glDeleteQueries(2, p.ids);
            pending.pop_front();
        }
    }
public:
    void begin(unsigned long long tick) {
        const auto ctx = eglGetCurrentContext();
        if (ctx == EGL_NO_CONTEXT) return;
        if (context != ctx) {
            context = ctx;
            pending.clear();
            current = {};
            const auto ext = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
            if (!ext || !std::strstr(ext, "GL_EXT_disjoint_timer_query")) return;
            mark = reinterpret_cast<PFNGLQUERYCOUNTEREXTPROC>(eglGetProcAddress("glQueryCounterEXT"));
            read = reinterpret_cast<PFNGLGETQUERYOBJECTUI64VEXTPROC>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
            std::fprintf(stderr, "GG_DEVICE %s / %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
        }
        if (!mark || !read) return;
        // A prepare without damage had no corresponding draw.
        if (current.ids[0]) glDeleteQueries(2, current.ids);
        current = {};
        poll();
        if (pending.size() >= 32) return;
        current.tick = tick;
        glGenQueries(2, current.ids);
        mark(current.ids[0], GL_TIMESTAMP_EXT);
    }

    void end() {
        if (!current.ids[0] || context != eglGetCurrentContext()) return;
        mark(current.ids[1], GL_TIMESTAMP_EXT);
        pending.push_back(current);
        current = {};
    }
};
inline Timer timer;
#else
inline constexpr bool noContent = false;
inline constexpr bool noGlass = false;
#endif
}
