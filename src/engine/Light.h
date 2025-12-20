#pragma once
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/glm.hpp>
#include <glm/gtx/type_aligned.hpp>

#include "Camera.h"

namespace whzengine {

struct Light {
  Light() = default;
  void initCam() {
    cam = Camera(glm::vec3(pos.x, pos.y, pos.z));
    cam.setFov(glm::degrees(outerAngle) * 2.0f);
    cam.setAspect(1.0f);
    VP = cam.projectionMatrix() * cam.viewMatrix();
    dir = glm::vec4(cam.direction(), 1.0f);
  }

  void recalculateVP() { VP = cam.projectionMatrix() * cam.viewMatrix(); }

  void setPos(glm::vec3 pos) {
    this->pos = glm::vec4(pos, 1.0f);
    cam.setPos(pos);
    recalculateVP();
  }

  void setColor(glm::vec3 color) { this->color = glm::vec4(color, 1.0f); }

  void setAmbientColor(glm::vec3 color) { this->ambientColor = glm::vec4(color, 1.0f); }

  glm::aligned_vec4 pos = glm::vec4(-9.0, 2.0, 2.0, 1.0);
  glm::aligned_vec4 dir = glm::vec4(0.0, 1.0, 0.0, 1.0);
  glm::aligned_vec4 color = {};
  glm::aligned_vec4 ambientColor = {};
  glm::aligned_mat4 VP = {};
  float innerAngle = 0.523599f;  // 30°
  float outerAngle = 1.22173f;   // 70°
  whzengine::Camera cam;
};

}  // namespace whzengine