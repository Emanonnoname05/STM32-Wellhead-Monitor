/**
 * @file    ota_downloader.c
 * @brief   基于 HTTP Range 断点续传的 OTA 固件下载器实现
 *          零动态内存分配，使用固定静态缓冲区，直写 W25Q64 OTA 暂存区并持久化断点元数据
 */
#include "ota_downloader.h"
#include "crc_utils.h"
#include "net_manager.h"
#include "shared_flash_map.h"
#include "bsp_w25q64.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OTA_CHUNK_SIZE          2048U   /* HTTP Range 分片大小 */
#define OTA_HTTP_HDR_RESERVE    512U
#define OTA_HTTP_BUF_SIZE       (OTA_CHUNK_SIZE + OTA_HTTP_HDR_RESERVE)
#define OTA_VERIFY_BUF_SIZE     512U
#define OTA_MAX_RETRY_PER_CHUNK 3U

/* 静态缓冲区，严禁使用 malloc/free */
static uint8_t s_http_buf[OTA_HTTP_BUF_SIZE];
static uint8_t s_verify_buf[OTA_VERIFY_BUF_SIZE];
static char    s_host[48];
static char    s_path[128];
static char    s_req_buf[256];

static void ota_kick_wdg(void)
{
    if (g_wdg_events != NULL) {
        (void)xEventGroupSetBits(g_wdg_events, WDG_BIT_COMM);
    }
}

static bool lock_flash(void)
{
    if (g_flash_mutex != NULL) {
        return (xSemaphoreTake(g_flash_mutex, pdMS_TO_TICKS(2000U)) == pdTRUE);
    }
    return true;
}

static void unlock_flash(void)
{
    if (g_flash_mutex != NULL) {
        (void)xSemaphoreGive(g_flash_mutex);
    }
}

static uint32_t ota_meta_calc_crc(const OtaMeta_t *m)
{
    return CRC32_Calc((const uint8_t *)m, (uint32_t)offsetof(OtaMeta_t, meta_crc32));
}

static bool ota_save_meta(const OtaMeta_t *meta)
{
    OtaMeta_t tmp;
    memcpy(&tmp, meta, sizeof(OtaMeta_t));
    tmp.magic = OTA_META_MAGIC;
    tmp.version[sizeof(tmp.version) - 1U] = '\0';
    tmp.meta_crc32 = ota_meta_calc_crc(&tmp);

    if (!lock_flash()) {
        return false;
    }
    BSP_W25Q64_EraseSector(EXT_FLASH_OTA_META_ADDR);
    BSP_W25Q64_WriteBuffer(EXT_FLASH_OTA_META_ADDR, (const uint8_t *)&tmp, (uint32_t)sizeof(OtaMeta_t));
    unlock_flash();
    return true;
}

static bool ota_load_meta(OtaMeta_t *out_meta)
{
    if (!lock_flash()) {
        return false;
    }
    BSP_W25Q64_Read(EXT_FLASH_OTA_META_ADDR, (uint8_t *)out_meta, (uint32_t)sizeof(OtaMeta_t));
    unlock_flash();

    if (out_meta->magic != OTA_META_MAGIC) {
        return false;
    }
    return (out_meta->meta_crc32 == ota_meta_calc_crc(out_meta));
}

/* 轻量解析 http://host[:port]/path */
static bool ota_parse_url(const char *url, char *host, uint16_t host_max, uint16_t *out_port, char *path, uint16_t path_max)
{
    const char *p;
    const char *slash;
    const char *colon;
    uint16_t    host_len;

    if (url == NULL || host == NULL || out_port == NULL || path == NULL) {
        return false;
    }

    p = strstr(url, "://");
    if (p != NULL) {
        if (strncmp(url, "http://", 7) != 0) {
            return false; /* 仅支持明文 HTTP */
        }
        p += 3;
    } else {
        p = url;
    }

    slash = strchr(p, '/');
    if (slash == NULL) {
        slash = p + strlen(p);
        (void)strncpy(path, "/", path_max - 1U);
        path[path_max - 1U] = '\0';
    } else {
        (void)strncpy(path, slash, path_max - 1U);
        path[path_max - 1U] = '\0';
    }

    colon = strchr(p, ':');
    if (colon != NULL && colon < slash) {
        host_len = (uint16_t)(colon - p);
        *out_port = (uint16_t)strtoul(colon + 1, NULL, 10);
        if (*out_port == 0U) {
            *out_port = 80U;
        }
    } else {
        host_len = (uint16_t)(slash - p);
        *out_port = 80U;
    }

    if (host_len == 0U || host_len >= host_max) {
        return false;
    }
    memcpy(host, p, host_len);
    host[host_len] = '\0';
    return true;
}

