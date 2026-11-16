#include "EngineAdapter.h"

#include <pxr/base/arch/symbols.h>
#include <pxr/base/gf/half.h>
#include <pxr/base/tf/diagnostic.h>
#include <pxr/base/tf/pyLock.h>
#include <pxr/base/work/threadLimits.h>
#include <pxr/imaging/hgiVulkan/commandBuffer.h>
#include <pxr/imaging/hgiVulkan/conversions.h>
#include <pxr/imaging/hgiVulkan/hgi.h>
#include <pxr/imaging/hgiVulkan/instance.h>
#include <pxr/imaging/hgiVulkan/texture.h>
#include <pxr/imaging/hio/image.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>

PXR_NAMESPACE_OPEN_SCOPE
namespace {
float Linear(float x) {
  return x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f);
}
whzengine::DecodedImage DecodeTexture(const whzengine::TextureBinding& t, int slot) {
  const auto start = std::chrono::steady_clock::now();
  whzengine::DecodedImage result;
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
      spec.flipped = false;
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

std::string ShaderDirectory() {
  std::string library;
  if (!ArchGetAddressInfo(reinterpret_cast<void*>(&ShaderDirectory), &library, nullptr,
                          nullptr, nullptr))
    throw std::runtime_error("Cannot locate WOLFI engine shader resources");
  return (std::filesystem::path(library).parent_path() / "resources" / "engine-shaders")
      .string();
}
}  // namespace
HdWolfiEngineAdapter::HdWolfiEngineAdapter(Hgi* hgi)
    : _hgi(dynamic_cast<HgiVulkan*>(hgi)) {
  if (!_hgi)
    throw std::runtime_error("WOLFI requires Vulkan Hgi for the shared engine renderer");
  auto device = _hgi->GetPrimaryDevice();
  whzcore::VulkanDeviceBinding binding;
  binding.instance = _hgi->GetVulkanInstance()->GetVulkanInstance();
  binding.physicalDevice = device->GetVulkanPhysicalDevice();
  binding.device = device->GetVulkanDevice();
  binding.graphicsQueue = device->GetCommandQueue()->GetVulkanGraphicsQueue();
  binding.graphicsQueueFamily = device->GetGfxQueueFamilyIndex();
  _context = std::make_shared<whzcore::Context>(binding);
  whzengine::RendererCreateInfo info;
  info.context = _context;
  info.shaderDirectory = ShaderDirectory();
  info.submitImmediate = [this](const auto& record) { SubmitImmediate(record); };
  _engine = std::make_unique<whzengine::Renderer>(std::move(info));
}
HdWolfiEngineAdapter::~HdWolfiEngineAdapter() {
  auto queue = _hgi->GetPrimaryDevice()->GetCommandQueue();
  queue->Flush(HgiSubmitWaitTypeWaitUntilCompleted);
  queue->ResetConsumedCommandBuffers(HgiSubmitWaitTypeWaitUntilCompleted);
  _engine.reset();
}
void HdWolfiEngineAdapter::SubmitImmediate(
    const std::function<void(VkCommandBuffer)>& record) {
  auto queue = _hgi->GetPrimaryDevice()->GetCommandQueue();
  auto cb = queue->AcquireCommandBuffer();
  record(cb->GetVulkanCommandBuffer());
  queue->SubmitToQueue(cb);
  queue->Flush(HgiSubmitWaitTypeWaitUntilCompleted);
  queue->ResetConsumedCommandBuffers(HgiSubmitWaitTypeWaitUntilCompleted);
}
void HdWolfiEngineAdapter::Sync(const HdWolfiSceneSnapshot& snapshot) {
  if (_meshVersion != snapshot.meshVersion) {
    _scene.meshes.clear();
    for (const auto& [path, m] : snapshot.meshes) {
      whzengine::RenderMesh out;
      if (m.geometry) {
        auto& cached = _geometry[m.geometry];
        auto g = cached.lock();
        if (!g) {
          auto converted = std::make_shared<whzengine::RenderGeometry>();
          converted->owner = m.geometry;
          converted->points = m.geometry->points;
          converted->normals = m.geometry->normals;
          converted->indices = m.geometry->indices;
          converted->cornerNormals = m.geometry->cornerNormals;
          converted->triangleFaces = m.geometry->triangleFaces;
          for (const auto& [name, uvs] : m.geometry->cornerUvs)
            converted->cornerUvs[name.GetString()] = uvs;
          cached = g = converted;
        }
        out.geometry = g;
      }
      out.revision = m.revision;
      out.material = m.materialPath.GetString();
      out.source = m.sourcePath.GetString();
      out.transform = m.transform;
      out.displayColor = m.displayColor;
      out.visible = m.visible;
      out.selected = m.selected;
      out.primId = m.primId;
      out.instanceId = m.instanceId;
      _scene.meshes[path.GetString()] = std::move(out);
    }
    _scene.meshVersion = _meshVersion = snapshot.meshVersion;
    for (auto it = _geometry.begin(); it != _geometry.end();)
      if (it->second.expired())
        it = _geometry.erase(it);
      else
        ++it;
  }
  if (_sceneVersion != snapshot.sceneVersion) {
    _scene.curves.clear();
    for (const auto& [path, c] : snapshot.curves)
      if (c.geometry) {
        whzengine::RenderCurve out;
        out.owner = c.geometry;
        out.points = c.geometry->points;
        out.colors = c.geometry->colors;
        out.counts = c.geometry->curveVertexCounts;
        out.transform = c.transform;
        out.visible = c.visible;
        _scene.curves[path.GetString()] = std::move(out);
      }
    _scene.sceneVersion = _sceneVersion = snapshot.sceneVersion;
  }
  if (_materialVersion != snapshot.materialVersion) {
    _scene.materials.clear();
    for (const auto& [path, m] : snapshot.materials) {
      whzengine::SurfaceMaterial out;
      out.revision = m.revision;
      out.diffuse = m.diffuse;
      out.emissive = m.emissive;
      out.roughness = m.roughness;
      out.metallic = m.metallic;
      out.opacity = m.opacity;
      out.opacityThreshold = m.opacityThreshold;
      out.supported = m.supported;
      for (int i = 0; i < 6; ++i) {
        auto& t = out.textures[i];
        const auto& s = m.textures[i];
        t.file = s.file;
        t.uvName = s.uvName.GetString();
        t.wrapS = s.wrapS.GetString();
        t.wrapT = s.wrapT.GetString();
        t.scale = s.scale;
        t.bias = s.bias;
        t.fallback = s.fallback;
        t.connected = s.connected;
        t.srgb = s.srgb;
        t.channel = s.channel;
      }
      _scene.materials[path.GetString()] = std::move(out);
    }
    _scene.materialVersion = _materialVersion = snapshot.materialVersion;
  }
  if (_subsetVersion != snapshot.subsetVersion) {
    _scene.subsets.clear();
    for (const auto& [path, s] : snapshot.subsets)
      _scene.subsets[path.GetString()] = {s.materialPath.GetString(), s.faces,
                                          s.revision};
    _scene.subsetVersion = _subsetVersion = snapshot.subsetVersion;
  }
  if (_lightVersion != snapshot.lightingVersion) {
    _scene.lights.clear();
    for (const auto& [path, l] : snapshot.lights) {
      whzengine::RenderLight out;
      out.type = l.type == TfToken("domeLight")      ? whzengine::RenderLight::Dome
                 : l.type == TfToken("distantLight") ? whzengine::RenderLight::Directional
                                                     : whzengine::RenderLight::Point;
      out.transform = l.transform;
      out.color = l.color;
      out.intensity = l.intensity;
      out.exposure = l.exposure;
      out.visible = l.visible;
      _scene.lights[path.GetString()] = out;
    }
    _scene.lightingVersion = _lightVersion = snapshot.lightingVersion;
  }
  auto context = ArGetResolver().GetCurrentContext();
  whzengine::ImageProvider images;
  images.concurrency = WorkGetConcurrencyLimit();
  images.decode = [context](const auto& texture, int slot) {
    ArResolverContextBinder binder(context);
    return DecodeTexture(texture, slot);
  };
  images.estimate = [](const auto& t) {
    auto image =
        HioImage::OpenForReading(t.file, 0, 0, HioImage::SourceColorSpace::Raw, true);
    if (!image || image->GetWidth() <= 0 || image->GetHeight() <= 0) return size_t(4096);
    auto type = HioGetHioType(image->GetFormat());
    size_t bpp = type == HioTypeFloat || type == HioTypeHalfFloat ? 16 : 4;
    return size_t(image->GetWidth()) * image->GetHeight() *
           std::max<size_t>(bpp * 3, size_t(image->GetBytesPerPixel()) * 2 + bpp);
  };
  TF_PY_ALLOW_THREADS_IN_SCOPE();
  _engine->Sync(_scene, images);
}
void HdWolfiEngineAdapter::Render(whzengine::FrameRequest request,
                                  const std::array<HgiTextureHandle, 4>& outputs) {
  auto queue = _hgi->GetPrimaryDevice()->GetCommandQueue();
  uint32_t slot = _nextSlot++ % 2;
  if (_complete[slot] && !*_complete[slot]) {
    queue->Flush(HgiSubmitWaitTypeWaitUntilCompleted);
    queue->ResetConsumedCommandBuffers(HgiSubmitWaitTypeWaitUntilCompleted);
  }
  auto cb = queue->AcquireCommandBuffer();
  bool submitted = false;
  try {
    std::array<HgiVulkanTexture*, 4> textures;
    for (int i = 0; i < 4; ++i) {
      textures[i] = static_cast<HgiVulkanTexture*>(outputs[i].Get());
      auto& t = *textures[i];
      auto layout = i == 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                           : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      t.LayoutBarrier(cb, t.GetImageLayout(), layout,
                      t.GetImageLayout() == VK_IMAGE_LAYOUT_UNDEFINED
                          ? 0
                          : VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT,
                      VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
      request.outputs[i] = {
          t.GetImage(),
          t.GetImageView(),
          HgiVulkanConversions::GetFormat(t.GetDescriptor().format, i == 1),
          {uint32_t(t.GetDescriptor().dimensions[0]),
           uint32_t(t.GetDescriptor().dimensions[1])},
          layout};
    }
    auto result = _engine->Record(cb->GetVulkanCommandBuffer(), request, slot);
    for (int i = 0; i < 4; ++i) {
      auto& t = *textures[i];
      auto layout = i == 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                           : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      t.LayoutBarrier(cb, result.layouts[i], layout, VK_ACCESS_MEMORY_WRITE_BIT,
                      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
                      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    }
    auto complete = std::make_shared<bool>(false);
    _complete[slot] = complete;
    cb->AddCompletedHandler([lifetime = result.lifetime, complete] { *complete = true; });
    queue->SubmitToQueue(cb);
    submitted = true;
    queue->Flush(HgiSubmitWaitTypeNoWait);
  } catch (...) {
    // Return the acquired buffer even when validation or resource setup fails.
    if (!submitted) queue->SubmitToQueue(cb);
    queue->Flush(HgiSubmitWaitTypeWaitUntilCompleted);
    queue->ResetConsumedCommandBuffers(HgiSubmitWaitTypeWaitUntilCompleted);
    throw;
  }
}
std::vector<whzengine::PickHit> HdWolfiEngineAdapter::Pick(
    const glm::vec3& o, const glm::vec3& d, const std::set<std::string>& visible,
    const glm::mat4* region) const {
  return _engine->Pick(o, d, visible, region);
}
void HdWolfiEngineAdapter::GetStats(VtDictionary* output) const {
  static const std::map<std::string, std::string> names = {
      {"surfaceVertexUploads", "wolfiSurfaceVertexUploads"},
      {"surfaceParameterUploads", "wolfiSurfaceParameterUploads"},
      {"lightingUploads", "wolfiLightingUploads"},
      {"bindingUpdates", "wolfiBindingUpdates"},
      {"surfaceMeshes", "wolfiSurfaceMeshes"}};
  for (const auto& [key, value] : _engine->GetStats()) {
    auto it = names.find(key);
    std::string name =
        it != names.end()
            ? it->second
            : "wolfi" + std::string(1, char(std::toupper(key[0]))) + key.substr(1);
    (*output)[name] = key == "surfaceMeshes" ? VtValue(int(value))
                      : key.ends_with("Ms")  ? VtValue(value)
                                             : VtValue(int64_t(value));
  }
}
PXR_NAMESPACE_CLOSE_SCOPE
