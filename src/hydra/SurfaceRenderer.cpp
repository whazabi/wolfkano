#include "SurfaceRenderer.h"

#include <pxr/base/gf/half.h>
#include <pxr/base/tf/diagnostic.h>
#include <pxr/imaging/hgi/attachmentDesc.h>
#include <pxr/imaging/hgi/blitCmds.h>
#include <pxr/imaging/hgi/shaderFunctionDesc.h>
#include <pxr/imaging/hio/image.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_inverse.hpp>

PXR_NAMESPACE_OPEN_SCOPE
namespace {
constexpr int kSlots = 6, kMaxLights = 8, kDataSize = 51;
struct Vertex {
  glm::vec3 position, normal;
  glm::vec2 uv[kSlots];
};
struct Constants {
  glm::mat4 vp;
  glm::vec4 camera;
  float selected;
  int objectId;
  glm::vec2 padding;
};
static_assert(sizeof(Constants) == 96);
const char* kNames[] = {"baseMap",   "roughMap",    "metalMap",
                        "normalMap", "emissiveMap", "opacityMap"};
HgiSamplerAddressMode Address(const TfToken& t) {
  if (t == TfToken("clamp")) return HgiSamplerAddressModeClampToEdge;
  if (t == TfToken("mirror")) return HgiSamplerAddressModeMirrorRepeat;
  if (t == TfToken("black")) return HgiSamplerAddressModeClampToBorderColor;
  return HgiSamplerAddressModeRepeat;
}
void Input(HgiShaderFunctionDesc* desc, const std::string& name, const std::string& type,
           int location) {
  HgiShaderFunctionParamDesc p;
  p.nameInShader = name;
  p.type = type;
  p.location = location;
  HgiShaderFunctionAddStageInput(desc, p);
}
float Linear(float x) {
  return x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f);
}
}  // namespace
HdWolfiSurfaceRenderer::~HdWolfiSurfaceRenderer() {
  _ClearMeshes();
  for (auto& [key, t] : _textures) {
    _hgi->DestroyTexture(&t.texture);
    _hgi->DestroySampler(&t.sampler);
  }
  _DestroyPipeline();
}
void HdWolfiSurfaceRenderer::_DestroyPipeline() {
  if (_idPipeline) _hgi->DestroyGraphicsPipeline(&_idPipeline);
  if (_idProgram) _hgi->DestroyShaderProgram(&_idProgram);
  if (_idFs) _hgi->DestroyShaderFunction(&_idFs);
  if (_pipeline) _hgi->DestroyGraphicsPipeline(&_pipeline);
  if (_program) _hgi->DestroyShaderProgram(&_program);
  if (_vs) _hgi->DestroyShaderFunction(&_vs);
  if (_fs) _hgi->DestroyShaderFunction(&_fs);
}
void HdWolfiSurfaceRenderer::_ClearMeshes() {
  for (auto& [path, groups] : _meshes)
    for (auto& m : groups) {
      if (m.bindings) _hgi->DestroyResourceBindings(&m.bindings);
      if (m.parameters) _hgi->DestroyBuffer(&m.parameters);
      if (m.vertices) _hgi->DestroyBuffer(&m.vertices);
    }
  _meshes.clear();
}
HdWolfiSurfaceRenderer::TextureResources HdWolfiSurfaceRenderer::_Texture(
    const HdWolfiTextureData& t, int slot) {
  std::string key = t.file + "|" + t.wrapS.GetString() + "|" + t.wrapT.GetString() + "|" +
                    std::to_string(t.srgb);
  // Missing/unconnected maps use a per-input constant fallback.
  if (t.file.empty()) {
    key += "|slot" + std::to_string(slot);
    if (t.connected)
      for (int c = 0; c < 4; ++c) key += "|" + std::to_string(t.fallback[c]);
  }
  if (auto it = _textures.find(key); it != _textures.end()) return it->second;
  int width = 1, height = 1;
  bool floatingPoint = false;
  std::vector<float> pixels(4, 1.f);
  if (slot == 3) pixels = {.5f, .5f, 1.f, 1.f};
  if (t.connected && t.file.empty())
    pixels = {t.fallback.x, t.fallback.y, t.fallback.z, t.fallback.w};
  if (!t.file.empty()) {
    const auto image =
        HioImage::OpenForReading(t.file, 0, 0, HioImage::SourceColorSpace::Raw, true);
    bool read = false;
    if (image && image->GetWidth() > 0 && image->GetHeight() > 0) {
      width = image->GetWidth();
      height = image->GetHeight();
      pixels.resize(size_t(width) * height * 4);
      HioImage::StorageSpec spec;
      spec.width = width;
      spec.height = height;
      // Hio's stb backend requires reads in the image's native format.
      spec.format = image->GetFormat();
      spec.flipped = true;
      std::vector<unsigned char> raw(size_t(width) * height * image->GetBytesPerPixel());
      spec.data = raw.data();
      read = image->Read(spec);
      const int channels = HioGetComponentCount(spec.format);
      const auto type = HioGetHioType(spec.format);
      floatingPoint = type == HioTypeFloat || type == HioTypeHalfFloat;
      const size_t stride = HioGetDataSizeOfType(type);
      auto component = [&](size_t offset) {
        const auto* p = raw.data() + offset * stride;
        if (type == HioTypeUnsignedByte || type == HioTypeUnsignedByteSRGB)
          return float(*p) / 255.f;
        if (type == HioTypeUnsignedShort) {
          uint16_t v;
          std::memcpy(&v, p, 2);
          return float(v) / 65535.f;
        }
        if (type == HioTypeFloat) {
          float v;
          std::memcpy(&v, p, 4);
          return v;
        }
        if (type == HioTypeHalfFloat) {
          GfHalf v;
          std::memcpy(&v, p, 2);
          return float(v);
        }
        return 0.f;
      };
      read = read && (type == HioTypeUnsignedByte || type == HioTypeUnsignedByteSRGB ||
                      type == HioTypeUnsignedShort || type == HioTypeFloat ||
                      type == HioTypeHalfFloat);
      if (read)
        for (size_t i = 0; i < size_t(width) * height; ++i) {
          for (int c = 0; c < 3; ++c)
            pixels[i * 4 + c] = component(i * channels + (channels < 3 ? 0 : c));
          pixels[i * 4 + 3] = channels == 2   ? component(i * channels + 1)
                              : channels == 4 ? component(i * channels + 3)
                                              : 1.f;
        }
    }
    if (!read) {
      TF_WARN("HdWolfi cannot read texture %s; using fallback", t.file.c_str());
      width = height = 1;
      pixels = {t.fallback.x, t.fallback.y, t.fallback.z, t.fallback.w};
    }
    if (t.srgb && floatingPoint)
      for (size_t i = 0; i < pixels.size(); i += 4)
        for (int c = 0; c < 3; ++c) pixels[i + c] = Linear(pixels[i + c]);
  }
  HgiTextureDesc desc;
  desc.debugName = "HdWolfi surface " + t.file;
  std::vector<unsigned char> bytes(pixels.size());
  for (size_t i = 0; i < pixels.size(); ++i)
    bytes[i] = static_cast<unsigned char>(std::clamp(pixels[i], 0.f, 1.f) * 255.f + .5f);
  desc.dimensions = GfVec3i(width, height, 1);
  desc.format = floatingPoint ? HgiFormatFloat32Vec4
                : t.srgb      ? HgiFormatUNorm8Vec4srgb
                              : HgiFormatUNorm8Vec4;
  desc.usage = HgiTextureUsageBitsShaderRead;
  desc.initialData = floatingPoint ? static_cast<void*>(pixels.data())
                                   : static_cast<void*>(bytes.data());
  desc.pixelsByteSize = floatingPoint ? pixels.size() * sizeof(float) : bytes.size();
  TextureResources result;
  result.texture = _hgi->CreateTexture(desc);
  HgiSamplerDesc sampler;
  sampler.addressModeU = Address(t.wrapS);
  sampler.addressModeV = Address(t.wrapT);
  sampler.magFilter = HgiSamplerFilterLinear;
  sampler.minFilter = HgiSamplerFilterLinear;
  result.sampler = _hgi->CreateSampler(sampler);
  // Bound the pending upload queue for large texture sets. Without a
  // submission all initial-data staging buffers remain live until the draw.
  auto uploads = _hgi->CreateBlitCmds();
  uploads->InsertMemoryBarrier(HgiMemoryBarrierAll);
  _hgi->SubmitCmds(uploads.get(), HgiSubmitWaitTypeWaitUntilCompleted);
  _hgi->GarbageCollect();
  _textures[key] = result;
  return result;
}
bool HdWolfiSurfaceRenderer::_CreatePipeline() {
  if (_pipeline && _idPipeline) return true;
  _DestroyPipeline();
  HgiShaderFunctionDesc vs;
  vs.debugName = "HdWolfi surface vertex";
  vs.shaderStage = HgiShaderStageVertex;
  HgiShaderFunctionAddConstantParam(&vs, "vp", "mat4");
  HgiShaderFunctionAddConstantParam(&vs, "camera", "vec4");
  HgiShaderFunctionAddConstantParam(&vs, "selected", "float");
  HgiShaderFunctionAddConstantParam(&vs, "objectId", "int");
  HgiShaderFunctionAddConstantParam(&vs, "padding", "vec2");
  Input(&vs, "position", "vec3", 0);
  Input(&vs, "normal", "vec3", 1);
  HgiShaderFunctionAddStageOutput(&vs, "worldPosition", "vec3", 0);
  HgiShaderFunctionAddStageOutput(&vs, "worldNormal", "vec3", 1);
  HgiShaderFunctionAddStageOutput(&vs, "gl_Position", "vec4", "position");
  std::string vertex =
      "void "
      "main(){gl_Position=vp*vec4(position,1);worldPosition=position;worldNormal=normal;";
  for (int i = 0; i < kSlots; ++i) {
    const auto n = std::to_string(i);
    Input(&vs, "uv" + n, "vec2", 2 + i);
    HgiShaderFunctionAddStageOutput(&vs, "texCoord" + n, "vec2", 2 + i);
    vertex += "texCoord" + n + "=uv" + n + ";";
  }
  vertex += "}";
  vs.shaderCode = vertex.c_str();
  _vs = _hgi->CreateShaderFunction(vs);
  HgiShaderFunctionDesc fs;
  fs.debugName = "HdWolfi Preview Surface";
  fs.shaderStage = HgiShaderStageFragment;
  HgiShaderFunctionAddConstantParam(&fs, "vp", "mat4");
  HgiShaderFunctionAddConstantParam(&fs, "camera", "vec4");
  HgiShaderFunctionAddConstantParam(&fs, "selected", "float");
  HgiShaderFunctionAddConstantParam(&fs, "objectId", "int");
  HgiShaderFunctionAddConstantParam(&fs, "padding", "vec2");
  Input(&fs, "worldPosition", "vec3", 0);
  Input(&fs, "worldNormal", "vec3", 1);
  HgiShaderFunctionAddStageOutput(&fs, "hd_FragColor", "vec4", 0);
  HgiShaderFunctionAddBuffer(&fs, "data", "vec4", 6, HgiBindingTypeUniformArray,
                             kDataSize);
  std::string fragment = R"(
vec4 decodeMap(vec4 sampleValue,int slot) {
  vec4 v=sampleValue*data[3+slot]+data[9+slot];
  int channel=int(data[15+slot].x);
  return channel>=0?vec4(v[channel]):v;
}
void main(){
)";
  for (int i = 0; i < kSlots; ++i) {
    Input(&fs, "texCoord" + std::to_string(i), "vec2", 2 + i);
    HgiShaderFunctionAddTexture(&fs, kNames[i], i);
    fragment += "vec4 t" + std::to_string(i) + "=decodeMap(HgiGet_" + kNames[i] +
                "(texCoord" + std::to_string(i) + ")," + std::to_string(i) + ");\n";
  }
  fragment += R"(
  vec3 base=data[0].rgb*t0.rgb;
  float alpha=clamp(data[0].a*t5.x,0.0,1.0);
  if(alpha<max(data[2].y,0.001))discard;
  if(data[2].y>0.0)alpha=1.0;
  vec3 N=normalize(worldNormal);
  vec3 V=normalize(camera.xyz-worldPosition);
  if(dot(N,V)<0.0) N=-N;
  if(data[18].y>0.5){
    vec3 q1=dFdx(worldPosition),q2=dFdy(worldPosition);
    vec2 st1=dFdx(texCoord3),st2=dFdy(texCoord3);
    float det=st1.x*st2.y-st1.y*st2.x;
    if(abs(det)>1e-8){
      vec3 T=normalize((q1*st2.y-q2*st1.y)/det);
      T=normalize(T-N*dot(N,T));vec3 B=cross(N,T)*sign(det);
      N=normalize(mat3(T,B,N)*normalize(t3.xyz));
    }
  }
  float rough=clamp(data[1].a*t1.x,0.04,1.0);
  float metal=clamp(data[2].x*t2.x,0.0,1.0);
  vec3 F0=mix(vec3(0.04),base,metal);
  vec3 result=vec3(0);
  int lightCount=int(data[2].w);
  if(lightCount==0)result=base*(data[2].z>0.5?0.15+0.85*max(dot(N,V),0.0):1.0);
  for(int i=0;i<8;++i){
    if(i>=lightCount)break;
    vec4 p=data[27+i*3], c=data[28+i*3], direction=data[29+i*3];
    if(p.w==2.0){result+=base*c.rgb;continue;}
    vec3 delta=p.xyz-worldPosition;
    float distance2=max(dot(delta,delta),0.01);
    vec3 L=p.w==0.0?normalize(-direction.xyz):normalize(delta);
    vec3 radiance=c.rgb*(p.w==0.0?1.0:1.0/distance2);
    float nl=max(dot(N,L),0.0),nv=max(dot(N,V),0.001);
    if(nl<=0.0)continue;
    vec3 H=normalize(V+L);float nh=max(dot(N,H),0.0),vh=max(dot(V,H),0.0);
    float a=rough*rough,a2=a*a;
    float d=a2/(3.14159265*pow(nh*nh*(a2-1.0)+1.0,2.0));
    float k=(rough+1.0)*(rough+1.0)/8.0;
    float g=(nl/(nl*(1.0-k)+k))*(nv/(nv*(1.0-k)+k));
    vec3 f=F0+(1.0-F0)*pow(1.0-vh,5.0);
    vec3 spec=d*g*f/max(4.0*nv*nl,0.001);
    result+=((1.0-f)*(1.0-metal)*base/3.14159265+spec)*radiance*nl;
  }
  result+=data[1].rgb*t4.rgb;
  if(selected>0.5)result=vec3(1.0,0.48,0.08);
  hd_FragColor=vec4(result,alpha);
}
)";
  fs.shaderCode = fragment.c_str();
  _fs = _hgi->CreateShaderFunction(fs);
  auto idDesc = fs;
  idDesc.stageOutputs.clear();
  HgiShaderFunctionAddStageOutput(&idDesc, "outId", "int", uint32_t(0));
  auto idCode = fragment;
  const auto output = idCode.find("hd_FragColor=vec4(result,alpha);");
  idCode.replace(output, std::string("hd_FragColor=vec4(result,alpha);").size(),
                 "outId=objectId;");
  idDesc.shaderCode = idCode.c_str();
  _idFs = _hgi->CreateShaderFunction(idDesc);
  if (!_vs || !_fs || !_vs->IsValid() || !_fs->IsValid()) {
    TF_WARN("HdWolfi surface shaders: %s / %s",
            _vs ? _vs->GetCompileErrors().c_str() : "null",
            _fs ? _fs->GetCompileErrors().c_str() : "null");
    return false;
  }
  HgiShaderProgramDesc program;
  program.shaderFunctions = {_vs, _fs};
  _program = _hgi->CreateShaderProgram(program);
  if (!_program || !_program->IsValid()) return false;
  HgiGraphicsPipelineDesc pipeline;
  pipeline.debugName = "HdWolfi Preview Surface";
  pipeline.shaderProgram = _program;
  pipeline.primitiveType = HgiPrimitiveTypeTriangleList;
  HgiVertexBufferDesc buffer;
  buffer.vertexStride = sizeof(Vertex);
  buffer.bindingIndex = 0;
  for (int i = 0; i < 8; ++i) {
    HgiVertexAttributeDesc attr;
    attr.shaderBindLocation = i;
    attr.format = i < 2 ? HgiFormatFloat32Vec3 : HgiFormatFloat32Vec2;
    attr.offset = i < 2 ? i * sizeof(glm::vec3)
                        : 2 * sizeof(glm::vec3) + (i - 2) * sizeof(glm::vec2);
    buffer.vertexAttributes.push_back(attr);
  }
  pipeline.vertexBuffers = {buffer};
  pipeline.shaderConstantsDesc.byteSize = sizeof(Constants);
  pipeline.shaderConstantsDesc.stageUsage = HgiShaderStageVertex | HgiShaderStageFragment;
  pipeline.depthState.depthTestEnabled = true;
  pipeline.depthState.depthCompareFn = HgiCompareFunctionLEqual;
  pipeline.rasterizationState.cullMode = HgiCullModeNone;
  HgiAttachmentDesc color;
  color.format = HgiFormatUNorm8Vec4;
  color.usage = HgiTextureUsageBitsColorTarget | HgiTextureUsageBitsShaderRead;
  pipeline.colorAttachmentDescs = {color};
  pipeline.depthAttachmentDesc.format = HgiFormatFloat32;
  pipeline.depthAttachmentDesc.usage =
      HgiTextureUsageBitsDepthTarget | HgiTextureUsageBitsShaderRead;
  _pipeline = _hgi->CreateGraphicsPipeline(pipeline);
  if (!_idFs || !_idFs->IsValid()) return false;
  program.shaderFunctions = {_vs, _idFs};
  _idProgram = _hgi->CreateShaderProgram(program);
  if (!_idProgram || !_idProgram->IsValid()) return false;
  pipeline.shaderProgram = _idProgram;
  pipeline.colorAttachmentDescs[0].format = HgiFormatInt32;
  pipeline.depthState.depthWriteEnabled = true;
  _idPipeline = _hgi->CreateGraphicsPipeline(pipeline);
  return bool(_pipeline) && bool(_idPipeline);
}
bool HdWolfiSurfaceRenderer::Sync(const HdWolfiSceneSnapshot& scene) {
  if (!_CreatePipeline()) return false;
  if (_version == scene.sceneVersion) return true;
  _ClearMeshes();
  const size_t activeLights =
      std::count_if(scene.lights.begin(), scene.lights.end(),
                    [](const auto& entry) { return entry.second.visible; });
  if (activeLights > kMaxLights) TF_WARN("HdWolfi supports at most eight active lights");
  for (const auto& [path, mesh] : scene.meshes) {
    if (mesh.indices.empty()) continue;
    std::map<int, SdfPath> faceMaterials;
    const SdfPath source = mesh.sourcePath.IsEmpty() ? path : mesh.sourcePath;
    for (const auto& [subsetPath, subset] : scene.subsets)
      if (subsetPath.GetParentPath() == source && !subset.materialPath.IsEmpty())
        for (int face : subset.faces) faceMaterials[face] = subset.materialPath;
    std::map<SdfPath, std::vector<size_t>> groups;
    for (size_t i = 0; i < mesh.indices.size(); ++i) {
      const int face = i / 3 < mesh.triangleFaces.size() ? mesh.triangleFaces[i / 3] : -1;
      const auto it = faceMaterials.find(face);
      groups[it == faceMaterials.end() ? mesh.materialPath : it->second].push_back(i);
    }
    for (const auto& [materialPath, corners] : groups) {
      HdWolfiMaterialData material;
      if (auto it = scene.materials.find(materialPath); it != scene.materials.end())
        material = it->second;
      if (!material.supported) material.diffuse = mesh.displayColor;
      std::array<glm::vec4, kDataSize> data{};
      data[0] = glm::vec4(material.diffuse, material.opacity);
      data[1] = glm::vec4(material.emissive, material.roughness);
      data[2] = glm::vec4(material.metallic, material.opacityThreshold,
                          material.supported ? 1.f : 0.f, 0.f);
      std::vector<Vertex> vertices;
      vertices.reserve(mesh.indices.size());
      const auto normalMatrix = glm::inverseTranspose(glm::mat3(mesh.transform));
      for (size_t i : corners) {
        Vertex v{};
        v.position =
            glm::vec3(mesh.transform * glm::vec4(mesh.points[mesh.indices[i]], 1));
        glm::vec3 n(0, 0, 1);
        if (i < mesh.cornerNormals.size())
          n = mesh.cornerNormals[i];
        else if (mesh.indices[i] < mesh.normals.size())
          n = mesh.normals[mesh.indices[i]];
        n = normalMatrix * n;
        v.normal = glm::dot(n, n) > 1e-12f ? glm::normalize(n) : glm::vec3(0, 0, 1);
        for (int slot = 0; slot < kSlots; ++slot) {
          if (auto uv = mesh.cornerUvs.find(material.textures[slot].uvName);
              uv != mesh.cornerUvs.end() && i < uv->second.size())
            v.uv[slot] = uv->second[i];
        }
        vertices.push_back(v);
      }
      int lightCount = 0;
      for (const auto& [lightPath, light] : scene.lights) {
        if (!light.visible) continue;
        if (lightCount == kMaxLights) break;
        const float type = light.type == TfToken("domeLight")      ? 2.f
                           : light.type == TfToken("distantLight") ? 0.f
                                                                   : 1.f;
        data[27 + lightCount * 3] = glm::vec4(glm::vec3(light.transform[3]), type);
        data[28 + lightCount * 3] = glm::vec4(
            light.color * std::max(light.intensity, 0.f) * std::exp2(light.exposure), 0);
        data[29 + lightCount * 3] = light.transform * glm::vec4(0, 0, -1, 0);
        ++lightCount;
      }
      data[2].w = float(lightCount == 0 && !scene.lights.empty() ? -1 : lightCount);
      HgiResourceBindingsDesc resources;
      for (int slot = 0; slot < kSlots; ++slot) {
        const auto& t = material.textures[slot];
        data[3 + slot] = t.scale;
        data[9 + slot] = t.bias;
        data[15 + slot] = glm::vec4(float(t.channel), t.connected ? 1.f : 0.f, 0, 0);
        const auto texture = _Texture(t, slot);
        HgiTextureBindDesc bind;
        bind.bindingIndex = slot;
        bind.stageUsage = HgiShaderStageFragment;
        bind.resourceType = HgiBindResourceTypeCombinedSamplerImage;
        bind.textures = {texture.texture};
        bind.samplers = {texture.sampler};
        resources.textures.push_back(bind);
      }
      MeshResources gpu;
      gpu.count = uint32_t(vertices.size());
      HgiBufferDesc vb;
      vb.usage = HgiBufferUsageVertex;
      vb.vertexStride = sizeof(Vertex);
      vb.byteSize = vertices.size() * sizeof(Vertex);
      vb.initialData = vertices.data();
      gpu.vertices = _hgi->CreateBuffer(vb);
      HgiBufferDesc ub;
      ub.usage = HgiBufferUsageUniform;
      ub.byteSize = sizeof(data);
      ub.initialData = data.data();
      gpu.parameters = _hgi->CreateBuffer(ub);
      HgiBufferBindDesc bind;
      bind.bindingIndex = 6;
      bind.resourceType = HgiBindResourceTypeUniformBuffer;
      bind.stageUsage = HgiShaderStageFragment;
      bind.buffers = {gpu.parameters};
      bind.offsets = {0};
      bind.sizes = {sizeof(data)};
      resources.buffers = {bind};
      gpu.bindings = _hgi->CreateResourceBindings(resources);
      _meshes[path].push_back(gpu);
    }
  }
  _version = scene.sceneVersion;
  return true;
}
void HdWolfiSurfaceRenderer::Draw(HgiGraphicsCmds* cmds, const SdfPath& path,
                                  const glm::mat4& vp, const glm::vec3& camera,
                                  bool selected, int id) {
  const auto it = _meshes.find(path);
  if (it == _meshes.end()) return;
  for (const auto& m : it->second) {
    Constants constants{vp, glm::vec4(camera, 1), selected ? 1.f : 0.f, id, glm::vec2(0)};
    const auto pipeline = id == -2 ? _pipeline : _idPipeline;
    cmds->BindPipeline(pipeline);
    cmds->BindResources(m.bindings);
    cmds->BindVertexBuffers({{m.vertices, 0, 0}});
    cmds->SetConstantValues(pipeline, HgiShaderStageVertex | HgiShaderStageFragment, 0,
                            sizeof(constants), &constants);
    cmds->Draw(m.count, 0, 1, 0);
  }
}
PXR_NAMESPACE_CLOSE_SCOPE
