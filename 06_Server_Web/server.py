"""
STM32 + MQTT 油气井口无线监测系统后端服务 (FastAPI + SQLite + WebSocket + 内置 MQTT Broker)。

运行方式:
    python server.py
监听地址:
    HTTP / WebSocket: http://0.0.0.0:8000
    MQTT Broker:      0.0.0.0:1883 (若未检测到外部 Broker，则自动启动内置 MiniMQTTBroker)
"""

import asyncio
import csv
import io
import json
import logging
import re
import socket
import sqlite3
import threading
import time
import uuid
import zlib
from contextlib import asynccontextmanager
from datetime import datetime
from pathlib import Path
from typing import Any, Dict, List, Optional, Set, Tuple

import paho.mqtt.client as mqtt
import uvicorn
from fastapi import FastAPI, File, Form, HTTPException, Query, Request, UploadFile, WebSocket, WebSocketDisconnect
from fastapi.responses import FileResponse, Response, StreamingResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field

from mini_mqtt_broker import MiniMQTTBroker

# ---------------------------------------------------------------------------
# 日志与路径常量
# ---------------------------------------------------------------------------
logging.basicConfig(
    level=logging.INFO,
    format="[%(asctime)s] %(levelname)s %(name)s: %(message)s",
)
logger = logging.getLogger("wellhead_server")

BASE_DIR = Path(__file__).resolve().parent
DATA_DIR = BASE_DIR / "data"
OTA_DIR = BASE_DIR / "ota_files"
STATIC_DIR = BASE_DIR / "static"
DB_PATH = DATA_DIR / "wellhead.db"

DEMO_FW_NAME = "well_v1.1.0.bin"
DEMO_FW_PATH = OTA_DIR / DEMO_FW_NAME
DEMO_FW_SIZE = 16384

MQTT_HOST = "127.0.0.1"
MQTT_PORT = 1883
ONLINE_TIMEOUT_SEC = 12.0

# MQTT 主题定义
TOPIC_TELEMETRY = "well/node01/telemetry"
TOPIC_HISTORY = "well/node01/history"
TOPIC_ACK = "well/node01/ack"
TOPIC_CMD_CONFIG = "well/node01/cmd/config"
TOPIC_CMD_OTA = "well/node01/cmd/ota"
TOPIC_CMD_SIM = "well/node01/cmd/sim"

# ---------------------------------------------------------------------------
# 全局运行状态
# ---------------------------------------------------------------------------
db_lock = threading.Lock()
ws_clients: Set[WebSocket] = set()
main_loop: Optional[asyncio.AbstractEventLoop] = None
mqtt_client: Optional[mqtt.Client] = None
builtin_broker: Optional[MiniMQTTBroker] = None
builtin_broker_task: Optional[asyncio.Task] = None

broker_mode: str = "unknown"
last_packet_time: float = 0.0
last_uptime_s: Optional[float] = None
was_online: bool = False
reconnect_count: int = 0
server_start_time: float = time.time()


# ---------------------------------------------------------------------------
# 工具函数
# ---------------------------------------------------------------------------
def is_port_open(host: str, port: int, timeout: float = 0.4) -> bool:
    """探测目标 TCP 端口是否已监听。"""
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.settimeout(timeout)
    try:
        sock.connect((host, port))
        return True
    except OSError:
        return False
    finally:
        sock.close()


def ensure_dirs_and_demo_fw() -> None:
    """创建运行目录并生成确定性演示固件 well_v1.1.0.bin (16KB)。"""
    DATA_DIR.mkdir(parents=True, exist_ok=True)
    OTA_DIR.mkdir(parents=True, exist_ok=True)
    STATIC_DIR.mkdir(parents=True, exist_ok=True)

    if not DEMO_FW_PATH.exists():
        header = b"WELLHEAD_FW_V1.1.0\x00"
        # 生成确定性载荷，便于重复验证 CRC32
        pattern = bytes((i * 37 + 13) & 0xFF for i in range(DEMO_FW_SIZE - len(header)))
        DEMO_FW_PATH.write_bytes(header + pattern)
        logger.info("已生成演示固件: %s (%d 字节)", DEMO_FW_PATH, DEMO_FW_SIZE)


def calc_crc32_hex(data: bytes) -> str:
    """计算大写 8 位十六进制 CRC32 字符串。"""
    return f"{zlib.crc32(data) & 0xFFFFFFFF:08X}"


def corrupt_crc_hex(crc_hex: str) -> str:
    """翻转 CRC32 最后一位十六进制字符，用于演示防变砖校验拒绝。"""
    last_char = crc_hex[-1].upper()
    flipped = "0" if last_char != "0" else "F"
    return crc_hex[:-1] + flipped


