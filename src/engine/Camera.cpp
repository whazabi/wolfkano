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

  const auto forwardVec = glm::normalize(glm::cross(right(), up()));

  const auto tanFovYHlf = glm::tan(glm::radians(_fov) * 0.5f);

  const float nearPlaneHlfHeight = _nearPlane * tanFovYHlf;
  const float farPlaneHlfHeight = _farPlane * tanFovYHlf;

  const glm::vec3 nearPlaneHlfHeightVec = nearPlaneHlfHeight * up();
  const glm::vec3 nearPlaneHlfWidthVec = nearPlaneHlfHeight * _aspect * right();

  const glm::vec3 farPlaneHlfHeightVec = farPlaneHlfHeight * up();
  const glm::vec3 farPlaneHlfWidthVec = farPlaneHlfHeight * _aspect * right();

  const glm::vec3 nearCamPos = position() + forwardVec * _nearPlane;
  const glm::vec3 farCamPos = position() + forwardVec * _farPlane;

  const glm::vec3 nearTopRight =
      nearCamPos + nearPlaneHlfWidthVec + nearPlaneHlfHeightVec;
  const glm::vec3 nearBottomRight =
      nearCamPos + nearPlaneHlfWidthVec - nearPlaneHlfHeightVec;
  const glm::vec3 nearTopLeft = nearCamPos - nearPlaneHlfWidthVec + nearPlaneHlfHeightVec;
  const glm::vec3 nearBottomLeft =
      nearCamPos - nearPlaneHlfWidthVec - nearPlaneHlfHeightVec;

  const glm::vec3 farTopRight = farCamPos + farPlaneHlfWidthVec + farPlaneHlfHeightVec;
  const glm::vec3 farBottomRight = farCamPos + farPlaneHlfWidthVec - farPlaneHlfHeightVec;
  const glm::vec3 farTopLeft = farCamPos - farPlaneHlfWidthVec + farPlaneHlfHeightVec;
  const glm::vec3 farBottomLeft = farCamPos - farPlaneHlfWidthVec - farPlaneHlfHeightVec;

  auto getNormal = [](const glm::vec3& corner, const glm::vec3& point1,
                      const glm::vec3& point2) {
    const glm::vec3 dir0 = point1 - corner;
    const glm::vec3 dir1 = point2 - corner;
    const glm::vec3 crossDir = glm::cross(dir0, dir1);
    return glm::normalize(crossDir);
  };

  const glm::vec3 leftNormal = getNormal(farBottomLeft, nearBottomLeft, farTopLeft);
  planes[0] = glm::vec4(leftNormal, -glm::dot(leftNormal, farBottomLeft));

  const glm::vec3 downNormal = getNormal(farBottomRight, nearBottomRight, farBottomLeft);
  planes[1] = glm::vec4(downNormal, -glm::dot(downNormal, farBottomRight));

  const glm::vec3 rightNormal = getNormal(farTopRight, nearTopRight, farBottomRight);
  planes[2] = glm::vec4(rightNormal, -glm::dot(rightNormal, farTopRight));

  const glm::vec3 upNormal = getNormal(farTopLeft, nearTopLeft, farTopRight);
  planes[3] = glm::vec4(upNormal, -glm::dot(upNormal, farTopLeft));

  const glm::vec3 nearNormal = getNormal(nearTopLeft, nearTopRight, nearBottomRight);
  planes[4] = glm::vec4(nearNormal, -glm::dot(nearNormal, nearTopLeft));

  const glm::vec3 farNormal = getNormal(farTopRight, farBottomRight, farTopLeft);
  planes[5] = glm::vec4(farNormal, -glm::dot(farNormal, farTopRight));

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
