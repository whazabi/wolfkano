#include "Camera.h"

#include <glm/gtc/matrix_transform.hpp>

#include "core/Utils.h"

namespace whzengine {
Camera::Camera(const glm::vec3& position, const glm::vec3& target, const glm::vec3& up,
               float near, float far, float aspect)
    : _position(position),
      _up(up),
      _target(target),
      _orientation(glm::lookAt(_position, target, up)),
      _nearPlane(near),
      _farPlane(far),
      _aspect(aspect) {
  _projectionMatrix =
      glm::perspective(glm::radians(_fov), _aspect, _nearPlane, _farPlane);
  ASSERT(!glm::all(glm::isnan(_orientation)), "Orientation is NaN");
}

glm::vec3 Camera::direction() const {
  const auto view = glm::mat4_cast(_orientation);
  return glm::vec3(view[0][2], view[1][2], view[2][2]);
}

void Camera::move(const glm::vec3& direction, float delta) {
  _isDirty = true;
  _position += direction * delta;
}

void Camera::setPos(const glm::vec3& position) {
  _isDirty = true;
  _position = position;
}

void Camera::setUpVector(const glm::vec3& up) {
  _isDirty = true;
  _up = normalize(up);
}

void Camera::rotate(const glm::vec2& delta, double deltaT) {
  const glm::quat deltaQuat =
      glm::quat(glm::vec3(-deltaT * delta.y, deltaT * delta.x, 0.0f));
  _orientation = deltaQuat * _orientation;
  _orientation = normalize(_orientation);

  _isDirty = true;
  const glm::mat4 view = glm::mat4_cast(_orientation);
  const glm::vec3 dir = -glm::vec3(view[0][2], view[1][2], view[2][2]);
  _orientation = glm::quat(glm::lookAt(_position, _position + dir, _up));

  ASSERT(!glm::all(glm::isnan(_orientation)), "Orientation is NaN");
}

glm::mat4 Camera::viewMatrix() const {
  const glm::mat4 t = glm::translate(glm::mat4(1.0f), -_position);
  const glm::mat4 r = glm::mat4_cast(_orientation);
  return r * t;
}

glm::vec3 Camera::eulerAngles() const {
  glm::vec3 eulerAngles = glm::eulerAngles(_orientation);
  eulerAngles = glm::degrees(eulerAngles);
  return eulerAngles;
}

void Camera::setEulerAngles(const glm::vec3& dir) {
  glm::vec3 eulerAngles = glm::radians(dir);
  _orientation = glm::quat(eulerAngles);
  _isDirty = true;
}

glm::vec3 Camera::right() const {
  const auto view = glm::mat4_cast(_orientation);
  return glm::vec3(view[0][0], view[1][0], view[2][0]);
}

glm::vec3 Camera::up() const { return -glm::normalize(glm::cross(right(), direction())); }

glm::vec3 Camera::position() const { return _position; }

glm::mat4 Camera::projectionMatrix() const { return _projectionMatrix; }

bool Camera::isDirty() const { return _isDirty; }

void Camera::setNotDirty() { _isDirty = false; }

}  // namespace whzengine
