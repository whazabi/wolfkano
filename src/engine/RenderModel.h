#pragma once
#include "Model.h"
#include "RenderScene.h"
namespace whzengine {
RenderScene MakeRenderScene(const std::shared_ptr<Model>& model);
ImageProvider MakeImageProvider(const std::shared_ptr<Model>& model);

}  // namespace whzengine
