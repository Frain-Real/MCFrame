// crypto/ecdsa.cpp — ECDSA P-256 на арифметике EccField и SHA-256.
#include "ecdsa.hpp"
#include "ecc.hpp"
#include "sha2.hpp"

namespace embed {
namespace crypto {
namespace {

using Field = detail::EccField<EccCurve::Secp256r1>;
using Jac = Field::JacPoint;
using P256 = Ecdh<EccCurve::Secp256r1>;
constexpr const detail::CurveParams& kParams =
    EccCurveTraits<EccCurve::Secp256r1>::params;
constexpr Size kW = EccWords;

bool is_zero_n(const uint32_t a[kW]) noexcept {
    uint32_t acc = 0u;
    for (Size i = 0; i < kW; ++i) acc |= a[i];
    return acc == 0u;
}

int cmp_words(const uint32_t a[kW], const uint32_t b[kW]) noexcept {
    for (Size i = kW; i > 0u; --i) {
        if (a[i - 1u] != b[i - 1u]) {
            return (a[i - 1u] > b[i - 1u]) ? 1 : -1;
        }
    }
    return 0;
}

void copy_words(uint32_t r[kW], const uint32_t a[kW]) noexcept {
    for (Size i = 0; i < kW; ++i) r[i] = a[i];
}

void sub_n(uint32_t r[kW], const uint32_t a[kW]) noexcept {
    uint64_t borrow = 0u;
    for (Size i = 0; i < kW; ++i) {
        const uint64_t d = static_cast<uint64_t>(a[i]) - kParams.n[i] - borrow;
        r[i] = static_cast<uint32_t>(d);
        borrow = (d >> 32) & 1u;
    }
}

void add_n(uint32_t r[kW], const uint32_t a[kW], const uint32_t b[kW]) noexcept {
    uint32_t t[kW + 1u];
    uint64_t carry = 0u;
    for (Size i = 0; i < kW; ++i) {
        const uint64_t s = static_cast<uint64_t>(a[i]) + b[i] + carry;
        t[i] = static_cast<uint32_t>(s);
        carry = s >> 32;
    }
    t[kW] = static_cast<uint32_t>(carry);
    const bool ge_n = (t[kW] != 0u) || (Field::cmp_n(t) >= 0);
    if (ge_n) {
        uint64_t borrow = 0u;
        for (Size i = 0; i < kW; ++i) {
            const uint64_t d = static_cast<uint64_t>(t[i]) - kParams.n[i] - borrow;
            t[i] = static_cast<uint32_t>(d);
            borrow = (d >> 32) & 1u;
        }
    }
    copy_words(r, t);
}

/// r = a·b mod n (a, b < n) удвоением-сложением, 256 итераций.
void mul_n(uint32_t r[kW], const uint32_t a[kW], const uint32_t b[kW]) noexcept {
    uint32_t res[kW] = {};
    uint32_t cur[kW];
    copy_words(cur, a);
    for (Size i = kW * 32u; i > 0u; --i) {
        const Size bit = i - 1u;
        add_n(res, res, res);
        if (((b[bit / 32u] >> (bit % 32u)) & 1u) != 0u) {
            add_n(res, res, cur);
        }
    }
    copy_words(r, res);
}

void inv_n(uint32_t r[kW], const uint32_t a[kW]) noexcept {
    uint32_t exp[kW];
    copy_words(exp, kParams.n);
    exp[0] -= 2u;   // n-2
    uint32_t res[kW] = {};
    res[0] = 1u;
    uint32_t base[kW];
    copy_words(base, a);
    for (Size i = kW * 32u; i > 0u; --i) {
        const Size bit = i - 1u;
        mul_n(res, res, res);
        if (((exp[bit / 32u] >> (bit % 32u)) & 1u) != 0u) {
            mul_n(res, res, base);
        }
    }
    copy_words(r, res);
}

void reduce_n(uint32_t r[kW], const uint32_t a[kW]) noexcept {
    if (Field::cmp_n(a) >= 0) {
        sub_n(r, a);
    } else {
        copy_words(r, a);
    }
}

void to_point(const uint32_t x[kW], const uint32_t y[kW],
              EccPoint& out) noexcept {
    BigInt<kW> bx;
    BigInt<kW> by;
    for (Size i = 0; i < kW; ++i) {
        bx.d[i] = x[i];
        by.d[i] = y[i];
    }
    bx.len = kW;
    by.len = kW;
    bx.normalize();
    by.normalize();
    out = EccPoint(bx, by);
}

void from_point(const EccPoint& point, uint32_t x[kW], uint32_t y[kW]) noexcept {
    for (Size i = 0; i < kW; ++i) {
        x[i] = (i < point.x.len) ? point.x.d[i] : 0u;
        y[i] = (i < point.y.len) ? point.y.d[i] : 0u;
    }
}

/// Скалярное умножение точки на скаляр (обычное слово-представление).
void point_mul(const uint32_t scalar[kW], const uint32_t px[kW],
               const uint32_t py[kW], Jac& out) noexcept {
    uint32_t xm[kW], ym[kW];
    Field::to_mont(xm, px);
    Field::to_mont(ym, py);
    Jac base;
    Field::jac_from_affine(base, xm, ym);
    Field::scalar_mul(out, scalar, base);
}

void hash_to_scalar(const uint8_t* message, Size len, uint32_t z[kW]) noexcept {
    uint8_t digest[32];
    Sha256::hash(message, len, digest);
    uint32_t words[kW];
    Field::from_bytes_be(words, digest);
    reduce_n(z, words);
}

} // namespace

bool EcdsaP256::is_valid_public_key(
    const uint8_t public_key[EcdsaP256PublicKeyBytes]) noexcept {
    uint32_t x[kW], y[kW];
    Field::from_bytes_be(x, public_key);
    Field::from_bytes_be(y, public_key + 32u);
    if (Field::cmp_p(x) >= 0 || Field::cmp_p(y) >= 0) {
        return false;
    }
    EccPoint point;
    to_point(x, y, point);
    return P256::is_on_curve(point);
}

bool EcdsaP256::verify_digest(
    const uint8_t public_key[EcdsaP256PublicKeyBytes],
    const uint8_t digest[32],
    const uint8_t signature[EcdsaP256SignatureBytes]) noexcept {
    if (public_key == nullptr || digest == nullptr || signature == nullptr) {
        return false;
    }
    if (!is_valid_public_key(public_key)) {
        return false;
    }

    uint32_t r[kW], s[kW];
    Field::from_bytes_be(r, signature);
    Field::from_bytes_be(s, signature + 32u);
    if (is_zero_n(r) || is_zero_n(s) ||
        Field::cmp_n(r) >= 0 || Field::cmp_n(s) >= 0) {
        return false;
    }

    uint32_t zWords[kW];
    Field::from_bytes_be(zWords, digest);
    uint32_t z[kW];
    reduce_n(z, zWords);

    uint32_t w[kW], u1[kW], u2[kW];
    inv_n(w, s);
    mul_n(u1, z, w);
    mul_n(u2, r, w);

    uint32_t qx[kW], qy[kW];
    Field::from_bytes_be(qx, public_key);
    Field::from_bytes_be(qy, public_key + 32u);

    const EccPoint generator = P256::generator();
    uint32_t gx[kW], gy[kW];
    from_point(generator, gx, gy);

    Jac r1, r2, sum;
    point_mul(u1, gx, gy, r1);
    point_mul(u2, qx, qy, r2);
    Field::jac_add(sum, r1, r2);

    uint32_t rx[kW], ry[kW];
    bool infinity = false;
    Field::jac_to_affine(rx, ry, infinity, sum);
    if (infinity) {
        return false;
    }
    Field::from_mont(rx, rx);
    uint32_t v[kW];
    reduce_n(v, rx);
    return cmp_words(v, r) == 0;
}

bool EcdsaP256::verify(const uint8_t public_key[EcdsaP256PublicKeyBytes],
                       const uint8_t* message, Size message_len,
                       const uint8_t signature[EcdsaP256SignatureBytes]) noexcept {
    if (message == nullptr && message_len != 0u) {
        return false;
    }
    uint8_t digest[32];
    Sha256::hash(message, message_len, digest);
    return verify_digest(public_key, digest, signature);
}

bool EcdsaP256::derive_public_key(
    const uint8_t private_key[EcdsaP256PrivateKeyBytes],
    uint8_t public_key[EcdsaP256PublicKeyBytes]) noexcept {
    if (private_key == nullptr || public_key == nullptr) {
        return false;
    }
    uint32_t d[kW];
    Field::from_bytes_be(d, private_key);
    if (is_zero_n(d) || Field::cmp_n(d) >= 0) {
        return false;
    }
    const EccPoint generator = P256::generator();
    uint32_t gx[kW], gy[kW];
    from_point(generator, gx, gy);
    Jac result;
    point_mul(d, gx, gy, result);
    uint32_t x[kW], y[kW];
    bool infinity = false;
    Field::jac_to_affine(x, y, infinity, result);
    if (infinity) {
        return false;
    }
    Field::from_mont(x, x);
    Field::from_mont(y, y);
    Field::to_bytes_be(public_key, x);
    Field::to_bytes_be(public_key + 32u, y);
    return true;
}

bool EcdsaP256::sign(const uint8_t private_key[EcdsaP256PrivateKeyBytes],
                     const uint8_t* message, Size message_len,
                     uint8_t signature[EcdsaP256SignatureBytes],
                     const uint8_t* nonce) noexcept {
    if (private_key == nullptr || signature == nullptr ||
        (message == nullptr && message_len != 0u)) {
        return false;
    }
    uint32_t d[kW];
    Field::from_bytes_be(d, private_key);
    if (is_zero_n(d) || Field::cmp_n(d) >= 0) {
        return false;
    }

    uint8_t digest[32];
    Sha256::hash(message, message_len, digest);
    uint32_t zWords[kW], z[kW];
    Field::from_bytes_be(zWords, digest);
    reduce_n(z, zWords);

    const EccPoint generator = P256::generator();
    uint32_t gx[kW], gy[kW];
    from_point(generator, gx, gy);

    uint8_t defaultNonce[32];
    for (uint32_t counter = 0u; counter < 256u; ++counter) {
        uint32_t k[kW];
        if (nonce != nullptr) {
            if (counter != 0u) return false;
            Field::from_bytes_be(k, nonce);
        } else {
            uint8_t seed[32 + 32 + 4];
            Sha256::hash(private_key, 32u, seed);
            Sha256::hash(message, message_len, seed + 32u);
            for (Size i = 0; i < 4u; ++i) {
                seed[64u + i] = static_cast<uint8_t>(counter >> (i * 8u));
            }
            Sha256::hash(seed, sizeof(seed), defaultNonce);
            Field::from_bytes_be(k, defaultNonce);
        }
        if (is_zero_n(k) || Field::cmp_n(k) >= 0) {
            if (nonce != nullptr) return false;
            continue;
        }

        Jac rj;
        point_mul(k, gx, gy, rj);
        uint32_t rx[kW], ry[kW];
        bool infinity = false;
        Field::jac_to_affine(rx, ry, infinity, rj);
        if (infinity) {
            if (nonce != nullptr) return false;
            continue;
        }
        Field::from_mont(rx, rx);
        uint32_t r[kW];
        reduce_n(r, rx);
        if (is_zero_n(r)) {
            if (nonce != nullptr) return false;
            continue;
        }

        uint32_t kInv[kW], rd[kW], sum[kW], s[kW];
        inv_n(kInv, k);
        mul_n(rd, r, d);
        add_n(sum, z, rd);
        mul_n(s, kInv, sum);
        if (is_zero_n(s)) {
            if (nonce != nullptr) return false;
            continue;
        }
        Field::to_bytes_be(signature, r);
        Field::to_bytes_be(signature + 32u, s);
        return true;
    }
    return false;
}

} // namespace crypto
} // namespace embed
