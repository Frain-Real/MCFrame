#!/usr/bin/env python3
"""mcflash — хост-инструмент MOLP v1 (Phase 6).

Команды:
  pack     образ + метаданные -> .mcfp
  sign     подписать образ (ECDSA P-256) и упаковать в .mcfp
  flash    залить .bin/.mcfp по UART или TCP/TLS (подпись отправляется SIGN)
  verify   проверить подпись (--public-key) или образ в слоте (VERIFY)
  monitor  периодически печатать STATE

MOLP: SOF 'O','T', version 1, little-endian, CRC-8/SMBUS заголовка и
CRC-32/ISO-HDLC кадра. Прошивка принимается с продолжением по next_offset.
"""
from __future__ import annotations

import argparse
import hashlib
import hmac
import os
import socket
import ssl
import struct
import sys
import time
import zlib
from dataclasses import dataclass
from pathlib import Path

SOF0, SOF1, VER = 0x4F, 0x54, 1
OP_INFO, OP_START, OP_DATA, OP_END = 1, 2, 3, 4
OP_SIGN, OP_ABORT, OP_ERASE = 5, 6, 7
OP_VERIFY, OP_ACTIVATE, OP_CONFIRM, OP_STATE = 8, 9, 10, 11
OP_READ = 12
ACK, NAK = 0x80, 0x81
AUTO_SLOT = 0xFFFF
START_RESUME = 1 << 0
HASH_SHA256 = 1
SIGN_KIND_ECDSA_P256 = 1

# ─────────────────────── ECDSA P-256 (чистый Python) ───────────────────────
#
# Нужен для подписи OTA-образа без внешних зависимостей: тот же алгоритм и то же
# сообщение, что проверяют загрузчик и приложение (MCFRAMEO||size||crc||fw||sha).
_P = 0xFFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF
_A = _P - 3
_B = 0x5AC635D8AA3A93E7B3EBBD55769886BC651D06B0CC53B0F63BCE3C3E27D2604B
_N = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
_G = (0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296,
      0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5)


def _ec_add(p, q):
    if p is None:
        return q
    if q is None:
        return p
    x1, y1 = p
    x2, y2 = q
    if x1 == x2 and (y1 + y2) % _P == 0:
        return None
    if p == q:
        lam = (3 * x1 * x1 + _A) * pow(2 * y1, -1, _P) % _P
    else:
        lam = (y2 - y1) * pow(x2 - x1, -1, _P) % _P
    x3 = (lam * lam - x1 - x2) % _P
    y3 = (lam * (x1 - x3) - y1) % _P
    return (x3, y3)


def _ec_mul(k, p):
    r = None
    while k:
        if k & 1:
            r = _ec_add(r, p)
        p = _ec_add(p, p)
        k >>= 1
    return r


def _on_curve(p):
    x, y = p
    return (y * y - (x * x * x + _A * x + _B)) % _P == 0


def _rfc6979_k(priv: int, digest: bytes) -> int:
    x = priv.to_bytes(32, "big")
    v = b"\x01" * 32
    k = b"\x00" * 32
    k = hmac.new(k, v + b"\x00" + x + digest, hashlib.sha256).digest()
    v = hmac.new(k, v, hashlib.sha256).digest()
    k = hmac.new(k, v + b"\x01" + x + digest, hashlib.sha256).digest()
    v = hmac.new(k, v, hashlib.sha256).digest()
    while True:
        v = hmac.new(k, v, hashlib.sha256).digest()
        cand = int.from_bytes(v, "big")
        if 1 <= cand < _N:
            return cand
        k = hmac.new(k, v + b"\x00", hashlib.sha256).digest()
        v = hmac.new(k, v, hashlib.sha256).digest()


def ecdsa_sign(private_key: int, message: bytes) -> bytes:
    digest = hashlib.sha256(message).digest()
    z = int.from_bytes(digest, "big")
    while True:
        k = _rfc6979_k(private_key, digest)
        r = _ec_mul(k, _G)[0] % _N
        if r == 0:
            continue
        s = (pow(k, -1, _N) * (z + r * private_key)) % _N
        if s == 0:
            continue
        return r.to_bytes(32, "big") + s.to_bytes(32, "big")


