#pragma once

#include "engine/Renderer.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiSession : public HdRenderParam {
 public:
  HdWolfiSession(HdRenderSettingsMap const& settingsMap);
  ~HdWolfiSession() override = default;

 private:
  whzengine::Renderer* _renderer;
  const HdRenderSettingsMap& _settingsMap;
};

PXR_NAMESPACE_CLOSE_SCOPE