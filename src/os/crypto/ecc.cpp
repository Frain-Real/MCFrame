#include "ecc.hpp"

namespace embed {
namespace crypto {

template class Ecdh<EccCurve::Secp256k1>;
template class Ecdh<EccCurve::Secp256r1>;

}
}
