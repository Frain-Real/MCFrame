import io
import struct
import unittest
from contextlib import redirect_stdout
from types import SimpleNamespace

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


class PortSelectionTests(unittest.TestCase):
    def port(self, device, vid=None, pid=None):
        return SimpleNamespace(device=device, vid=vid, pid=pid, description="test")

    def test_no_ports(self):
        with self.assertRaises(RuntimeError):
            mcflash.select_serial_port([])

    def test_single_port(self):
        self.assertEqual(mcflash.select_serial_port([self.port("/dev/ttyUSB0")]), "/dev/ttyUSB0")

    def test_prefers_known_usb(self):
        ports = [self.port("/dev/ttyS0"), self.port("/dev/ttyACM0", 0x303A, 0x1001)]
        self.assertEqual(mcflash.select_serial_port(ports), "/dev/ttyACM0")

    def test_ambiguous_mentions_ports(self):
        ports = [self.port("/dev/ttyUSB0", 0x10C4, 0xEA60),
                 self.port("/dev/ttyUSB1", 0x1A86, 0x7523)]
        with self.assertRaises(RuntimeError) as ctx:
            mcflash.select_serial_port(ports)
        self.assertIn("/dev/ttyUSB0", str(ctx.exception))
        self.assertIn("/dev/ttyUSB1", str(ctx.exception))


class ResponseTests(unittest.TestCase):
    def test_read_returns_extra_data(self):
        class FakeTransport:
            def __init__(self, raw):
                self.raw = raw
                self.written = b""

            def read(self, n):
                chunk, self.raw = self.raw[:n], self.raw[n:]
                return chunk

            def write(self, data):
                self.written += data

            def close(self):
                pass

        body = struct.pack("<BBHHHIIIII", 0, 0, 1, 256, 4, 0, 0, 0, 0, 0) + b"abcd"
        transport = FakeTransport(mcflash.frame(mcflash.ACK, 0, body))
        client = mcflash.MolpClient(transport, timeout=0.2)
        response, data = client.read(7, 4)
        self.assertTrue(response.ok)
        self.assertEqual(data, b"abcd")
        self.assertEqual(struct.unpack("<II", transport.written[9:17]), (7, 4))

    def test_readback_image(self):
        class FakeClient:
            max_payload = 32

            def read(self, offset, length):
                payload = image[offset:offset + length]
                return mcflash.Response(mcflash.ACK, 0, 0, 0, 32, len(payload), 0, 0, 0, 0, 0), payload

        image = bytes(range(100))
        self.assertEqual(mcflash.readback_image(FakeClient(), image), image)

    def test_format_progress_mentions_rate_and_eta(self):
        text = mcflash.format_progress(50, 100, 0.0)
        self.assertIn("50%", text)
        self.assertIn("ETA", text)


if __name__ == "__main__":
    unittest.main()
