#include "SurfaceRenderer.h"

#include <pxr/base/gf/half.h>
#include <pxr/base/tf/diagnostic.h>
#include <pxr/base/tf/pyLock.h>
#include <pxr/base/work/threadLimits.h>
#include <pxr/imaging/hgi/attachmentDesc.h>
#include <pxr/imaging/hgi/blitCmds.h>
#include <pxr/imaging/hgi/blitCmdsOps.h>
#include <pxr/imaging/hgi/shaderFunctionDesc.h>
#include <pxr/imaging/hio/image.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_inverse.hpp>
#include <set>

#include "TextureLoadQueue.h"

PXR_NAMESPACE_OPEN_SCOPE
namespace {
constexpr int kSlots = 6, kMaxLights = 8, kDataSize = 58;
struct Vertex {
  glm::vec3 position, normal;
  glm::vec2 uv[kSlots];
};
struct Constants {
  glm::mat4 vp;
  glm::vec4 camera;
  float selected;
  int objectId;
  int instanceId;
  float padding;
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
  if (_lightingBuffer) _hgi->DestroyBuffer(&_lightingBuffer);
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
void HdWolfiSurfaceRenderer::_DestroyGroup(MeshResources& m) {
  if (m.bindings) _hgi->DestroyResourceBindings(&m.bindings);
  if (m.parameters) _hgi->DestroyBuffer(&m.parameters);
  if (m.vertices) _hgi->DestroyBuffer(&m.vertices);
}
void HdWolfiSurfaceRenderer::_ClearMeshes() {
  for (auto& [path, entry] : _meshes)
    for (auto& m : entry.groups) _DestroyGroup(m);
  _meshes.clear();
}
std::string HdWolfiSurfaceRenderer::_TextureKey(const HdWolfiTextureData& t, int slot) {
  std::string key = t.file + "|" + t.wrapS.GetString() + "|" + t.wrapT.GetString() + "|" +
                    std::to_string(t.srgb);
  if (t.file.empty()) {
    key += "|slot" + std::to_string(slot);
    if (t.connected)
      for (int c = 0; c < 4; ++c) key += "|" + std::to_string(t.fallback[c]);
  }
  return key;
}
HdWolfiSurfaceRenderer::DecodedTexture HdWolfiSurfaceRenderer::_DecodeTexture(
    const HdWolfiTextureData& t, int slot) {
  const auto start = std::chrono::steady_clock::now();
  DecodedTexture result;
  bool read = false;
  if (!t.file.empty()) {
    const auto image =
        HioImage::OpenForReading(t.file, 0, 0, HioImage::SourceColorSpace::Raw, true);
    if (image && image->GetWidth() > 0 && image->GetHeight() > 0) {
      result.width = image->GetWidth();
      result.height = image->GetHeight();
      const size_t count = size_t(result.width) * result.height;
      const auto format = image->GetFormat();
      const auto type = HioGetHioType(format);
      const int channels = HioGetComponentCount(format);
      HioImage::StorageSpec spec;
      spec.width = result.width;
      spec.height = result.height;
      spec.format = format;
      spec.flipped = true;
      if ((type == HioTypeUnsignedByte || type == HioTypeUnsignedByteSRGB) &&
          channels >= 1 && channels <= 4) {
        // Read RGBA directly. For RGB/gray, align native data to the end of
        // the RGBA allocation, then expand forward without a float round trip.
        result.bytes.resize(count * 4);
        auto* native = result.bytes.data() + count * (4 - channels);
        spec.data = native;
        const auto readStart = std::chrono::steady_clock::now();
        read = image->Read(spec);
        result.readMs = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - readStart)
                            .count();
        if (read && channels != 4)
          for (size_t i = 0; i < count; ++i) {
            const unsigned char r = native[i * channels];
            const unsigned char g = channels >= 3 ? native[i * channels + 1] : r;
            const unsigned char b = channels >= 3 ? native[i * channels + 2] : r;
            const unsigned char alpha = channels == 2 ? native[i * channels + 1] : 255;
            result.bytes[i * 4] = r;
            result.bytes[i * 4 + 1] = g;
            result.bytes[i * 4 + 2] = b;
            result.bytes[i * 4 + 3] = alpha;
          }
      } else {
        // Preserve HDR and the existing 16-bit conversion behavior.
        std::vector<unsigned char> raw(count * image->GetBytesPerPixel());
        spec.data = raw.data();
        const auto readStart = std::chrono::steady_clock::now();
        read = image->Read(spec);
        result.readMs = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - readStart)
                            .count();
        result.floatingPoint = type == HioTypeFloat || type == HioTypeHalfFloat;
        read = read && channels >= 1 && channels <= 4 &&
               (result.floatingPoint || type == HioTypeUnsignedShort);
        if (read) {
          const size_t stride = HioGetDataSizeOfType(type);
          auto component = [&](size_t index) {
            const auto* p = raw.data() + index * stride;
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
            GfHalf v;
            std::memcpy(&v, p, 2);
            return float(v);
          };
          if (result.floatingPoint)
            result.floats.resize(count * 4);
          else
            result.bytes.resize(count * 4);
          for (size_t i = 0; i < count; ++i)
            for (int c = 0; c < 4; ++c) {
              float value = c == 3 ? (channels == 2   ? component(i * channels + 1)
                                      : channels == 4 ? component(i * channels + 3)
                                                      : 1.f)
                                   : component(i * channels + (channels < 3 ? 0 : c));
              if (result.floatingPoint)
                result.floats[i * 4 + c] = t.srgb && c < 3 ? Linear(value) : value;
              else
                result.bytes[i * 4 + c] =
                    static_cast<unsigned char>(std::clamp(value, 0.f, 1.f) * 255.f + .5f);
            }
        }
      }
    }
  }
  if (!read) {
    if (!t.file.empty())
      TF_WARN("HdWolfi cannot read texture %s; using fallback", t.file.c_str());
    result.width = result.height = 1;
    result.floatingPoint = false;
    result.floats.clear();
    glm::vec4 fallback(1);
    if (slot == 3) fallback = glm::vec4(.5, .5, 1, 1);
    if (t.connected) fallback = t.fallback;
    result.bytes.resize(4);
    for (int c = 0; c < 4; ++c)
      result.bytes[c] =
          static_cast<unsigned char>(std::clamp(fallback[c], 0.f, 1.f) * 255.f + .5f);
  }
  result.convertMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
          .count() -
      result.readMs;
  return result;
}
HdWolfiSurfaceRenderer::TextureResources HdWolfiSurfaceRenderer::_UploadTexture(
    const HdWolfiTextureData& t, DecodedTexture& pixels) {
  const auto start = std::chrono::steady_clock::now();
  HgiTextureDesc desc;
  desc.debugName = "HdWolfi surface " + t.file;
  desc.dimensions = GfVec3i(pixels.width, pixels.height, 1);
  desc.format = pixels.floatingPoint ? HgiFormatFloat32Vec4
                : t.srgb             ? HgiFormatUNorm8Vec4srgb
                                     : HgiFormatUNorm8Vec4;
  desc.usage = HgiTextureUsageBitsShaderRead;
  desc.initialData = pixels.floatingPoint ? static_cast<void*>(pixels.floats.data())
                                          : static_cast<void*>(pixels.bytes.data());
  desc.pixelsByteSize =
      pixels.floatingPoint ? pixels.floats.size() * sizeof(float) : pixels.bytes.size();
  TextureResources result;
  result.texture = _hgi->CreateTexture(desc);
  HgiSamplerDesc sampler;
  sampler.addressModeU = Address(t.wrapS);
  sampler.addressModeV = Address(t.wrapT);
  sampler.magFilter = HgiSamplerFilterLinear;
  sampler.minFilter = HgiSamplerFilterLinear;
  result.sampler = _hgi->CreateSampler(sampler);
  // Keep the validated bounded staging behavior; Hgi operations stay on main.
  auto uploads = _hgi->CreateBlitCmds();
  uploads->InsertMemoryBarrier(HgiMemoryBarrierAll);
  _hgi->SubmitCmds(uploads.get(), HgiSubmitWaitTypeWaitUntilCompleted);
  _hgi->GarbageCollect();
  _textureReadMs += pixels.readMs;
  _textureConvertMs += pixels.convertMs;
  _textureUploadMs +=
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
          .count();
  ++_textureLoads;
  _textureBytes += desc.pixelsByteSize;
  return result;
}
HdWolfiSurfaceRenderer::TextureResources HdWolfiSurfaceRenderer::_Texture(
    const HdWolfiTextureData& t, int slot) {
  const auto key = _TextureKey(t, slot);
  if (auto it = _textures.find(key); it != _textures.end()) return it->second;
  const auto start = std::chrono::steady_clock::now();
  auto pixels = _DecodeTexture(t, slot);
  _textureDecodeWallMs +=
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
          .count();
  const auto result = _UploadTexture(t, pixels);
  _textures[key] = result;
  return result;
}
void HdWolfiSurfaceRenderer::_PrefetchTextures(const HdWolfiSceneSnapshot& scene) {
  std::set<SdfPath> used, meshSources;
  for (const auto& [path, mesh] : scene.meshes)
    if (mesh.geometry && !mesh.geometry->indices.empty()) {
      used.insert(mesh.materialPath);
      meshSources.insert(mesh.sourcePath.IsEmpty() ? path : mesh.sourcePath);
    }
  for (const auto& [path, subset] : scene.subsets)
    if (meshSources.contains(path.GetParentPath())) used.insert(subset.materialPath);
  struct Request {
    std::string key;
    HdWolfiTextureData texture;
    int slot;
    size_t workingBytes = 4096;
  };
  std::vector<Request> requests;
  std::set<std::string> pending;
  for (const auto& path : used) {
    const auto it = scene.materials.find(path);
    if (it == scene.materials.end() || !it->second.supported) continue;
    for (int slot = 0; slot < kSlots; ++slot) {
      const auto& t = it->second.textures[slot];
      if (t.file.empty()) continue;
      const auto key = _TextureKey(t, slot);
      if (!_textures.contains(key) && pending.insert(key).second)
        requests.push_back({key, t, slot});
    }
  }
  if (requests.empty()) return;
  const auto pipelineStart = std::chrono::steady_clock::now();
  // Header-only inspection estimates output plus native/decompress scratch.
  // Payload decoding stays on workers; a single oversized image may run alone.
  for (auto& request : requests) {
    const auto image = HioImage::OpenForReading(request.texture.file, 0, 0,
                                                HioImage::SourceColorSpace::Raw, true);
    if (image && image->GetWidth() > 0 && image->GetHeight() > 0) {
      const auto type = HioGetHioType(image->GetFormat());
      const size_t bytesPerPixel =
          (type == HioTypeFloat || type == HioTypeHalfFloat) ? 16 : 4;
      const size_t estimate = std::max<size_t>(
          bytesPerPixel * 3, size_t(image->GetBytesPerPixel()) * 2 + bytesPerPixel);
      request.workingBytes = size_t(image->GetWidth()) * image->GetHeight() * estimate;
    }
    _textureLargestWorkingBytes =
        std::max<uint64_t>(_textureLargestWorkingBytes, request.workingBytes);
  }
  const unsigned limit = WorkGetConcurrencyLimit();
  const size_t count =
      std::min<size_t>(requests.size(), std::min<unsigned>(8, limit > 1 ? limit - 1 : 1));
  _textureDecodeWorkers = std::max<uint64_t>(_textureDecodeWorkers, count);
  if (limit <= 1) {
    for (const auto& request : requests) {
      _texturePeakWorkingBytes =
          std::max<uint64_t>(_texturePeakWorkingBytes, request.workingBytes);
      _Texture(request.texture, request.slot);
    }
    _texturePipelineWallMs += std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - pipelineStart)
                                  .count();
    return;
  }
  const auto context = ArGetResolver().GetCurrentContext();
  constexpr size_t budget = 512ull * 1024 * 1024;
  HdWolfiDetail::TextureQueueStats stats;
  {
    TF_PY_ALLOW_THREADS_IN_SCOPE();
    stats = HdWolfiDetail::RunTextureLoadQueue(
        requests.size(), count, budget,
        [&](size_t i) { return requests[i].workingBytes; },
        [&](size_t i) {
          ArResolverContextBinder binder(context);
          return _DecodeTexture(requests[i].texture, requests[i].slot);
        },
        [&](size_t i, DecodedTexture&& pixels) {
          // Workers keep decoding while the main thread commits a completed image.
          _textures[requests[i].key] = _UploadTexture(requests[i].texture, pixels);
        });
  }
  _texturePeakWorkingBytes =
      std::max<uint64_t>(_texturePeakWorkingBytes, stats.peakWorkingBytes);
  _textureDecodeWallMs += stats.decodeSpanMs;
  _texturePipelineWallMs += std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - pipelineStart)
                                .count();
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
  HgiShaderFunctionAddConstantParam(&vs, "instanceId", "int");
  HgiShaderFunctionAddConstantParam(&vs, "padding", "float");
  HgiShaderFunctionAddBuffer(&vs, "data", "vec4", 6, HgiBindingTypeUniformArray,
                             kDataSize);
  Input(&vs, "position", "vec3", 0);
  Input(&vs, "normal", "vec3", 1);
  HgiShaderFunctionAddStageOutput(&vs, "worldPosition", "vec3", 0);
  HgiShaderFunctionAddStageOutput(&vs, "worldNormal", "vec3", 1);
  HgiShaderFunctionAddStageOutput(&vs, "gl_Position", "vec4", "position");
  std::string vertex =
      "void "
      "main(){worldPosition=(mat4(data[51],data[52],data[53],data[54])*vec4(position,1))."
      "xyz;gl_Position=vp*vec4(worldPosition,1);worldNormal=mat3(data[55].xyz,data[56]."
      "xyz,data[57].xyz)*normal;";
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
  HgiShaderFunctionAddConstantParam(&fs, "instanceId", "int");
  HgiShaderFunctionAddConstantParam(&fs, "padding", "float");
  Input(&fs, "worldPosition", "vec3", 0);
  Input(&fs, "worldNormal", "vec3", 1);
  HgiShaderFunctionAddStageOutput(&fs, "hd_FragColor", "vec4", 0);
  HgiShaderFunctionAddBuffer(&fs, "data", "vec4", 6, HgiBindingTypeUniformArray,
                             kDataSize);
  HgiShaderFunctionAddBuffer(&fs, "frameLighting", "vec4", 7, HgiBindingTypeUniformArray,
                             25);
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
  int lightCount=int(frameLighting[24].x);
  if(lightCount==0)result=base*(data[2].z>0.5?0.15+0.85*max(dot(N,V),0.0):1.0);
  for(int i=0;i<8;++i){
    if(i>=lightCount)break;
    vec4 p=frameLighting[i*3], c=frameLighting[1+i*3], direction=frameLighting[2+i*3];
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
  HgiShaderFunctionAddStageOutput(&idDesc, "outInstanceId", "int", uint32_t(1));
  auto idCode = fragment;
  const auto output = idCode.find("hd_FragColor=vec4(result,alpha);");
  idCode.replace(output, std::string("hd_FragColor=vec4(result,alpha);").size(),
                 "outId=objectId;outInstanceId=instanceId;");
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
  pipeline.depthState.depthWriteEnabled = false;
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
  pipeline.colorAttachmentDescs.push_back(pipeline.colorAttachmentDescs[0]);
  pipeline.depthState.depthWriteEnabled = true;
  _idPipeline = _hgi->CreateGraphicsPipeline(pipeline);
  return bool(_pipeline) && bool(_idPipeline);
}
bool HdWolfiSurfaceRenderer::Sync(const HdWolfiSceneSnapshot& scene) {
  if (!_CreatePipeline()) return false;
  if (_meshVersion == scene.meshVersion && _materialVersion == scene.materialVersion &&
      _subsetVersion == scene.subsetVersion && _lightingVersion == scene.lightingVersion)
    return true;
  if (_meshVersion != scene.meshVersion || _materialVersion != scene.materialVersion ||
      _subsetVersion != scene.subsetVersion)
    _PrefetchTextures(scene);
  HgiBlitCmdsUniquePtr updates;
  auto upload = [&](HgiBufferHandle buffer, const auto& data) {
    if (!updates) updates = _hgi->CreateBlitCmds();
    HgiBufferCpuToGpuOp op;
    op.gpuDestinationBuffer = buffer;
    op.cpuSourceBuffer = data.data();
    op.byteSize = sizeof(data);
    updates->CopyBufferCpuToGpu(op);
  };
  if (_lightingVersion != scene.lightingVersion || !_lightingBuffer) {
    _lightingData = {};
    int count = 0;
    for (const auto& [path, light] : scene.lights) {
      if (!light.visible) continue;
      if (count == kMaxLights) {
        TF_WARN("HdWolfi supports at most eight active lights");
        break;
      }
      const float type = light.type == TfToken("domeLight")      ? 2.f
                         : light.type == TfToken("distantLight") ? 0.f
                                                                 : 1.f;
      _lightingData[count * 3] = glm::vec4(glm::vec3(light.transform[3]), type);
      _lightingData[count * 3 + 1] = glm::vec4(
          light.color * std::max(light.intensity, 0.f) * std::exp2(light.exposure), 0);
      _lightingData[count * 3 + 2] = light.transform * glm::vec4(0, 0, -1, 0);
      ++count;
    }
    _lightingData[24].x = float(count == 0 && !scene.lights.empty() ? -1 : count);
    if (!_lightingBuffer) {
      HgiBufferDesc desc;
      desc.usage = HgiBufferUsageUniform;
      desc.byteSize = sizeof(_lightingData);
      desc.initialData = _lightingData.data();
      _lightingBuffer = _hgi->CreateBuffer(desc);
    } else
      upload(_lightingBuffer, _lightingData);
    ++_lightingUploads;
  }
  // Lighting is shared by every surface. A moving host headlight updates one
  // small buffer and must not revisit thousands of mesh/material records.
  if (_meshVersion == scene.meshVersion && _materialVersion == scene.materialVersion &&
      _subsetVersion == scene.subsetVersion) {
    if (updates) _hgi->SubmitCmds(updates.get(), HgiSubmitWaitTypeNoWait);
    _lightingVersion = scene.lightingVersion;
    return true;
  }
  for (auto it = _meshes.begin(); it != _meshes.end();) {
    if (!scene.meshes.contains(it->first)) {
      for (auto& group : it->second.groups) _DestroyGroup(group);
      it = _meshes.erase(it);
    } else
      ++it;
  }
  for (const auto& [path, mesh] : scene.meshes) {
    auto& entry = _meshes[path];
    std::map<SdfPath, uint64_t> dependencies = entry.subsets;
    const SdfPath source = mesh.sourcePath.IsEmpty() ? path : mesh.sourcePath;
    if (_subsetVersion != scene.subsetVersion || entry.geometry != mesh.geometry) {
      dependencies.clear();
      for (const auto& [subsetPath, subset] : scene.subsets)
        if (subsetPath.GetParentPath() == source && subset.faces &&
            !subset.materialPath.IsEmpty())
          dependencies[subsetPath] = subset.revision;
    }
    bool rebuild = entry.geometry != mesh.geometry || dependencies != entry.subsets;
    if (entry.binding != mesh.materialPath) {
      if (!rebuild && dependencies.empty() && entry.groups.size() == 1) {
        entry.groups[0].materialPath = mesh.materialPath;
        entry.groups[0].materialRevision = ~uint64_t(0);
      } else
        rebuild = true;
    }
    if (rebuild) {
      for (auto& group : entry.groups) _DestroyGroup(group);
      entry.groups.clear();
      entry.geometry = mesh.geometry;
      entry.subsets = dependencies;
      if (mesh.geometry) {
        const auto& geometry = *mesh.geometry;
        std::map<int, SdfPath> faceMaterials;
        for (const auto& [subsetPath, revision] : dependencies) {
          const auto& subset = scene.subsets.at(subsetPath);
          for (int face : *subset.faces) faceMaterials[face] = subset.materialPath;
        }
        std::map<SdfPath, std::vector<uint32_t>> groups;
        for (size_t i = 0; i < geometry.indices.size(); ++i) {
          const int face =
              i / 3 < geometry.triangleFaces.size() ? geometry.triangleFaces[i / 3] : -1;
          const auto it = faceMaterials.find(face);
          groups[it == faceMaterials.end() ? mesh.materialPath : it->second].push_back(
              uint32_t(i));
        }
        entry.groups.reserve(groups.size());
        for (auto& [material, corners] : groups) {
          MeshResources group;
          group.materialPath = material;
          group.corners = std::move(corners);
          entry.groups.push_back(std::move(group));
        }
      }
    }
    entry.binding = mesh.materialPath;
    for (auto& group : entry.groups) {
      HdWolfiMaterialData material;
      if (const auto it = scene.materials.find(group.materialPath);
          it != scene.materials.end())
        material = it->second;
      if (!material.supported) material.diffuse = mesh.displayColor;
      std::array<TfToken, kSlots> uvNames;
      for (int slot = 0; slot < kSlots; ++slot)
        uvNames[slot] = material.textures[slot].uvName;
      if (!group.vertices || group.uvNames != uvNames) {
        if (group.vertices) _hgi->DestroyBuffer(&group.vertices);
        const auto& geometry = *mesh.geometry;
        std::array<const std::vector<glm::vec2>*, kSlots> uvs{};
        for (int slot = 0; slot < kSlots; ++slot)
          if (auto it = geometry.cornerUvs.find(uvNames[slot]);
              it != geometry.cornerUvs.end())
            uvs[slot] = &it->second;
        std::vector<Vertex> vertices;
        vertices.reserve(group.corners.size());
        for (size_t i : group.corners) {
          Vertex v{};
          v.position = geometry.points[geometry.indices[i]];
          v.normal = i < geometry.cornerNormals.size() ? geometry.cornerNormals[i]
                     : geometry.indices[i] < geometry.normals.size()
                         ? geometry.normals[geometry.indices[i]]
                         : glm::vec3(0, 0, 1);
          for (int slot = 0; slot < kSlots; ++slot)
            if (uvs[slot] && i < uvs[slot]->size()) v.uv[slot] = (*uvs[slot])[i];
          vertices.push_back(v);
        }
        HgiBufferDesc desc;
        desc.usage = HgiBufferUsageVertex;
        desc.vertexStride = sizeof(Vertex);
        desc.byteSize = vertices.size() * sizeof(Vertex);
        desc.initialData = vertices.data();
        group.vertices = _hgi->CreateBuffer(desc);
        group.count = uint32_t(vertices.size());
        group.uvNames = uvNames;
        ++_vertexUploads;
      }
      const bool materialChanged = group.materialRevision != material.revision;
      if (group.meshRevision != mesh.revision || materialChanged || !group.parameters) {
        auto& data = group.data;
        data = {};
        data[0] = glm::vec4(material.diffuse, material.opacity);
        data[1] = glm::vec4(material.emissive, material.roughness);
        data[2] = glm::vec4(material.metallic, material.opacityThreshold,
                            material.supported ? 1.f : 0.f, 0.f);
        for (int slot = 0; slot < kSlots; ++slot) {
          const auto& t = material.textures[slot];
          data[3 + slot] = t.scale;
          data[9 + slot] = t.bias;
          data[15 + slot] = glm::vec4(float(t.channel), t.connected ? 1.f : 0.f, 0, 0);
        }
        for (int i = 0; i < 4; ++i) data[51 + i] = mesh.transform[i];
        const auto normal = glm::inverseTranspose(glm::mat3(mesh.transform));
        for (int i = 0; i < 3; ++i) data[55 + i] = glm::vec4(normal[i], 0);
        if (!group.parameters) {
          HgiBufferDesc desc;
          desc.usage = HgiBufferUsageUniform;
          desc.byteSize = sizeof(data);
          desc.initialData = data.data();
          group.parameters = _hgi->CreateBuffer(desc);
        } else
          upload(group.parameters, data);
        ++_parameterUploads;
        group.meshRevision = mesh.revision;
      }
      if (materialChanged || !group.bindings) {
        if (group.bindings) _hgi->DestroyResourceBindings(&group.bindings);
        HgiResourceBindingsDesc resources;
        for (int slot = 0; slot < kSlots; ++slot) {
          const auto texture = _Texture(material.textures[slot], slot);
          HgiTextureBindDesc bind;
          bind.bindingIndex = slot;
          bind.stageUsage = HgiShaderStageFragment;
          bind.resourceType = HgiBindResourceTypeCombinedSamplerImage;
          bind.textures = {texture.texture};
          bind.samplers = {texture.sampler};
          resources.textures.push_back(bind);
        }
        HgiBufferBindDesc parameters;
        parameters.bindingIndex = 6;
        parameters.resourceType = HgiBindResourceTypeUniformBuffer;
        parameters.stageUsage = HgiShaderStageVertex | HgiShaderStageFragment;
        parameters.buffers = {group.parameters};
        parameters.offsets = {0};
        parameters.sizes = {sizeof(group.data)};
        HgiBufferBindDesc lighting = parameters;
        lighting.bindingIndex = 7;
        lighting.stageUsage = HgiShaderStageFragment;
        lighting.buffers = {_lightingBuffer};
        lighting.sizes = {sizeof(_lightingData)};
        resources.buffers = {parameters, lighting};
        group.bindings = _hgi->CreateResourceBindings(resources);
        group.materialRevision = material.revision;
        ++_bindingUpdates;
      }
    }
  }
  if (updates) _hgi->SubmitCmds(updates.get(), HgiSubmitWaitTypeNoWait);
  _meshVersion = scene.meshVersion;
  _materialVersion = scene.materialVersion;
  _subsetVersion = scene.subsetVersion;
  _lightingVersion = scene.lightingVersion;
  return true;
}
void HdWolfiSurfaceRenderer::BeginPass(HgiGraphicsCmds* cmds, bool ids) {
  cmds->BindPipeline(ids ? _idPipeline : _pipeline);
}
void HdWolfiSurfaceRenderer::Draw(HgiGraphicsCmds* cmds, const SdfPath& path,
                                  const glm::mat4& vp, const glm::vec3& camera,
                                  bool selected, int id, int instanceId) {
  const auto it = _meshes.find(path);
  if (it == _meshes.end()) return;
  for (const auto& group : it->second.groups) {
    Constants constants{vp, glm::vec4(camera, 1), selected ? 1.f : 0.f,
                        id, instanceId,           0.f};
    const auto pipeline = id == -2 ? _pipeline : _idPipeline;
    cmds->BindResources(group.bindings);
    cmds->BindVertexBuffers({{group.vertices, 0, 0}});
    cmds->SetConstantValues(pipeline, HgiShaderStageVertex | HgiShaderStageFragment, 0,
                            sizeof(constants), &constants);
    cmds->Draw(group.count, 0, 1, 0);
  }
}
void HdWolfiSurfaceRenderer::GetStats(VtDictionary* stats) const {
  (*stats)["wolfiTexturePipelineWallMs"] = VtValue(_texturePipelineWallMs);
  (*stats)["wolfiTextureDecodeWorkers"] = VtValue(int64_t(_textureDecodeWorkers));
  (*stats)["wolfiTexturePeakWorkingBytes"] = VtValue(int64_t(_texturePeakWorkingBytes));
  (*stats)["wolfiTextureLargestWorkingBytes"] =
      VtValue(int64_t(_textureLargestWorkingBytes));
  (*stats)["wolfiTextureWorkingBudgetBytes"] = VtValue(int64_t(512ull * 1024 * 1024));
  (*stats)["wolfiTextureDecodeWallMs"] = VtValue(_textureDecodeWallMs);
  (*stats)["wolfiTextureLoads"] = VtValue(int64_t(_textureLoads));
  (*stats)["wolfiTextureBytes"] = VtValue(int64_t(_textureBytes));
  (*stats)["wolfiTextureReadMs"] = VtValue(_textureReadMs);
  (*stats)["wolfiTextureConvertMs"] = VtValue(_textureConvertMs);
  (*stats)["wolfiTextureUploadMs"] = VtValue(_textureUploadMs);
  (*stats)["wolfiSurfaceVertexUploads"] = VtValue(int64_t(_vertexUploads));
  (*stats)["wolfiSurfaceParameterUploads"] = VtValue(int64_t(_parameterUploads));
  (*stats)["wolfiLightingUploads"] = VtValue(int64_t(_lightingUploads));
  (*stats)["wolfiBindingUpdates"] = VtValue(int64_t(_bindingUpdates));
  (*stats)["wolfiSurfaceMeshes"] = VtValue(int(_meshes.size()));
}
PXR_NAMESPACE_CLOSE_SCOPE
