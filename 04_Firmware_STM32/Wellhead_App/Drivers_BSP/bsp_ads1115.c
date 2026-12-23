/**
 * @file    bsp_ads1115.c
 * @brief   ADS1115 16位 I2C ADC 驱动实现 (I2C1, AIN0 单端单次采样)
 */
#include "bsp_ads1115.h"

#define ADS1115_I2C_ADDR        (ADS1115_I2C_ADDR_7BIT << 1)
#define ADS1115_REG_CONV        0x00U
#define ADS1115_REG_CFG         0x01U

/* 配置字: OS=1(启动单次), MUX=100(AIN0-GND), PGA=001(±4.096V),
 *         MODE=1(单次), DR=100(128SPS), COMP_QUE=11(禁用比较器) */
#define ADS1115_CFG_SINGLE_AIN0 0xC383U
#define ADS1115_LSB_VOLT        0.000125f   /* 4.096V / 32768 */
#define ADS1115_SAMPLE_COUNT    10U
#define ADS1115_I2C_TIMEOUT_MS  20U

static void ads_delay_ms(uint32_t ms)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        vTaskDelay(pdMS_TO_TICKS(ms));
    } else {
        HAL_Delay(ms);
    }
}

static bool ads_lock(void)
{
    if (g_i2c1_mutex != NULL && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        return (xSemaphoreTake(g_i2c1_mutex, pdMS_TO_TICKS(100)) == pdTRUE);
    }
    return true;
}

static void ads_unlock(void)
{
    if (g_i2c1_mutex != NULL && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        xSemaphoreGive(g_i2c1_mutex);
    }
}

static bool ads_read_raw_unlocked(int16_t *out_raw)
{
    uint8_t cfg[2];
    cfg[0] = (uint8_t)((ADS1115_CFG_SINGLE_AIN0 >> 8) & 0xFFU);
    cfg[1] = (uint8_t)(ADS1115_CFG_SINGLE_AIN0 & 0xFFU);

    if (HAL_I2C_Mem_Write(&hi2c1, ADS1115_I2C_ADDR, ADS1115_REG_CFG,
                          I2C_MEMADD_SIZE_8BIT, cfg, 2, ADS1115_I2C_TIMEOUT_MS) != HAL_OK) {
        return false;
    }

    /* 128SPS 转换周期约 7.8ms，等待 9ms 后读回 */
    ads_delay_ms(9);

    /* 轮询 OS 位确认转换完成 */
    uint8_t status[2] = {0};
    for (uint8_t retry = 0; retry < 3U; retry++) {
        if (HAL_I2C_Mem_Read(&hi2c1, ADS1115_I2C_ADDR, ADS1115_REG_CFG,
                             I2C_MEMADD_SIZE_8BIT, status, 2, ADS1115_I2C_TIMEOUT_MS) != HAL_OK) {
            return false;
        }
        if ((status[0] & 0x80U) != 0U) {
            break;
        }
        ads_delay_ms(3);
    }

    uint8_t data[2] = {0};
    if (HAL_I2C_Mem_Read(&hi2c1, ADS1115_I2C_ADDR, ADS1115_REG_CONV,
                         I2C_MEMADD_SIZE_8BIT, data, 2, ADS1115_I2C_TIMEOUT_MS) != HAL_OK) {
        return false;
    }

    *out_raw = (int16_t)(((uint16_t)data[0] << 8) | data[1]);
    return true;
}

bool BSP_ADS1115_Init(void)
{
    if (!ads_lock()) {
        return false;
    }
    HAL_StatusTypeDef st = HAL_I2C_IsDeviceReady(&hi2c1, ADS1115_I2C_ADDR, 3, ADS1115_I2C_TIMEOUT_MS);
    ads_unlock();
    return (st == HAL_OK);
}

bool BSP_ADS1115_ReadCurrentMa(float *out_ma)
{
    if (out_ma == NULL) {
        return false;
    }

    int16_t samples[ADS1115_SAMPLE_COUNT];
    if (!ads_lock()) {
        return false;
    }

    for (uint8_t i = 0; i < ADS1115_SAMPLE_COUNT; i++) {
        if (!ads_read_raw_unlocked(&samples[i])) {
            ads_unlock();
            return false;
        }
    }
    ads_unlock();

    /* 插入排序，去除最大值与最小值后求中间 8 点均值 */
    for (uint8_t i = 1; i < ADS1115_SAMPLE_COUNT; i++) {
        int16_t key = samples[i];
        int8_t j = (int8_t)(i - 1);
        while (j >= 0 && samples[j] > key) {
            samples[j + 1] = samples[j];
            j--;
        }
        samples[j + 1] = key;
    }

    int32_t sum = 0;
    for (uint8_t i = 1; i < (ADS1115_SAMPLE_COUNT - 1U); i++) {
        sum += samples[i];
    }

    float avg_raw = (float)sum / (float)(ADS1115_SAMPLE_COUNT - 2U);
    float volt = avg_raw * ADS1115_LSB_VOLT;
    if (volt < 0.0f) {
        volt = 0.0f;
    }
    *out_ma = (volt / ADS1115_SHUNT_OHM) * 1000.0f;
    return true;
}

bool BSP_ADS1115_ReadPressure(float k, float b, float *out_mpa,
                              float *out_ma, PressureFault_t *out_fault)
{
    float ma = 0.0f;
    if (!BSP_ADS1115_ReadCurrentMa(&ma)) {
        if (out_fault != NULL) {
            *out_fault = PRESS_FAULT_OPEN;
        }
        if (out_ma != NULL) {
            *out_ma = 0.0f;
        }
        if (out_mpa != NULL) {
            *out_mpa = 0.0f;
        }
        return false;
    }

    PressureFault_t fault = PRESS_FAULT_NORMAL;
    if (ma < 2.0f) {
        fault = PRESS_FAULT_OPEN;
    } else if (ma > 22.0f) {
        fault = PRESS_FAULT_SHORT;
    }

    if (out_ma != NULL) {
        *out_ma = ma;
    }
    if (out_fault != NULL) {
        *out_fault = fault;
    }
    if (out_mpa != NULL) {
        if (fault == PRESS_FAULT_NORMAL) {
            *out_mpa = k * ma + b;
        } else {
            *out_mpa = 0.0f;
        }
    }
    return true;
}