/* 在 s_http_buf 中查找 HTTP 响应头结束符 "\r\n\r\n" 并下载一片 Range 数据 */
static int ota_download_chunk(const char *host, uint16_t port, const char *path, uint32_t start, uint32_t end, uint8_t **out_body)
{
    uint32_t expected_len = (end - start) + 1U;
    int      req_len;
    uint16_t total_rx = 0U;
    uint32_t hdr_len  = 0U;
    bool     hdr_done = false;
    uint8_t  idle_cnt = 0U;

    if (NetMgr_EnsureConnected(host, port) == NET_LINK_OFFLINE) {
        return -1;
    }

    req_len = snprintf(s_req_buf, sizeof(s_req_buf),
                       "GET %s HTTP/1.1\r\n"
                       "Host: %s:%u\r\n"
                       "Range: bytes=%lu-%lu\r\n"
                       "Connection: close\r\n\r\n",
                       path, host, (unsigned)port,
                       (unsigned long)start, (unsigned long)end);
    if (req_len <= 0 || (uint32_t)req_len >= sizeof(s_req_buf)) {
        return -1;
    }

    if (!NetMgr_Send((const uint8_t *)s_req_buf, (uint16_t)req_len)) {
        return -1;
    }

    while (total_rx < OTA_HTTP_BUF_SIZE && idle_cnt < 10U) {
        ota_kick_wdg();
        int r = NetMgr_Recv(&s_http_buf[total_rx], (uint16_t)(OTA_HTTP_BUF_SIZE - total_rx), 400U);
        if (r < 0) {
            break;
        }
        if (r == 0) {
            idle_cnt++;
            continue;
        }
        idle_cnt = 0U;
        total_rx = (uint16_t)(total_rx + (uint16_t)r);

        if (!hdr_done && total_rx >= 4U) {
            uint16_t i;
            for (i = 0U; i + 3U < total_rx; i++) {
                if (s_http_buf[i] == '\r' && s_http_buf[i + 1U] == '\n' &&
                    s_http_buf[i + 2U] == '\r' && s_http_buf[i + 3U] == '\n') {
                    hdr_len  = (uint32_t)(i + 4U);
                    hdr_done = true;
                    break;
                }
            }
        }

        if (hdr_done && ((uint32_t)total_rx - hdr_len) >= expected_len) {
            break;
        }
    }

    NetMgr_Close();

    if (!hdr_done) {
        return -1;
    }

    /* 严格检查 HTTP 状态行中的状态码应为 206 Partial Content 或 200 OK */
    s_http_buf[hdr_len - 1U] = '\0';
    {
        const char *sp = strchr((const char *)s_http_buf, ' ');
        if (strncmp((const char *)s_http_buf, "HTTP/1.", 7) != 0 ||
            sp == NULL ||
            (strncmp(sp + 1, "206", 3) != 0 && strncmp(sp + 1, "200", 3) != 0)) {
            App_Log("[OTA] HTTP 状态异常");
            return -1;
        }
    }

    uint32_t body_got = (uint32_t)total_rx - hdr_len;
    if (body_got < expected_len) {
        return -1;
    }

    *out_body = &s_http_buf[hdr_len];
    return (int)expected_len;
}

