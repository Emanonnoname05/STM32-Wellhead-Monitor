"""
零依赖纯 Python asyncio 内置 MQTT 3.1.1 Broker。

支持:
- 变长 Remaining Length 编解码
- UTF-8 字符串编解码
- 通配符主题匹配 (+ / #)
- CONNECT -> CONNACK
- SUBSCRIBE -> SUBACK (授予 QoS 0/1)
- UNSUBSCRIBE -> UNSUBACK
- PUBLISH (QoS 0 / QoS 1，向发布者回复 PUBACK，并按订阅者授权 QoS 路由)
- PINGREQ -> PINGRESP
- DISCONNECT
"""

import asyncio
import logging
import struct
from dataclasses import dataclass, field
from typing import Dict, Optional, Set, Tuple

logger = logging.getLogger("mini_mqtt_broker")


# MQTT 3.1.1 控制报文类型
CONNECT = 1
CONNACK = 2
PUBLISH = 3
PUBACK = 4
SUBSCRIBE = 8
SUBACK = 9
UNSUBSCRIBE = 10
UNSUBACK = 11
PINGREQ = 12
PINGRESP = 13
DISCONNECT = 14


def encode_remaining_length(length: int) -> bytes:
    """将剩余长度编码为 MQTT 变长字节序列 (1~4 字节)。"""
    if length < 0 or length > 268435455:
        raise ValueError(f"非法的 MQTT Remaining Length: {length}")
    encoded = bytearray()
    while True:
        byte = length % 128
        length //= 128
        if length > 0:
            byte |= 0x80
        encoded.append(byte)
        if length == 0:
            break
    return bytes(encoded)


async def read_remaining_length(reader: asyncio.StreamReader) -> int:
    """从异步流中读取并解码 MQTT 变长剩余长度。"""
    multiplier = 1
    value = 0
    for _ in range(4):
        raw = await reader.readexactly(1)
        encoded_byte = raw[0]
        value += (encoded_byte & 0x7F) * multiplier
        if (encoded_byte & 0x80) == 0:
            return value
        multiplier *= 128
    raise ValueError("MQTT Remaining Length 格式错误 (超过 4 字节)")


def encode_utf8(text: str) -> bytes:
    """编码 MQTT UTF-8 字符串 (2 字节大端长度 + UTF-8 字节)。"""
    raw = text.encode("utf-8")
    return struct.pack("!H", len(raw)) + raw


def decode_utf8(data: bytes, offset: int) -> Tuple[str, int]:
    """从缓冲区解码 MQTT UTF-8 字符串，返回 (字符串, 新偏移量)。"""
    if offset + 2 > len(data):
        raise ValueError("UTF-8 字符串长度字段越界")
    (length,) = struct.unpack_from("!H", data, offset)
    offset += 2
    if offset + length > len(data):
        raise ValueError("UTF-8 字符串内容越界")
    text = data[offset : offset + length].decode("utf-8")
    return text, offset + length


def topic_matches(topic_filter: str, topic: str) -> bool:
    """按 MQTT 3.1.1 规范匹配主题过滤器 (支持 + 单级通配与 # 多级通配)。"""
    if topic_filter == topic:
        return True
    if not topic_filter:
        return False
    # MQTT 规范: 以 $ 开头的系统主题不能匹配以 + 或 # 开头的过滤器
    if topic.startswith("$") and (topic_filter.startswith("+") or topic_filter.startswith("#")):
        return False

    filter_levels = topic_filter.split("/")
    topic_levels = topic.split("/")

    f_len = len(filter_levels)
    t_len = len(topic_levels)

    i = 0
    while i < f_len:
        f_part = filter_levels[i]
        if f_part == "#":
            # # 必须位于过滤器末尾，匹配剩余零个或多个层级
            return i == f_len - 1
        if i >= t_len:
            return False
        if f_part != "+" and f_part != topic_levels[i]:
            return False
        i += 1

    return i == t_len


