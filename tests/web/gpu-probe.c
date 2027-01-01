// Standalone, off-screen ARM hardware check. Never opens a KMS primary node.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <xf86drm.h>
#include <gbm.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

static bool is_adreno304(const char *renderer)
{
    return renderer && (!strcmp(renderer, "FD304") || !strcmp(renderer, "Adreno 304") ||
                        !strcmp(renderer, "Adreno (TM) 304") || !strcmp(renderer, "Adreno304"));
}

static bool attach(GLuint program, GLenum type, const char *source)
{
    GLuint shader = glCreateShader(type);
    if (!shader) return false;
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok) glAttachShader(program, shader);
    glDeleteShader(shader);
    return ok;
}

// GBM on Mesa need not expose any pbuffer configs. Draw with real shaders
// into a GLES2 FBO, checking both the clear and the clipped triangle.
static const char *draw(void)
{
    GLuint fbo, colour;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenRenderbuffers(1, &colour);
    glBindRenderbuffer(GL_RENDERBUFFER, colour);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA4, 4, 4);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, colour);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return "incomplete-fbo";

    GLuint program = glCreateProgram();
    if (!program || !attach(program, GL_VERTEX_SHADER,
            "attribute vec2 p; void main(){ gl_Position = vec4(p, 0.0, 1.0); }") ||
        !attach(program, GL_FRAGMENT_SHADER,
            "precision mediump float; void main(){ gl_FragColor = vec4(0.0, 1.0, 0.0, 1.0); }"))
        return "compile-shader";
    glBindAttribLocation(program, 0, "p");
    glLinkProgram(program);
    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) return "link-program";
    glUseProgram(program);
    glViewport(0, 0, 4, 4);
    glDisable(GL_DITHER);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 2, 4);
    static const GLfloat vertices[] = { -1, -1, 3, -1, -1, 3 };
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, vertices);
    glEnableVertexAttribArray(0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    GLubyte pixels[16][4] = { { 0 } };
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    if (glGetError() != GL_NO_ERROR) return "gles-draw";
    for (int i = 0; i < 16; ++i) {
        bool left = i % 4 < 2;
        if (pixels[i][0] != (left ? 0 : 255) || pixels[i][1] != (left ? 255 : 0) ||
            pixels[i][2] != 0 || pixels[i][3] != 255) return "readback";
    }
    return NULL;
}

static const char *probe(const char *name, int fd)
{
    if (drmGetNodeTypeFromFd(fd) != DRM_NODE_RENDER) return "not-render-node";
    struct gbm_device *gbm = gbm_create_device(fd);
    if (!gbm) return "gbm-device";
    EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL);
    EGLContext context = EGL_NO_CONTEXT;
    const char *error = "egl-init";
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, NULL, NULL)) goto done;

    EGLConfig config;
    EGLint count = 0;
    const EGLint attrs[] = { EGL_SURFACE_TYPE, 0, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
    const EGLint version[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    error = "egl-config";
    if (!eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(display, attrs, &config, 1, &count) ||
        count != 1) goto done;
    error = "egl-surfaceless";
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    if (context == EGL_NO_CONTEXT ||
        !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) goto done;

    const char *renderer = (const char *)glGetString(GL_RENDERER);
    printf("OPENFLIP_GPU_RENDERER /dev/dri/%s %s\n", name, renderer ? renderer : "(unavailable)");
    error = is_adreno304(renderer) ? draw() : "expected-fd304";
    // Destroying the single-use context also releases its private GL objects.
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
done:
    if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
    if (display != EGL_NO_DISPLAY) eglTerminate(display);
    gbm_device_destroy(gbm);
    return error;
}

int main(void)
{
    DIR *dir = opendir("/dev/dri");
    if (!dir && errno != ENOENT) {
        fprintf(stderr, "OPENFLIP_GPU_FAIL /dev/dri: %s\n", strerror(errno));
        return 2;
    }
    bool found = false, passed = false;
    struct dirent *entry;
    while (dir && (entry = readdir(dir))) {
        const char *name = entry->d_name;
        if (strncmp(name, "renderD", 7) || !name[7] ||
            strspn(name + 7, "0123456789") != strlen(name + 7)) continue;
        found = true;
        int fd = openat(dirfd(dir), name, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        const char *error = fd < 0 ? strerror(errno) : probe(name, fd);
        if (error) fprintf(stderr, "OPENFLIP_GPU_NODE /dev/dri/%s %s\n", name, error);
        else {
            printf("OPENFLIP_GPU_NODE_OK /dev/dri/%s\n", name);
            passed = true;
        }
        if (fd >= 0) close(fd);
    }
    if (dir) closedir(dir);
    if (!passed) {
        fprintf(stderr, "OPENFLIP_GPU_FAIL %s\n", found ? "no-verified-fd304" : "no-render-node");
        return found ? 1 : 2;
    }
    puts("OPENFLIP_GPU_OK");
    return 0;
}