def derive_public_key(private_key: int) -> bytes:
    p = _ec_mul(private_key, _G)
    return p[0].to_bytes(32, "big") + p[1].to_bytes(32, "big")


def ecdsa_verify(public_key: bytes, message: bytes, signature: bytes) -> bool:
    if len(public_key) != 64 or len(signature) != 64:
        return False
    q = (int.from_bytes(public_key[:32], "big"), int.from_bytes(public_key[32:], "big"))
    if not (0 <= q[0] < _P and 0 <= q[1] < _P) or not _on_curve(q):
        return False
    r = int.from_bytes(signature[:32], "big")
    s = int.from_bytes(signature[32:], "big")
    if not (1 <= r < _N and 1 <= s < _N):
        return False
    z = int.from_bytes(hashlib.sha256(message).digest(), "big")
    w = pow(s, -1, _N)
    u1 = (z * w) % _N
    u2 = (r * w) % _N
    pt = _ec_add(_ec_mul(u1, _G), _ec_mul(u2, q))
    return pt is not None and pt[0] % _N == r


def sign_message(image: bytes, fw_version: int) -> bytes:
    validate_fw_version(fw_version)
    return (b"MCFRAMEO" + struct.pack("<III", len(image),
            zlib.crc32(image) & 0xFFFFFFFF, fw_version) +
            hashlib.sha256(image).digest())


def read_hex_key(text: str, nbytes: int) -> bytes:
    """Ключ из файла или строки: hex (2*nbytes символов) либо сырые байты."""
    p = Path(text)
    data = p.read_bytes() if p.exists() else text.encode()
    if len(data) == nbytes:
        return data
    try:
        raw = bytes.fromhex(data.decode().strip())
    except (ValueError, UnicodeDecodeError) as exc:
        raise ValueError("ключ должен быть hex или ровно %d байт" % nbytes) from exc
    if len(raw) != nbytes:
        raise ValueError("ключ должен быть %d байт" % nbytes)
    return raw


def crc8(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc << 1) ^ 0x07) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


def frame(op: int, seq: int, payload: bytes = b"", flags: int = 0) -> bytes:
    head = struct.pack("<BBBBH", VER, op, flags, seq, len(payload))
    hcrc = bytes([crc8(head)])
    body = head + hcrc + payload
    return bytes([SOF0, SOF1]) + body + struct.pack("<I", zlib.crc32(body) & 0xFFFFFFFF)


@dataclass
class Response:
    op: int
    code: int
    state: int
    slot: int
    max_payload: int
    detail: int
    next_offset: int
    image_crc32: int
    fw_version: int
    slot_offset: int
    slot_capacity: int

    @property
    def ok(self) -> bool:
        return self.op == ACK and self.code == 0

    @property
    def text(self) -> str:
        return (f"code={self.code} state={self.state} slot={self.slot} "
                f"next={self.next_offset} detail={self.detail}")


@dataclass
class Info:
    proto_version: int
    iface: int
    caps: int
    max_payload: int
    page_size: int
    fw_version: int
    slot_offset: tuple[int, int]
    slot_capacity: tuple[int, int]
    image_limit: int


class Transport:
    def read(self, n: int) -> bytes: ...
    def write(self, data: bytes) -> None: ...
    def close(self) -> None: ...


class SerialTransport(Transport):
    def __init__(self, port: str, baud: int) -> None:
        try:
            import serial  # type: ignore
        except ImportError as exc:
            raise SystemExit("нужен pyserial: pip install pyserial") from exc
        self._s = serial.Serial(port, baud, timeout=0.05)

    def read(self, n: int) -> bytes:
        return self._s.read(n)

    def write(self, data: bytes) -> None:
        self._s.write(data)

    def close(self) -> None:
        self._s.close()


