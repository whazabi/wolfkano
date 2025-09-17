#pragma once

#include <array>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
namespace whzcore {

class Camera {
 public:
  explicit Camera(const glm::vec3& position = glm::vec3(-1.0f, 0.0f, 0.0f),
                  const glm::vec3& target = glm::vec3(0.0f, 0.0f, 0.0f),
                  const glm::vec3& up = glm::vec3(0.0f, 0.0f, 1.0f), float near = 0.1f,
                  float far = 1000.0f, float aspect = 16.0f / 9.0f);

  std::array<glm::vec4, 6> calcFrustumPlanes() const;

  void move(const glm::vec3& direction, float delta);

  void setPos(const glm::vec3& position);

  void setUpVector(const glm::vec3& up);

  void rotate(const glm::vec2& delta, double deltaT = _speed);

  glm::mat4 projectionMatrix() const;

  glm::mat4 viewMatrix() const;

  glm::vec3 direction() const;

  glm::vec3 eulerAngles() const;

  void setEulerAngles(const glm::vec3& dir);

  glm::vec3 right() const;

  glm::vec3 up() const;

  glm::vec3 position() const;

 private:
  glm::vec3 _position;
  glm::vec3 _up;
  glm::vec3 _target;
  glm::quat _orientation;
  glm::mat4 _projectionMatrix{1.0f};
  float _nearPlane = 10.0f;
  float _farPlane = 1000.0f;
  float _fov = 63.0f;
  float _aspect = 16.0f / 9.0f;

  static constexpr float _speed = 4.0f;
};
}  // namespace whzcore