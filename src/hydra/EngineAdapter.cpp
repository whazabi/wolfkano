#include "EngineAdapter.h"

#include <pxr/base/arch/symbols.h>
#include <pxr/base/gf/half.h>
#include <pxr/base/tf/diagnostic.h>
#include <pxr/base/tf/envSetting.h>
#include <pxr/base/tf/pyLock.h>
#include <pxr/base/work/threadLimits.h>
#include <pxr/imaging/hio/image.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>

#include "RenderBuffer.h"
#include "SharedImage.h"
#include "core/Texture.h"

PXR_NAMESPACE_OPEN_SCOPE
TF_DEFINE_ENV_SETTING(HD_WOLFI_GEOMETRY_WORKERS, 0,
                      "Geometry sync concurrency including the renderer thread (0 = automatic)");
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
HdWolfiEngineAdapter::HdWolfiEngineAdapter() {
  std::vector<std::string> extensions;
#if defined(__linux__)
  extensions = {VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
                VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME};
#endif
  _context = std::make_shared<whzcore::Context>(
      nullptr, std::vector<std::string>{}, std::vector<std::string>{}, extensions,
      VK_QUEUE_GRAPHICS_BIT, "WOLFI", nullptr, HdWolfiSharedImage::MatchesCurrentGL);
  _commands = std::make_unique<whzcore::CommandQueueManager>(
      *_context, _context->device(), FrameSlotCount, FrameSlotCount,
      _context->graphicsQueueFamily(), _context->graphicsQueue());
  whzengine::RendererCreateInfo info;
  info.context = _context;
  const size_t hostLimit = std::max<size_t>(1, WorkGetConcurrencyLimit());
  const int requested = TfGetEnvSetting(HD_WOLFI_GEOMETRY_WORKERS);
  info.geometryWorkers = std::min<size_t>(hostLimit, requested > 0 ? requested : 8);
  info.shaderDirectory = ShaderDirectory();
  info.submitImmediate = [this](const auto& record) { SubmitImmediate(record); };
  info.submitBufferCopies = [this](const auto& record) { SubmitImmediate(record, true); };
  _engine = std::make_unique<whzengine::Renderer>(std::move(info));
}
HdWolfiEngineAdapter::~HdWolfiEngineAdapter() {
  _context->vk().vkQueueWaitIdle(_context->graphicsQueue());
}
void HdWolfiEngineAdapter::SubmitImmediate(
    const std::function<void(VkCommandBuffer)>& record, bool bufferCopy) {
  using Clock = std::chrono::steady_clock;
  using Milliseconds = std::chrono::duration<double, std::milli>;
  if (bufferCopy && _commands->hasPendingCommands()) {
    const auto start = Clock::now();
    _commands->waitForCompletion();
    _bufferSlotWaitMs += Milliseconds(Clock::now() - start).count();
  }
  auto cmd = _commands->startRecordCommands();
  record(cmd);
  _commands->endRecordCommands(cmd);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &cmd;
  _commands->submit(&submit);
  const auto start = Clock::now();
  _commands->waitForCompletion();
  if (bufferCopy) _bufferFenceWaitMs += Milliseconds(Clock::now() - start).count();
}
namespace {
void Transition(const whzcore::Context& context, VkCommandBuffer cmd,
                whzcore::Texture& texture, VkImageLayout from, VkImageLayout to) {
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcAccessMask = from == VK_IMAGE_LAYOUT_UNDEFINED
                              ? 0
                              : VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
  barrier.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
  barrier.oldLayout = from;
  barrier.newLayout = to;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = texture.vkImage();
  barrier.subresourceRange = {
      VkImageAspectFlags(texture.isDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT
                                            : VK_IMAGE_ASPECT_COLOR_BIT),
      0, 1, 0, 1};
  context.vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                    VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                                    nullptr, 1, &barrier);
}
}  // namespace
bool HdWolfiEngineAdapter::PresentShared(std::span<const PresentationImage> images,
                                         const std::function<void()>& composite) {
  if (images.empty()) {
    composite();
    return true;
  }
  if (!_presentationCommands) {
    const auto count = static_cast<uint32_t>(_presentationImages.size());
    _presentationCommands = std::make_unique<whzcore::CommandQueueManager>(
        *_context, _context->device(), count, count, _context->graphicsQueueFamily(),
        _context->graphicsQueue());
  }

  auto submit = [&](std::span<const PresentationImage> images, bool release) {
    if (_presentationCommands->hasPendingCommands()) ++_presentationWaits;
    auto cmd = _presentationCommands->startRecordCommands();
    auto& lifetimes = _presentationImages[_presentationSlot];
    lifetimes.assign(images.begin(), images.end());
    std::array<VkSemaphore, 2> semaphores{};
    std::array<VkImageMemoryBarrier, 2> barriers{};
    std::array<VkPipelineStageFlags, 2> stages{VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                               VK_PIPELINE_STAGE_ALL_COMMANDS_BIT};
    const auto family = _context->graphicsQueueFamily();
    for (size_t i = 0; i < images.size(); ++i) {
      const auto& shared = *images[i].shared;
      auto& image = shared.Image();
      auto& source = *images[i].source;
      if (release && &image != &source) {
        Transition(*_context, cmd, source, source.vkLayout(),
                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        Transition(*_context, cmd, image, image.vkLayout(),
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        const VkImageSubresourceLayers layers{
            VkImageAspectFlags(image.isDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT
                                              : VK_IMAGE_ASPECT_COLOR_BIT),
            0, 0, 1};
        const VkImageCopy copy{layers, {}, layers, {}, image.vkExtents()};
        _context->vk().vkCmdCopyImage(
            cmd, source.vkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.vkImage(),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        Transition(*_context, cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   source.vkLayout());
        image.setImageLayout(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      }
      auto& barrier = barriers[i];
      barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
      barrier.srcAccessMask =
          release ? VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT : 0;
      barrier.dstAccessMask =
          release ? 0 : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
      barrier.oldLayout = release ? image.vkLayout() : VK_IMAGE_LAYOUT_GENERAL;
      barrier.newLayout = release ? VK_IMAGE_LAYOUT_GENERAL : image.vkLayout();
      barrier.srcQueueFamilyIndex = release ? family : VK_QUEUE_FAMILY_EXTERNAL;
      barrier.dstQueueFamilyIndex = release ? VK_QUEUE_FAMILY_EXTERNAL : family;
      barrier.image = image.vkImage();
      barrier.subresourceRange = {
          VkImageAspectFlags(image.isDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT
                                            : VK_IMAGE_ASPECT_COLOR_BIT),
          0, 1, 0, 1};
      semaphores[i] = release ? shared.Ready() : shared.Returned();
    }
    _context->vk().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                                        0, nullptr, images.size(), barriers.data());
    _presentationCommands->endRecordCommands(cmd);
    VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    info.commandBufferCount = 1;
    info.pCommandBuffers = &cmd;
    if (release) {
      info.signalSemaphoreCount = images.size();
      info.pSignalSemaphores = semaphores.data();
    } else {
      info.waitSemaphoreCount = images.size();
      info.pWaitSemaphores = semaphores.data();
      info.pWaitDstStageMask = stages.data();
    }
    _presentationCommands->submit(&info);
    _presentationCommands->goToNextCmdBuffer();
    _presentationSlot = (_presentationSlot + 1) % _presentationImages.size();
  };

  submit(images, true);
  bool allWaited = true;
  for (const auto& image : images) {
    image.shared->ReleasedToGL();
    allWaited &= image.shared->WaitGL();
  }
  std::exception_ptr failure;
  if (allWaited) {
    try {
      composite();
    } catch (...) {
      failure = std::current_exception();
    }
  }
  std::array<PresentationImage, 2> returned;
  size_t returnCount = 0;
  for (const auto& image : images)
    if (image.shared->ReleaseGL()) returned[returnCount++] = image;
  if (returnCount) {
    const auto returning = std::span(returned.data(), returnCount);
    submit(returning, false);
    for (const auto& image : returning) image.shared->Reacquired();
  }
  if (failure) std::rethrow_exception(failure);
  return returnCount == images.size();
}

void HdWolfiEngineAdapter::Readback(whzcore::Texture& texture, std::span<uint8_t> bytes) {
  auto staging =
      _context->createReadbackBuffer(bytes.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  SubmitImmediate([&](VkCommandBuffer cmd) {
    const auto layout = texture.vkLayout();
    Transition(*_context, cmd, texture, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {
        VkImageAspectFlags(texture.isDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT
                                              : VK_IMAGE_ASPECT_COLOR_BIT),
        0, 0, 1};
    copy.imageExtent = texture.vkExtents();
    _context->vk().vkCmdCopyImageToBuffer(cmd, texture.vkImage(),
                                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                          staging->vkBuffer(), 1, &copy);
    Transition(*_context, cmd, texture, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout);
  });
  const auto* data = staging->map();
  staging->invalidate();
  std::memcpy(bytes.data(), data, bytes.size());
  staging->unmap();
}
namespace {
whzengine::RenderPose _ToRenderPose(const std::shared_ptr<const HdWolfiSkinPose>& pose) {
  whzengine::RenderPose out;
  if (!pose) return out;
  out.owner = pose;
  out.joints = pose->joints;
  out.blendShapeWeights = pose->blendShapeWeights;
  return out;
}
}  // namespace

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
      if (m.skin) {
        auto skin = std::make_shared<whzengine::RenderSkin>();
        skin->owner = m.skin;
        skin->influences = m.skin->influences;
        skin->influencesPerPoint = m.skin->influencesPerPoint;
        skin->constantInfluences = m.skin->constantInfluences;
        skin->blendShapeOffsets = m.skin->blendShapeOffsets;
        skin->blendShapeOffsetRanges = m.skin->blendShapeOffsetRanges;
        skin->joints = m.skin->joints;
        skin->blendShapeReach = m.skin->blendShapeReach;
        out.skin = std::move(skin);
        out.pose = _ToRenderPose(m.pose);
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
    _scene.transformVersion = _transformVersion = snapshot.transformVersion;
    _scene.poseVersion = _poseVersion = snapshot.poseVersion;
    for (auto it = _geometry.begin(); it != _geometry.end();)
      if (it->second.expired())
        it = _geometry.erase(it);
      else
        ++it;
  }
  if (_transformVersion != snapshot.transformVersion) {
    // Transform-only edits: update the cached records in place.
    for (const auto& [path, m] : snapshot.meshes)
      if (auto it = _scene.meshes.find(path.GetString()); it != _scene.meshes.end())
        it->second.transform = m.transform;
    _scene.transformVersion = _transformVersion = snapshot.transformVersion;
  }
  if (_poseVersion != snapshot.poseVersion) {
    // Pose-only edits of skinned meshes: update the cached records in place.
    for (const auto& [path, m] : snapshot.meshes)
      if (m.skin)
        if (auto it = _scene.meshes.find(path.GetString()); it != _scene.meshes.end())
          it->second.pose = _ToRenderPose(m.pose);
    _scene.poseVersion = _poseVersion = snapshot.poseVersion;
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
                 : l.coneAngle < 180.f              ? whzengine::RenderLight::Spot
                                                     : whzengine::RenderLight::Point;
      out.transform = l.transform;
      out.color = l.color;
      out.intensity = l.intensity;
      out.exposure = l.exposure;
      out.size = out.type == whzengine::RenderLight::Directional ? glm::radians(l.size)
                                                                 : l.size;
      if (out.type == whzengine::RenderLight::Spot) {
        out.outerAngle = glm::radians(l.coneAngle);
        out.innerAngle = out.outerAngle * (1.f - glm::clamp(l.coneSoftness, 0.f, 1.f));
      }
      // Dome images are decoded raw; the engine treats 8-bit panoramas as sRGB.
      if (out.type == whzengine::RenderLight::Dome) out.texture.file = l.textureFile;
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
                                  const std::array<HdWolfiRenderBuffer*, 4>& outputs) {
  // Hydra expects bottom-first AOV rows. Reflect clip-space Y to compensate
  // for the engine's negative-height Vulkan viewport.
  for (int column = 0; column < request.projection.length(); ++column)
    request.projection[column][1] = -request.projection[column][1];

  const uint32_t slot = _nextSlot;
  if (_commands->hasPendingCommands()) ++_renderWaits;
  auto cmd = _commands->startRecordCommands();
  _inFlight[slot].reset();
  using Images = std::array<std::shared_ptr<whzcore::Texture>, 4>;
  Images images;
  for (size_t i = 0; i < images.size(); ++i) {
    images[i] = outputs[i]->GetImage();
    auto& image = *images[i];
    const auto layout = i == 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                               : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    Transition(*_context, cmd, image, image.vkLayout(), layout);
    const auto extent = image.vkExtents();
    request.outputs[i] = {image.vkImage(),
                          image.vkImageView(),
                          image.vkFormat(),
                          {extent.width, extent.height},
                          layout};
  }
  auto result = _engine->Record(cmd, request, slot);
  _commands->endRecordCommands(cmd);
  struct FrameLifetime {
    Images images;
    std::shared_ptr<void> engine;
  };
  auto lifetime = std::make_shared<FrameLifetime>(FrameLifetime{images, result.lifetime});
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &cmd;
  _commands->submit(&submit);
  for (size_t i = 0; i < images.size(); ++i) images[i]->setImageLayout(result.layouts[i]);
  _inFlight[slot] = std::move(lifetime);
  _commands->goToNextCmdBuffer();
  _nextSlot = (slot + 1) % _inFlight.size();
}
std::vector<whzengine::PickHit> HdWolfiEngineAdapter::Pick(
    const glm::vec3& o, const glm::vec3& d, const std::set<std::string>& visible,
    const glm::mat4* region) const {
  return _engine->Pick(o, d, visible, region);
}
void HdWolfiEngineAdapter::GetStats(VtDictionary* output) const {
  (*output)["wolfiBufferSlotWaitMs"] = VtValue(_bufferSlotWaitMs);
  (*output)["wolfiBufferFenceWaitMs"] = VtValue(_bufferFenceWaitMs);
  (*output)["wolfiPresentationWaits"] = VtValue(_presentationWaits);
  (*output)["wolfiRenderSlotWaits"] = VtValue(_renderWaits);
  (*output)["wolfiSharedImageImports"] = VtValue(_sharedImageImports);
  (*output)["wolfiDynamicRendering"] = VtValue(true);
  (*output)["wolfiOwnsVulkanDevice"] = VtValue(true);
  (*output)["wolfiVulkanDevice"] =
      VtValue(std::string(_context->physicalDevice().properties().properties.deviceName));
  static const std::map<std::string, std::string> names = {
      {"surfaceVertexUploads", "wolfiSurfaceVertexUploads"},
      {"surfaceParameterUploads", "wolfiSurfaceParameterUploads"},
      {"lightingUploads", "wolfiLightingUploads"},
      {"activeLights", "wolfiActiveLights"},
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
