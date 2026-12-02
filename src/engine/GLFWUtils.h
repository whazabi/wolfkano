#pragma once

#ifdef USE_WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#define GLFW_EXPOSE_NATIVE_WGL
#elif defined(USE_X11)
#define GLFW_EXPOSE_NATIVE_X11
#elif defined(USE_WAYLAND)
#define GLFW_EXPOSE_NATIVE_WAYLAND
#define GLFW_EXPOSE_NATIVE_EGL
#endif

#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <glm/glm.hpp>
#include <volk.h>

#include "Camera.h"
#include "Light.h"

extern whzengine::Camera* _camera;
extern whzengine::Light* _light;

void* initWindow(GLFWwindow** outWindow, whzengine::Camera* camPtr, whzengine::Light* lightPtr = nullptr, int width = 1920,
                 int height = 1080);

void* initWindow(GLFWwindow** outWindow, const char* title);

extern int _width;
extern int _height;
extern bool _mouseLeftPressed;
extern bool _mouseRightPressed;
extern glm::vec2 _mousePos;
// Borrowed display connection; GLFW retains ownership.
void* getWindowDisplay();

VkExtent2D getSwapchainExtent(GLFWwindow* window,
                              const VkSurfaceCapabilitiesKHR& capabilities);
