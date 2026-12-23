/**
 * @file    bsp_ds3231.c
 * @brief   DS3231 RTC 驱动实现 (BCD <-> Unix 时间戳转换，离线安全回退)
 */
#include "bsp_ds3231.h"

#define DS3231_I2C_ADDR         (DS3231_I2C_ADDR_7BIT << 1)
#define DS3231_REG_TIME         0x00U
#define DS3231_I2C_TIMEOUT_MS   20U
/* 若 I2C RTC 不在线，回退为 2025-01-01 00:00:00 UTC + 系统运行秒数 */
#define DS3231_FALLBACK_EPOCH   1735689600U

static bool rtc_lock(void)
{
    if (g_i2c1_mutex != NULL && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        return (xSemaphoreTake(g_i2c1_mutex, pdMS_TO_TICKS(100)) == pdTRUE);
    }
    return true;
}

static void rtc_unlock(void)
{
    if (g_i2c1_mutex != NULL && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        xSemaphoreGive(g_i2c1_mutex);
    }
}

static uint8_t bcd_to_bin(uint8_t bcd)
{
    return (uint8_t)(((bcd >> 4) * 10U) + (bcd & 0x0FU));
}

static uint8_t bin_to_bcd(uint8_t bin)
{
    return (uint8_t)(((bin / 10U) << 4) | (bin % 10U));
}

static bool is_leap_year(uint16_t year)
{
    return (((year % 4U) == 0U && (year % 100U) != 0U) || ((year % 400U) == 0U));
}

static uint32_t datetime_to_unix(uint16_t year, uint8_t month, uint8_t day,
                                 uint8_t hour, uint8_t min, uint8_t sec)
{
    static const uint8_t mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (year < 1970U || month < 1U || month > 12U || day < 1U || day > 31U) {
        return DS3231_FALLBACK_EPOCH;
    }

    uint32_t days = 0;
    for (uint16_t y = 1970U; y < year; y++) {
        days += is_leap_year(y) ? 366U : 365U;
    }
    for (uint8_t m = 1U; m < month; m++) {
        days += mdays[m - 1U];
        if (m == 2U && is_leap_year(year)) {
            days += 1U;
        }
    }
    days += (uint32_t)(day - 1U);

    return (days * 86400U) + ((uint32_t)hour * 3600U) + ((uint32_t)min * 60U) + (uint32_t)sec;
}

static void unix_to_datetime(uint32_t ts, uint16_t *year, uint8_t *month, uint8_t *day,
                             uint8_t *hour, uint8_t *min, uint8_t *sec, uint8_t *dow)
{
    static const uint8_t mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    uint32_t days = ts / 86400U;
    uint32_t rem  = ts % 86400U;

    *hour = (uint8_t)(rem / 3600U);
    rem  %= 3600U;
    *min  = (uint8_t)(rem / 60U);
    *sec  = (uint8_t)(rem % 60U);
    /* 1970-01-01 为周四(4)，映射到 DS3231 1~7 */
    *dow  = (uint8_t)(((days + 3U) % 7U) + 1U);

    uint16_t y = 1970U;
    while (1) {
        uint32_t dy = is_leap_year(y) ? 366U : 365U;
        if (days >= dy) {
            days -= dy;
            y++;
        } else {
            break;
        }
    }
    *year = y;

    uint8_t m = 1U;
    while (m <= 12U) {
        uint32_t dm = mdays[m - 1U];
        if (m == 2U && is_leap_year(y)) {
            dm += 1U;
        }
        if (days >= dm) {
            days -= dm;
            m++;
        } else {
            break;
        }
    }
    *month = m;
    *day   = (uint8_t)(days + 1U);
}

bool BSP_DS3231_Init(void)
{
    if (!rtc_lock()) {
        return false;
    }
    HAL_StatusTypeDef st = HAL_I2C_IsDeviceReady(&hi2c1, DS3231_I2C_ADDR, 3, DS3231_I2C_TIMEOUT_MS);
    rtc_unlock();
    return (st == HAL_OK);
}

bool BSP_DS3231_GetUnixTime(uint32_t *out_ts)
{
    if (out_ts == NULL) {
        return false;
    }

    uint8_t buf[7] = {0};
    bool ok = false;

    if (rtc_lock()) {
        HAL_StatusTypeDef st = HAL_I2C_Mem_Read(&hi2c1, DS3231_I2C_ADDR, DS3231_REG_TIME,
                                                I2C_MEMADD_SIZE_8BIT, buf, 7, DS3231_I2C_TIMEOUT_MS);
        rtc_unlock();
        if (st == HAL_OK) {
            uint8_t sec   = bcd_to_bin(buf[0] & 0x7FU);
            uint8_t min   = bcd_to_bin(buf[1] & 0x7FU);
            uint8_t hour  = bcd_to_bin(buf[2] & 0x3FU);
            uint8_t day   = bcd_to_bin(buf[4] & 0x3FU);
            uint8_t month = bcd_to_bin(buf[5] & 0x1FU);
            uint16_t year = (uint16_t)(2000U + bcd_to_bin(buf[6]));
            *out_ts = datetime_to_unix(year, month, day, hour, min, sec);
            ok = true;
        }
    }

    if (!ok) {
        *out_ts = DS3231_FALLBACK_EPOCH + (HAL_GetTick() / 1000U);
    }
    return ok;
}

bool BSP_DS3231_SetUnixTime(uint32_t ts)
{
    uint16_t year = 2025;
    uint8_t month = 1, day = 1, hour = 0, min = 0, sec = 0, dow = 1;
    unix_to_datetime(ts, &year, &month, &day, &hour, &min, &sec, &dow);

    if (year < 2000U) {
        year = 2000U;
    }

    uint8_t buf[7];
    buf[0] = bin_to_bcd(sec);
    buf[1] = bin_to_bcd(min);
    buf[2] = bin_to_bcd(hour);
    buf[3] = bin_to_bcd(dow);
    buf[4] = bin_to_bcd(day);
    buf[5] = bin_to_bcd(month);
    buf[6] = bin_to_bcd((uint8_t)(year - 2000U));

    if (!rtc_lock()) {
        return false;
    }
    HAL_StatusTypeDef st = HAL_I2C_Mem_Write(&hi2c1, DS3231_I2C_ADDR, DS3231_REG_TIME,
                                             I2C_MEMADD_SIZE_8BIT, buf, 7, DS3231_I2C_TIMEOUT_MS);
    rtc_unlock();
    return (st == HAL_OK);
}
