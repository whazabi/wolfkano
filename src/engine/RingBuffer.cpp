#include "RingBuffer.h"

namespace whzengine {
RingBuffer::RingBuffer(uint32_t ringSize, whzcore::Context& context, size_t bufferSize,
                       const std::string& name)
    : _ringSize(ringSize), _context(context), _bufferSize(bufferSize) {
  for (uint32_t i = 0; i < _ringSize; ++i) {
    _bufferRing.emplace_back(
        _context.createPersistentBuffer(_bufferSize,
#ifdef VK_KHR_buffer_device_address
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
                                            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                        name + " " + std::to_string(i)));
  }
}

void RingBuffer::nextBuffer() {
  ++_ringIndex;
  if (_ringIndex >= _ringSize) {
    _ringIndex = 0;
  }
}

const whzcore::Buffer* RingBuffer::buffer() const {
  return _bufferRing[_ringIndex].get();
}
}  // namespace whzengine