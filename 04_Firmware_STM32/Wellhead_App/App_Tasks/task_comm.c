/**
 * @file    task_comm.c
 * @brief   双链路网络通信、MQTT 遥测上报、离线补传与下行配置/OTA 任务实现
 */
#include "task_comm.h"
#include "net_manager.h"
#include "mqtt_client.h"
#include "ring_cache.h"
#include "sys_config.h"
#include "ota_downloader.h"
#include <string.h>

#define MQTT_CLIENT_ID            "wellhead-node01"
#define TOPIC_TELEMETRY           "well/node01/telemetry"
#define TOPIC_HISTORY             "well/node01/history"
#define TOPIC_CMD_CONFIG          "well/node01/cmd/config"
#define TOPIC_CMD_OTA             "well/node01/cmd/ota"
#define TOPIC_ACK                 "well/node01/ack"

#define COMM_CYCLE_DELAY_MS       (100U)
#define MQTT_PING_INTERVAL_MS     (15000U)
#define MQTT_RECONNECT_GAP_MS     (3000U)

#define COMM_JSON_BUF_SIZE        (512U)
#define COMM_TOPIC_BUF_SIZE       (96U)
#define COMM_PAYLOAD_BUF_SIZE     (512U)

static TaskHandle_t s_comm_task_handle = NULL;
static bool         s_mqtt_connected   = false;
static char         s_json_buf[COMM_JSON_BUF_SIZE];
static char         s_rx_topic[COMM_TOPIC_BUF_SIZE];
static char         s_rx_payload[COMM_PAYLOAD_BUF_SIZE];

/**
 * @brief  OTA 执行过程进度/状态回调，回发 ACK 并刷新全局进度
 */
static void comm_ota_status_cb(const char *type,
                               const char *cmd_id,
                               const char *status,
                               const char *msg,
                               int progress)
{
    int len;

    if (progress < 0) {
        progress = 0;
    } else if (progress > 100) {
        progress = 100;
    }
    g_ota_progress = (uint8_t)progress;

    if (g_wdg_events != NULL) {
        (void)xEventGroupSetBits(g_wdg_events, WDG_BIT_COMM);
    }

    if (!s_mqtt_connected) {
        return;
    }

    len = MQTT_FormatAckJson((type != NULL) ? type : "ota_progress",
                             (cmd_id != NULL) ? cmd_id : "",
                             (status != NULL) ? status : "downloading",
                             (msg != NULL) ? msg : "",
                             progress,
                             s_json_buf,
                             sizeof(s_json_buf));
    if (len > 0) {
        (void)MQTT_Publish(TOPIC_ACK, s_json_buf, (uint16_t)len, 0U);
    }
}

/**
 * @brief  处理下行远程参数配置指令
 */
static void comm_handle_config_cmd(const char *payload)
{
    SysConfig_t cfg;
    char cmd_id[24];
    bool ok = false;
    const char *result_msg = "invalid_json";
    int len;

    memset(cmd_id, 0, sizeof(cmd_id));
    SysConfig_GetCopy(&cfg);

    if (MQTT_ParseConfigJson(payload, &cfg, cmd_id, sizeof(cmd_id))) {
        if (cfg.period_sec < 1U || cfg.period_sec > 60U) {
            result_msg = "period_out_of_range";
        } else if (cfg.modbus_addr < 1U || cfg.modbus_addr > 247U) {
            result_msg = "modbus_addr_invalid";
        } else if (cfg.pressure_high_mpa <= 0.0f || cfg.temp_high_c <= 0.0f) {
            result_msg = "threshold_invalid";
        } else if (SysConfig_Save(&cfg)) {
            ok = true;
            result_msg = "applied";
            App_Log("[COMM] config updated: period=%us P_hi=%.2f T_hi=%.1f addr=%u\r\n",
                    (unsigned)cfg.period_sec,
                    (double)cfg.pressure_high_mpa,
                    (double)cfg.temp_high_c,
                    (unsigned)cfg.modbus_addr);
        } else {
            result_msg = "flash_save_failed";
        }
    }

    len = MQTT_FormatAckJson("config_ack",
                             cmd_id,
                             ok ? "ok" : "error",
                             result_msg,
                             ok ? 100 : 0,
                             s_json_buf,
                             sizeof(s_json_buf));
    if (len > 0 && s_mqtt_connected) {
        (void)MQTT_Publish(TOPIC_ACK, s_json_buf, (uint16_t)len, 0U);
    }
}

