#include "sha2.hpp"

namespace embed {
namespace crypto {

template class Sha2<Sha2Variant::Sha224>;
template class Sha2<Sha2Variant::Sha256>;
template class Sha2<Sha2Variant::Sha384>;
template class Sha2<Sha2Variant::Sha512>;
template class Sha2<Sha2Variant::Sha512_224>;
template class Sha2<Sha2Variant::Sha512_256>;

}
}