static bool ota_write_flash(uint32_t offset, const uint8_t *data, uint32_t len)
{
    uint32_t cur = 0U;

    if (!lock_flash()) {
        return false;
    }

    while (cur < len) {
        uint32_t addr = EXT_FLASH_OTA_BASE + offset + cur;
        uint32_t sector_rem = W25Q64_SECTOR_SIZE - (addr % W25Q64_SECTOR_SIZE);
        uint32_t write_len = ((len - cur) < sector_rem) ? (len - cur) : sector_rem;

        /* 跨入新 4KB 扇区时先执行擦除 */
        if ((addr % W25Q64_SECTOR_SIZE) == 0U) {
            BSP_W25Q64_EraseSector(addr);
        }
        BSP_W25Q64_WriteBuffer(addr, &data[cur], write_len);
        cur += write_len;
    }

    unlock_flash();
    return true;
}

static uint32_t ota_verify_flash_crc32(uint32_t fw_size)
{
    uint32_t crc    = CRC32_Init();
    uint32_t offset = 0U;

    while (offset < fw_size) {
        uint32_t chunk = ((fw_size - offset) < OTA_VERIFY_BUF_SIZE) ? (fw_size - offset) : OTA_VERIFY_BUF_SIZE;
        ota_kick_wdg();
        if (!lock_flash()) {
            return 0U;
        }
        BSP_W25Q64_Read(EXT_FLASH_OTA_BASE + offset, s_verify_buf, chunk);
        unlock_flash();

        crc = CRC32_Update(crc, s_verify_buf, chunk);
        offset += chunk;
    }

    return CRC32_Final(crc);
}

static void ota_notify(OtaProgressCb_t cb, const char *type, const char *cmd_id, const char *status, const char *msg, int progress)
{
    if (progress >= 0 && progress <= 100) {
        g_ota_progress = (uint8_t)progress;
    }
    if (cb != NULL) {
        cb(type, cmd_id, status, msg, progress);
    }
}

