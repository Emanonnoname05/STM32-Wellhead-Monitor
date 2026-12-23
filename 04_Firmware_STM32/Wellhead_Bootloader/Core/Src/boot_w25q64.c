/**
 * @file    boot_w25q64.c
 * @brief   Minimal SPI2 W25Q64 NOR Flash driver (polling mode, zero RTOS dependency)
 */
#include "boot_w25q64.h"
#include "main.h"
#include "shared_flash_map.h"

#define W25Q_CMD_WRITE_ENABLE    0x06U
#define W25Q_CMD_READ_SR1        0x05U
#define W25Q_CMD_READ_DATA       0x03U
#define W25Q_CMD_PAGE_PROGRAM    0x02U
#define W25Q_CMD_SECTOR_ERASE_4K 0x20U
#define W25Q_CMD_JEDEC_ID        0x9FU

#define W25Q_SR1_BUSY            0x01U
#define W25Q_TIMEOUT_MS          500U
#define W25Q_ERASE_TIMEOUT_MS    1000U

static SPI_HandleTypeDef *s_hspi = NULL;

static inline void cs_low(void)
{
    HAL_GPIO_WritePin(W25Q64_CS_GPIO_Port, W25Q64_CS_Pin, GPIO_PIN_RESET);
}

static inline void cs_high(void)
{
    HAL_GPIO_WritePin(W25Q64_CS_GPIO_Port, W25Q64_CS_Pin, GPIO_PIN_SET);
}

static bool spi_tx(const uint8_t *buf, uint16_t len)
{
    return (HAL_SPI_Transmit(s_hspi, (uint8_t *)buf, len, W25Q_TIMEOUT_MS) == HAL_OK);
}

static bool spi_rx(uint8_t *buf, uint16_t len)
{
    return (HAL_SPI_Receive(s_hspi, buf, len, W25Q_TIMEOUT_MS) == HAL_OK);
}

static bool wait_busy(uint32_t timeout_ms)
{
    uint8_t cmd = W25Q_CMD_READ_SR1;
    uint8_t sr = 0U;
    uint32_t start = HAL_GetTick();

    cs_low();
    if (!spi_tx(&cmd, 1U)) {
        cs_high();
        return false;
    }

    do {
        if (!spi_rx(&sr, 1U)) {
            cs_high();
            return false;
        }
        if ((sr & W25Q_SR1_BUSY) == 0U) {
            cs_high();
            return true;
        }
    } while ((HAL_GetTick() - start) < timeout_ms);

    cs_high();
    return false;
}

static bool write_enable(void)
{
    uint8_t cmd = W25Q_CMD_WRITE_ENABLE;
    cs_low();
    bool ok = spi_tx(&cmd, 1U);
    cs_high();
    return ok;
}

bool boot_w25q64_init(SPI_HandleTypeDef *hspi)
{
    if (hspi == NULL) {
        return false;
    }
    s_hspi = hspi;
    cs_high();
    HAL_Delay(5);

    uint32_t id = boot_w25q64_read_id();
    /* W25Q64 JEDEC ID is typically 0xEF4017 (accept any valid non-0x00/0xFF Flash) */
    if (id == 0x00000000U || id == 0x00FFFFFFU) {
        return false;
    }
    return true;
}

uint32_t boot_w25q64_read_id(void)
{
    if (s_hspi == NULL) {
        return 0U;
    }
    uint8_t cmd = W25Q_CMD_JEDEC_ID;
    uint8_t id[3] = {0U, 0U, 0U};

    cs_low();
    bool ok = spi_tx(&cmd, 1U) && spi_rx(id, 3U);
    cs_high();
    if (!ok) {
        return 0U;
    }
    return ((uint32_t)id[0] << 16) | ((uint32_t)id[1] << 8) | (uint32_t)id[2];
}

bool boot_w25q64_read_buffer(uint32_t addr, uint8_t *buf, size_t len)
{
    if (s_hspi == NULL || buf == NULL || len == 0U) {
        return false;
    }
    if ((addr + len) > W25Q64_TOTAL_SIZE) {
        return false;
    }

    uint8_t hdr[4] = {
        W25Q_CMD_READ_DATA,
        (uint8_t)(addr >> 16),
        (uint8_t)(addr >> 8),
        (uint8_t)(addr & 0xFFU)
    };

    cs_low();
    bool ok = spi_tx(hdr, 4U);
    if (ok) {
        size_t remain = len;
        uint8_t *p = buf;
        while (remain > 0U && ok) {
            uint16_t chunk = (remain > 0xFFFFU) ? 0xFFFFU : (uint16_t)remain;
            ok = spi_rx(p, chunk);
            p += chunk;
            remain -= chunk;
        }
    }
    cs_high();
    return ok;
}

bool boot_w25q64_erase_sector_4k(uint32_t addr)
{
    if (s_hspi == NULL || addr >= W25Q64_TOTAL_SIZE) {
        return false;
    }
    addr &= ~(W25Q64_SECTOR_SIZE - 1U);

    if (!write_enable()) {
        return false;
    }

    uint8_t hdr[4] = {
        W25Q_CMD_SECTOR_ERASE_4K,
        (uint8_t)(addr >> 16),
        (uint8_t)(addr >> 8),
        (uint8_t)(addr & 0xFFU)
    };

    cs_low();
    bool ok = spi_tx(hdr, 4U);
    cs_high();
    if (!ok) {
        return false;
    }
    return wait_busy(W25Q_ERASE_TIMEOUT_MS);
}

bool boot_w25q64_write_page(uint32_t addr, const uint8_t *buf, size_t len)
{
    if (s_hspi == NULL || buf == NULL || len == 0U || len > W25Q64_PAGE_SIZE) {
        return false;
    }
    if ((addr + len) > W25Q64_TOTAL_SIZE) {
        return false;
    }
    /* Ensure write does not cross a 256-byte page boundary */
    if (((addr & (W25Q64_PAGE_SIZE - 1U)) + len) > W25Q64_PAGE_SIZE) {
        return false;
    }

    if (!write_enable()) {
        return false;
    }

    uint8_t hdr[4] = {
        W25Q_CMD_PAGE_PROGRAM,
        (uint8_t)(addr >> 16),
        (uint8_t)(addr >> 8),
        (uint8_t)(addr & 0xFFU)
    };

    cs_low();
    bool ok = spi_tx(hdr, 4U) && spi_tx(buf, (uint16_t)len);
    cs_high();
    if (!ok) {
        return false;
    }
    return wait_busy(W25Q_TIMEOUT_MS);
}

bool boot_w25q64_write_buffer(uint32_t addr, const uint8_t *buf, size_t len)
{
    if (s_hspi == NULL || buf == NULL || len == 0U) {
        return false;
    }
    if ((addr + len) > W25Q64_TOTAL_SIZE) {
        return false;
    }

    size_t offset = 0U;
    while (offset < len) {
        uint32_t cur_addr = addr + (uint32_t)offset;
        size_t page_rem = W25Q64_PAGE_SIZE - (cur_addr & (W25Q64_PAGE_SIZE - 1U));
        size_t chunk = (len - offset < page_rem) ? (len - offset) : page_rem;
        if (!boot_w25q64_write_page(cur_addr, buf + offset, chunk)) {
            return false;
        }
        offset += chunk;
    }
    return true;
}
