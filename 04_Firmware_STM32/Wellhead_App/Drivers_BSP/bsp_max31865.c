/**
 * @file    bsp_max31865.c
 * @brief   MAX31865 3线制 PT100 驱动实现 (Callendar-Van Dusen 换算)
 */
#include "bsp_max31865.h"
#include <math.h>

#define MAX31865_REG_CONFIG       0x00U
#define MAX31865_REG_RTD_MSB      0x01U
#define MAX31865_REG_RTD_LSB      0x02U
#define MAX31865_REG_FAULT_STATUS 0x07U

#define MAX31865_CFG_BIAS         0x80U
#define MAX31865_CFG_1SHOT        0x20U
#define MAX31865_CFG_3WIRE        0x10U
#define MAX31865_CFG_FAULTCLEAR   0x02U
#define MAX31865_CFG_FILT50HZ     0x01U

#define RTD_A                     3.90830e-3f
#define RTD_B                    -5.77500e-7f

#define MAX31865_CS_LOW()         HAL_GPIO_WritePin(MAX31865_CS_GPIO_Port, MAX31865_CS_Pin, GPIO_PIN_RESET)
#define MAX31865_CS_HIGH()        HAL_GPIO_WritePin(MAX31865_CS_GPIO_Port, MAX31865_CS_Pin, GPIO_PIN_SET)

static void max_delay_ms(uint32_t ms)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        vTaskDelay(pdMS_TO_TICKS(ms));
    } else {
        HAL_Delay(ms);
    }
}

static bool max_write_reg(uint8_t reg, uint8_t val)
{
    uint8_t tx[2] = { (uint8_t)(reg | 0x80U), val };
    MAX31865_CS_LOW();
    HAL_StatusTypeDef st = HAL_SPI_Transmit(&hspi3, tx, 2, 20);
    MAX31865_CS_HIGH();
    return (st == HAL_OK);
}

static bool max_read_regs(uint8_t reg, uint8_t *buf, uint16_t len)
{
    uint8_t addr = (uint8_t)(reg & 0x7FU);
    MAX31865_CS_LOW();
    HAL_StatusTypeDef st = HAL_SPI_Transmit(&hspi3, &addr, 1, 20);
    if (st == HAL_OK) {
        st = HAL_SPI_Receive(&hspi3, buf, len, 20);
    }
    MAX31865_CS_HIGH();
    return (st == HAL_OK);
}

static float rtd_to_celsius(uint16_t rtd_raw)
{
    float rt = ((float)rtd_raw / 32768.0f) * MAX31865_RREF;
    float z1 = -RTD_A;
    float z2 = (RTD_A * RTD_A) - (4.0f * RTD_B);
    float z3 = (4.0f * RTD_B) / MAX31865_RNOMINAL;
    float z4 = 2.0f * RTD_B;

    float temp = z2 + (z3 * rt);
    if (temp >= 0.0f) {
        temp = (sqrtf(temp) + z1) / z4;
    } else {
        temp = -1.0f; /* 保护分支，下方走低温拟合 */
    }

    if (temp >= 0.0f) {
        return temp;
    }

    /* 0℃ 以下线性近似回退 (精确度足够覆盖低温工况) */
    return (rt - MAX31865_RNOMINAL) / (MAX31865_RNOMINAL * RTD_A);
}

bool BSP_MAX31865_Init(void)
{
    MAX31865_CS_HIGH();
    uint8_t cfg = (uint8_t)(MAX31865_CFG_3WIRE | MAX31865_CFG_FAULTCLEAR | MAX31865_CFG_FILT50HZ);
    return max_write_reg(MAX31865_REG_CONFIG, cfg);
}

bool BSP_MAX31865_ReadTemp(float *out_temp_c, TempFault_t *out_fault)
{
    if (out_temp_c == NULL) {
        return false;
    }

    /* 使能 VBIAS，稳定 10ms 后启动单次转换 */
    uint8_t base_cfg = (uint8_t)(MAX31865_CFG_BIAS | MAX31865_CFG_3WIRE | MAX31865_CFG_FILT50HZ);
    if (!max_write_reg(MAX31865_REG_CONFIG, base_cfg)) {
        if (out_fault != NULL) {
            *out_fault = TEMP_FAULT_OPEN;
        }
        return false;
    }
    max_delay_ms(10);

    if (!max_write_reg(MAX31865_REG_CONFIG, (uint8_t)(base_cfg | MAX31865_CFG_1SHOT))) {
        if (out_fault != NULL) {
            *out_fault = TEMP_FAULT_OPEN;
        }
        return false;
    }
    max_delay_ms(65);

    uint8_t rtd_buf[2] = {0};
    if (!max_read_regs(MAX31865_REG_RTD_MSB, rtd_buf, 2)) {
        if (out_fault != NULL) {
            *out_fault = TEMP_FAULT_OPEN;
        }
        return false;
    }

    /* 读取完关闭偏置降低自热 */
    (void)max_write_reg(MAX31865_REG_CONFIG, (uint8_t)(MAX31865_CFG_3WIRE | MAX31865_CFG_FILT50HZ));

    uint16_t raw = (uint16_t)(((uint16_t)rtd_buf[0] << 8) | rtd_buf[1]);
    bool lsb_fault = ((raw & 0x0001U) != 0U);
    uint16_t rtd = (uint16_t)(raw >> 1);

    uint8_t fault_reg = 0;
    (void)max_read_regs(MAX31865_REG_FAULT_STATUS, &fault_reg, 1);

    if (lsb_fault || fault_reg != 0U || rtd == 0U || rtd >= 0x7FFFU) {
        /* 清除故障锁存，便于下次恢复 */
        (void)max_write_reg(MAX31865_REG_CONFIG,
                            (uint8_t)(MAX31865_CFG_3WIRE | MAX31865_CFG_FAULTCLEAR | MAX31865_CFG_FILT50HZ));
        *out_temp_c = 0.0f;
        if (out_fault != NULL) {
            *out_fault = TEMP_FAULT_OPEN;
        }
        return false;
    }

    *out_temp_c = rtd_to_celsius(rtd);
    if (out_fault != NULL) {
        *out_fault = TEMP_FAULT_NORMAL;
    }
    return true;
}
