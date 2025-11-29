#include "SlangLightingPass.h"

namespace whzengine {

void SlangLightingPass::initialize(whzcore::Context* context) {
  _context = context;

  // Initialize Slang
  _globalSession = slang::createGlobalSession();

  slang::SessionDesc sessionDesc = {};
  slang::TargetDesc targetDesc = {};
  targetDesc.format = SLANG_SPIRV;
  targetDesc.profile = _globalSession->findProfile("spirv_1_5");
  sessionDesc.targets = &targetDesc;
  sessionDesc.targetCount = 1;

  _globalSession->createSession(sessionDesc, _session.writeRef());

  // Load the lighting module
  auto shaderPath =
      utils::getExecutablePath().parent_path() / "resources/shaders/lighting.slang";
  _lightingModule = _session->loadModuleFromSource(
      "lighting", readFileToString(shaderPath.string()).c_str(), nullptr);
}

void SlangLightingPass::compileVariant(const LightingConfiguration& config) {
  uint32_t variantKey = config.getVariantKey();

  // Check if already cached
  if (_variantCache.find(variantKey) != _variantCache.end()) {
    return;
  }

  // Create specialized program
  auto specializedProgram = createSpecializedProgram(config);

  // Get SPIR-V
  slang::ComPtr<slang::IBlob> vertexBlob, fragmentBlob;
  specializedProgram->getEntryPointCode(0, 0, vertexBlob.writeRef());    // Vertex
  specializedProgram->getEntryPointCode(1, 0, fragmentBlob.writeRef());  // Fragment

  // Create Vulkan shaders
  auto vertexShader = _context->createShaderModuleFromSpirv(
      vertexBlob->getBufferPointer(), vertexBlob->getBufferSize(),
      VK_SHADER_STAGE_VERTEX_BIT, "lighting_vertex_specialized");

  auto fragmentShader = _context->createShaderModuleFromSpirv(
      fragmentBlob->getBufferPointer(), fragmentBlob->getBufferSize(),
      VK_SHADER_STAGE_FRAGMENT_BIT, "lighting_fragment_specialized");

  // Create pipeline with specialized shaders
  // Use Slang's reflection to get descriptor set layouts automatically
  auto pipeline = createPipelineFromSlangReflection(specializedProgram,
                                                    {vertexShader, fragmentShader});

  _variantCache[variantKey] = pipeline;
}

slang::ComPtr<slang::IComponentType> SlangLightingPass::createSpecializedProgram(
    const LightingConfiguration& config) {
  // Get entry points
  slang::ComPtr<slang::IEntryPoint> vertexEntry, fragmentEntry;
  _lightingModule->findEntryPointByName("vertexMain", vertexEntry.writeRef());
  _lightingModule->findEntryPointByName("fragmentMain", fragmentEntry.writeRef());

  // Create base program
  std::vector<slang::ComPtr<slang::IComponentType>> components = {
      _lightingModule, vertexEntry, fragmentEntry};

  slang::ComPtr<slang::IComponentType> program;
  _session->createCompositeComponentType(components.data(), components.size(),
                                         program.writeRef());

  // Create specialization arguments
  auto specializationArgs = createSpecializationArgs(config);

  // Specialize the program
  slang::ComPtr<slang::IComponentType> specializedProgram;
  program->specialize(specializationArgs.data(), specializationArgs.size(),
                      specializedProgram.writeRef());

  return specializedProgram;
}

std::vector<slang::SpecializationArg> SlangLightingPass::createSpecializationArgs(
    const LightingConfiguration& config) {
  std::vector<slang::SpecializationArg> args;

  // Specialize based on material type
  slang::ComPtr<slang::ITypeConformance> materialConformance;
  switch (config.materialType) {
    case MaterialType::SIMPLE:
      _session->getTypeConformanceByName(_lightingModule, "SimpleMaterial", "IMaterial",
                                         materialConformance.writeRef());
      break;
    case MaterialType::PBR:
      _session->getTypeConformanceByName(_lightingModule, "PBRMaterial", "IMaterial",
                                         materialConformance.writeRef());
      break;
  }

  slang::SpecializationArg materialArg;
  materialArg.kind = slang::SpecializationArg::Kind::Type;
  materialArg.type = materialConformance;
  args.push_back(materialArg);

  // Similar for light type and shadow type...

  return args;
}

void SlangLightingPass::render(VkCommandBuffer cmdBuf,
                               const LightingConfiguration& config, uint32_t frameIndex,
                               const Light& light, const glm::mat4& viewMat,
                               const glm::mat4& projMat) {
  // Ensure variant is compiled
  compileVariant(config);

  // Get cached pipeline
  uint32_t variantKey = config.getVariantKey();
  auto pipeline = _variantCache[variantKey];

  // Bind pipeline
  vkCmdBindPipeline(cmdBuf, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->pipeline());

  // Update and bind parameter blocks (same as before)
  // ...

  // Draw
  vkCmdDraw(cmdBuf, 3, 1, 0, 0);
}

}  // namespace whzengine
