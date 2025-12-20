#pragma once

#include <array>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/type_aligned.hpp>

struct UniformTransforms {
  glm::aligned_mat4 model;
  glm::aligned_mat4 view;
  glm::aligned_mat4 projection;
  glm::aligned_mat4 prevViewMat = glm::mat4(1.0);
  glm::aligned_mat4 jitter = glm::mat4(1.0);
};

namespace whzengine {

class Camera {
 public:
  explicit Camera(const glm::vec3& position = glm::vec3(-1.0f, 0.0f, 0.0f),
                  const glm::vec3& target = glm::vec3(0.0f, 0.0f, 0.0f),
                  const glm::vec3& up = glm::vec3(0.0f, 0.0f, -1.0f), float near = 0.1f,
                  float far = 4000.0f, float aspect = 16.0f / 9.0f);

  std::array<glm::vec4, 6> calcFrustumPlanes() const;

  void move(const glm::vec3& direction, float delta);

  void setPos(const glm::vec3& position);

  void setUpVector(const glm::vec3& up);

  void rotate(const glm::vec2& delta, float deltaT = _speed);

  glm::mat4 projectionMatrix() const;

  glm::mat4 viewMatrix() const;

  glm::vec3 direction() const;

  glm::vec3 eulerAngles() const;

  void setEulerAngles(const glm::vec3& dir);

  void setFov(float fov);

  void setAspect(float aspect);

  glm::vec3 right() const;

  glm::vec3 up() const;

  glm::vec3 position() const;

  bool isDirty() const;

  void setNotDirty();

 private:
  glm::vec3 _position;
  glm::vec3 _worldUp;
  glm::vec3 _target;
  glm::quat _orientation;
  glm::mat4 _projectionMatrix{1.0f};
  float _nearPlane = 10.0f;
  float _farPlane = 1000.0f;
  float _fov = 63.0f;
  float _aspect = 16.0f / 9.0f;

  static constexpr float _speed = 4.0f;
  bool _isDirty = true;
};
}  // namespace whzengine