#pragma once

#include <pxr/pxr.h>

#include <functional>
#include <memory>

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiGLContext {
 public:
  static bool HasCurrent();
  static std::shared_ptr<HdWolfiGLContext> Capture();
  ~HdWolfiGLContext();

  bool IsCurrent() const;
  bool WithCurrent(const std::function<void()>& action) const;

 private:
  struct State;
  explicit HdWolfiGLContext(std::unique_ptr<State> state);
  std::unique_ptr<State> _state;
};

PXR_NAMESPACE_CLOSE_SCOPE
