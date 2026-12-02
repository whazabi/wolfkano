#include "GLFWUtils.h"

#include <imgui.h>

#include <cstdio>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <glm/glm.hpp>
#if defined(GLFW_EXPOSE_NATIVE_X11)
#include <X11/Xatom.h>
#endif

#include "Camera.h"
#include "core/Utils.h"

// Define the global variables declared as extern in the header
whzengine::Camera* _camera = nullptr;
whzengine::Light* _light = nullptr;
int _width = 0;
int _height = 0;
bool _mouseLeftPressed = false;
bool _mouseRightPressed = false;
glm::vec2 _mousePos = glm::vec2(0.0f);

#if defined(_WIN32) || defined(__linux__)

void* initWindow(GLFWwindow** outWindow, whzengine::Camera* camPtr, whzengine::Light* lightPtr, int width,
                 int height) {
  void* windowHandle = nullptr;
#if defined(USE_WAYLAND)
  glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_WAYLAND);
#elif defined(USE_X11)
  glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
#endif
  if (!glfwInit()) {
    return windowHandle;
  }

  _camera = camPtr;
  _light = lightPtr;

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
  const char* title = "Whazabi Renderer";

  GLFWmonitor* monitor = glfwGetPrimaryMonitor();
  const GLFWvidmode* mode = glfwGetVideoMode(monitor);

  uint32_t posX = (mode->width - width) / 2;
  uint32_t posY = (mode->height - height) / 2;

  GLFWwindow* window = glfwCreateWindow(width, height, title, nullptr, nullptr);
  if (!window) {
    glfwTerminate();
    return windowHandle;
  }

#if defined(GLFW_EXPOSE_NATIVE_WIN32)
  HWND hwnd = glfwGetWin32Window(window);
  SetWindowLongPtr(
      hwnd, GWL_STYLE,
      GetWindowLongPtrA(hwnd, GWL_STYLE) & ~(WS_MAXIMIZEBOX | WS_MINIMIZEBOX));
  windowHandle = (void*)hwnd;
#elif defined(GLFW_EXPOSE_NATIVE_X11)
  Display* display = glfwGetX11Display();
  Window x11Window = glfwGetX11Window(window);

  Atom wmState = XInternAtom(display, "_NET_WM_STATE", False);
  Atom wmStateAbove = XInternAtom(display, "_NET_WM_STATE_ABOVE", False);

  if (wmState != None && wmStateAbove != None) {
    XChangeProperty(display, x11Window, wmState, XA_ATOM, 32, PropModeReplace,
                    (unsigned char*)&wmStateAbove, 1);
  }

  windowHandle = (void*)x11Window;
#elif defined(GLFW_EXPOSE_NATIVE_WAYLAND)
  struct wl_display* display = glfwGetWaylandDisplay();
  struct wl_surface* surface = glfwGetWaylandWindow(window);
  // Set up Wayland-specific window attributes here
  windowHandle = (void*)surface;
#endif

  glfwSetWindowPos(window, posX, posY);
  glfwSetErrorCallback([](int error, const char* description) {
    fprintf(stderr, "GLFW Error %d: %s\n", error, description);
  });

  glfwSetCursorPosCallback(window, [](auto* window, double x, double y) {
    // Handle cursor position updates
    if (ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse) {
      return;
    }
    int width, height;
    glfwGetFramebufferSize(window, &width, &height);
    glm::vec2 newMousePos = glm::vec2(x / width, y / height);
    if (_mouseRightPressed) {
      const auto delta = newMousePos - _mousePos;
      if (_camera) {
        _camera->rotate(delta);
      }
    }
    _mousePos = newMousePos;
  });

  glfwSetMouseButtonCallback(window, [](auto* window, int button, int action, int mods) {
    if (ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse) {
      return;
    }
    if (button == GLFW_MOUSE_BUTTON_LEFT) {
      _mouseLeftPressed = (action == GLFW_PRESS);
    } else if (button == GLFW_MOUSE_BUTTON_RIGHT) {
      _mouseRightPressed = (action == GLFW_PRESS);
    }
  });

  glfwSetKeyCallback(
      window, [](auto* window, int key, int scancode, int action, int mods) {
        if (ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureKeyboard) {
          return;
        }

        const bool pressed = action != GLFW_RELEASE;
        if (key == GLFW_KEY_ESCAPE && pressed) {
          glfwSetWindowShouldClose(window, GLFW_TRUE);
        }

        double deltaT = 1.0;
        if (mods & GLFW_MOD_SHIFT) {
          deltaT = 50.0f;
        }

        if (key == GLFW_KEY_ESCAPE && pressed) {
          glfwSetWindowShouldClose(window, GLFW_TRUE);
        }
        if (key == GLFW_KEY_W && pressed) {
          if (_camera) {
            _camera->move(-_camera->direction(), deltaT);
          }
        }
        if (key == GLFW_KEY_S && pressed) {
          if (_camera) {
            _camera->move(_camera->direction(), deltaT);
          }
        }
        if (key == GLFW_KEY_A && pressed) {
          if (_camera) {
            _camera->move(-_camera->right(), deltaT);
          }
        }
        if (key == GLFW_KEY_D && pressed) {
          if (_camera) {
            _camera->move(_camera->right(), deltaT);
          }
        }
        if (key == GLFW_KEY_SPACE && pressed) {
          if (_camera) {
            _camera->move(_camera->up(), deltaT);
          }
        }
        if (key == GLFW_KEY_C && pressed) {
          if (_camera) {
            _camera->move(-_camera->up(), deltaT);
          }
        }

        // Light controls
        if (key == GLFW_KEY_U && pressed) {
          if (_light) {
            auto pos = glm::vec3(_light->pos.x, _light->pos.y, _light->pos.z);
            pos.y += deltaT;
            _light->setPos(pos);
          }
        }
        if (key == GLFW_KEY_J && pressed) {
          if (_light) {
            auto pos = glm::vec3(_light->pos.x, _light->pos.y, _light->pos.z);
            pos.y -= deltaT;
            _light->setPos(pos);
          }
        }
        if (key == GLFW_KEY_I && pressed) {
          if (_light) {
            auto pos = glm::vec3(_light->pos.x, _light->pos.y, _light->pos.z);
            pos.z -= deltaT;
            _light->setPos(pos);
          }
        }
        if (key == GLFW_KEY_K && pressed) {
          if (_light) {
            auto pos = glm::vec3(_light->pos.x, _light->pos.y, _light->pos.z);
            pos.z += deltaT;
            _light->setPos(pos);
          }
        }
        if (key == GLFW_KEY_O && pressed) {
          if (_light) {
            auto pos = glm::vec3(_light->pos.x, _light->pos.y, _light->pos.z);
            pos.x -= deltaT;
            _light->setPos(pos);
          }
        }
        if (key == GLFW_KEY_L && pressed) {
          if (_light) {
            auto pos = glm::vec3(_light->pos.x, _light->pos.y, _light->pos.z);
            pos.x += deltaT;
            _light->setPos(pos);
          }
        }
      });

  glfwGetWindowSize(window, &_width, &_height);

  if (outWindow) {
    *outWindow = window;
  }

  return windowHandle;
}

