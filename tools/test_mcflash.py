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