/**
 * @brief  处理下行远程 OTA 升级指令
 */
static void comm_handle_ota_cmd(const char *payload)
{
    OtaCmd_t ota_cmd;

    memset(&ota_cmd, 0, sizeof(ota_cmd));
    if (!MQTT_ParseOtaJson(payload, &ota_cmd)) {
        App_Log("[COMM] invalid OTA JSON\r\n");
        return;
    }

    if (ota_cmd.url[0] == '\0' || ota_cmd.size == 0U || ota_cmd.size > INT_FLASH_APP_MAX_SIZE) {
        comm_ota_status_cb("ota_error", ota_cmd.cmd_id, "error", "invalid_ota_params", 0);
        return;
    }

    App_Log("[COMM] OTA start: ver=%s size=%lu url=%s\r\n",
            ota_cmd.version, (unsigned long)ota_cmd.size, ota_cmd.url);
    comm_ota_status_cb("ota_progress", ota_cmd.cmd_id, "downloading", "accepted", 0);

    /* OTA 下载器将独占 NetMgr TCP 连接执行 HTTP Range 请求，必须先退出 MQTT 会话状态避免混发二进制包 */
    s_mqtt_connected = false;
    NetMgr_Close();

    if (!OTA_Execute(&ota_cmd, comm_ota_status_cb)) {
        App_Log("[COMM] OTA failed or rejected\r\n");
    }
}

/**
 * @brief  将单条记录格式化为 JSON 并发布到指定主题
 */
static bool comm_publish_record(const char *topic, const WellRecord_t *rec)
{
    int len = MQTT_FormatTelemetryJson(rec, s_json_buf, sizeof(s_json_buf));
    if (len <= 0) {
        return false;
    }
    return MQTT_Publish(topic, s_json_buf, (uint16_t)len, 0U);
}

/**
 * @brief  确保 MQTT 连接并完成下行指令主题订阅
 */
static bool comm_ensure_mqtt(uint32_t *last_retry_tick)
{
    uint32_t now = HAL_GetTick();

    if (s_mqtt_connected) {
        return true;
    }
    if ((now - *last_retry_tick) < MQTT_RECONNECT_GAP_MS) {
        return false;
    }
    *last_retry_tick = now;

    if (!MQTT_Connect(MQTT_CLIENT_ID)) {
        App_Log("[COMM] MQTT connect failed\r\n");
        return false;
    }

    if (!MQTT_Subscribe(TOPIC_CMD_CONFIG, 0U) || !MQTT_Subscribe(TOPIC_CMD_OTA, 0U)) {
        App_Log("[COMM] MQTT subscribe failed\r\n");
    }

    s_mqtt_connected = true;
    App_Log("[COMM] MQTT connected & subscribed\r\n");
    return true;
}

