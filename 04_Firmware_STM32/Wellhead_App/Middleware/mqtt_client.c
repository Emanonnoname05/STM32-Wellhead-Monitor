/**
 * @file    mqtt_client.c
 * @brief   零动态内存分配 MQTT 3.1.1 客户端及轻量 JSON 编解码实现
 *          全部收发缓冲区采用 static 固定大小数组，确保 72 小时无内存泄漏
 */
#include "mqtt_client.h"
#include "net_manager.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MQTT_TX_BUF_SIZE        768U
#define MQTT_RX_BUF_SIZE        768U

/* MQTT 3.1.1 固定报头类型 */
#define MQTT_PKT_CONNECT        0x10U
#define MQTT_PKT_CONNACK        0x20U
#define MQTT_PKT_PUBLISH        0x30U
#define MQTT_PKT_PUBACK         0x40U
#define MQTT_PKT_SUBSCRIBE      0x82U
#define MQTT_PKT_SUBACK         0x90U
#define MQTT_PKT_PINGREQ        0xC0U
#define MQTT_PKT_PINGRESP       0xD0U

static uint8_t  s_tx_buf[MQTT_TX_BUF_SIZE];
static uint8_t  s_rx_buf[MQTT_RX_BUF_SIZE];
static uint16_t s_rx_len = 0U;
static uint16_t s_packet_id = 1U;

static void mqtt_stream_reset(void)
{
    s_rx_len = 0U;
}

static void mqtt_stream_consume(uint16_t n)
{
    if (n >= s_rx_len) {
        s_rx_len = 0U;
        return;
    }
    if (n > 0U) {
        memmove(s_rx_buf, &s_rx_buf[n], (size_t)(s_rx_len - n));
        s_rx_len = (uint16_t)(s_rx_len - n);
    }
}

/* 从底层 TCP 流追加数据到静态接收缓冲区，返回本次新增字节数（<0 表示断链） */
static int mqtt_stream_fill(uint32_t timeout_ms)
{
    uint16_t space;
    int      got;

    if (s_rx_len >= MQTT_RX_BUF_SIZE) {
        return 0;
    }
    space = (uint16_t)(MQTT_RX_BUF_SIZE - s_rx_len);
    got = NetMgr_Recv(&s_rx_buf[s_rx_len], space, timeout_ms);
    if (got > 0) {
        s_rx_len = (uint16_t)(s_rx_len + (uint16_t)got);
    }
    return got;
}

/* 编码 MQTT 可变字节剩余长度字段，返回占用字节数 (1~4) */
static uint8_t mqtt_encode_rem_len(uint8_t *dst, uint32_t len)
{
    uint8_t count = 0U;
    do {
        uint8_t byte = (uint8_t)(len % 128U);
        len /= 128U;
        if (len > 0U) {
            byte |= 0x80U;
        }
        dst[count++] = byte;
    } while (len > 0U && count < 4U);
    return count;
}

/*
 * 检查 s_rx_buf 头部是否已构成一条完整 MQTT 报文：
 *   返回  1 : 完整帧，已填充 out_hdr/out_len_bytes/out_rem_len/out_total_len
 *   返回  0 : 数据尚未收全，需要继续等待
 *   返回 -1 : 协议格式错误或报文超过缓冲区上限
 */
