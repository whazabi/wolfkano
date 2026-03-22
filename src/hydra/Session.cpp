#include "Session.h"

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiSession::HdWolfiSession(HdRenderSettingsMap const& settingsMap)
    : _renderer(new whzengine::Renderer()), _settingsMap(settingsMap) {}

PXR_NAMESPACE_CLOSE_SCOPE