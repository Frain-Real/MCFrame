#include "os/ota/ota_protocol.hpp"
#include <cstddef>
#include <cstdint>

namespace {

using embed::Size;
using namespace embed::ota::proto;

void consume_frame(const Frame& frame) noexcept {
    if (frame.too_large || frame.payload == nullptr) return;
    uint32_t acc = 0u;
    for (Size i = 0u; i < frame.len; ++i) acc += frame.payload[i];
    (void)acc;
}

void consume_stream(const uint8_t* data, Size size) noexcept {
    if (data == nullptr || size == 0u) return;
    uint8_t buf[decoder_buffer_size(kMaxPayload)]{};
    Decoder dec;
    dec.init(buf, sizeof(buf), kMaxPayload);
    Frame frame{};
    Size pos = 0u;
    for (uint32_t iter = 0u; iter < 256u && pos < size; ++iter) {
        Size chunk = 1u + (data[pos] % 32u);
        if (chunk > size - pos) chunk = size - pos;
        const Decoder::Step step = dec.feed(data + pos, chunk, frame);
        if (step.consumed == 0u) break;
        pos += step.consumed;
        if (step.ready) {
            consume_frame(frame);
            uint32_t drained = 0u;
            while (drained < 32u && dec.resume(frame)) {
                consume_frame(frame);
                ++drained;
            }
        }
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (data == nullptr || size == 0u || size > 512u) return 0;
    const Size n = static_cast<Size>(size);
    consume_stream(data, n);

    uint8_t frame[frame_size(kMaxPayload)]{};
    Size plen = n;
    if (plen > kMaxPayload) plen = kMaxPayload;
    const uint8_t flags = (n > 1u) ? data[1] : 0u;
    const uint8_t seq = (n > 2u) ? data[2] : 0u;
    const Size flen = encode(frame, sizeof(frame), Op::Data, flags, seq, data, plen);
    if (flen != 0u) consume_stream(frame, flen);
    return 0;
}