class TcpTransport(Transport):
    def __init__(self, host: str, port: int, tls: bool, cafile: str | None = None) -> None:
        raw = socket.create_connection((host, port), timeout=10)
        if tls:
            ctx = ssl.create_default_context(cafile=cafile)
            self._s = ctx.wrap_socket(raw, server_hostname=host)
        else:
            self._s = raw
        self._s.settimeout(0.05)

    def read(self, n: int) -> bytes:
        try:
            return self._s.recv(n)
        except socket.timeout:
            return b""

    def write(self, data: bytes) -> None:
        self._s.sendall(data)

    def close(self) -> None:
        self._s.close()


class MolpClient:
    def __init__(self, transport: Transport, timeout: float = 5.0) -> None:
        self.t = transport
        self.timeout = timeout
        self.seq = 0
        self.buf = b""
        self.max_payload = 128

    def _read_frame(self) -> tuple[int, int, bytes]:
        deadline = time.monotonic() + self.timeout
        while time.monotonic() < deadline:
            self.buf += self.t.read(256)
            start = self.buf.find(bytes([SOF0, SOF1]))
            if start < 0:
                self.buf = self.buf[-1:]
                continue
            if len(self.buf) - start < 13:
                continue
            head = self.buf[start + 2:start + 8]
            if len(head) < 6 or self.buf[start + 8] != crc8(head):
                self.buf = self.buf[start + 3:]
                continue
            length = struct.unpack("<H", head[4:6])[0]
            total = 13 + length
            if len(self.buf) - start < total:
                continue
            body = self.buf[start + 2:start + 9 + length]
            if struct.unpack("<I", self.buf[start + 9 + length:start + total])[0] != zlib.crc32(body):
                self.buf = self.buf[start + 3:]
                continue
            op = head[1]
            seq = head[3]
            payload = self.buf[start + 9:start + 9 + length]
            self.buf = self.buf[start + total:]
            return op, seq, payload
        raise TimeoutError("ответ не получен")

    def _exchange(self, op: int, payload: bytes = b"", flags: int = 0) -> tuple[Response, bytes]:
        self.t.write(frame(op, self.seq, payload, flags))
        self.seq = (self.seq + 1) & 0xFF
        while True:
            r_op, _r_seq, data = self._read_frame()
            if r_op not in (ACK, NAK) or len(data) < 28:
                continue
            code, state, slot, max_payload, detail, nxt, crc, fw, off, cap = struct.unpack(
                "<BBHHHIIIII", data[:28])
            if r_op == NAK and code == 1:  # посторонний BadFrame
                continue
            if max_payload:
                self.max_payload = min(self.max_payload, max_payload)
            return (Response(r_op, code, state, slot, max_payload, detail, nxt, crc, fw, off, cap),
                    data[28:])

    def request(self, op: int, payload: bytes = b"", flags: int = 0) -> Response:
        return self._exchange(op, payload, flags)[0]

    def info(self) -> Info:
        # INFO отвечает не Response, а отдельной 32-байтовой структурой:
        # первые байты — версия/возможности, а не code/state. Разбираем её
        # отдельно, иначе code=version(1) выглядит как отказ INFO.
        self.t.write(frame(OP_INFO, self.seq, bytes([VER])))
        self.seq = (self.seq + 1) & 0xFF
        while True:
            r_op, _r_seq, data = self._read_frame()
            if r_op not in (ACK, NAK):
                continue
            if r_op == NAK:
                if len(data) < 28:
                    continue
                code, state, slot, max_payload, detail, nxt, crc, fw, off, cap = (
                    struct.unpack("<BBHHHIIIII", data[:28]))
                if code == 1:  # посторонний BadFrame
                    continue
                raise RuntimeError(
                    f"INFO отклонён: code={code} state={state} slot={slot} "
                    f"next={nxt} detail={detail}")
            if len(data) < 32:
                continue
            (version, iface, caps, max_payload, page_size, fw_version,
             off0, off1, cap0, cap1, image_limit) = struct.unpack(
                 "<HBBHHIIIIII", data[:32])
            info = Info(version, iface, caps, max_payload, page_size, fw_version,
                        (off0, off1), (cap0, cap1), image_limit)
            if max_payload:
                self.max_payload = min(self.max_payload, max_payload)
            return info

    def start(self, image: bytes, fw_version: int, resume: bool) -> Response:
        sha = hashlib.sha256(image).digest()
        flags = START_RESUME if resume else 0
        payload = struct.pack("<IIIHHBBI32s", len(image), zlib.crc32(image) & 0xFFFFFFFF,
                              fw_version, AUTO_SLOT, self.max_payload - 4,
                              HASH_SHA256, flags, 0, sha)
        return self.request(OP_START, payload)

    def data(self, offset: int, chunk: bytes) -> Response:
        return self.request(OP_DATA, struct.pack("<I", offset) + chunk)

    def end(self, image: bytes) -> Response:
        return self.request(OP_END, struct.pack("<II32s", len(image),
                                                zlib.crc32(image) & 0xFFFFFFFF,
                                                hashlib.sha256(image).digest()))

    def sign(self, signature: bytes, kind: int = SIGN_KIND_ECDSA_P256) -> Response:
        """Отправить подпись фрагментами: заголовок total_len/offset/kind."""
        total = len(signature)
        off = 0
        last = Response(ACK, 0, 0, 0, self.max_payload, 0, 0, 0, 0, 0, 0)
        while off < total:
            chunk = signature[off:off + max(1, self.max_payload - 6)]
            payload = struct.pack("<HHBB", total, off, kind, 0) + chunk
            last = self.request(OP_SIGN, payload)
            if not last.ok:
                return last
            off += len(chunk)
        return last

    def activate(self) -> Response:
        return self.request(OP_ACTIVATE, struct.pack("<H", AUTO_SLOT))

    def verify(self, image: bytes, slot: int = 0) -> Response:
        # VERIFY не поддерживает kSlotAuto: устройство проверяет только 0/1,
        # поэтому слот обязан передать хост (после START он известен из ответа).
        payload = struct.pack("<IIHBB32s", len(image), zlib.crc32(image) & 0xFFFFFFFF,
                              slot, HASH_SHA256, 0, hashlib.sha256(image).digest())
        return self.request(OP_VERIFY, payload)

    def state(self) -> Response:
        return self.request(OP_STATE)

    def read(self, offset: int, length: int) -> tuple[Response, bytes]:
        return self._exchange(OP_READ, struct.pack("<II", offset, length))


