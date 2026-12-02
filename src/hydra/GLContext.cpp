#include "GLContext.h"

#include <pxr/imaging/garch/glApi.h>
#if defined(__linux__)
#include <pxr/imaging/garch/glPlatformContext.h>
#endif

#include <array>
#include <atomic>
#include <string>
#include <string_view>

PXR_NAMESPACE_OPEN_SCOPE

struct HdWolfiGLContext::State {
  GLuint marker = 0;
  std::string label;
#if defined(__linux__)
  GarchGLPlatformContextState viewport;
  GLXContext shared = nullptr;
  GLXPbuffer drawable = 0;
#endif
};

HdWolfiGLContext::HdWolfiGLContext(std::unique_ptr<State> state)
    : _state(std::move(state)) {}

bool HdWolfiGLContext::HasCurrent() {
#if defined(__linux__)
  if (!GarchGLPlatformContextState().context) return false;
#endif
  if (!glGetString) GarchGLApiLoad();
  return glGetString && glGetString(GL_VERSION);
}

std::shared_ptr<HdWolfiGLContext> HdWolfiGLContext::Capture() {
  auto state = std::make_unique<State>();
#if defined(__linux__)
  const auto& viewport = state->viewport;
  if (!viewport.IsValid()) return {};
  int screen = 0;
  if (glXQueryContext(viewport.display, viewport.context, GLX_SCREEN, &screen) != 0)
    return {};
  const int attributes[] = {GLX_DRAWABLE_TYPE, GLX_PBUFFER_BIT, GLX_RENDER_TYPE,
                            GLX_RGBA_BIT, None};
  int count = 0;
  GLXFBConfig* configs = glXChooseFBConfig(viewport.display, screen, attributes, &count);
  if (count > 0) {
    state->shared = glXCreateNewContext(viewport.display, configs[0], GLX_RGBA_TYPE,
                                        viewport.context, True);
    if (state->shared) {
      const int size[] = {GLX_PBUFFER_WIDTH, 1, GLX_PBUFFER_HEIGHT, 1, None};
      state->drawable = glXCreatePbuffer(viewport.display, configs[0], size);
    }
  }
  if (configs) XFree(configs);
#endif
  // A labeled object distinguishes a new share group even if its GLX context
  // address and object names have been reused.
  static std::atomic<uint64_t> nextLabel{0};
  state->label = "WOLFI viewport " + std::to_string(nextLabel.fetch_add(1));
  glCreateBuffers(1, &state->marker);
  glObjectLabel(GL_BUFFER, state->marker, state->label.size(), state->label.data());
  return std::shared_ptr<HdWolfiGLContext>(new HdWolfiGLContext(std::move(state)));
}

HdWolfiGLContext::~HdWolfiGLContext() {
  if (_state->marker) WithCurrent([&] { glDeleteBuffers(1, &_state->marker); });
#if defined(__linux__)
  if (_state->drawable) glXDestroyPbuffer(_state->viewport.display, _state->drawable);
  if (_state->shared) glXDestroyContext(_state->viewport.display, _state->shared);
#endif
}

bool HdWolfiGLContext::IsCurrent() const {
#if defined(__linux__)
  if (glXGetCurrentContext() != _state->viewport.context) return false;
#endif
  if (!_state->marker || !glIsBuffer(_state->marker)) return false;
  std::array<GLchar, 48> label{};
  GLsizei length = 0;
  glGetObjectLabel(GL_BUFFER, _state->marker, label.size(), &length, label.data());
  return std::string_view(label.data(), length) == _state->label;
}

bool HdWolfiGLContext::WithCurrent(const std::function<void()>& action) const {
#if defined(__linux__)
  const GarchGLPlatformContextState previous;
  if (IsCurrent()) {
    action();
    return true;
  }
  if (!_state->shared || !_state->drawable) return false;
  const GLXDrawable previousRead = glXGetCurrentReadDrawable();
  auto* display = _state->viewport.display;
  if (!glXMakeContextCurrent(display, _state->drawable, _state->drawable, _state->shared))
    return false;
  action();
  if (previous.context) {
    glXMakeContextCurrent(previous.display, previous.drawable, previousRead,
                          previous.context);
  } else {
    glXMakeContextCurrent(display, None, None, nullptr);
  }
  return true;
#else
  if (!IsCurrent()) return false;
  action();
  return true;
#endif
}

PXR_NAMESPACE_CLOSE_SCOPE
