/**
 * @file    system_stm32f4xx.c
 * @brief   CMSIS Cortex-M4 Device Peripheral Access Layer System Source File (App @ 0x08008000)
 */
#include "stm32f4xx.h"

#if !defined (HSE_VALUE)
  #define HSE_VALUE    ((uint32_t)8000000U)
#endif

#if !defined (HSI_VALUE)
  #define HSI_VALUE    ((uint32_t)16000000U)
#endif

uint32_t SystemCoreClock = 16000000U;
const uint8_t AHBPrescTable[16] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6, 7, 8, 9};
const uint8_t APBPrescTable[8]  = {0, 0, 0, 0, 1, 2, 3, 4};

void SystemInit(void)
{
#if (__FPU_PRESENT == 1) && (__FPU_USED == 1)
    SCB->CPACR |= ((3UL << 10U * 2U) | (3UL << 11U * 2U)); /* Enable FPU */
#endif
    /* Relocate vector table to App base (0x08008000) */
    SCB->VTOR = 0x08008000U;
}

void SystemCoreClockUpdate(void)
{
    uint32_t tmp = RCC->CFGR & RCC_CFGR_SWS;
    uint32_t pllvco = 0U, pllp = 2U, pllsource = 0U, pllm = 2U;

    switch (tmp) {
        case 0x00U: /* HSI */
            SystemCoreClock = HSI_VALUE;
            break;
        case 0x04U: /* HSE */
            SystemCoreClock = HSE_VALUE;
            break;
        case 0x08U: /* PLL */
            pllsource = (RCC->PLLCFGR & RCC_PLLCFGR_PLLSRC) >> 22U;
            pllm = RCC->PLLCFGR & RCC_PLLCFGR_PLLM;
            if (pllsource != 0U) {
                pllvco = (HSE_VALUE / pllm) * ((RCC->PLLCFGR & RCC_PLLCFGR_PLLN) >> 6U);
            } else {
                pllvco = (HSI_VALUE / pllm) * ((RCC->PLLCFGR & RCC_PLLCFGR_PLLN) >> 6U);
            }
            pllp = (((RCC->PLLCFGR & RCC_PLLCFGR_PLLP) >> 16U) + 1U) * 2U;
            SystemCoreClock = pllvco / pllp;
            break;
        default:
            SystemCoreClock = HSI_VALUE;
            break;
    }

    tmp = AHBPrescTable[((RCC->CFGR & RCC_CFGR_HPRE) >> 4U)];
    SystemCoreClock >>= tmp;
}