@dataclass
class PackImage:
    image: bytes
    fw_version: int
    sha256: bytes
    crc32: int
    signature: bytes = b""
    signature_kind: int = 0


PACK_MAGIC = b"MCFP"


def validate_fw_version(fw_version: int) -> None:
    """fw_version входит в кадры .mcfp/MOLP как uint32."""
    if not isinstance(fw_version, int) or not 0 <= fw_version <= 0xFFFFFFFF:
        raise ValueError(
            f"--fw-version должен быть целым в диапазоне 0..4294967295, получено {fw_version!r}")


def pack(image: bytes, fw_version: int, signature: bytes = b"",
         signature_kind: int = SIGN_KIND_ECDSA_P256) -> bytes:
    validate_fw_version(fw_version)
    if len(image) > 0xFFFFFFFF:
        raise ValueError("образ больше 4 ГиБ и не помещается в .mcfp")
    sha = hashlib.sha256(image).digest()
    if signature:
        if len(signature) != 64:
            raise ValueError("подпись P-256 должна быть 64 байта")
        return (PACK_MAGIC + struct.pack("<HIII32sBBH", 2, fw_version, len(image),
                                         zlib.crc32(image) & 0xFFFFFFFF, sha,
                                         signature_kind, 64, 0) + signature + image)
    return (PACK_MAGIC + struct.pack("<HIII32s", 1, fw_version, len(image),
                                     zlib.crc32(image) & 0xFFFFFFFF, sha) + image)