static int mqtt_peek_frame(uint8_t *out_hdr, uint8_t *out_len_bytes, uint32_t *out_rem_len, uint32_t *out_total_len)
{
    uint32_t mul   = 1U;
    uint32_t value = 0U;
    uint8_t  idx   = 0U;

    if (s_rx_len < 2U) {
        return 0;
    }

    while (idx < 4U) {
        if ((uint16_t)(1U + idx) >= s_rx_len) {
            return 0; /* 剩余长度字段尚未收全 */
        }
        uint8_t byte = s_rx_buf[1U + idx];
        idx++;
        value += (uint32_t)(byte & 0x7FU) * mul;
        if ((byte & 0x80U) == 0U) {
            uint32_t total = 1U + (uint32_t)idx + value;
            if (total > MQTT_RX_BUF_SIZE) {
                return -1;
            }
            if (s_rx_len < total) {
                return 0; /* 载荷尚未收全 */
            }
            *out_hdr       = s_rx_buf[0];
            *out_len_bytes = idx;
            *out_rem_len   = value;
            *out_total_len = total;
            return 1;
        }
        mul *= 128U;
    }
    return -1; /* 超过 4 字节剩余长度，非法报文 */
}

static uint16_t mqtt_next_pid(void)
{
    uint16_t pid = s_packet_id++;
    if (s_packet_id == 0U) {
        s_packet_id = 1U;
    }
    return pid;
}

static uint16_t mqtt_write_str(uint8_t *dst, const char *str)
{
    uint16_t slen = (uint16_t)strlen(str);
    dst[0] = (uint8_t)(slen >> 8);
    dst[1] = (uint8_t)(slen & 0xFFU);
    memcpy(&dst[2], str, slen);
    return (uint16_t)(2U + slen);
}

static const char *link_to_str(uint8_t link)
{
    if (link == (uint8_t)NET_LINK_ETH) {
        return "ETH";
    }
    if (link == (uint8_t)NET_LINK_WIFI) {
        return "WIFI";
    }
    return "OFFLINE";
}

bool MQTT_Connect(const char *client_id)
{
    const char *cid = (client_id != NULL && client_id[0] != '\0') ? client_id : "wellhead-node01";
    uint16_t cid_len = (uint16_t)strlen(cid);
    uint32_t rem_len = 10U + 2U + cid_len;
    uint16_t pos = 0U;
    int      rx_len;

    if ((rem_len + 5U) > MQTT_TX_BUF_SIZE) {
        return false;
    }

    s_tx_buf[pos++] = MQTT_PKT_CONNECT;
    pos += mqtt_encode_rem_len(&s_tx_buf[pos], rem_len);

    /* 可变报头：协议名 MQTT、协议级别 4 (3.1.1)、CleanSession=1、KeepAlive=30s */
    s_tx_buf[pos++] = 0x00U;
    s_tx_buf[pos++] = 0x04U;
    s_tx_buf[pos++] = 'M';
    s_tx_buf[pos++] = 'Q';
    s_tx_buf[pos++] = 'T';
    s_tx_buf[pos++] = 'T';
    s_tx_buf[pos++] = 0x04U;
    s_tx_buf[pos++] = 0x02U;
    s_tx_buf[pos++] = (uint8_t)(MQTT_KEEPALIVE_SEC >> 8);
    s_tx_buf[pos++] = (uint8_t)(MQTT_KEEPALIVE_SEC & 0xFFU);

    /* 载荷：Client Identifier */
    pos += mqtt_write_str(&s_tx_buf[pos], cid);

    if (!NetMgr_Send(s_tx_buf, pos)) {
        return false;
    }

    mqtt_stream_reset();
    rx_len = mqtt_stream_fill(3000U);
    while (rx_len >= 0 && s_rx_len < 4U) {
        rx_len = mqtt_stream_fill(500U);
        if (rx_len <= 0) {
            break;
        }
    }
    if (s_rx_len >= 4U && s_rx_buf[0] == MQTT_PKT_CONNACK && s_rx_buf[1] == 0x02U && s_rx_buf[3] == 0x00U) {
        mqtt_stream_consume(4U);
        App_Log("[MQTT] 连接 Broker 成功 (client_id=%s)", cid);
        return true;
    }

    App_Log("[MQTT] CONNACK 异常 (rx=%u b0=0x%02X rc=0x%02X)",
            (unsigned)s_rx_len, (s_rx_len > 0U) ? s_rx_buf[0] : 0U, (s_rx_len >= 4U) ? s_rx_buf[3] : 0xFFU);
    mqtt_stream_reset();
    return false;
}