def sanitize_filename(filename: str) -> str:
    """清理上传文件名，防止路径穿越与非法字符。"""
    base = Path(filename).name
    safe = re.sub(r"[^A-Za-z0-9._-]", "_", base).strip("._")
    if not safe:
        safe = f"fw_{int(time.time())}.bin"
    return safe


def safe_ota_path(filename: str) -> Path:
    """校验下载文件名并确保目标路径位于 ota_files/ 目录内。"""
    if not filename or "/" in filename or "\\" in filename or ".." in filename:
        raise HTTPException(status_code=400, detail="非法文件名")
    target = (OTA_DIR / filename).resolve()
    ota_root = OTA_DIR.resolve()
    if ota_root not in target.parents:
        raise HTTPException(status_code=403, detail="禁止访问目录外文件")
    if not target.is_file():
        raise HTTPException(status_code=404, detail="固件文件不存在")
    return target


# ---------------------------------------------------------------------------
# SQLite 数据访问层
# ---------------------------------------------------------------------------
def get_conn() -> sqlite3.Connection:
    conn = sqlite3.connect(str(DB_PATH), check_same_thread=False)
    conn.row_factory = sqlite3.Row
    return conn


def init_db() -> None:
    """初始化数据库表与默认配置行。"""
    with db_lock:
        conn = get_conn()
        try:
            conn.execute(
                """
                CREATE TABLE IF NOT EXISTS telemetry (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    node_id TEXT,
                    ts REAL,
                    pressure_mpa REAL,
                    pressure_ma REAL,
                    pressure_fault INTEGER,
                    temp_c REAL,
                    temp_fault INTEGER,
                    valve INTEGER,
                    flow_m3h REAL,
                    rs485_ok INTEGER,
                    link TEXT,
                    cache_count INTEGER,
                    fw_ver TEXT,
                    free_heap_kb REAL,
                    uptime_s REAL,
                    history INTEGER,
                    received_at REAL
                )
                """
            )
            conn.execute(
                """
                CREATE TABLE IF NOT EXISTS events (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    ts REAL,
                    level TEXT,
                    source TEXT,
                    message TEXT
                )
                """
            )
            conn.execute(
                """
                CREATE TABLE IF NOT EXISTS config (
                    id INTEGER PRIMARY KEY CHECK (id = 1),
                    period_sec INTEGER NOT NULL DEFAULT 2,
                    pressure_high_mpa REAL NOT NULL DEFAULT 1.2,
                    temp_high_c REAL NOT NULL DEFAULT 80.0,
                    modbus_addr INTEGER NOT NULL DEFAULT 1,
                    updated_at REAL
                )
                """
            )
            conn.execute(
                """
                INSERT OR IGNORE INTO config (id, period_sec, pressure_high_mpa, temp_high_c, modbus_addr, updated_at)
                VALUES (1, 2, 1.2, 80.0, 1, ?)
                """,
                (time.time(),),
            )
            conn.commit()
        finally:
            conn.close()


def db_log_event(level: str, source: str, message: str) -> Dict[str, Any]:
    """写入事件日志并返回字典。"""
    ts = time.time()
    with db_lock:
        conn = get_conn()
        try:
            cur = conn.execute(
                "INSERT INTO events (ts, level, source, message) VALUES (?, ?, ?, ?)",
                (ts, level, source, message),
            )
            conn.commit()
            event_id = cur.lastrowid
        finally:
            conn.close()
    return {"id": event_id, "ts": ts, "level": level, "source": source, "message": message}


def db_get_config() -> Dict[str, Any]:
    """读取单例配置。"""
    with db_lock:
        conn = get_conn()
        try:
            row = conn.execute("SELECT * FROM config WHERE id = 1").fetchone()
            if row is None:
                return {
                    "id": 1,
                    "period_sec": 2,
                    "pressure_high_mpa": 1.2,
                    "temp_high_c": 80.0,
                    "modbus_addr": 1,
                    "updated_at": time.time(),
                }
            return dict(row)
        finally:
            conn.close()


def db_update_config(period_sec: int, pressure_high_mpa: float, temp_high_c: float, modbus_addr: int) -> Dict[str, Any]:
    """更新单例配置。"""
    now = time.time()
    with db_lock:
        conn = get_conn()
        try:
            conn.execute(
                """
                UPDATE config
                SET period_sec = ?, pressure_high_mpa = ?, temp_high_c = ?, modbus_addr = ?, updated_at = ?
                WHERE id = 1
                """,
                (period_sec, pressure_high_mpa, temp_high_c, modbus_addr, now),
            )
            conn.commit()
        finally:
            conn.close()
    return {
        "id": 1,
        "period_sec": period_sec,
        "pressure_high_mpa": pressure_high_mpa,
        "temp_high_c": temp_high_c,
        "modbus_addr": modbus_addr,
        "updated_at": now,
    }


