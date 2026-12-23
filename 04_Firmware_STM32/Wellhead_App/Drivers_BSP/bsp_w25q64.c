/**
 * @file    bsp_w25q64.c
 * @brief   W25Q64 SPI Flash 驱动实现 (支持 g_flash_mutex 与自动跨页写入)
 */
#include "bsp_w25q64.h"

#define CMD_READ_JEDEC_ID     0x9FU
#define CMD_READ_SR1          0x05U
#define CMD_WRITE_ENABLE      0x06U
#define CMD_READ_DATA         0x03U
#define CMD_PAGE_PROGRAM      0x02U
#define CMD_SECTOR_ERASE_4K   0x20U

#define SR1_BUSY_MASK         0x01U

#define W25Q64_CS_LOW()       HAL_GPIO_WritePin(W25Q64_CS_GPIO_Port, W25Q64_CS_Pin, GPIO_PIN_RESET)
#define W25Q64_CS_HIGH()      HAL_GPIO_WritePin(W25Q64_CS_GPIO_Port, W25Q64_CS_Pin, GPIO_PIN_SET)

static bool flash_lock(void)
{
    if (g_flash_mutex != NULL && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        return (xSemaphoreTake(g_flash_mutex, pdMS_TO_TICKS(1000)) == pdTRUE);
    }
    return true;
}

static void flash_unlock(void)
{
    if (g_flash_mutex != NULL && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        xSemaphoreGive(g_flash_mutex);
    }
}

static bool flash_wait_busy(uint32_t timeout_ms)
{
    uint32_t start = HAL_GetTick();
    uint8_t cmd = CMD_READ_SR1;
    uint8_t sr = 0;

    while ((HAL_GetTick() - start) < timeout_ms) {
        W25Q64_CS_LOW();
        HAL_StatusTypeDef st = HAL_SPI_Transmit(&hspi2, &cmd, 1, 20);
        if (st == HAL_OK) {
            st = HAL_SPI_Receive(&hspi2, &sr, 1, 20);
        }
        W25Q64_CS_HIGH();
        if (st != HAL_OK) {
            return false;
        }
        if ((sr & SR1_BUSY_MASK) == 0U) {
            return true;
        }
        if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }
    return false;
}

static bool flash_write_enable(void)
{
    uint8_t cmd = CMD_WRITE_ENABLE;
    W25Q64_CS_LOW();
    HAL_StatusTypeDef st = HAL_SPI_Transmit(&hspi2, &cmd, 1, 20);
    W25Q64_CS_HIGH();
    return (st == HAL_OK);
}

static bool flash_write_page_unlocked(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    if (len == 0U || len > W25Q64_PAGE_SIZE) {
        return false;
    }
    if (!flash_write_enable()) {
        return false;
    }

    uint8_t hdr[4] = {
        CMD_PAGE_PROGRAM,
        (uint8_t)((addr >> 16) & 0xFFU),
        (uint8_t)((addr >> 8) & 0xFFU),
        (uint8_t)(addr & 0xFFU)
    };

    W25Q64_CS_LOW();
    HAL_StatusTypeDef st = HAL_SPI_Transmit(&hspi2, hdr, 4, 20);
    if (st == HAL_OK) {
        st = HAL_SPI_Transmit(&hspi2, (uint8_t *)buf, (uint16_t)len, 100);
    }
    W25Q64_CS_HIGH();

    if (st != HAL_OK) {
        return false;
    }
    return flash_wait_busy(50);
}

uint32_t BSP_W25Q64_ReadID(void)
{
    if (!flash_lock()) {
        return 0U;
    }
    uint8_t cmd = CMD_READ_JEDEC_ID;
    uint8_t id[3] = {0};

    W25Q64_CS_LOW();
    HAL_StatusTypeDef st = HAL_SPI_Transmit(&hspi2, &cmd, 1, 20);
    if (st == HAL_OK) {
        st = HAL_SPI_Receive(&hspi2, id, 3, 20);
    }
    W25Q64_CS_HIGH();
    flash_unlock();

    if (st != HAL_OK) {
        return 0U;
    }
    return ((uint32_t)id[0] << 16) | ((uint32_t)id[1] << 8) | (uint32_t)id[2];
}

