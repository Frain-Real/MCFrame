#include "aes.hpp"

namespace embed {
namespace crypto {

template class Aes<AesKeySize::Aes128, AesMode::Ecb, false, false>;
template class Aes<AesKeySize::Aes128, AesMode::Cbc, false, false>;
template class Aes<AesKeySize::Aes128, AesMode::Ctr, false, false>;
template class Aes<AesKeySize::Aes256, AesMode::Ctr, false, false>;

template class Aes<AesKeySize::Aes128, AesMode::Ecb, true, false>;
template class Aes<AesKeySize::Aes128, AesMode::Cbc, true, false>;
template class Aes<AesKeySize::Aes128, AesMode::Cbc, true, true>;
template class Aes<AesKeySize::Aes192, AesMode::Ecb, true, false>;
template class Aes<AesKeySize::Aes192, AesMode::Cbc, true, true>;
template class Aes<AesKeySize::Aes256, AesMode::Ecb, true, false>;
template class Aes<AesKeySize::Aes256, AesMode::Cbc, true, false>;
template class Aes<AesKeySize::Aes256, AesMode::Cbc, true, true>;
template class Aes<AesKeySize::Aes256, AesMode::Ctr, true, false>;

}
}
