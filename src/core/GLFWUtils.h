#pragma once

#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#define GLFW_EXPOSE_NATIVE_WGL
#elif defined(__linux__)
#define GLFW_EXPOSE_NATIVE_X11
#define GLFW_EXPOSE_NATIVE_GLX

#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <glm/glm.hpp>

#include "Camera.h"

extern whzcore::Camera* _camera;

bool initWindow(GLFWwindow** outWindow, whzcore::Camera* camPtr, int width = 1280,
                int height = 720);

bool initWindow(GLFWwindow** outWindow, const char* title);

extern int _width;
extern int _height;
extern bool _mouseLeftPressed;
extern bool _mouseRightPressed;
extern glm::vec2 _mousePos;

#endif