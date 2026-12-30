#include "os/net/http.hpp"
#include "fuzz_support.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

using embed::Size;
using embed::Status;
using fuzz::BufferFactory;
using fuzz::BufferSocket;

bool count_body(void* ctx, const uint8_t*, Size len) noexcept {
    *static_cast<Size*>(ctx) += len;
    return true;
}

void run_http(const uint8_t* data, Size size) noexcept {
    BufferSocket socket(data, size);
    BufferFactory factory(socket);
    embed::net::http::Client<256> client;
    embed::net::http::Request req{};
    req.url = "http://example.com/";
    embed::net::http::Response resp{};
    Size body = 0u;
    (void)client.request(factory, req, resp, &count_body, &body, 0u);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (data == nullptr || size > 1024u) return 0;
    const Size n = static_cast<Size>(size);
    run_http(data, n);

    static const char kStatus[] = "HTTP/1.1 200 OK\r\n";
    uint8_t buf[1100]{};
    if (n + sizeof(kStatus) - 1u <= sizeof(buf)) {
        std::memcpy(buf, kStatus, sizeof(kStatus) - 1u);
        std::memcpy(buf + sizeof(kStatus) - 1u, data, n);
        run_http(buf, static_cast<Size>(sizeof(kStatus) - 1u + n));
    }

    static const char kChunked[] =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
    if (n + sizeof(kChunked) - 1u <= sizeof(buf)) {
        std::memcpy(buf, kChunked, sizeof(kChunked) - 1u);
        std::memcpy(buf + sizeof(kChunked) - 1u, data, n);
        run_http(buf, static_cast<Size>(sizeof(kChunked) - 1u + n));
    }
    return 0;
}
