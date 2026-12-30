import io
import struct
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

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


class InfoTests(unittest.TestCase):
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

    def test_info_parses_info_struct_not_response(self):
        payload = struct.pack(
            "<HBBHHIIIIII", 1, 2, 0x3F, 256, 256, 0x01020304,
            0x1000, 0x4000, 0x3000, 0x3000, 0x100000)
        client = mcflash.MolpClient(
            self.FakeTransport(mcflash.frame(mcflash.ACK, 0, payload)), timeout=0.2)
        info = client.info()
        self.assertEqual(info.proto_version, 1)
        self.assertEqual(info.iface, 2)
        self.assertEqual(info.caps, 0x3F)
        self.assertEqual(info.max_payload, 256)
        self.assertEqual(info.fw_version, 0x01020304)
        self.assertEqual(info.slot_offset, (0x1000, 0x4000))
        self.assertEqual(info.slot_capacity, (0x3000, 0x3000))
        self.assertEqual(info.image_limit, 0x100000)

    def test_verify_uses_requested_slot(self):
        body = struct.pack("<BBHHHIIIII", 0, 0, 0, 64, 0, 0, 0, 0, 0, 0)
        transport = self.FakeTransport(mcflash.frame(mcflash.ACK, 0, body))
        client = mcflash.MolpClient(transport, timeout=0.2)
        response = client.verify(b"image", slot=1)
        self.assertTrue(response.ok)
        self.assertEqual(struct.unpack("<H", transport.written[17:19])[0], 1)


class ConfirmTests(unittest.TestCase):
    def args(self, **overrides):
        values = {"yes": False, "non_interactive": False}
        values.update(overrides)
        return SimpleNamespace(**values)

    def test_non_tty_requires_explicit_flag(self):
        stdin = SimpleNamespace(isatty=lambda: False)
        with patch.object(mcflash.sys, "stdin", stdin):
            with self.assertRaises(SystemExit) as ctx:
                mcflash.confirm_destructive(self.args(), "Прошивка")
        self.assertIn("--yes", str(ctx.exception))

    def test_non_interactive_flag_accepts(self):
        stdin = SimpleNamespace(isatty=lambda: False)
        with patch.object(mcflash.sys, "stdin", stdin):
            mcflash.confirm_destructive(self.args(non_interactive=True), "Прошивка")

    def test_yes_accepts_without_prompt(self):
        stdin = SimpleNamespace(isatty=lambda: False)
        with patch.object(mcflash.sys, "stdin", stdin):
            mcflash.confirm_destructive(self.args(yes=True), "Прошивка")

    def test_tty_prompt_accepts_and_rejects(self):
        stdin = SimpleNamespace(isatty=lambda: True)
        with patch.object(mcflash.sys, "stdin", stdin):
            with patch("builtins.input", return_value="y"):
                mcflash.confirm_destructive(self.args(), "Прошивка")
            with patch("builtins.input", return_value="n"):
                with self.assertRaises(SystemExit):
                    mcflash.confirm_destructive(self.args(), "Прошивка")


def make_args(image_path, **overrides):
    values = {
        "image": str(image_path),
        "fw_version": None,
        "private_key": None,
        "require_signature": False,
        "yes": True,
        "non_interactive": False,
        "resume": False,
        "flash_timeout": 10.0,
        "retries": 1,
        "verify": False,
        "readback": False,
        "activate": False,
    }
    values.update(overrides)
    return SimpleNamespace(**values)


class FakeFlashClient:
    def __init__(self, image, slot=1):
        self.image = image
        self.slot = slot
        self.max_payload = 64
        self.t = SimpleNamespace(close=lambda: None)
        self.calls = []
        self.verify_slot = None
        self.signature = None

    def info(self):
        return mcflash.Info(1, 1, 0x3F, self.max_payload, 256, 0,
                            (0, 0), (64, 64), 64)

    def start(self, image, fw, resume):
        self.calls.append(("start", fw, resume))
        return self.ack(state=1, next_offset=0, fw=fw)

    def data(self, offset, chunk):
        self.calls.append(("data", offset, len(chunk)))
        return self.ack(state=2, next_offset=offset + len(chunk))

    def end(self, image):
        return self.ack(state=3, detail=77, next_offset=len(image))

    def sign(self, signature, kind=mcflash.SIGN_KIND_ECDSA_P256):
        self.signature = signature
        return self.ack(state=4)

    def verify(self, image, slot=0):
        self.verify_slot = slot
        return self.ack(state=5)

    def read(self, offset, length):
        data = self.image[offset:offset + length]
        return self.ack(state=5, detail=len(data), next_offset=offset), data

    def activate(self):
        return self.ack(state=6)

    def ack(self, **fields):
        values = {
            "state": 0, "slot": self.slot, "max_payload": self.max_payload,
            "detail": 0, "next_offset": 0, "image_crc32": 0, "fw_version": 0,
        }
        values.update(fields)
        return mcflash.Response(
            mcflash.ACK, 0, values["state"], values["slot"],
            values["max_payload"], values["detail"], values["next_offset"],
            values["image_crc32"], values["fw_version"], 0, 64)


