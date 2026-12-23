/**
 * @file    bsp_valve.c
 * @brief   井口阀门限位开关非阻塞 20ms 消抖实现
 */
#include "bsp_valve.h"

#define VALVE_CH_COUNT       2U
#define VALVE_DEBOUNCE_MS    20U

typedef struct {
    uint8_t  stable_state;
    uint8_t  last_raw;
    uint32_t last_change_ms;
} ValveDebounce_t;

static ValveDebounce_t s_valve[VALVE_CH_COUNT];

static uint8_t valve_read_raw(uint8_t channel)
{
    GPIO_PinState st = GPIO_PIN_SET;
    if (channel == 0U) {
        st = HAL_GPIO_ReadPin(VALVE_DI1_GPIO_Port, VALVE_DI1_Pin);
    } else {
        st = HAL_GPIO_ReadPin(VALVE_DI2_GPIO_Port, VALVE_DI2_Pin);
    }
    /* 光耦/限位开关低电平有效: 0V -> OPEN(1) */
    return (st == GPIO_PIN_RESET) ? 1U : 0U;
}

void BSP_Valve_Init(void)
{
    uint32_t now = HAL_GetTick();
    for (uint8_t ch = 0; ch < VALVE_CH_COUNT; ch++) {
        uint8_t raw = valve_read_raw(ch);
        s_valve[ch].stable_state   = raw;
        s_valve[ch].last_raw       = raw;
        s_valve[ch].last_change_ms = now;
    }
}

uint8_t BSP_Valve_ReadDebounced(uint8_t channel)
{
    if (channel >= VALVE_CH_COUNT) {
        return 0U;
    }

    uint32_t now = HAL_GetTick();
    uint8_t raw = valve_read_raw(channel);
    ValveDebounce_t *v = &s_valve[channel];

    if (raw != v->last_raw) {
        v->last_raw = raw;
        v->last_change_ms = now;
    } else if (raw != v->stable_state && (now - v->last_change_ms) >= VALVE_DEBOUNCE_MS) {
        v->stable_state = raw;
    }

    return v->stable_state;
}