@dataclass(eq=False)
class _ClientSession:
    client_id: str
    writer: asyncio.StreamWriter
    subscriptions: Dict[str, int] = field(default_factory=dict)  # topic_filter -> granted_qos (0|1)
    next_packet_id: int = 1
    write_lock: asyncio.Lock = field(default_factory=asyncio.Lock)

    def alloc_packet_id(self) -> int:
        pid = self.next_packet_id
        self.next_packet_id = (self.next_packet_id % 65535) + 1
        return pid

    async def send(self, packet: bytes) -> None:
        async with self.write_lock:
            if not self.writer.is_closing():
                self.writer.write(packet)
                await self.writer.drain()


class MiniMQTTBroker:
    """轻量级嵌入式 MQTT 3.1.1 Broker。"""

    def __init__(self, host: str = "0.0.0.0", port: int = 1883):
        self.host = host
        self.port = port
        self._server: Optional[asyncio.AbstractServer] = None
        self._clients: Set[_ClientSession] = set()
        self._running = False

    @property
    def is_running(self) -> bool:
        return self._running

    async def start(self) -> None:
        """启动 TCP 监听。"""
        if self._running:
            return
        self._server = await asyncio.start_server(
            self._handle_client,
            host=self.host,
            port=self.port,
            reuse_address=True,
        )
        self._running = True
        logger.info("内置 MQTT 3.1.1 Broker 已启动，监听 %s:%d", self.host, self.port)

    async def serve_forever(self) -> None:
        """启动并持续运行直到被取消或调用 stop()。"""
        await self.start()
        if self._server is None:
            return
        try:
            async with self._server:
                await self._server.serve_forever()
        except asyncio.CancelledError:
            pass
        finally:
            await self.stop()

    async def stop(self) -> None:
        """优雅关闭 Broker 与所有客户端连接。"""
        self._running = False
        if self._server is not None:
            self._server.close()
            try:
                await self._server.wait_closed()
            except Exception:
                pass
            self._server = None

        clients = list(self._clients)
        self._clients.clear()
        for session in clients:
            try:
                if not session.writer.is_closing():
                    session.writer.close()
                    await session.writer.wait_closed()
            except Exception:
                pass
        logger.info("内置 MQTT Broker 已停止")

    async def _route_publish(self, topic: str, payload: bytes, pub_qos: int, retain: bool) -> None:
        """向所有匹配主题过滤器的订阅者转发 PUBLISH 报文。"""
        topic_bytes = encode_utf8(topic)
        # 复制快照，避免遍历时集合变化
        sessions = list(self._clients)
        for session in sessions:
            matched_qos: Optional[int] = None
            for topic_filter, sub_qos in list(session.subscriptions.items()):
                if topic_matches(topic_filter, topic):
                    if matched_qos is None or sub_qos > matched_qos:
                        matched_qos = sub_qos
            if matched_qos is None:
                continue

            deliver_qos = min(pub_qos, matched_qos, 1)
            flags = (deliver_qos << 1) | (1 if retain else 0)
            header_byte = (PUBLISH << 4) | flags

            if deliver_qos == 1:
                pid = session.alloc_packet_id()
                body = topic_bytes + struct.pack("!H", pid) + payload
            else:
                body = topic_bytes + payload

            packet = bytes([header_byte]) + encode_remaining_length(len(body)) + body
            try:
                await session.send(packet)
            except Exception:
                # 客户端异常断开时静默跳过，由其自身协程负责清理
                pass

    async def _handle_client(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        peer = writer.get_extra_info("peername")
        session = _ClientSession(client_id=f"anon-{id(writer)}", writer=writer)
        self._clients.add(session)
        try:
            while self._running:
                try:
                    fixed = await reader.readexactly(1)
                except asyncio.IncompleteReadError:
                    break

                packet_byte = fixed[0]
                packet_type = (packet_byte >> 4) & 0x0F
                flags = packet_byte & 0x0F
                remaining_len = await read_remaining_length(reader)
                payload = await reader.readexactly(remaining_len) if remaining_len > 0 else b""

                if packet_type == CONNECT:
                    self._parse_connect(session, payload)
                    # CONNACK: session_present=0, return_code=0 (Connection Accepted)
                    await session.send(b"\x20\x02\x00\x00")
                    logger.debug("MQTT 客户端连接: %s (%s)", session.client_id, peer)

                elif packet_type == PUBLISH:
                    pub_qos = (flags >> 1) & 0x03
                    retain = bool(flags & 0x01)
                    topic, offset = decode_utf8(payload, 0)
                    packet_id: Optional[int] = None
                    if pub_qos > 0:
                        if offset + 2 > len(payload):
                            raise ValueError("PUBLISH QoS>0 缺少 packet_id")
                        (packet_id,) = struct.unpack_from("!H", payload, offset)
                        offset += 2
                    msg_payload = payload[offset:]

                    if pub_qos == 1 and packet_id is not None:
                        await session.send(struct.pack("!BBH", (PUBACK << 4), 2, packet_id))

                    await self._route_publish(topic, msg_payload, pub_qos, retain)

                elif packet_type == PUBACK:
                    # 本实现不维护重传队列，收到 PUBACK 直接确认跳过
                    continue

                elif packet_type == SUBSCRIBE:
                    if len(payload) < 2:
                        raise ValueError("SUBSCRIBE 报文过短")
                    (packet_id,) = struct.unpack_from("!H", payload, 0)
                    offset = 2
                    return_codes = bytearray()
                    while offset < len(payload):
                        topic_filter, offset = decode_utf8(payload, offset)
                        if offset >= len(payload):
                            raise ValueError("SUBSCRIBE 缺少 QoS 字节")
                        req_qos = payload[offset] & 0x03
                        offset += 1
                        granted_qos = min(req_qos, 1)
                        session.subscriptions[topic_filter] = granted_qos
                        return_codes.append(granted_qos)
                    body = struct.pack("!H", packet_id) + bytes(return_codes)
                    await session.send(bytes([SUBACK << 4]) + encode_remaining_length(len(body)) + body)

                elif packet_type == UNSUBSCRIBE:
                    if len(payload) < 2:
                        raise ValueError("UNSUBSCRIBE 报文过短")
                    (packet_id,) = struct.unpack_from("!H", payload, 0)
                    offset = 2
                    while offset < len(payload):
                        topic_filter, offset = decode_utf8(payload, offset)
                        session.subscriptions.pop(topic_filter, None)
                    await session.send(struct.pack("!BBH", (UNSUBACK << 4), 2, packet_id))

                elif packet_type == PINGREQ:
                    await session.send(b"\xd0\x00")

                elif packet_type == DISCONNECT:
                    break

                else:
                    logger.debug("忽略未处理的 MQTT 报文类型: %d (%s)", packet_type, peer)

        except (asyncio.IncompleteReadError, ConnectionResetError, BrokenPipeError):
            pass
        except Exception as exc:
            logger.debug("MQTT 客户端异常断开 %s: %s", peer, exc)
        finally:
            self._clients.discard(session)
            try:
                if not writer.is_closing():
                    writer.close()
                    await writer.wait_closed()
            except Exception:
                pass
            logger.debug("MQTT 客户端已断开: %s (%s)", session.client_id, peer)

    @staticmethod
    def _parse_connect(session: _ClientSession, payload: bytes) -> None:
        """解析 CONNECT 报文，提取 client_id。"""
        if len(payload) < 6:
            return
        try:
            _proto_name, offset = decode_utf8(payload, 0)
            if offset + 4 > len(payload):
                return
            _proto_level = payload[offset]
            _connect_flags = payload[offset + 1]
            # keep_alive = payload[offset + 2 : offset + 4]
            offset += 4
            if offset < len(payload):
                client_id, offset = decode_utf8(payload, offset)
                if client_id:
                    session.client_id = client_id
        except Exception:
            pass


async def _main() -> None:
    logging.basicConfig(
        level=logging.INFO,
        format="[%(asctime)s] %(levelname)s %(name)s: %(message)s",
    )
    broker = MiniMQTTBroker(host="0.0.0.0", port=1883)
    await broker.serve_forever()


if __name__ == "__main__":
    try:
        asyncio.run(_main())
    except KeyboardInterrupt:
        print("\n内置 MQTT Broker 已退出。")
