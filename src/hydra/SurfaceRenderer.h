#pragma once
#include <pxr/imaging/hgi/graphicsCmds.h>
#include <pxr/imaging/hgi/graphicsPipeline.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/resourceBindings.h>
#include <pxr/imaging/hgi/sampler.h>
#include <pxr/imaging/hgi/shaderProgram.h>

#include "Session.h"
PXR_NAMESPACE_OPEN_SCOPE
// Native Hgi shading resources. No scene delegate or render index is involved.
class HdWolfiSurfaceRenderer {
 public:
  explicit HdWolfiSurfaceRenderer(Hgi* hgi) : _hgi(hgi) {}
  ~HdWolfiSurfaceRenderer();
  bool Sync(const HdWolfiSceneSnapshot& scene);
  void Draw(HgiGraphicsCmds*, const SdfPath&, const glm::mat4& viewProjection,
            const glm::vec3& camera, bool selected, int id = -2);

 private:
  struct MeshResources {
    HgiBufferHandle vertices, parameters;
    HgiResourceBindingsHandle bindings;
    uint32_t count = 0;
  };
  struct TextureResources {
    HgiTextureHandle texture;
    HgiSamplerHandle sampler;
  };
  TextureResources _Texture(const HdWolfiTextureData&, int slot);
  bool _CreatePipeline();
  void _DestroyPipeline();
  void _ClearMeshes();
  Hgi* _hgi;
  uint64_t _version = ~uint64_t(0);
  std::map<SdfPath, std::vector<MeshResources>> _meshes;
  std::map<std::string, TextureResources> _textures;
  HgiShaderFunctionHandle _vs, _fs, _idFs;
  HgiShaderProgramHandle _program, _idProgram;
  HgiGraphicsPipelineHandle _pipeline, _idPipeline;
};
PXR_NAMESPACE_CLOSE_SCOPE