void* initWindow(GLFWwindow** outWindow, const char* title = "WhazabiEngine") {
  void* windowHandle = nullptr;
#if defined(USE_WAYLAND)
  glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_WAYLAND);
#elif defined(USE_X11)
  glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
#endif
  if (!glfwInit()) {
    return windowHandle;
  }

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);

  uint32_t posX = 200;
  uint32_t posY = 200;
  uint32_t width = 1920;
  uint32_t height = 1080;

  GLFWwindow* window = glfwCreateWindow(width, height, title, nullptr, nullptr);

  if (!window) {
    glfwTerminate();
    return windowHandle;
  }

  glfwSetWindowPos(window, posX, posY);

  glfwSetErrorCallback([](int error, const char* description) {
    printf("GLFW Error %d: %s\n", error, description);
  });

  glfwSetKeyCallback(window,
                     [](GLFWwindow* window, int key, int code, int action, int mods) {
                       const bool pressed = action != GLFW_RELEASE;
                       if (key == GLFW_KEY_ESCAPE && pressed) {
                         glfwSetWindowShouldClose(window, GLFW_TRUE);
                       }
                     });

#if defined(GLFW_EXPOSE_NATIVE_WIN32)
  HWND hwnd = glfwGetWin32Window(window);
  SetWindowLongPtr(
      hwnd, GWL_STYLE,
      GetWindowLongPtrA(hwnd, GWL_STYLE) & ~(WS_MAXIMIZEBOX | WS_MINIMIZEBOX));
  windowHandle = (void*)hwnd;
#elif defined(GLFW_EXPOSE_NATIVE_X11)
  Display* display = glfwGetX11Display();
  Window x11Window = glfwGetX11Window(window);
  XSetWindowAttributes attributes;
  attributes.override_redirect = True;
  XChangeWindowAttributes(display, x11Window, CWOverrideRedirect, &attributes);
  windowHandle = (void*)x11Window;
#elif defined(GLFW_EXPOSE_NATIVE_WAYLAND)
  struct wl_display* display = glfwGetWaylandDisplay();
  struct wl_surface* surface = glfwGetWaylandWindow(window);
  // Set up Wayland-specific window attributes here
  windowHandle = (void*)surface;
#endif

  if (outWindow) {
    *outWindow = window;
  }

  return windowHandle;
}

#endif
void* getWindowDisplay() {
#if defined(USE_WAYLAND)
  return glfwGetWaylandDisplay();
#else
  return nullptr;
#endif
}

VkExtent2D getSwapchainExtent(GLFWwindow* window,
                              const VkSurfaceCapabilitiesKHR& capabilities) {
  if (capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max()) {
    return capabilities.currentExtent;
  }

  int width = 0;
  int height = 0;
  glfwGetFramebufferSize(window, &width, &height);
  if (width <= 0 || height <= 0) {
    throw std::runtime_error("Cannot create a swapchain for an empty framebuffer");
  }
  // Wayland leaves the swapchain size to the application. minImageExtent
  // describes the supported lower bound, not the window's pixel dimensions.
  return {
      std::clamp(static_cast<uint32_t>(width), capabilities.minImageExtent.width,
                 capabilities.maxImageExtent.width),
      std::clamp(static_cast<uint32_t>(height), capabilities.minImageExtent.height,
                 capabilities.maxImageExtent.height),
  };
}
