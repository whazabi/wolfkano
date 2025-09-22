#pragma once

#include <memory>
#include <string>
#include <vector>

#include "core/Buffer.h"
#include "core/Context.h"
#include "core/Utils.h"

namespace whzengine {

class RingBuffer final {
 public:
  RingBuffer(uint32_t ringSize, whzcore::Context& context, size_t bufferSize,
             const std::string& name = "Ring Buffer");
  void nextBuffer();

  const whzcore::Buffer* buffer() const;

  const std::shared_ptr<whzcore::Buffer>& buffer(uint32_t index) const {
    ASSERT(index < _bufferRing.size(), "Invalid buffer index");
    return _bufferRing[index];
  }

 private:
  uint32_t _ringSize;
  const whzcore::Context& _context;
  uint32_t _ringIndex = 0;
  size_t _bufferSize;
  std::vector<std::shared_ptr<whzcore::Buffer>> _bufferRing;
};
}  // namespace whzengine