bool MQTT_Subscribe(const char *topic, uint8_t qos)
{
    uint16_t tlen;
    uint32_t rem_len;
    uint16_t pos = 0U;
    uint16_t pid;
    int      rx_len;

    if (topic == NULL || topic[0] == '\0') {
        return false;
    }
    if (qos > 1U) {
        qos = 1U;
    }

    tlen    = (uint16_t)strlen(topic);
    rem_len = 2U + 2U + tlen + 1U;
    if ((rem_len + 5U) > MQTT_TX_BUF_SIZE) {
        return false;
    }

    pid = mqtt_next_pid();
    s_tx_buf[pos++] = MQTT_PKT_SUBSCRIBE;
    pos += mqtt_encode_rem_len(&s_tx_buf[pos], rem_len);
    s_tx_buf[pos++] = (uint8_t)(pid >> 8);
    s_tx_buf[pos++] = (uint8_t)(pid & 0xFFU);
    pos += mqtt_write_str(&s_tx_buf[pos], topic);
    s_tx_buf[pos++] = qos;

    if (!NetMgr_Send(s_tx_buf, pos)) {
        return false;
    }

    {
        uint32_t start_tick = HAL_GetTick();
        while ((HAL_GetTick() - start_tick) < 2000U) {
            uint8_t  hdr = 0U, lb = 0U;
            uint32_t rl = 0U, total = 0U;
            int      st = mqtt_peek_frame(&hdr, &lb, &rl, &total);

            if (st == 1) {
                if ((hdr & 0xF0U) == MQTT_PKT_SUBACK && rl == 3U && total == 5U) {
                    uint16_t rx_pid = (uint16_t)(((uint16_t)s_rx_buf[2] << 8) | s_rx_buf[3]);
                    uint8_t  rc     = s_rx_buf[4];
                    mqtt_stream_consume((uint16_t)total);
                    if (rx_pid == pid && rc != 0x80U) {
                        App_Log("[MQTT] 订阅成功: %s (QoS=%u)", topic, qos);
                        return true;
                    }
                    App_Log("[MQTT] 订阅被拒绝: %s (pid=%u/%u rc=0x%02X)", topic, rx_pid, pid, rc);
                    return false;
                }
                if ((hdr & 0xF0U) == MQTT_PKT_PUBLISH) {
                    /* 保留先到的下行 PUBLISH，避免丢失控制指令 */
                    break;
                }
                mqtt_stream_consume((uint16_t)total);
                continue;
            }
            if (st < 0) {
                mqtt_stream_reset();
                return false;
            }
            rx_len = mqtt_stream_fill(200U);
            if (rx_len < 0) {
                return false;
            }
        }
    }

    App_Log("[MQTT] 订阅超时: %s (buf=%u)", topic, (unsigned)s_rx_len);
    return false;
}

