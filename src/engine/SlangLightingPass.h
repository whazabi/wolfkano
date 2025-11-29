#pragma once

#include <slang.h>

#include <unordered_map>

#include "core/Context.h"

namespace whzengine {

enum class MaterialType { SIMPLE, PBR };

enum class LightType { DIRECTIONAL, SPOT, POINT };

enum class ShadowType { NONE, BASIC, PCF };

struct LightingConfiguration {
  MaterialType materialType = MaterialType::SIMPLE;
  LightType lightType = LightType::SPOT;
  ShadowType shadowType = ShadowType::PCF;

  // Generate unique key for shader variant caching
  uint32_t getVariantKey() const {
    return (static_cast<uint32_t>(materialType) << 16) |
           (static_cast<uint32_t>(lightType) << 8) | static_cast<uint32_t>(shadowType);
  }
};

class SlangLightingPass {
 public:
  void initialize(whzcore::Context* context);

  // Compile shader variant for specific configuration
  void compileVariant(const LightingConfiguration& config);

  // Render with specific configuration
  void render(VkCommandBuffer cmdBuf, const LightingConfiguration& config,
              uint32_t frameIndex, const Light& light, const glm::mat4& viewMat,
              const glm::mat4& projMat);

  // Hot reload for development
  void reloadShaders();

 private:
  whzcore::Context* _context = nullptr;

  // Slang session management
  slang::ComPtr<slang::IGlobalSession> _globalSession;
  slang::ComPtr<slang::ISession> _session;
  slang::ComPtr<slang::IModule> _lightingModule;

  // Cache compiled variants
  std::unordered_map<uint32_t, std::shared_ptr<whzcore::Pipeline>> _variantCache;

  // Create specialized program for configuration
  slang::ComPtr<slang::IComponentType> createSpecializedProgram(
      const LightingConfiguration& config);

  // Generate specialization constants
  std::vector<slang::SpecializationArg> createSpecializationArgs(
      const LightingConfiguration& config);
};

}  // namespace whzengine