def _parse_fault_flag(value: Any) -> int:
    """将布尔、数字或字符串故障字段规范化为 0（正常）/ 1（故障）。"""
    if value is None or value is False:
        return 0
    if isinstance(value, (int, float)):
        return 0 if value == 0 else 1
    text = str(value).strip().lower()
    if text in ("", "0", "false", "none", "ok", "normal"):
        return 0
    return 1


def db_insert_telemetry(data: Dict[str, Any], is_history: bool = False) -> Dict[str, Any]:
    """保存一条遥测/补传记录并返回规范化字典。"""
    now = time.time()
    rec = {
        "node_id": str(data.get("node_id", "node01")),
        "ts": float(data.get("ts", now)),
        "pressure_mpa": float(data.get("pressure_mpa", 0.0)),
        "pressure_ma": float(data.get("pressure_ma", 4.0)),
        "pressure_fault": _parse_fault_flag(data.get("pressure_fault", "normal")),
        "temp_c": float(data.get("temp_c", 0.0)),
        "temp_fault": _parse_fault_flag(data.get("temp_fault", "normal")),
        "valve": int(bool(data.get("valve", 0))),
        "flow_m3h": float(data.get("flow_m3h", 0.0)),
        "rs485_ok": int(bool(data.get("rs485_ok", 1))),
        "link": str(data.get("link", "ETH")),
        "cache_count": int(data.get("cache_count", 0)),
        "fw_ver": str(data.get("fw_ver", "v1.0.0")),
        "free_heap_kb": float(data.get("free_heap_kb", 0.0)),
        "uptime_s": float(data.get("uptime_s", 0.0)),
        "history": 1 if (is_history or bool(data.get("history", 0))) else 0,
        "received_at": now,
    }
    with db_lock:
        conn = get_conn()
        try:
            cur = conn.execute(
                """
                INSERT INTO telemetry (
                    node_id, ts, pressure_mpa, pressure_ma, pressure_fault,
                    temp_c, temp_fault, valve, flow_m3h, rs485_ok, link,
                    cache_count, fw_ver, free_heap_kb, uptime_s, history, received_at
                ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                (
                    rec["node_id"],
                    rec["ts"],
                    rec["pressure_mpa"],
                    rec["pressure_ma"],
                    rec["pressure_fault"],
                    rec["temp_c"],
                    rec["temp_fault"],
                    rec["valve"],
                    rec["flow_m3h"],
                    rec["rs485_ok"],
                    rec["link"],
                    rec["cache_count"],
                    rec["fw_ver"],
                    rec["free_heap_kb"],
                    rec["uptime_s"],
                    rec["history"],
                    rec["received_at"],
                ),
            )
            conn.commit()
            rec["id"] = cur.lastrowid
        finally:
            conn.close()
    return rec


def db_get_latest_telemetry() -> Optional[Dict[str, Any]]:
    with db_lock:
        conn = get_conn()
        try:
            row = conn.execute("SELECT * FROM telemetry ORDER BY id DESC LIMIT 1").fetchone()
            return dict(row) if row else None
        finally:
            conn.close()


def db_get_recent_events(limit: int = 50) -> List[Dict[str, Any]]:
    with db_lock:
        conn = get_conn()
        try:
            rows = conn.execute(
                "SELECT * FROM events ORDER BY id DESC LIMIT ?",
                (limit,),
            ).fetchall()
            return [dict(r) for r in rows]
        finally:
            conn.close()


def db_get_history(limit: int = 80) -> List[Dict[str, Any]]:
    """返回最近 limit 条遥测记录，并按 ts/id 升序排列便于前端绘图。"""
    with db_lock:
        conn = get_conn()
        try:
            rows = conn.execute(
                """
                SELECT * FROM (
                    SELECT * FROM telemetry ORDER BY id DESC LIMIT ?
                ) sub ORDER BY ts ASC, id ASC
                """,
                (limit,),
            ).fetchall()
            return [dict(r) for r in rows]
        finally:
            conn.close()


def db_get_stats(cfg: Dict[str, Any]) -> Dict[str, Any]:
    """统计总包数、历史补传数、报警数与在线率等核心指标。"""
    p_high = float(cfg.get("pressure_high_mpa", 1.2))
    t_high = float(cfg.get("temp_high_c", 80.0))
    with db_lock:
        conn = get_conn()
        try:
            total_packets = conn.execute("SELECT COUNT(*) FROM telemetry").fetchone()[0]
            history_replayed = conn.execute("SELECT COUNT(*) FROM telemetry WHERE history = 1").fetchone()[0]
            alarms_count = conn.execute(
                """
                SELECT COUNT(*) FROM telemetry
                WHERE pressure_fault = 1
                   OR temp_fault = 1
                   OR pressure_mpa >= ?
                   OR temp_c >= ?
                """,
                (p_high, t_high),
            ).fetchone()[0]
            latest_row = conn.execute("SELECT uptime_s, received_at FROM telemetry ORDER BY id DESC LIMIT 1").fetchone()
            first_row = conn.execute("SELECT received_at FROM telemetry ORDER BY id ASC LIMIT 1").fetchone()
        finally:
            conn.close()

    online = (time.time() - last_packet_time) <= ONLINE_TIMEOUT_SEC if last_packet_time > 0 else False
    uptime_s = float(latest_row["uptime_s"]) if latest_row else 0.0

    # 估算在线率：根据最近采收跨度与采样周期对比，无数据时在线显示 0%
    if total_packets == 0:
        online_rate = 0.0
    else:
        period = max(1.0, float(cfg.get("period_sec", 2)))
        span = max(period, float(latest_row["received_at"]) - float(first_row["received_at"]))
        expected = max(1.0, span / period + 1.0)
        online_rate = round(min(100.0, (total_packets / expected) * 100.0), 1)
        if not online and online_rate > 95.0:
            online_rate = round(max(0.0, online_rate - 5.0), 1)

    return {
        "total_packets": total_packets,
        "history_replayed": history_replayed,
        "reconnect_count": reconnect_count,
        "alarms_count": alarms_count,
        "online_rate": online_rate,
        "uptime_s": uptime_s,
    }


def db_get_all_telemetry_for_csv() -> List[Dict[str, Any]]:
    with db_lock:
        conn = get_conn()
        try:
            rows = conn.execute("SELECT * FROM telemetry ORDER BY ts ASC, id ASC").fetchall()
            return [dict(r) for r in rows]
        finally:
            conn.close()


# ---------------------------------------------------------------------------
# WebSocket 广播桥接
# ---------------------------------------------------------------------------
async def _broadcast_ws(message: Dict[str, Any]) -> None:
    if not ws_clients:
        return
    text = json.dumps(message, ensure_ascii=False)
    dead: List[WebSocket] = []
    for ws in list(ws_clients):
        try:
            await ws.send_text(text)
        except Exception:
            dead.append(ws)
    for ws in dead:
        ws_clients.discard(ws)


def schedule_broadcast(kind: str, payload: Any) -> None:
    """从任意线程安全地向所有 WebSocket 客户端推送消息。"""
    if main_loop is None or main_loop.is_closed():
        return
    message = {"kind": kind, "payload": payload}
    asyncio.run_coroutine_threadsafe(_broadcast_ws(message), main_loop)


def log_and_broadcast_event(level: str, source: str, message: str) -> Dict[str, Any]:
    evt = db_log_event(level, source, message)
    schedule_broadcast("event", evt)
    return evt


# ---------------------------------------------------------------------------
# MQTT 回调函数 (兼容 paho-mqtt 2.x 与 1.x)
# ---------------------------------------------------------------------------
def _handle_telemetry_message(data: Dict[str, Any], is_history: bool) -> None:
    global last_packet_time, last_uptime_s, was_online, reconnect_count

    rec = db_insert_telemetry(data, is_history=is_history)
    now = time.time()

    if not is_history:
        # 检查是否由离线恢复在线或设备重启 (uptime_s 回落)
        if last_packet_time > 0 and not was_online and (now - last_packet_time) > ONLINE_TIMEOUT_SEC:
            reconnect_count += 1
            log_and_broadcast_event("info", "link", f"节点 {rec['node_id']} 已重连上线 (累计重连 {reconnect_count} 次)")
        elif last_uptime_s is not None and rec["uptime_s"] + 1.0 < last_uptime_s:
            reconnect_count += 1
            log_and_broadcast_event("info", "node", f"节点 {rec['node_id']} 重启恢复 (固件 {rec['fw_ver']})")

        last_packet_time = now
        last_uptime_s = rec["uptime_s"]
        was_online = True
    else:
        if last_packet_time == 0:
            last_packet_time = now
            was_online = True

    # 阈值/故障报警记录
    cfg = db_get_config()
    if rec["pressure_fault"]:
        log_and_broadcast_event("error", "sensor", f"井口压力传感器故障/断线 (当前电流 {rec['pressure_ma']:.2f} mA)")
    elif rec["pressure_mpa"] >= float(cfg["pressure_high_mpa"]):
        log_and_broadcast_event(
            "warn",
            "alarm",
            f"井口压力超限报警: {rec['pressure_mpa']:.3f} MPa >= {cfg['pressure_high_mpa']:.2f} MPa",
        )

    if rec["temp_fault"]:
        log_and_broadcast_event("error", "sensor", "井口温度传感器故障")
    elif rec["temp_c"] >= float(cfg["temp_high_c"]):
        log_and_broadcast_event(
            "warn",
            "alarm",
            f"井口温度超限报警: {rec['temp_c']:.1f} ℃ >= {cfg['temp_high_c']:.1f} ℃",
        )

    schedule_broadcast("history" if is_history else "telemetry", rec)


def _handle_ack_message(data: Dict[str, Any]) -> None:
    global reconnect_count

    ack_type = str(data.get("type", data.get("ack_type", "ack")))
    ok = bool(data.get("ok", True))
    msg = str(data.get("message", json.dumps(data, ensure_ascii=False)))

    if ack_type in ("sim_ack", "ota_done"):
        if ack_type == "ota_done" and ok:
            reconnect_count += 1
        elif ack_type == "sim_ack" and data.get("action") in ("restore_eth", "offline_8s"):
            reconnect_count += 1

    level = "info" if ok else "error"
    log_and_broadcast_event(level, ack_type, msg)
    schedule_broadcast("ack", data)


def on_mqtt_connect(client: mqtt.Client, userdata: Any, flags: Any, reason_code: Any, properties: Any = None) -> None:
    rc_val = getattr(reason_code, "value", reason_code)
    if rc_val == 0:
        client.subscribe([(TOPIC_TELEMETRY, 1), (TOPIC_HISTORY, 1), (TOPIC_ACK, 1)])
        logger.info("MQTT 客户端已连接 %s:%d 并订阅节点主题", MQTT_HOST, MQTT_PORT)
        log_and_broadcast_event("info", "mqtt", f"已连接 MQTT Broker ({broker_mode}) 并订阅 well/node01/#")
    else:
        logger.error("MQTT 连接失败，返回码: %s", reason_code)


def on_mqtt_message(client: mqtt.Client, userdata: Any, message: mqtt.MQTTMessage) -> None:
    topic = message.topic
    try:
        payload_str = message.payload.decode("utf-8")
        data = json.loads(payload_str)
    except Exception as exc:
        logger.warning("解析 MQTT 消息失败 [%s]: %s", topic, exc)
        return

    try:
        if topic == TOPIC_TELEMETRY:
            _handle_telemetry_message(data, is_history=False)
        elif topic == TOPIC_HISTORY:
            _handle_telemetry_message(data, is_history=True)
        elif topic == TOPIC_ACK:
            _handle_ack_message(data)
    except Exception as exc:
        logger.exception("处理 MQTT 主题 %s 时异常: %s", topic, exc)


def create_mqtt_client() -> mqtt.Client:
    """创建 paho-mqtt 客户端（优先 2.x CallbackAPIVersion.VERSION2，兼容 1.x）。"""
    client_id = f"wellhead-server-{uuid.uuid4().hex[:6]}"
    if hasattr(mqtt, "CallbackAPIVersion"):
        client = mqtt.Client(callback_api_version=mqtt.CallbackAPIVersion.VERSION2, client_id=client_id)
        client.on_connect = on_mqtt_connect
    else:
        client = mqtt.Client(client_id=client_id)

        def _on_connect_v1(c: Any, u: Any, f: Any, rc: Any) -> None:
            on_mqtt_connect(c, u, f, rc, None)

        client.on_connect = _on_connect_v1

    client.on_message = on_mqtt_message
    return client


def publish_json(topic: str, payload: Dict[str, Any], qos: int = 1) -> None:
    if mqtt_client is None:
        raise HTTPException(status_code=503, detail="MQTT 客户端未就绪")
    raw = json.dumps(payload, ensure_ascii=False)
    info = mqtt_client.publish(topic, raw, qos=qos)
    if info.rc != mqtt.MQTT_ERR_SUCCESS:
        raise HTTPException(status_code=502, detail=f"MQTT 发布失败 (rc={info.rc})")


# ---------------------------------------------------------------------------
# FastAPI 生命周期
# ---------------------------------------------------------------------------
@asynccontextmanager
async def lifespan(app: FastAPI):
    global main_loop, builtin_broker, builtin_broker_task, broker_mode, mqtt_client

    main_loop = asyncio.get_running_loop()
    ensure_dirs_and_demo_fw()
    init_db()

    # 检测 1883 端口是否已有外部 Broker
    if is_port_open(MQTT_HOST, MQTT_PORT):
        broker_mode = "external"
        logger.info("检测到外部 MQTT Broker 已在 %s:%d 运行，跳过内置 Broker", MQTT_HOST, MQTT_PORT)
    else:
        broker_mode = "builtin"
        builtin_broker = MiniMQTTBroker(host="0.0.0.0", port=MQTT_PORT)
        await builtin_broker.start()
        builtin_broker_task = asyncio.create_task(builtin_broker.serve_forever())

    # 启动 paho-mqtt 后台线程
    mqtt_client = create_mqtt_client()
    try:
        mqtt_client.connect_async(MQTT_HOST, MQTT_PORT, keepalive=30)
        mqtt_client.loop_start()
    except Exception as exc:
        logger.error("启动 MQTT 客户端循环失败: %s", exc)

    db_log_event("info", "system", f"后端服务已启动，MQTT 模式: {broker_mode}")

    try:
        yield
    finally:
        if mqtt_client is not None:
            try:
                mqtt_client.loop_stop()
                mqtt_client.disconnect()
            except Exception:
                pass
            mqtt_client = None

        if builtin_broker is not None:
            await builtin_broker.stop()
            builtin_broker = None

        if builtin_broker_task is not None:
            builtin_broker_task.cancel()
            try:
                await builtin_broker_task
            except asyncio.CancelledError:
                pass
            builtin_broker_task = None


app = FastAPI(title="油气井口无线监测系统后端", lifespan=lifespan)

# 确保静态目录存在后再挂载
STATIC_DIR.mkdir(parents=True, exist_ok=True)
app.mount("/static", StaticFiles(directory=str(STATIC_DIR)), name="static")


# ---------------------------------------------------------------------------
# 请求体模型
# ---------------------------------------------------------------------------
class ConfigPayload(BaseModel):
    period_sec: int = Field(..., ge=1, le=60, description="上报周期 (秒)")
    pressure_high_mpa: float = Field(..., ge=0.2, le=1.6, description="高压报警阈值 (MPa)")
    temp_high_c: float = Field(..., ge=20.0, le=200.0, description="高温报警阈值 (℃)")
    modbus_addr: int = Field(..., ge=1, le=247, description="Modbus 从站地址")


class DemoOtaPayload(BaseModel):
    corrupt: bool = False


class SimPayload(BaseModel):
    action: str


ALLOWED_SIM_ACTIONS = {
    "toggle_valve",
    "cut_eth",
    "restore_eth",
    "offline_8s",
    "sensor_open",
    "sensor_normal",
}


# ---------------------------------------------------------------------------
# HTTP / WebSocket 路由
# ---------------------------------------------------------------------------
@app.get("/")
async def index() -> FileResponse:
    index_path = STATIC_DIR / "index.html"
    if not index_path.is_file():
        raise HTTPException(status_code=404, detail="前端页面 static/index.html 尚未创建")
    return FileResponse(str(index_path))


@app.get("/api/status")
async def api_status() -> Dict[str, Any]:
    global was_online
    now = time.time()
    online = (now - last_packet_time) <= ONLINE_TIMEOUT_SEC if last_packet_time > 0 else False
    if was_online and not online:
        was_online = False

    cfg = db_get_config()
    latest = db_get_latest_telemetry()
    stats = db_get_stats(cfg)
    events = db_get_recent_events(50)

    return {
        "broker_mode": broker_mode,
        "online": online,
        "latest": latest,
        "config": cfg,
        "stats": stats,
        "events": events,
    }


@app.get("/api/history")
async def api_history(limit: int = Query(default=80, ge=1, le=2000)) -> Dict[str, Any]:
    records = db_get_history(limit=limit)
    events = db_get_recent_events(50)
    return {"records": records, "events": events}


@app.get("/api/export/csv")
async def api_export_csv() -> StreamingResponse:
    rows = db_get_all_telemetry_for_csv()

    def _generate():
        buf = io.StringIO()
        # 写入 UTF-8 BOM，确保 Excel 打开中文不乱码
        buf.write("\ufeff")
        writer = csv.writer(buf)
        writer.writerow([
            "序号",
            "节点ID",
            "采集时间",
            "压力(MPa)",
            "电流(mA)",
            "压力故障",
            "温度(℃)",
            "温度故障",
            "阀门状态",
            "瞬时流量(m3/h)",
            "RS485状态",
            "链路类型",
            "缓存条数",
            "固件版本",
            "剩余堆内存(KB)",
            "运行时长(s)",
            "补传数据",
            "入库时间",
        ])
        yield buf.getvalue()
        buf.seek(0)
        buf.truncate(0)

        for r in rows:
            ts_str = datetime.fromtimestamp(r["ts"]).strftime("%Y-%m-%d %H:%M:%S")
            rx_str = datetime.fromtimestamp(r["received_at"]).strftime("%Y-%m-%d %H:%M:%S")
            writer.writerow([
                r["id"],
                r["node_id"],
                ts_str,
                f"{r['pressure_mpa']:.3f}",
                f"{r['pressure_ma']:.2f}",
                "故障" if r["pressure_fault"] else "正常",
                f"{r['temp_c']:.2f}",
                "故障" if r["temp_fault"] else "正常",
                "开启" if r["valve"] else "关闭",
                f"{r['flow_m3h']:.2f}",
                "正常" if r["rs485_ok"] else "异常",
                r["link"],
                r["cache_count"],
                r["fw_ver"],
                f"{r['free_heap_kb']:.1f}",
                f"{r['uptime_s']:.1f}",
                "是" if r["history"] else "否",
                rx_str,
            ])
            yield buf.getvalue()
            buf.seek(0)
            buf.truncate(0)

    headers = {
        "Content-Disposition": 'attachment; filename="wellhead_72h_report.csv"',
    }
    return StreamingResponse(_generate(), media_type="text/csv; charset=utf-8", headers=headers)


@app.post("/api/config")
async def api_update_config(payload: ConfigPayload) -> Dict[str, Any]:
    cfg = db_update_config(
        period_sec=payload.period_sec,
        pressure_high_mpa=payload.pressure_high_mpa,
        temp_high_c=payload.temp_high_c,
        modbus_addr=payload.modbus_addr,
    )
    cmd_id = f"cfg-{uuid.uuid4().hex[:8]}"
    cmd_msg = {
        "cmd_id": cmd_id,
        "period_sec": cfg["period_sec"],
        "pressure_high_mpa": cfg["pressure_high_mpa"],
        "temp_high_c": cfg["temp_high_c"],
        "modbus_addr": cfg["modbus_addr"],
    }
    publish_json(TOPIC_CMD_CONFIG, cmd_msg, qos=1)
    log_and_broadcast_event(
        "info",
        "config",
        f"下发参数配置 [{cmd_id}]: 周期={cfg['period_sec']}s, 高压阈值={cfg['pressure_high_mpa']}MPa, "
        f"高温阈值={cfg['temp_high_c']}℃, Modbus地址={cfg['modbus_addr']}",
    )
    schedule_broadcast("config", cfg)
    return {"ok": True, "cmd_id": cmd_id, "config": cfg}


@app.post("/api/ota/upload")
async def api_ota_upload(
    file: UploadFile = File(...),
    version: str = Form(...),
    corrupt_crc: bool = Form(False),
) -> Dict[str, Any]:
    if not file.filename:
        raise HTTPException(status_code=400, detail="未提供固件文件")

    safe_name = sanitize_filename(file.filename)
    data = await file.read()
    if not data:
        raise HTTPException(status_code=400, detail="固件文件内容为空")

    target_path = OTA_DIR / safe_name
    target_path.write_bytes(data)

    size = len(data)
    real_crc = calc_crc32_hex(data)
    send_crc = corrupt_crc_hex(real_crc) if corrupt_crc else real_crc
    cmd_id = f"ota-{uuid.uuid4().hex[:8]}"
    url = f"http://127.0.0.1:8000/api/ota/download/{safe_name}"

    cmd_msg = {
        "cmd_id": cmd_id,
        "version": version.strip(),
        "url": url,
        "size": size,
        "crc32": send_crc,
    }
    publish_json(TOPIC_CMD_OTA, cmd_msg, qos=1)
    mode_desc = "（已篡改CRC用于防变砖测试）" if corrupt_crc else ""
    log_and_broadcast_event(
        "warn" if corrupt_crc else "info",
        "ota",
        f"发起 OTA 升级 [{cmd_id}]: 文件={safe_name}, 版本={version}, 大小={size}B, CRC32={send_crc}{mode_desc}",
    )
    return {"ok": True, "cmd_id": cmd_id, "file": safe_name, "real_crc32": real_crc, "sent": cmd_msg}


@app.post("/api/ota/demo")
async def api_ota_demo(body: Optional[DemoOtaPayload] = None) -> Dict[str, Any]:
    corrupt = body.corrupt if body is not None else False
    ensure_dirs_and_demo_fw()
    data = DEMO_FW_PATH.read_bytes()
    size = len(data)
    real_crc = calc_crc32_hex(data)
    send_crc = corrupt_crc_hex(real_crc) if corrupt else real_crc
    cmd_id = f"ota-{uuid.uuid4().hex[:8]}"
    url = f"http://127.0.0.1:8000/api/ota/download/{DEMO_FW_NAME}"

    cmd_msg = {
        "cmd_id": cmd_id,
        "version": "v1.1.0",
        "url": url,
        "size": size,
        "crc32": send_crc,
    }
    publish_json(TOPIC_CMD_OTA, cmd_msg, qos=1)
    mode_desc = "（模拟CRC损坏）" if corrupt else ""
    log_and_broadcast_event(
        "warn" if corrupt else "info",
        "ota",
        f"触发演示 OTA [{cmd_id}]: {DEMO_FW_NAME} v1.1.0, 大小={size}B, CRC32={send_crc}{mode_desc}",
    )
    return {"ok": True, "cmd_id": cmd_id, "real_crc32": real_crc, "sent": cmd_msg}


def _parse_range_header(range_header: str, total_size: int) -> Tuple[int, int]:
    """解析 HTTP Range 头 (bytes=start-end)，返回闭区间 (start, end)。"""
    match = re.match(r"bytes=(\d*)-(\d*)", range_header.strip())
    if not match:
        raise HTTPException(status_code=416, detail="无效的 Range 请求头")
    start_str, end_str = match.groups()
    if start_str == "" and end_str == "":
        raise HTTPException(status_code=416, detail="空的 Range 范围")

    if start_str == "":
        # 后缀范围: bytes=-N
        suffix = int(end_str)
        if suffix <= 0:
            raise HTTPException(status_code=416, detail="Range 后缀越界")
        start = max(0, total_size - suffix)
        end = total_size - 1
    else:
        start = int(start_str)
        end = int(end_str) if end_str != "" else total_size - 1

    if start >= total_size or start < 0 or end < start:
        raise HTTPException(status_code=416, detail="Range 超出文件大小")
    end = min(end, total_size - 1)
    return start, end


@app.get("/api/ota/download/{filename}")
async def api_ota_download(filename: str, request: Request) -> Response:
    target = safe_ota_path(filename)
    data = target.read_bytes()
    total_size = len(data)
    range_header = request.headers.get("range")

    if not range_header:
        return Response(
            content=data,
            status_code=200,
            media_type="application/octet-stream",
            headers={
                "Accept-Ranges": "bytes",
                "Content-Length": str(total_size),
                "Content-Disposition": f'attachment; filename="{target.name}"',
            },
        )

    start, end = _parse_range_header(range_header, total_size)
    chunk = data[start : end + 1]
    return Response(
        content=chunk,
        status_code=206,
        media_type="application/octet-stream",
        headers={
            "Accept-Ranges": "bytes",
            "Content-Range": f"bytes {start}-{end}/{total_size}",
            "Content-Length": str(len(chunk)),
            "Content-Disposition": f'attachment; filename="{target.name}"',
        },
    )


@app.post("/api/sim")
async def api_sim(payload: SimPayload) -> Dict[str, Any]:
    action = payload.action.strip()
    if action not in ALLOWED_SIM_ACTIONS:
        raise HTTPException(
            status_code=400,
            detail=f"不支持的仿真动作: {action}，允许值: {sorted(ALLOWED_SIM_ACTIONS)}",
        )
    cmd_id = f"sim-{uuid.uuid4().hex[:8]}"
    cmd_msg = {"cmd_id": cmd_id, "action": action}
    publish_json(TOPIC_CMD_SIM, cmd_msg, qos=1)
    log_and_broadcast_event("info", "sim", f"下发仿真控制 [{cmd_id}]: {action}")
    return {"ok": True, "cmd_id": cmd_id, "action": action}


@app.websocket("/ws")
async def websocket_endpoint(ws: WebSocket) -> None:
    await ws.accept()
    ws_clients.add(ws)
    try:
        # 连接建立后立即推送一次当前状态提示
        await ws.send_text(
            json.dumps(
                {
                    "kind": "event",
                    "payload": {
                        "ts": time.time(),
                        "level": "info",
                        "source": "ws",
                        "message": f"WebSocket 实时通道已建立 (broker={broker_mode})",
                    },
                },
                ensure_ascii=False,
            )
        )
        while True:
            # 保持连接，忽略客户端发来的心跳文本
            await ws.receive_text()
    except WebSocketDisconnect:
        pass
    except Exception:
        pass
    finally:
        ws_clients.discard(ws)


if __name__ == "__main__":
    uvicorn.run(app, host="0.0.0.0", port=8000)