bool OTA_Execute(const OtaCmd_t *cmd, OtaProgressCb_t progress_cb)
{
    OtaMeta_t meta;
    uint16_t  port         = 80U;
    uint32_t  expected_crc = 0U;
    uint32_t  dl_offset    = 0U;
    uint32_t  actual_crc   = 0U;
    char      msg_buf[96];

    if (cmd == NULL || cmd->size == 0U || cmd->size > EXT_FLASH_OTA_MAX_SIZE ||
        cmd->size > INT_FLASH_APP_MAX_SIZE) {
        ota_notify(progress_cb, "ota_error", (cmd != NULL) ? cmd->cmd_id : "", "error", "固件大小非法", -1);
        return false;
    }

    if (!ota_parse_url(cmd->url, s_host, (uint16_t)sizeof(s_host), &port, s_path, (uint16_t)sizeof(s_path))) {
        ota_notify(progress_cb, "ota_error", cmd->cmd_id, "error", "OTA URL 解析失败", -1);
        return false;
    }

    expected_crc = (uint32_t)strtoul(cmd->crc32_hex, NULL, 16);

    /* 检查是否可从上次断点续传 */
    memset(&meta, 0, sizeof(meta));
    if (ota_load_meta(&meta) &&
        meta.flag == OTA_FLAG_IDLE &&
        meta.fw_size == cmd->size &&
        meta.fw_crc32 == expected_crc &&
        strncmp(meta.version, cmd->version, sizeof(meta.version) - 1U) == 0 &&
        meta.dl_offset > 0U &&
        meta.dl_offset < cmd->size) {
        dl_offset = meta.dl_offset;
        App_Log("[OTA] 检测到断点，从 %lu / %lu 字节处续传",
                (unsigned long)dl_offset, (unsigned long)cmd->size);
    } else {
        dl_offset = 0U;
        memset(&meta, 0, sizeof(meta));
        meta.magic     = OTA_META_MAGIC;
        meta.flag      = OTA_FLAG_IDLE;
        meta.fw_size   = cmd->size;
        meta.fw_crc32  = expected_crc;
        meta.dl_offset = 0U;
        (void)strncpy(meta.version, cmd->version, sizeof(meta.version) - 1U);
        (void)ota_save_meta(&meta);
    }

    ota_notify(progress_cb, "ota_progress", cmd->cmd_id, "downloading", "开始 HTTP Range 下载",
               (int)((dl_offset * 100U) / cmd->size));

    /* 分片断点续传下载循环 */
    while (dl_offset < cmd->size) {
        uint32_t chunk = ((cmd->size - dl_offset) < OTA_CHUNK_SIZE) ? (cmd->size - dl_offset) : OTA_CHUNK_SIZE;
        uint32_t end   = dl_offset + chunk - 1U;
        uint8_t *body  = NULL;
        int      got   = -1;
        uint8_t  retry;

        for (retry = 0U; retry < OTA_MAX_RETRY_PER_CHUNK; retry++) {
            ota_kick_wdg();
            got = ota_download_chunk(s_host, port, s_path, dl_offset, end, &body);
            if (got == (int)chunk && body != NULL) {
                break;
            }
            App_Log("[OTA] 分片 %lu-%lu 下载失败，重试 %u/%u",
                    (unsigned long)dl_offset, (unsigned long)end,
                    (unsigned)(retry + 1U), (unsigned)OTA_MAX_RETRY_PER_CHUNK);
            if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
                vTaskDelay(pdMS_TO_TICKS(300U));
            }
        }

        if (got != (int)chunk || body == NULL) {
            (void)snprintf(msg_buf, sizeof(msg_buf), "下载中断，已保存断点 %lu/%luB",
                           (unsigned long)dl_offset, (unsigned long)cmd->size);
            ota_notify(progress_cb, "ota_error", cmd->cmd_id, "error", msg_buf,
                       (int)((dl_offset * 100U) / cmd->size));
            return false;
        }

        if (!ota_write_flash(dl_offset, body, chunk)) {
            ota_notify(progress_cb, "ota_error", cmd->cmd_id, "error", "写入 W25Q64 失败", -1);
            return false;
        }

        dl_offset += chunk;
        meta.dl_offset = dl_offset;
        (void)ota_save_meta(&meta);

        int pct = (int)((dl_offset * 100U) / cmd->size);
        (void)snprintf(msg_buf, sizeof(msg_buf), "下载进度 %d%% (%lu/%luB)",
                       pct, (unsigned long)dl_offset, (unsigned long)cmd->size);
        ota_notify(progress_cb, "ota_progress", cmd->cmd_id, "downloading", msg_buf, pct);
    }

    /* 下载完成：回读暂存区执行全包 IEEE CRC32 校验 */
    actual_crc = ota_verify_flash_crc32(cmd->size);
    App_Log("[OTA] CRC32 校验: 实际=0x%08lX 期望=0x%08lX",
            (unsigned long)actual_crc, (unsigned long)expected_crc);

    if (actual_crc != expected_crc) {
        meta.flag      = OTA_FLAG_REJECT;
        meta.dl_offset = 0U;
        (void)ota_save_meta(&meta);

        (void)snprintf(msg_buf, sizeof(msg_buf), "CRC32校验失败(实际%08lX!=期望%08lX)，已拒刷保留旧固件",
                       (unsigned long)actual_crc, (unsigned long)expected_crc);
        ota_notify(progress_cb, "ota_error", cmd->cmd_id, "error", msg_buf, -1);
        return false;
    }

    /* 校验通过：标记 OTA_FLAG_READY，通知上位机后复位交由 Bootloader 刷写 */
    meta.flag      = OTA_FLAG_READY;
    meta.fw_size   = cmd->size;
    meta.fw_crc32  = actual_crc;
    meta.dl_offset = cmd->size;
    (void)ota_save_meta(&meta);

    (void)snprintf(msg_buf, sizeof(msg_buf), "CRC32校验通过(%08lX)，即将重启升级至%s",
                   (unsigned long)actual_crc, cmd->version);
    ota_notify(progress_cb, "ota_done", cmd->cmd_id, "done", msg_buf, 100);

    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        vTaskDelay(pdMS_TO_TICKS(500U));
    }

    NVIC_SystemReset();
    return true;
}
