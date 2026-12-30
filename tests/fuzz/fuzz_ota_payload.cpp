#include "os/ota/ota_protocol.hpp"
#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace embed::ota::proto;
    if (data == nullptr || size > 256u) return 0;
    Info info{};
    Start start{};
    End end{};
    Sign sign{};
    Read read{};
    Verify verify{};
    Response response{};
    uint16_t slot = 0u;
    (void)decode_info(data, size, info);
    (void)decode_start(data, size, start);
    (void)decode_end(data, size, end);
    (void)decode_sign_header(data, size, sign);
    (void)decode_erase(data, size, slot);
    (void)decode_read(data, size, read);
    (void)decode_verify(data, size, verify);
    (void)decode_response(data, size, response);
    if (size >= 4u) (void)get_u32(data);
    if (size >= 2u) (void)get_u16(data);
    return 0;
}