static void task_comm_entry(void *arg)
{
    (void)arg;

    SysConfig_t cfg;
    WellRecord_t rec;
    uint32_t last_ping_tick = HAL_GetTick();
    uint32_t last_mqtt_retry_tick = 0U;

    App_Log("[COMM] task started (prio=%u, stack=%u words)\r\n",
            (unsigned)TASK_COMM_PRIORITY, (unsigned)TASK_COMM_STACK_WORDS);

    for (;;) {
        NetLinkState_t link;
        uint32_t now = HAL_GetTick();

        SysConfig_GetCopy(&cfg);

        /* 1. 维护双链路网络连接 (ETH 优先，WiFi 热备) */
        (void)NetMgr_EnsureConnected(cfg.broker_ip, cfg.broker_port);
        link = NetMgr_GetState();
        g_net_state = link;

        if (link == NET_LINK_OFFLINE) {
            s_mqtt_connected = false;
            while (g_sensor_queue != NULL && xQueueReceive(g_sensor_queue, &rec, 0U) == pdPASS) {
                rec.link = (uint8_t)NET_LINK_OFFLINE;
                (void)RingCache_Push(&rec);
            }
            g_cache_count = RingCache_Count();
        } else {
            if (!comm_ensure_mqtt(&last_mqtt_retry_tick)) {
                while (g_sensor_queue != NULL && xQueueReceive(g_sensor_queue, &rec, 0U) == pdPASS) {
                    (void)RingCache_Push(&rec);
                }
                g_cache_count = RingCache_Count();
            } else {
                /* 每周期最多补传 1 条离线历史记录 */
                if (RingCache_Count() > 0U) {
                    WellRecord_t hist_rec;
                    if (RingCache_Pop(&hist_rec)) {
                        hist_rec.history = 1U;
                        if (comm_publish_record(TOPIC_HISTORY, &hist_rec)) {
                            last_ping_tick = now;
                        } else {
                            (void)RingCache_Push(&hist_rec);
                            s_mqtt_connected = false;
                        }
                    }
                    g_cache_count = RingCache_Count();
                }

                /* 发送实时采集记录 */
                while (g_sensor_queue != NULL && xQueueReceive(g_sensor_queue, &rec, 0U) == pdPASS) {
                    rec.link = (uint8_t)link;
                    rec.history = 0U;
                    rec.cache_count = (uint16_t)((g_cache_count > 65535U) ? 65535U : g_cache_count);

                    if (s_mqtt_connected && comm_publish_record(TOPIC_TELEMETRY, &rec)) {
                        last_ping_tick = HAL_GetTick();
                    } else {
                        (void)RingCache_Push(&rec);
                        g_cache_count = RingCache_Count();
                        s_mqtt_connected = false;
                    }
                }

                /* 轮询下行控制指令 (config / ota) */
                if (s_mqtt_connected &&
                    MQTT_Poll(s_rx_topic, sizeof(s_rx_topic),
                              s_rx_payload, sizeof(s_rx_payload))) {
                    if (strcmp(s_rx_topic, TOPIC_CMD_CONFIG) == 0) {
                        comm_handle_config_cmd(s_rx_payload);
                    } else if (strcmp(s_rx_topic, TOPIC_CMD_OTA) == 0) {
                        comm_handle_ota_cmd(s_rx_payload);
                    }
                    last_ping_tick = HAL_GetTick();
                }

                /* 心跳保活 */
                if (s_mqtt_connected && (HAL_GetTick() - last_ping_tick) >= MQTT_PING_INTERVAL_MS) {
                    if (MQTT_Ping()) {
                        last_ping_tick = HAL_GetTick();
                    } else {
                        App_Log("[COMM] MQTT ping failed\r\n");
                        s_mqtt_connected = false;
                    }
                }
            }
        }

        if (g_wdg_events != NULL) {
            (void)xEventGroupSetBits(g_wdg_events, WDG_BIT_COMM);
        }
        vTaskDelay(pdMS_TO_TICKS(COMM_CYCLE_DELAY_MS));
    }
}

BaseType_t Task_Comm_Start(void)
{
    if (s_comm_task_handle != NULL) {
        return pdPASS;
    }
    return xTaskCreate(task_comm_entry,
                       "TaskComm",
                       TASK_COMM_STACK_WORDS,
                       NULL,
                       TASK_COMM_PRIORITY,
                       &s_comm_task_handle);
}

TaskHandle_t Task_Comm_GetHandle(void)
{
    return s_comm_task_handle;
}
