#include "crc.hpp"

namespace embed {
namespace crypto {

template struct Crc<uint8_t,  0x07u,       0x00u,       0x00u,       false>;
template struct Crc<uint8_t,  0x07u,       0xFFu,       0x00u,       true>;
template struct Crc<uint16_t, 0x1021u,     0xFFFFu,     0x0000u,     false>;
template struct Crc<uint16_t, 0x8005u,     0xFFFFu,     0x0000u,     true>;
template struct Crc<uint16_t, 0x8005u,     0x0000u,     0x0000u,     true>;
template struct Crc<uint32_t, 0x04C11DB7u, 0xFFFFFFFFu, 0x00000000u, false>;
template struct Crc<uint32_t, 0x04C11DB7u, 0xFFFFFFFFu, 0xFFFFFFFFu, true>;

}
}