bool BSP_W25Q64_Init(void)
{
    W25Q64_CS_HIGH();
    uint32_t id = BSP_W25Q64_ReadID();
    /* 兼容 EF4017 (W25Q64) 以及同系列 0xEF40xx */
    return ((id & 0xFFFF00U) == 0xEF4000U);
}

bool BSP_W25Q64_Read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    if (buf == NULL || len == 0U || (addr + len) > W25Q64_TOTAL_SIZE) {
        return false;
    }
    if (!flash_lock()) {
        return false;
    }

    uint8_t hdr[4] = {
        CMD_READ_DATA,
        (uint8_t)((addr >> 16) & 0xFFU),
        (uint8_t)((addr >> 8) & 0xFFU),
        (uint8_t)(addr & 0xFFU)
    };

    W25Q64_CS_LOW();
    HAL_StatusTypeDef st = HAL_SPI_Transmit(&hspi2, hdr, 4, 20);
    uint32_t remain = len;
    uint8_t *p = buf;
    while (st == HAL_OK && remain > 0U) {
        uint16_t chunk = (remain > 4096U) ? 4096U : (uint16_t)remain;
        st = HAL_SPI_Receive(&hspi2, p, chunk, 200);
        p += chunk;
        remain -= chunk;
    }
    W25Q64_CS_HIGH();

    flash_unlock();
    return (st == HAL_OK);
}

bool BSP_W25Q64_EraseSector(uint32_t addr)
{
    if (addr >= W25Q64_TOTAL_SIZE) {
        return false;
    }
    uint32_t sector_addr = addr & ~(W25Q64_SECTOR_SIZE - 1U);

    if (!flash_lock()) {
        return false;
    }
    bool ok = false;
    if (flash_write_enable()) {
        uint8_t hdr[4] = {
            CMD_SECTOR_ERASE_4K,
            (uint8_t)((sector_addr >> 16) & 0xFFU),
            (uint8_t)((sector_addr >> 8) & 0xFFU),
            (uint8_t)(sector_addr & 0xFFU)
        };
        W25Q64_CS_LOW();
        HAL_StatusTypeDef st = HAL_SPI_Transmit(&hspi2, hdr, 4, 20);
        W25Q64_CS_HIGH();
        if (st == HAL_OK) {
            ok = flash_wait_busy(500);
        }
    }
    flash_unlock();
    return ok;
}

bool BSP_W25Q64_WritePage(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    if (buf == NULL || len == 0U || len > W25Q64_PAGE_SIZE || (addr + len) > W25Q64_TOTAL_SIZE) {
        return false;
    }
    if (!flash_lock()) {
        return false;
    }
    bool ok = flash_write_page_unlocked(addr, buf, len);
    flash_unlock();
    return ok;
}

bool BSP_W25Q64_WriteBuffer(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    if (buf == NULL || len == 0U || (addr + len) > W25Q64_TOTAL_SIZE) {
        return false;
    }
    if (!flash_lock()) {
        return false;
    }

    uint32_t cur_addr = addr;
    const uint8_t *p = buf;
    uint32_t remain = len;
    bool ok = true;

    while (remain > 0U) {
        uint32_t page_off = cur_addr % W25Q64_PAGE_SIZE;
        uint32_t page_rem = W25Q64_PAGE_SIZE - page_off;
        uint32_t chunk = (remain < page_rem) ? remain : page_rem;

        if (!flash_write_page_unlocked(cur_addr, p, chunk)) {
            ok = false;
            break;
        }
        cur_addr += chunk;
        p += chunk;
        remain -= chunk;
    }

    flash_unlock();
    return ok;
}
