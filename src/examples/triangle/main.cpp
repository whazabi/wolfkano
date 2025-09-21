#include <string>
#include <vector>

#include "core/GLFWUtils.h"

GLFWwindow* _window = nullptr;

int main(int argc, char** argv) {
  initWindow(&_window, "Triangle");

  std::vector<std::string> validationLayers;
#ifdef _DEBUG
  validationLayers.push_back("VK_LAYER_KHRONOS_validation");
#endif
}