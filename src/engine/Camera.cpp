#include "Camera.h"

#include <glm/gtc/matrix_transform.hpp>

#include "core/Utils.h"

namespace whzengine {
Camera::Camera(const glm::vec3& position, const glm::vec3& target, const glm::vec3& up,
               float near, float far, float aspect)
    : _position(position),
      _worldUp(up),
      _target(target),
      _orientation(glm::lookAt(_position, target, up)),
      _nearPlane(near),
      _farPlane(far),
      _aspect(aspect) {
  _projectionMatrix =
      glm::perspective<double>(glm::radians(_fov), _aspect, _nearPlane, _farPlane);
  ASSERT(!glm::all(glm::isnan(_orientation)), "Orientation is NaN");
}

std::array<glm::vec4, 6> Camera::calcFrustumPlanes() const {
  std::array<glm::vec4, 6> planes;

  // Get camera vectors - use standard convention
  const glm::vec3 forward = -direction();  // Negative because OpenGL looks down -Z
  const glm::vec3 rightVec = right();
  const glm::vec3 upVec = up();

  const float tanHalfFov = glm::tan(glm::radians(_fov) * 0.5f);
  const float nearHeight = _nearPlane * tanHalfFov;
  const float nearWidth = nearHeight * _aspect;
  const float farHeight = _farPlane * tanHalfFov;
  const float farWidth = farHeight * _aspect;

  const glm::vec3 nearCenter = position() + forward * _nearPlane;
  const glm::vec3 farCenter = position() + forward * _farPlane;

  // Create a helper function to make a plane from 3 points (with correct winding)
  auto makePlane = [](const glm::vec3& p1, const glm::vec3& p2,
                      const glm::vec3& p3) -> glm::vec4 {
    glm::vec3 v1 = p2 - p1;
    glm::vec3 v2 = p3 - p1;
    glm::vec3 normal = glm::normalize(glm::cross(v1, v2));
    float d = -glm::dot(normal, p1);
    return glm::vec4(normal, d);
  };

  // Calculate frustum corners
  const glm::vec3 nearTopLeft = nearCenter + upVec * nearHeight - rightVec * nearWidth;
  const glm::vec3 nearTopRight = nearCenter + upVec * nearHeight + rightVec * nearWidth;
  const glm::vec3 nearBottomLeft = nearCenter - upVec * nearHeight - rightVec * nearWidth;
  const glm::vec3 nearBottomRight =
      nearCenter - upVec * nearHeight + rightVec * nearWidth;

  const glm::vec3 farTopLeft = farCenter + upVec * farHeight - rightVec * farWidth;
  const glm::vec3 farTopRight = farCenter + upVec * farHeight + rightVec * farWidth;
  const glm::vec3 farBottomLeft = farCenter - upVec * farHeight - rightVec * farWidth;
  const glm::vec3 farBottomRight = farCenter - upVec * farHeight + rightVec * farWidth;

  // Create planes with normals pointing inward (toward frustum center)
  planes[0] = makePlane(position(), nearBottomLeft, nearTopLeft);      // Left
  planes[1] = makePlane(position(), nearBottomRight, nearBottomLeft);  // Bottom
  planes[2] = makePlane(position(), nearTopRight, nearBottomRight);    // Right
  planes[3] = makePlane(position(), nearTopLeft, nearTopRight);        // Top
  planes[4] = makePlane(nearTopLeft, nearTopRight, nearBottomRight);   // Near
  planes[5] = makePlane(farTopRight, farTopLeft, farBottomLeft);       // Far

  return planes;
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
  _worldUp = glm::normalize(up);
}

void Camera::rotate(const glm::vec2& delta, float deltaT) {
  const glm::quat pitch = glm::angleAxis(-deltaT * delta.y, glm::vec3(1.0f, 0.0f, 0.0f));
  const glm::quat yaw = glm::angleAxis(deltaT * delta.x, glm::vec3(0.0f, 1.0f, 0.0f));
  glm::quat deltaQuat = pitch * yaw;
  deltaQuat = glm::normalize(deltaQuat);
  _orientation = deltaQuat * _orientation;

  _isDirty = true;

  ASSERT(!glm::all(glm::isnan(_orientation)), "Orientation messed up");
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

void Camera::setFov(float fov) {
  if (fov < 0.0f || fov > 180.0f) return;
  _fov = fov;
  _projectionMatrix =
      glm::perspective<double>(glm::radians(_fov), _aspect, _nearPlane, _farPlane);
}

void Camera::setAspect(float aspect) {
  if (aspect < 0.0f) return;
  _aspect = aspect;
  _projectionMatrix =
      glm::perspective<double>(glm::radians(_fov), _aspect, _nearPlane, _farPlane);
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
