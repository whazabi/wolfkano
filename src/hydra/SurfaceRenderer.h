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
  void GetStats(VtDictionary*) const;
  void BeginPass(HgiGraphicsCmds*, bool ids);
  void Draw(HgiGraphicsCmds*, const SdfPath&, const glm::mat4& viewProjection,
            const glm::vec3& camera, bool selected, int id = -2, int instanceId = -1);

 private:
  struct MeshResources {
    HgiBufferHandle vertices, parameters;
    HgiResourceBindingsHandle bindings;
    uint32_t count = 0;
    SdfPath materialPath;
    std::array<TfToken, 6> uvNames;
    std::vector<uint32_t> corners;
    std::array<glm::vec4, 58> data{};
    uint64_t materialRevision = ~uint64_t(0), meshRevision = ~uint64_t(0);
  };
  struct MeshEntry {
    std::shared_ptr<const HdWolfiMeshGeometry> geometry;
    SdfPath binding;
    std::map<SdfPath, uint64_t> subsets;
    std::vector<MeshResources> groups;
  };
  struct TextureResources {
    HgiTextureHandle texture;
    HgiSamplerHandle sampler;
  };
  struct DecodedTexture {
    int width = 1, height = 1;
    bool floatingPoint = false;
    std::vector<unsigned char> bytes;
    std::vector<float> floats;
    double readMs = 0, convertMs = 0;
  };
  static std::string _TextureKey(const HdWolfiTextureData&, int);
  static DecodedTexture _DecodeTexture(const HdWolfiTextureData&, int);
  TextureResources _UploadTexture(const HdWolfiTextureData&, DecodedTexture&);
  void _PrefetchTextures(const HdWolfiSceneSnapshot&);
  TextureResources _Texture(const HdWolfiTextureData&, int slot);
  bool _CreatePipeline();
  void _DestroyPipeline();
  void _ClearMeshes();
  void _DestroyGroup(MeshResources&);
  Hgi* _hgi;
  uint64_t _meshVersion = ~uint64_t(0), _materialVersion = ~uint64_t(0);
  uint64_t _subsetVersion = ~uint64_t(0), _lightingVersion = ~uint64_t(0);
  uint64_t _vertexUploads = 0, _parameterUploads = 0, _lightingUploads = 0;
  uint64_t _bindingUpdates = 0;
  uint64_t _textureLoads = 0, _textureBytes = 0;
  double _textureReadMs = 0, _textureConvertMs = 0, _textureUploadMs = 0;
  double _textureDecodeWallMs = 0, _texturePipelineWallMs = 0;
  uint64_t _texturePeakWorkingBytes = 0, _textureLargestWorkingBytes = 0;
  uint64_t _textureDecodeWorkers = 0;
  HgiBufferHandle _lightingBuffer;
  std::array<glm::vec4, 25> _lightingData{};
  std::map<SdfPath, MeshEntry> _meshes;
  std::map<std::string, TextureResources> _textures;
  HgiShaderFunctionHandle _vs, _fs, _idFs;
  HgiShaderProgramHandle _program, _idProgram;
  HgiGraphicsPipelineHandle _pipeline, _idPipeline;
};
PXR_NAMESPACE_CLOSE_SCOPE