def unpack(data: bytes) -> PackImage:
    if len(data) < 50 or data[:4] != PACK_MAGIC:
        raise ValueError("не .mcfp")
    version = struct.unpack("<H", data[4:6])[0]
    if version == 1:
        fw, size, crc, sha = struct.unpack("<III32s", data[6:50])
        header = 50
        signature, signature_kind = b"", 0
    elif version == 2:
        if len(data) < 118:
            raise ValueError("повреждённый .mcfp")
        fw, size, crc, sha, kind, siglen, _ = struct.unpack("<III32sBBH", data[6:54])
        if siglen != 64:
            raise ValueError("повреждённый .mcfp")
        signature = data[54:118]
        signature_kind = kind
        header = 118
    else:
        raise ValueError("неизвестная версия .mcfp")
    if len(data) - header != size:
        raise ValueError("повреждённый .mcfp")
    image = data[header:]
    if (zlib.crc32(image) & 0xFFFFFFFF) != crc or hashlib.sha256(image).digest() != sha:
        raise ValueError("CRC/SHA .mcfp не сошлись")
    return PackImage(image, fw, sha, crc, signature, signature_kind)


def load_image(path: str) -> PackImage:
    data = Path(path).read_bytes()
    if data[:4] == PACK_MAGIC:
        return unpack(data)
    return PackImage(data, 0, hashlib.sha256(data).digest(), zlib.crc32(data) & 0xFFFFFFFF)


# Известные USB-VID/PID отладочных интерфейсов. Автовыбор не должен
# угадывать среди произвольных COM-портов: если подходящих несколько,
# честно просим указать --port.
KNOWN_USB_IDS = {
    (0x303A, 0x1001),  # ESP32-C3 USB Serial/JTAG
    (0x303A, 0x0002),  # ESP32-S3 USB Serial/JTAG
    (0x10C4, 0xEA60),  # CP210x
    (0x1A86, 0x7523),  # CH340
    (0x1A86, 0x55D4),  # CH9102
    (0x0403, 0x6001),  # FTDI FT232
    (0x0403, 0x6010),  # FTDI FT2232
    (0x0483, 0x3748),  # ST-Link V2 (virtual COM)
    (0x0483, 0x374B),  # ST-Link V2-1
    (0x0483, 0x374E),  # ST-Link V3
}


def select_serial_port(ports: list) -> str:
    """Выбрать один порт; ports — объекты с device/vid/pid/description."""
    if not ports:
        raise RuntimeError("последовательные порты не найдены; укажите --port")
    known = [p for p in ports if (getattr(p, "vid", None), getattr(p, "pid", None)) in KNOWN_USB_IDS]
    candidates = known or list(ports)
    if len(candidates) == 1:
        return candidates[0].device
    lines = []
    for p in candidates:
        lines.append(f"  {p.device} — {getattr(p, 'description', '') or 'без описания'}")
    raise RuntimeError("найдено несколько последовательных портов; укажите --port:\n" + "\n".join(lines))


def find_serial_port() -> str:
    try:
        from serial.tools import list_ports  # type: ignore
    except ImportError as exc:
        raise RuntimeError("нужен pyserial для автовыбора порта: pip install pyserial") from exc
    return select_serial_port(list(list_ports.comports()))


def open_client(args: argparse.Namespace) -> MolpClient:
    port = getattr(args, "port", None)
    if port and port != "auto":
        return MolpClient(SerialTransport(port, args.baud), args.timeout)
    if getattr(args, "host", None):
        return MolpClient(TcpTransport(args.host, args.tcp_port, args.tls, args.cafile), args.timeout)
    return MolpClient(SerialTransport(find_serial_port(), args.baud), args.timeout)


def cmd_pack(args: argparse.Namespace) -> int:
    validate_fw_version(args.fw_version)
    img = load_image(args.image)
    out = Path(args.output)
    write_output(out, pack(img.image, args.fw_version), args.force)
    print(f"pack: {out} image={len(img.image)} fw={args.fw_version} crc=0x{img.crc32:08x}")
    return 0


