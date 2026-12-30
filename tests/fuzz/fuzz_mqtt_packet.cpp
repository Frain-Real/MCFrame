#include "os/net/mqtt.hpp"
#include "fuzz_support.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

using embed::Size;
using embed::Status;
using fuzz::BufferFactory;
using fuzz::BufferSocket;

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (data == nullptr || size > 512u) return 0;
    static const uint8_t kConnack[4] = {0x20u, 0x02u, 0x00u, 0x00u};
    uint8_t buf[4u + 512u]{};
    std::memcpy(buf, kConnack, sizeof(kConnack));
    if (size > 0u) std::memcpy(buf + sizeof(kConnack), data, size);

    BufferSocket socket(buf, static_cast<Size>(sizeof(kConnack) + size));
    BufferFactory factory(socket);
    embed::net::mqtt::Client<256> client;
    embed::net::mqtt::Config cfg{};
    cfg.host = "fuzz";
    cfg.port = 1883u;
    cfg.client_id = "fuzz";
    cfg.keepalive_s = 0u;
    cfg.auto_reconnect = false;
    (void)client.init(factory, cfg);
    if (client.connect(0u) == Status::Ok) {
        for (uint8_t i = 0u; i < 32u; ++i) {
            const Status st = client.poll(0u);
            if (st == Status::Timeout || st == Status::Unavailable) break;
            if (st != Status::Ok && st != Status::NoMemory) break;
        }
    }
    return 0;
}
