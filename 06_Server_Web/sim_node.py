#!/usr/bin/env python3
"""Virtual STM32F407VET6 oil & gas wellhead monitoring node simulator.

Connects to an MQTT broker (default 127.0.0.1:1883, override via MQTT_HOST /
MQTT_PORT) using paho-mqtt (2.x VERSION2 API with 1.x fallback).

Simulated subsystems:
  - Analog 4-20 mA pressure transmitter (with open-circuit fault injection)
  - Temperature transmitter
  - RS485 Modbus RTU flow meter
  - Motorized wellhead valve
  - Dual-link network (ETH primary / WIFI backup)
  - W25Q64 SPI Flash offline ring buffer (8-second outage & history replay)
  - HTTP Range chunked OTA downloader with CRC32 anti-brick verification
"""

from __future__ import annotations

import json
import math
import os
import random
import re
import signal
import sys
import threading
import time
import urllib.error
import urllib.request
import zlib
from typing import Any, Dict, List, Optional

import paho.mqtt.client as mqtt

NODE_ID = "node01"
MQTT_HOST = os.environ.get("MQTT_HOST", "127.0.0.1")
MQTT_PORT = int(os.environ.get("MQTT_PORT", "1883"))
MQTT_KEEPALIVE = 30

TOPIC_TELEMETRY = f"well/{NODE_ID}/telemetry"
TOPIC_HISTORY = f"well/{NODE_ID}/history"
TOPIC_ACK = f"well/{NODE_ID}/ack"

TOPIC_CMD_CONFIG = f"well/{NODE_ID}/cmd/config"
TOPIC_CMD_OTA = f"well/{NODE_ID}/cmd/ota"
TOPIC_CMD_SIM = f"well/{NODE_ID}/cmd/sim"

OTA_CHUNK_SIZE = 2048
OTA_MAX_TOTAL_SLEEP_S = 2.0
OTA_DEFAULT_CHUNK_SLEEP_S = 0.25

PAHO_V2 = hasattr(mqtt, "CallbackAPIVersion")


def log(msg: str) -> None:
    ts = time.strftime("%Y-%m-%d %H:%M:%S", time.localtime())
    print(f"[{ts}] [SIM:{NODE_ID}] {msg}", flush=True)


def clamp(value: float, low: float, high: float) -> float:
    return max(low, min(high, value))