def write_output(path: Path, data: bytes, force: bool) -> None:
    if path.exists() and not force:
        raise RuntimeError(f"файл {path} уже существует; укажите --force для перезаписи")
    try:
        path.write_bytes(data)
    except OSError as exc:
        raise RuntimeError(f"не удалось записать {path}: {exc}") from exc


def confirm_destructive(args: argparse.Namespace, action: str) -> None:
    """Подтвердить изменение прошивки.

    Без TTY нельзя молча соглашаться: в скриптах/CI это делало защиту
    бессмысленной. Нужен явный --yes или --non-interactive.
    """
    if getattr(args, "yes", False) or getattr(args, "non_interactive", False):
        return
    if not sys.stdin.isatty():
        raise SystemExit(
            f"{action}: нет терминала для подтверждения; "
            "укажите --yes или --non-interactive")
    try:
        answer = input(f"{action} изменит прошивку устройства. Продолжить? [y/N] ")
    except EOFError:
        answer = ""
    if answer.strip().lower() not in ("y", "yes", "д", "да"):
        raise SystemExit("отменено")


def format_progress(offset: int, total: int, started: float) -> str:
    elapsed = max(time.monotonic() - started, 1e-9)
    rate = offset / elapsed
    pct = 100 * offset // max(1, total)
    eta = (total - offset) / rate if rate > 0 else 0.0
    return (f"\r{min(pct, 100):3d}% {offset}/{total} "
            f"{rate / 1024:.1f} КиБ/с ETA {eta:.1f}с")


def readback_image(client: MolpClient, image: bytes) -> bytes:
    parts: list[bytes] = []
    offset = 0
    while offset < len(image):
        chunk_size = max(1, client.max_payload - 28)
        want = min(chunk_size, len(image) - offset)
        r, data = client.read(offset, want)
        if not r.ok:
            raise RuntimeError(f"READ at {offset}: {r.text}")
        if not data:
            raise RuntimeError(f"READ at {offset}: пустой ответ")
        parts.append(data)
        offset += len(data)
    return b"".join(parts)
def cmd_sign(args: argparse.Namespace) -> int:
    img = load_image(args.image)
    fw = args.fw_version if args.fw_version is not None else img.fw_version
    validate_fw_version(fw)
    priv = int.from_bytes(read_hex_key(args.key, 32), "big")
    if not (1 <= priv < _N):
        raise ValueError("непригодный приватный ключ")
    sig = ecdsa_sign(priv, sign_message(img.image, fw))
    out = Path(args.output)
    write_output(out, pack(img.image, fw, sig), args.force)
    print(f"sign: {out} image={len(img.image)} fw={fw} pub={derive_public_key(priv).hex()}")
    return 0