bool MQTT_Publish(const char *topic, const char *payload, uint16_t len, uint8_t qos)
{
    uint16_t tlen;
    uint32_t rem_len;
    uint16_t pos = 0U;
    uint16_t pid = 0U;
    uint8_t  header;

    if (topic == NULL || payload == NULL) {
        return false;
    }
    if (qos > 1U) {
        qos = 1U;
    }

    tlen    = (uint16_t)strlen(topic);
    rem_len = 2U + tlen + ((qos > 0U) ? 2U : 0U) + len;
    if ((rem_len + 5U) > MQTT_TX_BUF_SIZE) {
        App_Log("[MQTT] PUBLISH 报文超长 (%lu B)", (unsigned long)rem_len);
        return false;
    }

    header = (uint8_t)(MQTT_PKT_PUBLISH | (uint8_t)(qos << 1));
    s_tx_buf[pos++] = header;
    pos += mqtt_encode_rem_len(&s_tx_buf[pos], rem_len);
    pos += mqtt_write_str(&s_tx_buf[pos], topic);

    if (qos > 0U) {
        pid = mqtt_next_pid();
        s_tx_buf[pos++] = (uint8_t)(pid >> 8);
        s_tx_buf[pos++] = (uint8_t)(pid & 0xFFU);
    }

    if (len > 0U) {
        memcpy(&s_tx_buf[pos], payload, len);
        pos += len;
    }

    if (!NetMgr_Send(s_tx_buf, pos)) {
        return false;
    }

    if (qos == 1U) {
        /* 通过流缓冲区等待对应 pid 的 PUBACK；若遇到先到的下行 PUBLISH 则保留不丢弃 */
        uint32_t start_tick = HAL_GetTick();
        while ((HAL_GetTick() - start_tick) < 200U) {
            uint8_t  hdr = 0U, lb = 0U;
            uint32_t rl = 0U, total = 0U;
            int      st = mqtt_peek_frame(&hdr, &lb, &rl, &total);

            if (st == 1) {
                if ((hdr & 0xF0U) == MQTT_PKT_PUBACK && rl == 2U && total == 4U) {
                    uint16_t rx_pid = (uint16_t)(((uint16_t)s_rx_buf[2] << 8) | s_rx_buf[3]);
                    mqtt_stream_consume((uint16_t)total);
                    if (rx_pid == pid) {
                        break;
                    }
                    continue;
                }
                if ((hdr & 0xF0U) == MQTT_PKT_PUBLISH) {
                    break;
                }
                mqtt_stream_consume((uint16_t)total);
                continue;
            }
            if (st < 0) {
                mqtt_stream_reset();
                break;
            }
            if (mqtt_stream_fill(50U) < 0) {
                return false;
            }
        }
    }
    return true;
}

bool MQTT_Ping(void)
{
    static const uint8_t pingreq[2] = { MQTT_PKT_PINGREQ, 0x00U };
    uint32_t start_tick = HAL_GetTick();

    if (!NetMgr_Send(pingreq, 2U)) {
        return false;
    }
    while ((HAL_GetTick() - start_tick) < 1500U) {
        uint8_t  hdr = 0U, lb = 0U;
        uint32_t rl = 0U, total = 0U;
        int      st = mqtt_peek_frame(&hdr, &lb, &rl, &total);

        if (st == 1) {
            if ((hdr & 0xF0U) == MQTT_PKT_PINGRESP && rl == 0U && total == 2U) {
                mqtt_stream_consume(2U);
                return true;
            }
            if ((hdr & 0xF0U) == MQTT_PKT_PUBLISH) {
                /* 下行 PUBLISH 先到，说明链路存活且避免丢弃控制帧 */
                return true;
            }
            mqtt_stream_consume((uint16_t)total);
            continue;
        }
        if (st < 0) {
            mqtt_stream_reset();
            return false;
        }
        if (mqtt_stream_fill(200U) < 0) {
            return false;
        }
    }
    return false;
}