class WellheadNodeSimulator:
    def __init__(self, host: str, port: int) -> None:
        self.host = host
        self.port = port
        self.lock = threading.Lock()
        self.stop_event = threading.Event()
        self.connected_event = threading.Event()

        # Persisted node state (in memory)
        self.fw_ver: str = "v1.0.0"
        self.period_sec: float = 2.0
        self.pressure_high_mpa: float = 1.2
        self.temp_high_c: float = 80.0
        self.modbus_addr: int = 1
        self.valve: int = 1
        self.eth_up: bool = True
        self.link: str = "ETH"
        self.sensor_open: bool = False
        self.offline_cache: List[Dict[str, Any]] = []
        self.offline_until: float = 0.0
        self.start_time: float = time.time()

        # Internal smooth sensor walk state
        self._pressure_mpa: float = 0.70
        self._temp_c: float = 36.4
        self._flow_m3h: float = 52.0

        # Background operation guards
        self._manual_offline: bool = False
        self._offline_running: bool = False
        self._ota_running: bool = False

        self.client: mqtt.Client = self._build_mqtt_client()

    def _build_mqtt_client(self) -> mqtt.Client:
        client_id = f"stm32-{NODE_ID}-sim"
        if PAHO_V2:
            client = mqtt.Client(
                callback_api_version=mqtt.CallbackAPIVersion.VERSION2,
                client_id=client_id,
            )
            client.on_connect = self._on_connect_v2
            client.on_disconnect = self._on_disconnect_v2
        else:
            client = mqtt.Client(client_id=client_id)
            client.on_connect = self._on_connect_v1
            client.on_disconnect = self._on_disconnect_v1

        client.on_message = self._on_message
        client.reconnect_delay_set(min_delay=1, max_delay=5)
        return client

    # ------------------------------------------------------------------
    # MQTT callbacks (paho 2.x VERSION2 and 1.x fallback)
    # ------------------------------------------------------------------
    def _handle_connected(self, reason_desc: str) -> None:
        log(f"Connected to MQTT broker {self.host}:{self.port} ({reason_desc})")
        self.connected_event.set()
        for topic in (TOPIC_CMD_CONFIG, TOPIC_CMD_OTA, TOPIC_CMD_SIM):
            self.client.subscribe(topic, qos=1)
            log(f"Subscribed: {topic}")

    def _on_connect_v2(
        self,
        client: mqtt.Client,
        userdata: Any,
        flags: Any,
        reason_code: Any,
        properties: Any,
    ) -> None:
        rc_val = getattr(reason_code, "value", reason_code)
        if rc_val == 0:
            self._handle_connected(f"rc={reason_code}")
        else:
            log(f"MQTT connect rejected: reason_code={reason_code}")

    def _on_connect_v1(
        self,
        client: mqtt.Client,
        userdata: Any,
        flags: Any,
        rc: int,
    ) -> None:
        if rc == 0:
            self._handle_connected(f"rc={rc}")
        else:
            log(f"MQTT connect rejected: rc={rc}")

    def _on_disconnect_v2(
        self,
        client: mqtt.Client,
        userdata: Any,
        disconnect_flags: Any,
        reason_code: Any,
        properties: Any,
    ) -> None:
        self.connected_event.clear()
        if self._manual_offline:
            log("MQTT disconnected intentionally for offline simulation")
        else:
            log(f"MQTT disconnected (reason_code={reason_code})")

    def _on_disconnect_v1(
        self,
        client: mqtt.Client,
        userdata: Any,
        rc: int,
    ) -> None:
        self.connected_event.clear()
        if self._manual_offline:
            log("MQTT disconnected intentionally for offline simulation")
        else:
            log(f"MQTT disconnected (rc={rc})")

    def _on_message(
        self,
        client: mqtt.Client,
        userdata: Any,
        msg: mqtt.MQTTMessage,
    ) -> None:
        raw = msg.payload.decode("utf-8", errors="replace")
        try:
            payload = json.loads(raw) if raw.strip() else {}
        except json.JSONDecodeError as exc:
            log(f"Invalid JSON on {msg.topic}: {exc}")
            return

        if not isinstance(payload, dict):
            log(f"Ignoring non-object JSON on {msg.topic}")
            return

        log(f"RX {msg.topic}: {json.dumps(payload, ensure_ascii=False)}")

        # Dispatch off paho's network/callback thread to avoid mutex re-entry deadlocks
        if msg.topic == TOPIC_CMD_CONFIG:
            threading.Thread(target=self._handle_config, args=(payload,), daemon=True).start()
        elif msg.topic == TOPIC_CMD_SIM:
            threading.Thread(target=self._handle_sim, args=(payload,), daemon=True).start()
        elif msg.topic == TOPIC_CMD_OTA:
            threading.Thread(target=self._handle_ota, args=(payload,), daemon=True).start()

    # ------------------------------------------------------------------
    # Publishing helpers
    # ------------------------------------------------------------------
    def _publish_json(self, topic: str, payload: Dict[str, Any], qos: int = 1) -> bool:
        if not self.connected_event.is_set():
            return False
        data = json.dumps(payload, ensure_ascii=False)
        info = self.client.publish(topic, data, qos=qos)
        if info.rc != mqtt.MQTT_ERR_SUCCESS:
            log(f"Publish failed on {topic} (rc={info.rc})")
            return False
        return True

    def _publish_ack(
        self,
        ack_type: str,
        cmd_id: str,
        status: str,
        message: str,
        ota_progress: Optional[int] = None,
    ) -> None:
        with self.lock:
            fw_ver = self.fw_ver
        ack = {
            "node_id": NODE_ID,
            "type": ack_type,
            "cmd_id": cmd_id,
            "status": status,
            "message": message,
            "fw_ver": fw_ver,
            "ota_progress": ota_progress,
        }
        self._publish_json(TOPIC_ACK, ack, qos=1)
        log(f"TX {TOPIC_ACK}: type={ack_type} status={status} progress={ota_progress} msg={message}")

    # ------------------------------------------------------------------
    # Sensor physics & telemetry frame generation
    # ------------------------------------------------------------------
    def _build_telemetry_unlocked(
        self,
        *,
        history: bool = False,
        link_override: Optional[str] = None,
        cache_count_override: Optional[int] = None,
        ts_override: Optional[float] = None,
    ) -> Dict[str, Any]:
        # Smooth pressure walk depending on valve state
        if self.valve == 1:
            p_low, p_high = 0.55, 0.85
            target_p = 0.70
        else:
            p_low, p_high = 0.85, 1.05
            target_p = 0.95

        drift_p = (target_p - self._pressure_mpa) * 0.25 + random.uniform(-0.035, 0.035)
        self._pressure_mpa = clamp(self._pressure_mpa + drift_p, p_low, p_high)

        if self.sensor_open:
            pressure_mpa = 0.0
            pressure_ma = 0.15
            pressure_fault = "open_circuit"
        else:
            pressure_mpa = round(self._pressure_mpa, 3)
            pressure_ma = round(clamp(4.0 + (pressure_mpa / 1.0) * 16.0, 4.0, 20.0), 2)
            pressure_fault = "normal"

        # Smooth temperature walk (34 ~ 39 C)
        drift_t = (36.5 - self._temp_c) * 0.18 + random.uniform(-0.22, 0.22)
        self._temp_c = clamp(self._temp_c + drift_t, 34.0, 39.0)
        temp_c = round(self._temp_c, 2)

        # RS485 flow meter (46 ~ 58 m3/h when valve=1, 0.0 when closed)
        if self.valve == 1:
            drift_f = (52.0 - self._flow_m3h) * 0.22 + random.uniform(-1.4, 1.4)
            self._flow_m3h = clamp(self._flow_m3h + drift_f, 46.0, 58.0)
            flow_m3h = round(self._flow_m3h, 2)
        else:
            flow_m3h = 0.0

        ts = round(ts_override if ts_override is not None else time.time(), 3)
        uptime_s = int(max(0.0, ts - self.start_time))
        link = link_override if link_override is not None else self.link
        cache_count = (
            cache_count_override if cache_count_override is not None else len(self.offline_cache)
        )

        return {
            "node_id": NODE_ID,
            "ts": ts,
            "pressure_mpa": pressure_mpa,
            "pressure_ma": pressure_ma,
            "pressure_fault": pressure_fault,
            "temp_c": temp_c,
            "temp_fault": "normal",
            "valve": self.valve,
            "flow_m3h": flow_m3h,
            "rs485_ok": True,
            "link": link,
            "cache_count": cache_count,
            "fw_ver": self.fw_ver,
            "free_heap_kb": 68.4,
            "uptime_s": uptime_s,
            "history": history,
        }

    def emit_telemetry(self) -> None:
        with self.lock:
            if self._manual_offline:
                return
            frame = self._build_telemetry_unlocked(history=False)
        if self._publish_json(TOPIC_TELEMETRY, frame, qos=0):
            log(
                f"TX telemetry: P={frame['pressure_mpa']:.3f}MPa "
                f"({frame['pressure_ma']:.2f}mA {frame['pressure_fault']}) "
                f"T={frame['temp_c']:.2f}C F={frame['flow_m3h']:.2f}m3/h "
                f"V={frame['valve']} link={frame['link']} "
                f"cache={frame['cache_count']} fw={frame['fw_ver']}"
            )

    # ------------------------------------------------------------------
    # Command handlers
    # ------------------------------------------------------------------
    def _handle_config(self, payload: Dict[str, Any]) -> None:
        cmd_id = str(payload.get("cmd_id", ""))
        errors: List[str] = []
        updates: Dict[str, Any] = {}

        if "period_sec" in payload and payload["period_sec"] is not None:
            try:
                val = float(payload["period_sec"])
                if not (1.0 <= val <= 3600.0):
                    errors.append("period_sec must be in [1, 3600]")
                else:
                    updates["period_sec"] = int(val) if val.is_integer() else round(val, 2)
            except (TypeError, ValueError):
                errors.append("period_sec must be numeric")

        if "pressure_high_mpa" in payload and payload["pressure_high_mpa"] is not None:
            try:
                val = float(payload["pressure_high_mpa"])
                if not (0.1 <= val <= 10.0):
                    errors.append("pressure_high_mpa must be in [0.1, 10.0]")
                else:
                    updates["pressure_high_mpa"] = round(val, 3)
            except (TypeError, ValueError):
                errors.append("pressure_high_mpa must be numeric")

        if "temp_high_c" in payload and payload["temp_high_c"] is not None:
            try:
                val = float(payload["temp_high_c"])
                if not (20.0 <= val <= 200.0):
                    errors.append("temp_high_c must be in [20.0, 200.0]")
                else:
                    updates["temp_high_c"] = round(val, 2)
            except (TypeError, ValueError):
                errors.append("temp_high_c must be numeric")

        if "modbus_addr" in payload and payload["modbus_addr"] is not None:
            try:
                raw_addr = payload["modbus_addr"]
                if isinstance(raw_addr, bool):
                    raise ValueError("bool not allowed")
                val_f = float(raw_addr)
                if not val_f.is_integer() or not (1 <= int(val_f) <= 247):
                    errors.append("modbus_addr must be an integer in [1, 247]")
                else:
                    updates["modbus_addr"] = int(val_f)
            except (TypeError, ValueError):
                errors.append("modbus_addr must be an integer in [1, 247]")

        if errors:
            self._publish_ack("config_ack", cmd_id, "error", "; ".join(errors))
            return

        with self.lock:
            for key, value in updates.items():
                setattr(self, key, value)
            summary = (
                f"Config applied: period_sec={self.period_sec}, "
                f"pressure_high_mpa={self.pressure_high_mpa}, "
                f"temp_high_c={self.temp_high_c}, "
                f"modbus_addr={self.modbus_addr}"
            )

        self._publish_ack("config_ack", cmd_id, "ok", summary)
        self.emit_telemetry()

    def _handle_sim(self, payload: Dict[str, Any]) -> None:
        cmd_id = str(payload.get("cmd_id", ""))
        action = str(payload.get("action", "")).strip()

        if action == "toggle_valve":
            with self.lock:
                self.valve = 0 if self.valve == 1 else 1
                state_text = "OPEN (1)" if self.valve == 1 else "CLOSED (0)"
            self._publish_ack("sim_ack", cmd_id, "ok", f"Valve toggled -> {state_text}")
            self.emit_telemetry()

        elif action == "cut_eth":
            with self.lock:
                self.eth_up = False
                if not self._manual_offline:
                    self.link = "WIFI"
            self._publish_ack("sim_ack", cmd_id, "ok", "ETH link down; switched to WIFI backup")
            self.emit_telemetry()

        elif action == "restore_eth":
            with self.lock:
                self.eth_up = True
                if not self._manual_offline:
                    self.link = "ETH"
            self._publish_ack("sim_ack", cmd_id, "ok", "ETH link restored; switched back to ETH")
            self.emit_telemetry()

        elif action == "sensor_open":
            with self.lock:
                self.sensor_open = True
            self._publish_ack(
                "sim_ack", cmd_id, "ok", "Pressure sensor open-circuit fault injected (0.15 mA)"
            )
            self.emit_telemetry()

        elif action == "sensor_normal":
            with self.lock:
                self.sensor_open = False
            self._publish_ack("sim_ack", cmd_id, "ok", "Pressure sensor restored to normal 4-20 mA")
            self.emit_telemetry()

        elif action == "offline_8s":
            with self.lock:
                if self._offline_running:
                    self._publish_ack(
                        "sim_ack", cmd_id, "error", "Offline simulation already in progress"
                    )
                    return
                self._offline_running = True

            threading.Thread(
                target=self._run_offline_8s,
                args=(cmd_id,),
                daemon=True,
                name="sim-offline-8s",
            ).start()

        else:
            self._publish_ack("sim_ack", cmd_id, "error", f"Unknown sim action: {action!r}")

    def _run_offline_8s(self, cmd_id: str) -> None:
        try:
            self._publish_ack(
                "sim_ack",
                cmd_id,
                "ok",
                "Simulating 8s network outage; caching telemetry to W25Q64",
            )
            # Brief delay so ack leaves the socket before disconnect
            time.sleep(0.15)

            with self.lock:
                self._manual_offline = True
                self.link = "OFFLINE"
                self.offline_until = time.time() + 8.0

            log("Starting 8s offline outage simulation (disconnecting MQTT)")
            try:
                self.client.disconnect()
            except Exception as exc:
                log(f"Error during intentional disconnect: {exc}")
            try:
                self.client.loop_stop()
            except Exception:
                pass

            # Record 1 sample per second for 8 seconds into simulated W25Q64 buffer
            for i in range(8):
                if self.stop_event.is_set():
                    return
                with self.lock:
                    next_count = len(self.offline_cache) + 1
                    record = self._build_telemetry_unlocked(
                        history=False,
                        link_override="OFFLINE",
                        cache_count_override=next_count,
                    )
                    self.offline_cache.append(record)
                log(f"W25Q64 cached record {i + 1}/8 (cache_count={next_count})")
                self.stop_event.wait(1.0)

            # Restore link & reconnect MQTT
            with self.lock:
                self._manual_offline = False
                self.offline_until = 0.0
                self.link = "ETH" if self.eth_up else "WIFI"
                restored_link = self.link

            log(f"8s outage finished; reconnecting MQTT (link={restored_link})...")
            if not self._connect_with_retry(max_attempts=15):
                log("Failed to reconnect after offline simulation")
                return
            self.client.loop_start()
            self.connected_event.wait(timeout=5.0)

            # Replay cached records to well/node01/history at 0.25s intervals
            with self.lock:
                pending = list(self.offline_cache)
                self.offline_cache.clear()
                current_fw = self.fw_ver

            total = len(pending)
            log(f"Replaying {total} cached W25Q64 records to {TOPIC_HISTORY}...")
            for idx, rec in enumerate(pending):
                if self.stop_event.is_set():
                    return
                remaining = max(0, total - 1 - idx)
                replay_pkt = dict(rec)
                replay_pkt["history"] = True
                replay_pkt["cache_count"] = remaining
                replay_pkt["fw_ver"] = current_fw
                self._publish_json(TOPIC_HISTORY, replay_pkt, qos=1)
                log(
                    f"TX history replay {idx + 1}/{total}: ts={replay_pkt['ts']} "
                    f"cache_count={remaining}"
                )
                time.sleep(0.25)

            self.emit_telemetry()
        finally:
            with self.lock:
                self._manual_offline = False
                self._offline_running = False

    def _handle_ota(self, payload: Dict[str, Any]) -> None:
        cmd_id = str(payload.get("cmd_id", ""))
        url = str(payload.get("url", "")).strip()
        version = str(payload.get("version") or payload.get("fw_ver") or "").strip()
        expected_crc = str(payload.get("crc32", "")).strip().upper()

        if not url:
            self._publish_ack("ota_error", cmd_id, "error", "Missing firmware URL", 0)
            return
        if not version:
            self._publish_ack("ota_error", cmd_id, "error", "Missing target firmware version", 0)
            return

        with self.lock:
            if self._ota_running:
                self._publish_ack(
                    "ota_error", cmd_id, "error", "Another OTA task is already running", 0
                )
                return
            self._ota_running = True

        threading.Thread(
            target=self._run_ota_download,
            args=(cmd_id, url, version, expected_crc),
            daemon=True,
            name="sim-ota-worker",
        ).start()

    def _parse_content_range_total(self, header_value: Optional[str]) -> Optional[int]:
        if not header_value:
            return None
        match = re.search(r"/(\d+)\s*$", header_value)
        if match:
            return int(match.group(1))
        return None

    def _run_ota_download(
        self,
        cmd_id: str,
        url: str,
        version: str,
        expected_crc: str,
    ) -> None:
        try:
            log(f"Starting OTA download: version={version} url={url} expected_crc={expected_crc}")
            self._publish_ack(
                "ota_progress",
                cmd_id,
                "downloading",
                f"Starting HTTP Range download for {version}",
                0,
            )

            buf = bytearray()
            offset = 0
            total_size: Optional[int] = None
            chunk_sleep = OTA_DEFAULT_CHUNK_SLEEP_S

            while True:
                if self.stop_event.is_set():
                    return

                end = offset + OTA_CHUNK_SIZE - 1
                req = urllib.request.Request(
                    url,
                    headers={"Range": f"bytes={offset}-{end}"},
                    method="GET",
                )

                try:
                    with urllib.request.urlopen(req, timeout=10) as resp:
                        status = resp.getcode()
                        data = resp.read()
                        content_range = resp.headers.get("Content-Range")
                        content_length = resp.headers.get("Content-Length")
                except urllib.error.HTTPError as exc:
                    if exc.code == 416 and offset > 0:
                        # Reached EOF
                        break
                    raise

                if not data:
                    break

                buf.extend(data)
                offset += len(data)

                if total_size is None:
                    parsed_total = self._parse_content_range_total(content_range)
                    if parsed_total is not None:
                        total_size = parsed_total
                    elif status == 200:
                        total_size = len(data)
                    elif content_length and content_length.isdigit() and status == 200:
                        total_size = int(content_length)

                    if total_size is not None and total_size > 0:
                        est_chunks = max(1, math.ceil(total_size / OTA_CHUNK_SIZE))
                        chunk_sleep = min(
                            OTA_DEFAULT_CHUNK_SLEEP_S, OTA_MAX_TOTAL_SLEEP_S / est_chunks
                        )

                if total_size and total_size > 0:
                    pct = int(clamp(round(len(buf) * 100.0 / total_size), 0, 100))
                else:
                    pct = min(99, int(len(buf) / OTA_CHUNK_SIZE) * 10)

                self._publish_ack(
                    "ota_progress",
                    cmd_id,
                    "downloading",
                    f"Downloaded {len(buf)}/{total_size or '?'} bytes ({version})",
                    pct,
                )

                # If server ignored Range and returned 200 OK full payload, finish now
                if status == 200:
                    break
                if total_size is not None and offset >= total_size:
                    break

                time.sleep(chunk_sleep)

            actual_crc = f"{zlib.crc32(buf) & 0xFFFFFFFF:08X}"
            log(
                f"OTA download complete: {len(buf)} bytes, "
                f"actual_crc={actual_crc}, expected_crc={expected_crc or '(none)'}"
            )

            if expected_crc and actual_crc.upper() != expected_crc.upper():
                self._publish_ack(
                    "ota_error",
                    cmd_id,
                    "rejected",
                    (
                        f"CRC32 mismatch (actual={actual_crc}, expected={expected_crc}); "
                        f"anti-brick protection triggered, keeping {self.fw_ver}"
                    ),
                    None,
                )
                return

            with self.lock:
                self.fw_ver = version

            self._publish_ack(
                "ota_done",
                cmd_id,
                "ok",
                (
                    f"CRC32 verified ({actual_crc}); rebooting and Bootloader jumped "
                    f"to {version}"
                ),
                100,
            )
            self.emit_telemetry()

        except Exception as exc:
            log(f"OTA error: {exc}")
            self._publish_ack(
                "ota_error",
                cmd_id,
                "error",
                f"OTA download failed ({exc}); keeping {self.fw_ver}",
                None,
            )
        finally:
            with self.lock:
                self._ota_running = False

    # ------------------------------------------------------------------
    # Lifecycle
    # ------------------------------------------------------------------
    def _connect_with_retry(self, max_attempts: Optional[int] = None) -> bool:
        attempt = 0
        while not self.stop_event.is_set():
            attempt += 1
            try:
                self.client.connect(self.host, self.port, keepalive=MQTT_KEEPALIVE)
                return True
            except Exception as exc:
                log(
                    f"Waiting for MQTT broker {self.host}:{self.port} "
                    f"(attempt {attempt}): {exc}"
                )
                if max_attempts is not None and attempt >= max_attempts:
                    return False
                self.stop_event.wait(2.0)
        return False

    def run(self) -> None:
        log(
            f"Starting STM32F407VET6 simulator (fw={self.fw_ver}, "
            f"broker={self.host}:{self.port}, paho_v2={PAHO_V2})"
        )
        if not self._connect_with_retry():
            return

        self.client.loop_start()
        self.connected_event.wait(timeout=5.0)

        try:
            while not self.stop_event.is_set():
                if not self._manual_offline:
                    self.emit_telemetry()
                with self.lock:
                    sleep_s = max(0.5, float(self.period_sec))
                self.stop_event.wait(sleep_s)
        finally:
            log("Shutting down simulator...")
            try:
                self.client.loop_stop()
            except Exception:
                pass
            try:
                self.client.disconnect()
            except Exception:
                pass

    def stop(self) -> None:
        self.stop_event.set()


def main() -> int:
    sim = WellheadNodeSimulator(MQTT_HOST, MQTT_PORT)

    def _sig_handler(signum: int, frame: Any) -> None:
        log(f"Received signal {signum}, stopping...")
        sim.stop()

    signal.signal(signal.SIGINT, _sig_handler)
    if hasattr(signal, "SIGTERM"):
        signal.signal(signal.SIGTERM, _sig_handler)

    sim.run()
    return 0


if __name__ == "__main__":
    sys.exit(main())
