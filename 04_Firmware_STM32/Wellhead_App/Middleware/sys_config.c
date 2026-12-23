/**
 * @file    sys_config.c
 * @brief   系统掉电参数持久化管理实现
 *          零动态内存分配，通过 g_flash_mutex 与 g_cfg_mutex 保证多任务并发安全
 */
#include "sys_config.h"
#include "crc_utils.h"
#include "shared_flash_map.h"
#include "bsp_w25q64.h"
#include <stddef.h>
#include <string.h>

/* 计算 SysConfig_t 中除末尾 crc32 字段外的所有字节 CRC32 */
static uint32_t sys_cfg_calc_crc(const SysConfig_t *cfg)
{
    return CRC32_Calc((const uint8_t *)cfg, (uint32_t)offsetof(SysConfig_t, crc32));
}

/* 参数范围合法性检查，避免异常数据导致采样或通信卡死 */
static bool sys_cfg_is_valid(const SysConfig_t *cfg)
{
    if (cfg == NULL) {
        return false;
    }
    if (cfg->magic != SYS_CFG_MAGIC) {
        return false;
    }
    if (cfg->crc32 != sys_cfg_calc_crc(cfg)) {
        return false;
    }
    if (cfg->period_sec < 1U || cfg->period_sec > 60U) {
        return false;
    }
    if (cfg->modbus_addr < 1U || cfg->modbus_addr > 247U) {
        return false;
    }
    if (cfg->broker_port == 0U) {
        return false;
    }
    return true;
}

static void lock_cfg(void)
{
    if (g_cfg_mutex != NULL) {
        (void)xSemaphoreTake(g_cfg_mutex, portMAX_DELAY);
    }
}

static void unlock_cfg(void)
{
    if (g_cfg_mutex != NULL) {
        (void)xSemaphoreGive(g_cfg_mutex);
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

void SysConfig_LoadDefault(SysConfig_t *cfg)
{
    if (cfg == NULL) {
        return;
    }
    memset(cfg, 0, sizeof(SysConfig_t));

    cfg->magic             = SYS_CFG_MAGIC;
    cfg->period_sec        = 2U;
    cfg->broker_port       = 1883U;
    cfg->pressure_high_mpa = 1.20f;
    cfg->temp_high_c       = 80.0f;
    cfg->modbus_addr       = 1U;
    /* 4~20mA 线性标定: 0~1.6MPa -> k = 0.1 MPa/mA, b = -0.4 MPa */
    cfg->press_k           = 0.1f;
    cfg->press_b           = -0.4f;

    (void)strncpy(cfg->wifi_ssid, "Wellhead_WiFi", sizeof(cfg->wifi_ssid) - 1U);
    (void)strncpy(cfg->wifi_pass, "12345678", sizeof(cfg->wifi_pass) - 1U);
    (void)strncpy(cfg->broker_ip, "192.168.1.100", sizeof(cfg->broker_ip) - 1U);

    cfg->crc32 = sys_cfg_calc_crc(cfg);
}

bool SysConfig_Init(void)
{
    SysConfig_t loaded;
    bool flash_ok = false;

    memset(&loaded, 0, sizeof(loaded));

    if (lock_flash()) {
        BSP_W25Q64_Read(EXT_FLASH_CFG_ADDR, (uint8_t *)&loaded, (uint32_t)sizeof(SysConfig_t));
        unlock_flash();
        flash_ok = true;
    }

    if (flash_ok && sys_cfg_is_valid(&loaded)) {
        lock_cfg();
        memcpy(&g_sys_cfg, &loaded, sizeof(SysConfig_t));
        unlock_cfg();
        App_Log("[CFG] 从 Flash 加载参数成功: 周期=%us 高压=%.2fMPa 高温=%.1fC Modbus=%u",
                loaded.period_sec, loaded.pressure_high_mpa, loaded.temp_high_c, loaded.modbus_addr);
        return true;
    }

    /* Flash 内容为空或校验失败，加载默认配置并尝试回写 */
    App_Log("[CFG] Flash 参数无效或首次上电，加载并写入默认参数");
    SysConfig_LoadDefault(&loaded);
    return SysConfig_Save(&loaded);
}

bool SysConfig_Save(const SysConfig_t *cfg)
{
    SysConfig_t temp;
    SysConfig_t verify;
    bool ok = false;

    if (cfg == NULL) {
        return false;
    }

    memcpy(&temp, cfg, sizeof(SysConfig_t));
    temp.magic = SYS_CFG_MAGIC;
    /* 确保字符串以 NUL 结尾 */
    temp.wifi_ssid[sizeof(temp.wifi_ssid) - 1U] = '\0';
    temp.wifi_pass[sizeof(temp.wifi_pass) - 1U] = '\0';
    temp.broker_ip[sizeof(temp.broker_ip) - 1U] = '\0';
    temp.crc32 = sys_cfg_calc_crc(&temp);

    if (lock_flash()) {
        BSP_W25Q64_EraseSector(EXT_FLASH_CFG_ADDR);
        BSP_W25Q64_WriteBuffer(EXT_FLASH_CFG_ADDR, (const uint8_t *)&temp, (uint32_t)sizeof(SysConfig_t));
        memset(&verify, 0, sizeof(verify));
        BSP_W25Q64_Read(EXT_FLASH_CFG_ADDR, (uint8_t *)&verify, (uint32_t)sizeof(SysConfig_t));
        unlock_flash();

        if (memcmp(&temp, &verify, sizeof(SysConfig_t)) == 0) {
            ok = true;
        } else {
            App_Log("[CFG] 回读校验失败");
        }
    }

    /* 无论 Flash 回读是否成功，仍保证内存中 g_sys_cfg 为最新有效配置 */
    lock_cfg();
    memcpy(&g_sys_cfg, &temp, sizeof(SysConfig_t));
    unlock_cfg();

    return ok;
}

void SysConfig_GetCopy(SysConfig_t *out)
{
    if (out == NULL) {
        return;
    }
    lock_cfg();
    memcpy(out, &g_sys_cfg, sizeof(SysConfig_t));
    unlock_cfg();
}