bool MQTT_Poll(char *out_topic, uint16_t topic_max, char *out_payload, uint16_t payload_max)
{
    bool tried_fill = false;

    if (out_topic == NULL || out_payload == NULL || topic_max == 0U || payload_max == 0U) {
        return false;
    }

    for (;;) {
        uint8_t  hdr = 0U, len_bytes = 0U;
        uint32_t rem_len = 0U, total_len = 0U;
        int      st = mqtt_peek_frame(&hdr, &len_bytes, &rem_len, &total_len);

        if (st == 0) {
            if (tried_fill) {
                return false; /* 不完整帧留在 s_rx_buf 等待下次补齐 */
            }
            tried_fill = true;
            if (mqtt_stream_fill(50U) <= 0) {
                return false;
            }
            continue;
        }

        if (st < 0) {
            App_Log("[MQTT] 丢弃畸形或超长接收帧 (buf=%u)", (unsigned)s_rx_len);
            mqtt_stream_reset();
            return false;
        }

        /* 收到完整报文：若非 PUBLISH（如 PINGRESP/PUBACK/SUBACK），精确消费后继续检查后续报文 */
        uint8_t pkt_type = (uint8_t)(hdr & 0xF0U);
        if (pkt_type != MQTT_PKT_PUBLISH) {
            mqtt_stream_consume((uint16_t)total_len);
            continue;
        }

        uint8_t  qos = (uint8_t)((hdr >> 1) & 0x03U);
        uint32_t pos = (uint32_t)1U + (uint32_t)len_bytes;
        uint32_t pkt_end = total_len;
        uint16_t topic_len;
        uint16_t copy_len;
        uint32_t pay_len;

        if ((pos + 2U) > pkt_end) {
            mqtt_stream_consume((uint16_t)total_len);
            continue;
        }

        topic_len = (uint16_t)(((uint16_t)s_rx_buf[pos] << 8) | s_rx_buf[pos + 1U]);
        pos += 2U;
        if ((pos + topic_len) > pkt_end) {
            mqtt_stream_consume((uint16_t)total_len);
            continue;
        }

        copy_len = (topic_len < (uint16_t)(topic_max - 1U)) ? topic_len : (uint16_t)(topic_max - 1U);
        memcpy(out_topic, &s_rx_buf[pos], copy_len);
        out_topic[copy_len] = '\0';
        pos += topic_len;

        /* 若 QoS == 1，回发 PUBACK (0x40 0x02 pidH pidL) */
        if (qos == 1U) {
            uint8_t puback[4];
            if ((pos + 2U) > pkt_end) {
                mqtt_stream_consume((uint16_t)total_len);
                continue;
            }
            puback[0] = MQTT_PKT_PUBACK;
            puback[1] = 0x02U;
            puback[2] = s_rx_buf[pos];
            puback[3] = s_rx_buf[pos + 1U];
            pos += 2U;
            (void)NetMgr_Send(puback, 4U);
        } else if (qos == 2U) {
            if ((pos + 2U) > pkt_end) {
                mqtt_stream_consume((uint16_t)total_len);
                continue;
            }
            pos += 2U;
        }

        /* 严格按 rem_len 计算 payload 长度，防止粘包污染 */
        pay_len = (pos <= pkt_end) ? (pkt_end - pos) : 0U;
        copy_len = (pay_len < (uint32_t)(payload_max - 1U)) ? (uint16_t)pay_len : (uint16_t)(payload_max - 1U);
        if (copy_len > 0U) {
            memcpy(out_payload, &s_rx_buf[pos], copy_len);
        }
        out_payload[copy_len] = '\0';

        mqtt_stream_consume((uint16_t)total_len);
        return true;
    }
}

