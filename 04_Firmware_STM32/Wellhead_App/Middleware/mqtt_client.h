/**
 * @file    mqtt_client.h
 * @brief   零动态内存分配 MQTT 3.1.1 客户端及 JSON 编解码接口
 *          运行于 NetMgr 统一传输层之上，主题与字段严格对齐 06_Server_Web/server.py
 */
#ifndef MQTT_CLIENT_H
#define MQTT_CLIENT_H

#include <stdbool.h>
#include <stdint.h>
#include "app_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 与后端 server.py 严格一致的 MQTT 主题定义 */
#define MQTT_TOPIC_TELEMETRY    "well/node01/telemetry"
#define MQTT_TOPIC_HISTORY      "well/node01/history"
#define MQTT_TOPIC_ACK          "well/node01/ack"
#define MQTT_TOPIC_CMD_CONFIG   "well/node01/cmd/config"
#define MQTT_TOPIC_CMD_OTA      "well/node01/cmd/ota"

#define MQTT_KEEPALIVE_SEC      30U

/**
 * @brief  发送 MQTT 3.1.1 CONNECT 报文并等待 CONNACK (rc == 0)
 * @param  client_id  客户端 ID 字符串（若为 NULL 则使用默认 "wellhead-node01"）
 * @return true 连接成功，false 失败
 */
bool MQTT_Connect(const char *client_id);

/**
 * @brief  订阅指定 MQTT 主题并等待 SUBACK
 * @param  topic  主题字符串
 * @param  qos    服务质量 (0 或 1)
 * @return true 订阅成功，false 失败
 */
bool MQTT_Subscribe(const char *topic, uint8_t qos);

/**
 * @brief  发布 MQTT 消息（QoS 1 会发送 Packet ID 并短暂等待 PUBACK）
 * @param  topic    目标主题字符串
 * @param  payload  载荷数据指针
 * @param  len      载荷字节数
 * @param  qos      服务质量 (0 或 1)
 * @return true 发送成功，false 失败
 */
bool MQTT_Publish(const char *topic, const char *payload, uint16_t len, uint8_t qos);

/**
 * @brief  发送 MQTT PINGREQ 心跳包并等待 PINGRESP
 * @return true 心跳正常，false 超时或断开
 */
bool MQTT_Ping(void);

/**
 * @brief  非阻塞/短超时轮询接收下行 PUBLISH 消息（QoS 1 自动回发 PUBACK）
 * @param  out_topic    输出主题缓冲区
 * @param  topic_max    主题缓冲区最大长度
 * @param  out_payload  输出载荷缓冲区（保证 NUL 结尾）
 * @param  payload_max  载荷缓冲区最大长度
 * @return true 收到一条完整 PUBLISH 消息，false 无消息或非 PUBLISH 控制包
 */
bool MQTT_Poll(char *out_topic, uint16_t topic_max, char *out_payload, uint16_t payload_max);

/**
 * @brief  将 WellRecord_t 格式化为与 server.py 对齐的遥测/补传 JSON 字符串
 * @param  rec       记录结构体指针
 * @param  buf       输出缓冲区
 * @param  buf_size  缓冲区容量
 * @return 写入字节数（不含 '\0'），<0 表示失败
 */
int MQTT_FormatTelemetryJson(const WellRecord_t *rec, char *buf, uint16_t buf_size);

/**
 * @brief  格式化下行指令执行回执 / OTA 进度 JSON 字符串
 * @param  type          回执类型，如 "config_ack" / "ota_progress" / "ota_done" / "ota_error"
 * @param  cmd_id        对应指令 ID
 * @param  status        状态字符串，如 "ok" / "downloading" / "error" / "done"
 * @param  message       中文/英文描述信息
 * @param  ota_progress  OTA 百分比 (0~100)，非 OTA 可传 -1
 * @param  buf           输出缓冲区
 * @param  buf_size      缓冲区容量
 * @return 写入字节数（不含 '\0'），<0 表示失败
 */
int MQTT_FormatAckJson(const char *type,
                       const char *cmd_id,
                       const char *status,
                       const char *message,
                       int ota_progress,
                       char *buf,
                       uint16_t buf_size);

/**
 * @brief  轻量 strstr 解析下行参数配置 JSON（零 malloc），仅覆盖 JSON 中出现的字段
 * @param  json        输入 JSON 字符串
 * @param  cfg         待更新的配置结构体指针（调用前应先用 SysConfig_GetCopy 填充）
 * @param  out_cmd_id  输出 cmd_id 缓冲区（可为 NULL）
 * @param  cmd_id_max  cmd_id 缓冲区容量
 * @return true 至少成功解析到一个有效配置字段
 */
bool MQTT_ParseConfigJson(const char *json, SysConfig_t *cfg, char *out_cmd_id, uint16_t cmd_id_max);

/**
 * @brief  轻量 strstr 解析下行 OTA 升级指令 JSON（零 malloc）
 * @param  json     输入 JSON 字符串
 * @param  out_cmd  输出 OtaCmd_t 结构体指针
 * @return true 解析成功且 url/size/crc32 完整有效
 */
bool MQTT_ParseOtaJson(const char *json, OtaCmd_t *out_cmd);

#ifdef __cplusplus
}
#endif

#endif /* MQTT_CLIENT_H */