def cmd_flash(args: argparse.Namespace) -> int:
    img = load_image(args.image)
    fw = args.fw_version if args.fw_version is not None else img.fw_version
    validate_fw_version(fw)
    fw_changed = args.fw_version is not None and args.fw_version != img.fw_version
    sig = img.signature
    if args.private_key:
        priv = int.from_bytes(read_hex_key(args.private_key, 32), "big")
        if not (1 <= priv < _N):
            raise ValueError("непригодный приватный ключ")
        sig = ecdsa_sign(priv, sign_message(img.image, fw))
        if fw_changed:
            print(f"re-sign: подпись пересчитана для fw={fw}")
    elif fw_changed and sig:
        # В START уйдёт новая версия, а подпись .mcfp подписана под старую:
        # устройство отвергнет SIGN как Auth. Лучше отказать до записи.
        raise RuntimeError(
            f"--fw-version={fw} меняет подписанное поле образа (подпись для "
            f"fw={img.fw_version}); укажите --private-key для переподписи "
            "или подпишите .mcfp заново")
    if args.require_signature and not sig:
        raise RuntimeError("нужна подпись: укажите --private-key или подписанный .mcfp")
    confirm_destructive(args, "Прошивка")
    client = open_client(args)
    try:
        client.info()
        r = client.start(img.image, fw, args.resume)
        if not r.ok:
            raise RuntimeError(f"START: {r.text}")
        slot = r.slot if r.slot in (0, 1) else 0
        offset = r.next_offset
        started = time.monotonic()
        deadline = started + args.flash_timeout
        retries = 0
        print(f"start: offset={offset} max_payload={client.max_payload}")
        while offset < len(img.image):
            if time.monotonic() > deadline:
                raise TimeoutError(f"прошивка не завершилась за {args.flash_timeout:.1f} с")
            chunk = img.image[offset:offset + max(1, client.max_payload - 4)]
            try:
                r = client.data(offset, chunk)
            except TimeoutError:
                retries += 1
                if retries > args.retries:
                    raise TimeoutError(
                        f"DATA: нет ответа после {args.retries} повторов, offset={offset}")
                print(f"\rповтор DATA ({retries}/{args.retries}) на offset={offset}", end="", flush=True)
                continue
            if not r.ok and r.code == 3:  # BadOffset
                offset = r.next_offset
                retries = 0
                continue
            if not r.ok:
                raise RuntimeError(f"DATA at {offset}: {r.text}")
            if r.next_offset == offset and len(chunk) > 0:
                retries += 1
                if retries > args.retries:
                    raise RuntimeError(f"DATA: устройство не приняло блок на offset={offset}")
                continue
            offset = r.next_offset
            retries = 0
            print(format_progress(offset, len(img.image), started), end="", flush=True)
        print()
        r = client.end(img.image)
        if not r.ok:
            raise RuntimeError(f"END: {r.text}")
        end_text = r.text
        print(f"end: {end_text}")
        if sig:
            r = client.sign(sig)
            if not r.ok:
                raise RuntimeError(f"SIGN: {r.text}")
        if args.verify:
            r = client.verify(img.image, slot)
            if not r.ok:
                raise RuntimeError(f"VERIFY: {r.text}")
        if args.readback:
            got = readback_image(client, img.image)
            if got != img.image:
                diff = next((i for i, (a, b) in enumerate(zip(got, img.image)) if a != b),
                            min(len(got), len(img.image)))
                raise RuntimeError(
                    f"READBACK: образ не совпал (получено {len(got)} байт, первое отличие {diff})")
            print(f"readback: {len(got)} байт совпали")
        if args.activate:
            r = client.activate()
            if not r.ok:
                raise RuntimeError(f"ACTIVATE: {r.text}")
        print(f"done: {end_text}")
        return 0
    finally:
        client.t.close()


def cmd_verify(args: argparse.Namespace) -> int:
    img = load_image(args.image)
    if args.fw_version is not None:
        validate_fw_version(args.fw_version)
    if args.public_key:
        pub = read_hex_key(args.public_key, 64)
        if not img.signature:
            print("verify: образ не подписан")
            return 1
        if img.signature_kind != SIGN_KIND_ECDSA_P256:
            print("verify: неизвестный вид подписи")
            return 1
        fw = args.fw_version if args.fw_version is not None else img.fw_version
        ok = ecdsa_verify(pub, sign_message(img.image, fw), img.signature)
        print("verify: подпись верна" if ok else "verify: подпись не сошлась")
        return 0 if ok else 1
    client = open_client(args)
    try:
        client.info()
        slot = getattr(args, "slot", 0)
        r = client.verify(img.image, slot)
        print(f"verify: slot={slot} {r.text}")
        return 0 if r.ok else 1
    finally:
        client.t.close()


def cmd_monitor(args: argparse.Namespace) -> int:
    client = open_client(args)
    try:
        count = 0
        while args.count <= 0 or count < args.count:
            r = client.state()
            print(time.strftime("%H:%M:%S"), r.text, flush=True)
            count += 1
            if args.count > 0 and count >= args.count:
                break
            time.sleep(args.interval)
    except KeyboardInterrupt:
        return 0
    finally:
        client.t.close()