int MQTT_FormatTelemetryJson(const WellRecord_t *rec, char *buf, uint16_t buf_size)
{
    const char *p_fault;
    const char *t_fault;
    float       free_heap_kb;

    if (rec == NULL || buf == NULL || buf_size == 0U) {
        return -1;
    }

    if (rec->pressure_fault == (uint8_t)PRESS_FAULT_OPEN) {
        p_fault = "open";
    } else if (rec->pressure_fault == (uint8_t)PRESS_FAULT_SHORT) {
        p_fault = "short";
    } else {
        p_fault = "normal";
    }

    t_fault = (rec->temp_fault == (uint8_t)TEMP_FAULT_OPEN) ? "open" : "normal";
    free_heap_kb = (float)rec->free_heap_kb10 / 10.0f;

    int n = snprintf(
        buf, buf_size,
        "{"
        "\"node_id\":\"%s\","
        "\"ts\":%lu,"
        "\"pressure_mpa\":%.3f,"
        "\"pressure_ma\":%.2f,"
        "\"pressure_fault\":\"%s\","
        "\"temp_c\":%.2f,"
        "\"temp_fault\":\"%s\","
        "\"valve\":%u,"
        "\"flow_m3h\":%.2f,"
        "\"rs485_ok\":%u,"
        "\"link\":\"%s\","
        "\"cache_count\":%u,"
        "\"fw_ver\":\"%s\","
        "\"free_heap_kb\":%.1f,"
        "\"uptime_s\":%lu,"
        "\"history\":%u"
        "}",
        NODE_ID_STR,
        (unsigned long)rec->ts,
        (double)rec->pressure_mpa,
        (double)rec->pressure_ma,
        p_fault,
        (double)rec->temp_c,
        t_fault,
        (unsigned)rec->valve,
        (double)rec->flow_m3h,
        (unsigned)rec->rs485_ok,
        link_to_str(rec->link),
        (unsigned)rec->cache_count,
        FW_VERSION_STR,
        (double)free_heap_kb,
        (unsigned long)rec->uptime_s,
        (unsigned)rec->history
    );
    return (n > 0 && n < (int)buf_size) ? n : -1;
}

int MQTT_FormatAckJson(const char *type,
                       const char *cmd_id,
                       const char *status,
                       const char *message,
                       int ota_progress,
                       char *buf,
                       uint16_t buf_size)
{
    bool ok = true;

    if (buf == NULL || buf_size == 0U) {
        return -1;
    }
    if (status != NULL && (strcmp(status, "error") == 0 || strcmp(status, "fail") == 0 || strcmp(status, "reject") == 0)) {
        ok = false;
    }

    int n = snprintf(
        buf, buf_size,
        "{"
        "\"type\":\"%s\","
        "\"cmd_id\":\"%s\","
        "\"ok\":%s,"
        "\"status\":\"%s\","
        "\"message\":\"%s\","
        "\"ota_progress\":%d"
        "}",
        (type != NULL) ? type : "ack",
        (cmd_id != NULL) ? cmd_id : "",
        ok ? "true" : "false",
        (status != NULL) ? status : "ok",
        (message != NULL) ? message : "",
        ota_progress
    );
    return (n > 0 && n < (int)buf_size) ? n : -1;
}

/* 轻量级 JSON 字段提取辅助函数（零动态内存分配） */
static const char *json_find_key(const char *json, const char *key)
{
    size_t      klen = strlen(key);
    const char *search = json;

    while ((search = strstr(search, key)) != NULL) {
        const char *p = search + klen;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            p++;
        }
        if (*p == ':') {
            p++;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
                p++;
            }
            return p;
        }
        search = p;
    }
    return NULL;
}

static bool json_get_str(const char *json, const char *key, char *out, uint16_t out_max)
{
    const char *p;
    const char *end;
    uint16_t    len;

    if (json == NULL || key == NULL || out == NULL || out_max == 0U) {
        return false;
    }
    p = json_find_key(json, key);
    if (p == NULL || *p != '"') {
        return false;
    }
    p++;
    end = strchr(p, '"');
    if (end == NULL) {
        return false;
    }
    len = (uint16_t)(end - p);
    if (len >= out_max) {
        len = (uint16_t)(out_max - 1U);
    }
    memcpy(out, p, len);
    out[len] = '\0';
    return true;
}

static bool json_get_u32(const char *json, const char *key, uint32_t *out)
{
    const char *p;
    char       *endptr = NULL;
    unsigned long val;

    if (json == NULL || key == NULL || out == NULL) {
        return false;
    }
    p = json_find_key(json, key);
    if (p == NULL) {
        return false;
    }
    val = strtoul(p, &endptr, 10);
    if (endptr == p) {
        return false;
    }
    *out = (uint32_t)val;
    return true;
}

