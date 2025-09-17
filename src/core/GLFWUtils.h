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

static whzcore::Camera* _camera = nullptr;

bool initWindow(GLFWwindow** outWindow, whzcore::Camera* camPtr, int width = 1280,
                int height = 720);

int _width = 0;
int _height = 0;
bool _mouseLeftPressed = false;
bool _mouseRightPressed = false;
glm::vec2 _mousePos = glm::vec2(0.0f);

#endif