def main() -> int:
    ap = argparse.ArgumentParser(description="MCFrame MOLP v1 flasher")
    sub = ap.add_subparsers(dest="cmd", required=True)

    def fw_version_arg(text: str) -> int:
        try:
            value = int(text, 10)
        except ValueError as exc:
            raise argparse.ArgumentTypeError(
                "ожидается целое число в диапазоне 0..4294967295") from exc
        if not 0 <= value <= 0xFFFFFFFF:
            raise argparse.ArgumentTypeError(
                "ожидается целое число в диапазоне 0..4294967295")
        return value

    p = sub.add_parser("pack")
    p.add_argument("image")
    p.add_argument("-o", "--output", required=True)
    p.add_argument("--fw-version", type=fw_version_arg, default=0)
    p.add_argument("--force", action="store_true", help="перезаписать существующий -o")
    p.set_defaults(func=cmd_pack)

    def io_args(sp: argparse.ArgumentParser) -> None:
        sp.add_argument("image")
        sp.add_argument("--port")
        sp.add_argument("--baud", type=int, default=115200)
        sp.add_argument("--host")
        sp.add_argument("--tcp-port", type=int, default=3333)
        sp.add_argument("--tls", action="store_true")
        sp.add_argument("--cafile")
        sp.add_argument("--timeout", type=float, default=5.0)

    p = sub.add_parser("sign")
    p.add_argument("image")
    p.add_argument("-o", "--output", required=True)
    p.add_argument("--key", required=True, help="приватный ключ P-256 (hex или 32 байта)")
    p.add_argument("--fw-version", type=fw_version_arg, default=None)
    p.add_argument("--force", action="store_true", help="перезаписать существующий -o")
    p.set_defaults(func=cmd_sign)

    p = sub.add_parser("flash")
    io_args(p)
    p.add_argument("--fw-version", type=fw_version_arg)
    p.add_argument("--resume", action="store_true")
    p.add_argument("--verify", action="store_true")
    p.add_argument("--readback", action="store_true", help="прочитать слот обратно и сверить с файлом")
    p.add_argument("--activate", action="store_true")
    p.add_argument("--yes", action="store_true", help="не спрашивать подтверждение")
    p.add_argument("--non-interactive", action="store_true",
                   help="не спрашивать подтверждение (для скриптов; заменяет --yes)")
    p.add_argument("--retries", type=int, default=3, help="повторов DATA при таймауте")
    p.add_argument("--flash-timeout", type=float, default=120.0, help="общий лимит времени прошивки, с")
    p.add_argument("--private-key")
    p.add_argument("--require-signature", action="store_true")
    p.set_defaults(func=cmd_flash)

    p = sub.add_parser("verify")
    io_args(p)
    p.add_argument("--public-key", help="проверить подпись локально этим ключом")
    p.add_argument("--slot", type=int, choices=(0, 1), default=0,
                   help="слот для проверки на устройстве (0 или 1)")
    p.add_argument("--fw-version", type=fw_version_arg, default=None,
                   help="версия для локальной проверки подписи (по умолчанию из .mcfp)")
    p.set_defaults(func=cmd_verify)

    p = sub.add_parser("monitor")
    p.add_argument("--port")
    p.add_argument("--baud", type=int, default=115200)
    p.add_argument("--host")
    p.add_argument("--tcp-port", type=int, default=3333)
    p.add_argument("--tls", action="store_true")
    p.add_argument("--cafile")
    p.add_argument("--timeout", type=float, default=5.0)
    p.add_argument("--interval", type=float, default=1.0)
    p.add_argument("--count", type=int, default=0, help="сколько раз опросить (0 — бесконечно)")
    p.set_defaults(func=cmd_monitor)

    args = ap.parse_args()
    try:
        return int(args.func(args))
    except (RuntimeError, TimeoutError, ValueError, OSError, struct.error) as exc:
        print(f"mcflash: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
