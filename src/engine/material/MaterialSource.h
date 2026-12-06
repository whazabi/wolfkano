#pragma once

#include <MaterialXCore/Document.h>

#include <string>

namespace whzengine::material {

// A MaterialX material as a scene hands it to the renderer
// (SurfaceMaterial::mtlx). The document needs no library: generation
// normalizes the graph into a document over the renderer's library. Hosts
// must not modify a document after handing it over; publish a new
// MaterialSource for an edit (the renderer caches by object identity).
struct MaterialSource {
  MaterialX::DocumentPtr document;
  // Path of a surfacematerial node or of a surface shader node; empty: the
  // document's first material node.
  std::string element;
};

// The element MaterialSource names, or null.
inline MaterialX::ElementPtr MaterialElement(const MaterialSource& source) {
  if (!source.document) return nullptr;
  if (!source.element.empty()) return source.document->getDescendant(source.element);
  const auto materials = source.document->getMaterialNodes();
  return materials.empty() ? nullptr : MaterialX::ElementPtr(materials.front());
}

}  // namespace whzengine::material