static bool json_get_float(const char *json, const char *key, float *out)
{
    const char *p;
    char       *endptr = NULL;
    double      val;

    if (json == NULL || key == NULL || out == NULL) {
        return false;
    }
    p = json_find_key(json, key);
    if (p == NULL) {
        return false;
    }
    val = strtod(p, &endptr);
    if (endptr == p) {
        return false;
    }
    *out = (float)val;
    return true;
}

bool MQTT_ParseConfigJson(const char *json, SysConfig_t *cfg, char *out_cmd_id, uint16_t cmd_id_max)
{
    uint32_t u32_val = 0U;
    float    f_val   = 0.0f;
    bool     updated = false;

    if (json == NULL || cfg == NULL) {
        return false;
    }

    if (out_cmd_id != NULL && cmd_id_max > 0U) {
        out_cmd_id[0] = '\0';
        (void)json_get_str(json, "\"cmd_id\"", out_cmd_id, cmd_id_max);
    }

    if (json_get_u32(json, "\"period_sec\"", &u32_val)) {
        if (u32_val >= 1U && u32_val <= 60U) {
            cfg->period_sec = (uint16_t)u32_val;
            updated = true;
        }
    }
    if (json_get_float(json, "\"pressure_high_mpa\"", &f_val)) {
        if (f_val >= 0.2f && f_val <= 1.6f) {
            cfg->pressure_high_mpa = f_val;
            updated = true;
        }
    }
    if (json_get_float(json, "\"temp_high_c\"", &f_val)) {
        if (f_val >= 20.0f && f_val <= 200.0f) {
            cfg->temp_high_c = f_val;
            updated = true;
        }
    }
    if (json_get_u32(json, "\"modbus_addr\"", &u32_val)) {
        if (u32_val >= 1U && u32_val <= 247U) {
            cfg->modbus_addr = (uint8_t)u32_val;
            updated = true;
        }
    }
    if (json_get_str(json, "\"broker_ip\"", cfg->broker_ip, (uint16_t)sizeof(cfg->broker_ip))) {
        updated = true;
    }
    if (json_get_u32(json, "\"broker_port\"", &u32_val) && u32_val > 0U && u32_val <= 65535U) {
        cfg->broker_port = (uint16_t)u32_val;
        updated = true;
    }
    if (json_get_str(json, "\"wifi_ssid\"", cfg->wifi_ssid, (uint16_t)sizeof(cfg->wifi_ssid))) {
        updated = true;
    }
    if (json_get_str(json, "\"wifi_pass\"", cfg->wifi_pass, (uint16_t)sizeof(cfg->wifi_pass))) {
        updated = true;
    }

    return updated;
}

bool MQTT_ParseOtaJson(const char *json, OtaCmd_t *out_cmd)
{
    if (json == NULL || out_cmd == NULL) {
        return false;
    }
    memset(out_cmd, 0, sizeof(OtaCmd_t));

    (void)json_get_str(json, "\"cmd_id\"", out_cmd->cmd_id, (uint16_t)sizeof(out_cmd->cmd_id));
    (void)json_get_str(json, "\"version\"", out_cmd->version, (uint16_t)sizeof(out_cmd->version));

    if (!json_get_str(json, "\"url\"", out_cmd->url, (uint16_t)sizeof(out_cmd->url))) {
        return false;
    }
    if (!json_get_u32(json, "\"size\"", &out_cmd->size) || out_cmd->size == 0U ||
        out_cmd->size > INT_FLASH_APP_MAX_SIZE) {
        return false;
    }

    /* 兼容 server.py 的 "crc32" 字段与备用 "crc32_hex" 字段 */
    if (!json_get_str(json, "\"crc32\"", out_cmd->crc32_hex, (uint16_t)sizeof(out_cmd->crc32_hex))) {
        if (!json_get_str(json, "\"crc32_hex\"", out_cmd->crc32_hex, (uint16_t)sizeof(out_cmd->crc32_hex))) {
            return false;
        }
    }

    return true;
}
