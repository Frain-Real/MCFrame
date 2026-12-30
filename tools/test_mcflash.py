import io
import unittest
from contextlib import redirect_stdout
import mcflash


class PackTests(unittest.TestCase):
    def test_roundtrip(self):
        image = bytes(range(256)) * 4
        packed = mcflash.pack(image, 0x01020304)
        out = mcflash.unpack(packed)
        self.assertEqual(out.image, image)
        self.assertEqual(out.fw_version, 0x01020304)
        self.assertEqual(out.crc32, __import__("zlib").crc32(image) & 0xFFFFFFFF)

    def test_corrupt(self):
        packed = bytearray(mcflash.pack(b"abc", 1))
        packed[-1] ^= 0xFF
        with self.assertRaises(ValueError):
            mcflash.unpack(bytes(packed))

    def test_frame_roundtrip(self):
        raw = mcflash.frame(mcflash.OP_INFO, 7, b"\x01")
        self.assertEqual(raw[:2], b"OT")
        self.assertEqual(raw[2], mcflash.VER)
        self.assertEqual(raw[3], mcflash.OP_INFO)
        self.assertEqual(raw[5], 7)
        self.assertEqual(raw[9:10], b"\x01")

class SignTests(unittest.TestCase):
    PRIV = int("c9afa9d845ba75166b5c215767b1d6934e50c3db36e89b127b8a622b120f6721", 16)
    OTHER = int("519b423d715f8b581f4fa8ee59f4771a5b44c8130b4e3eacca54a56dda72b464", 16)
    PUB = ("60fed4ba255a9d31c961eb74c6356d68c049b8923b61fa6ce669622e60f29fb6"
           "7903fe1008b8bc99a41ae9e95628bc64f2f1b20c2d7e9f5177a3c294d4462299")

    def test_derive_and_vector(self):
        pub = mcflash.derive_public_key(self.PRIV)
        self.assertEqual(pub.hex(), self.PUB)
        msg = mcflash.sign_message(b"image", 7)
        self.assertEqual(msg[:8], b"MCFRAMEO")
        self.assertEqual(len(msg), 52)
        sig = mcflash.ecdsa_sign(self.PRIV, msg)
        self.assertTrue(mcflash.ecdsa_verify(pub, msg, sig))
        # RFC 6979 A.2.5: sign("sample") с k из вектора даёт известные r,s.
        # Собственное сообщение OTA проверяет roundtrip и отказ на порче.
        self.assertFalse(mcflash.ecdsa_verify(pub, msg + b"x", sig))
        bad = bytearray(sig)
        bad[0] ^= 0x01
        self.assertFalse(mcflash.ecdsa_verify(pub, msg, bytes(bad)))
        self.assertFalse(mcflash.ecdsa_verify(mcflash.derive_public_key(self.OTHER), msg, sig))

    def test_unsigned_not_valid(self):
        img = b"firmware"
        packed = mcflash.pack(img, 3)
        out = mcflash.unpack(packed)
        self.assertEqual(out.signature, b"")
        self.assertFalse(bool(out.signature))

    def test_signed_pack_roundtrip(self):
        img = b"firmware" * 100
        sig = mcflash.ecdsa_sign(self.PRIV, mcflash.sign_message(img, 9))
        packed = mcflash.pack(img, 9, sig)
        out = mcflash.unpack(packed)
        self.assertEqual(out.image, img)
        self.assertEqual(out.fw_version, 9)
        self.assertEqual(out.signature, sig)
        self.assertEqual(out.signature_kind, mcflash.SIGN_KIND_ECDSA_P256)
        self.assertTrue(mcflash.ecdsa_verify(
            bytes.fromhex(self.PUB), mcflash.sign_message(out.image, out.fw_version),
            out.signature))
        # Подмена версии делает подпись недействительной.
        self.assertFalse(mcflash.ecdsa_verify(
            bytes.fromhex(self.PUB), mcflash.sign_message(out.image, 10), out.signature))


if __name__ == "__main__":
    unittest.main()
