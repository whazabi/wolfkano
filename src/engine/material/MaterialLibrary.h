#pragma once

#include <MaterialXCore/Document.h>
#include <MaterialXFormat/File.h>
#include <MaterialXGenShader/GenContext.h>

#include <filesystem>
#include <memory>
#include <string>

namespace whzengine::material {

// Folder names below a library root. The plugin bundle and the build tree
// both use this layout: <root>/libraries is the MaterialX standard library
// and <root>/wolfi holds Wolfi's own node definitions and implementations.
inline constexpr const char* kStandardLibraryFolder = "libraries";
inline constexpr const char* kWolfiLibraryFolder = "wolfi";

// The MaterialX standard library plus Wolfi's definitions. Loaded once and
// then only read, so code-generation threads can share it; each thread still
// needs its own MaterialX GenContext.
class MaterialLibrary {
 public:
  // Returns null and sets error if root lacks the standard library.
  static std::shared_ptr<const MaterialLibrary> Load(const std::filesystem::path& root,
                                                     std::string* error = nullptr);

  // Library definitions only. Attach them to a material document with
  // Document::setDataLibrary. Treat as read-only: MaterialX's color and unit
  // systems take a non-const document but only read it.
  const MaterialX::DocumentPtr& Definitions() const { return _definitions; }
  // Search path for source-code implementations (genglsl/genslang files).
  const MaterialX::FileSearchPath& SourceSearchPath() const { return _sourceSearchPath; }
  const std::filesystem::path& Root() const { return _root; }

  // Prepares a context for code generation against this library: source
  // search path, default color management, distance and angle unit
  // conversion (meters), and shader metadata. Call once per GenContext; the
  // context's generator is modified and must not be shared between threads.
  void Configure(MaterialX::GenContext& context) const;

 private:
  MaterialX::DocumentPtr _definitions;
  MaterialX::FileSearchPath _sourceSearchPath;
  std::filesystem::path _root;
};

}  // namespace whzengine::material