class FlashCliTests(unittest.TestCase):
    PRIV = SignTests.PRIV
    PUB = SignTests.PUB

    def test_end_response_is_printed_and_verify_uses_start_slot(self):
        image = b"0123456789" * 2
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fw.bin"
            path.write_bytes(image)
            fake = FakeFlashClient(image, slot=1)
            args = make_args(path, verify=True, readback=True)
            out = io.StringIO()
            with patch.object(mcflash, "open_client", return_value=fake):
                with redirect_stdout(out):
                    rc = mcflash.cmd_flash(args)
        self.assertEqual(rc, 0)
        text = out.getvalue()
        self.assertIn("end: code=0 state=3 slot=1", text)
        self.assertIn("detail=77", text)
        self.assertIn("done: code=0 state=3 slot=1", text)
        self.assertIn("readback: 20 байт совпали", text)
        self.assertEqual(fake.verify_slot, 1)

    def test_fw_version_change_on_signed_pack_without_key_is_rejected(self):
        image = b"firmware" * 4
        sig = mcflash.ecdsa_sign(self.PRIV, mcflash.sign_message(image, 3))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fw.mcfp"
            path.write_bytes(mcflash.pack(image, 3, sig))
            args = make_args(path, fw_version=4)
            with patch.object(mcflash, "open_client",
                              side_effect=AssertionError("сеть не должна вызываться")):
                with self.assertRaises(RuntimeError) as ctx:
                    mcflash.cmd_flash(args)
        self.assertIn("--private-key", str(ctx.exception))

    def test_fw_version_change_with_key_resigns(self):
        image = b"firmware" * 4
        sig = mcflash.ecdsa_sign(self.PRIV, mcflash.sign_message(image, 3))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fw.mcfp"
            path.write_bytes(mcflash.pack(image, 3, sig))
            fake = FakeFlashClient(image)
            args = make_args(path, fw_version=4,
                             private_key=f"{self.PRIV:064x}")
            with patch.object(mcflash, "open_client", return_value=fake):
                with redirect_stdout(io.StringIO()):
                    rc = mcflash.cmd_flash(args)
        self.assertEqual(rc, 0)
        self.assertIn(("start", 4, False), fake.calls)
        self.assertTrue(mcflash.ecdsa_verify(
            bytes.fromhex(self.PUB), mcflash.sign_message(image, 4), fake.signature))

    def test_readback_mismatch_is_reported(self):
        image = b"0123456789" * 2
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fw.bin"
            path.write_bytes(image)
            fake = FakeFlashClient(image)
            fake.image = b"x" * len(image)
            args = make_args(path, readback=True)
            with patch.object(mcflash, "open_client", return_value=fake):
                with redirect_stdout(io.StringIO()):
                    with self.assertRaises(RuntimeError) as ctx:
                        mcflash.cmd_flash(args)
        self.assertIn("READBACK", str(ctx.exception))


class VerifyCliTests(unittest.TestCase):
    def test_public_key_uses_fw_version_override(self):
        image = b"firmware" * 4
        sig = mcflash.ecdsa_sign(SignTests.PRIV, mcflash.sign_message(image, 3))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fw.mcfp"
            path.write_bytes(mcflash.pack(image, 3, sig))
            args = SimpleNamespace(image=str(path), public_key=SignTests.PUB,
                                   fw_version=3)
            with redirect_stdout(io.StringIO()):
                self.assertEqual(mcflash.cmd_verify(args), 0)
            args.fw_version = 4
            with redirect_stdout(io.StringIO()):
                self.assertEqual(mcflash.cmd_verify(args), 1)

    def test_device_verify_passes_slot(self):
        image = b"firmware" * 4
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fw.bin"
            path.write_bytes(image)
            fake = FakeFlashClient(image, slot=1)
            args = SimpleNamespace(image=str(path), public_key=None,
                                   fw_version=None, slot=1)
            out = io.StringIO()
            with patch.object(mcflash, "open_client", return_value=fake):
                with redirect_stdout(out):
                    rc = mcflash.cmd_verify(args)
        self.assertEqual(rc, 0)
        self.assertEqual(fake.verify_slot, 1)
        self.assertIn("verify: slot=1", out.getvalue())


if __name__ == "__main__":
    unittest.main()
