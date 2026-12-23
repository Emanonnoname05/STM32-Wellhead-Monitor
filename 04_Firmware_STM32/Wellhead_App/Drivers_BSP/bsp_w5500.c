/**
 * @file    bsp_w5500.c
 * @brief   W5500 Socket 0 TCP 驱动实现 (SPI1, CS=PC4, RST=PC5)
 */
#include "bsp_w5500.h"

/* SPI 控制字节 BSB 定义 */
#define W5500_BSB_COMMON      (0x00U << 3)
#define W5500_BSB_S0_REG      (0x01U << 3)
#define W5500_BSB_S0_TX       (0x02U << 3)
#define W5500_BSB_S0_RX       (0x03U << 3)
#define W5500_RWB_READ        (0x00U << 2)
#define W5500_RWB_WRITE       (0x01U << 2)

/* 公共寄存器偏移 */
#define REG_MR                0x0000U
#define REG_GAR               0x0001U
#define REG_SUBR              0x0005U
#define REG_SHAR              0x0009U
#define REG_SIPR              0x000FU
#define REG_PHYCFGR           0x002EU
#define REG_VERSIONR          0x0039U

/* Socket 0 寄存器偏移 */
#define Sn_MR                 0x0000U
#define Sn_CR                 0x0001U
#define Sn_IR                 0x0002U
#define Sn_SR                 0x0003U
#define Sn_PORT               0x0004U
#define Sn_DIPR               0x000CU
#define Sn_DPORT              0x0010U
#define Sn_TX_FSR             0x0020U
#define Sn_TX_WR              0x0024U
#define Sn_RX_RSR             0x0026U
#define Sn_RX_RD              0x0028U
#define Sn_RXBUF_SIZE         0x001EU
#define Sn_TXBUF_SIZE         0x001FU

/* Socket 模式 / 命令 / 状态 */
#define Sn_MR_TCP             0x01U
#define Sn_CR_OPEN            0x01U
#define Sn_CR_CONNECT         0x04U
#define Sn_CR_DISCON          0x08U
#define Sn_CR_CLOSE           0x10U
#define Sn_CR_SEND            0x20U
#define Sn_CR_RECV            0x40U

#define SOCK_CLOSED           0x00U
#define SOCK_INIT             0x13U
#define SOCK_ESTABLISHED      0x17U
#define SOCK_CLOSE_WAIT       0x1CU

#define W5500_CS_LOW()        HAL_GPIO_WritePin(W5500_CS_GPIO_Port, W5500_CS_Pin, GPIO_PIN_RESET)
#define W5500_CS_HIGH()       HAL_GPIO_WritePin(W5500_CS_GPIO_Port, W5500_CS_Pin, GPIO_PIN_SET)

static uint16_t s_local_port = 50000U;

static void w5500_delay_ms(uint32_t ms)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        vTaskDelay(pdMS_TO_TICKS(ms));
    } else {
        HAL_Delay(ms);
    }
}

static void w5500_write_buf(uint16_t addr, uint8_t bsb, const uint8_t *buf, uint16_t len)
{
    uint8_t hdr[3] = {
        (uint8_t)((addr >> 8) & 0xFFU),
        (uint8_t)(addr & 0xFFU),
        (uint8_t)(bsb | W5500_RWB_WRITE)
    };
    W5500_CS_LOW();
    (void)HAL_SPI_Transmit(&hspi1, hdr, 3, 20);
    if (len > 0U) {
        (void)HAL_SPI_Transmit(&hspi1, (uint8_t *)buf, len, 100);
    }
    W5500_CS_HIGH();
}

static void w5500_read_buf(uint16_t addr, uint8_t bsb, uint8_t *buf, uint16_t len)
{
    uint8_t hdr[3] = {
        (uint8_t)((addr >> 8) & 0xFFU),
        (uint8_t)(addr & 0xFFU),
        (uint8_t)(bsb | W5500_RWB_READ)
    };
    W5500_CS_LOW();
    (void)HAL_SPI_Transmit(&hspi1, hdr, 3, 20);
    if (len > 0U) {
        (void)HAL_SPI_Receive(&hspi1, buf, len, 100);
    }
    W5500_CS_HIGH();
}

static void w5500_write_u8(uint16_t addr, uint8_t bsb, uint8_t val)
{
    w5500_write_buf(addr, bsb, &val, 1);
}

static uint8_t w5500_read_u8(uint16_t addr, uint8_t bsb)
{
    uint8_t val = 0;
    w5500_read_buf(addr, bsb, &val, 1);
    return val;
}

static void w5500_write_u16(uint16_t addr, uint8_t bsb, uint16_t val)
{
    uint8_t buf[2] = { (uint8_t)(val >> 8), (uint8_t)(val & 0xFFU) };
    w5500_write_buf(addr, bsb, buf, 2);
}

static uint16_t w5500_read_u16(uint16_t addr, uint8_t bsb)
{
    uint8_t buf[2] = {0};
    w5500_read_buf(addr, bsb, buf, 2);
    return (uint16_t)(((uint16_t)buf[0] << 8) | buf[1]);
}

static void w5500_exec_cmd(uint8_t cmd)
{
    w5500_write_u8(Sn_CR, W5500_BSB_S0_REG, cmd);
    uint32_t start = HAL_GetTick();
    while (w5500_read_u8(Sn_CR, W5500_BSB_S0_REG) != 0U) {
        if ((HAL_GetTick() - start) > 20U) {
            break;
        }
    }
}

bool BSP_W5500_Init(void)
{
    W5500_CS_HIGH();

    /* 硬件复位脉冲 */
    HAL_GPIO_WritePin(W5500_RST_GPIO_Port, W5500_RST_Pin, GPIO_PIN_RESET);
    w5500_delay_ms(50);
    HAL_GPIO_WritePin(W5500_RST_GPIO_Port, W5500_RST_Pin, GPIO_PIN_SET);
    w5500_delay_ms(100);

    /* 读取芯片版本号，W5500 固定为 0x04 */
    uint8_t ver = w5500_read_u8(REG_VERSIONR, W5500_BSB_COMMON);
    if (ver != 0x04U) {
        return false;
    }

    /* 软复位 */
    w5500_write_u8(REG_MR, W5500_BSB_COMMON, 0x80U);
    w5500_delay_ms(20);

    /* 配置 Socket 0 TX/RX 缓冲区各 2KB */
    w5500_write_u8(Sn_RXBUF_SIZE, W5500_BSB_S0_REG, 2U);
    w5500_write_u8(Sn_TXBUF_SIZE, W5500_BSB_S0_REG, 2U);
    return true;
}

bool BSP_W5500_IsPhyLinkUp(void)
{
    uint8_t phy = w5500_read_u8(REG_PHYCFGR, W5500_BSB_COMMON);
    return ((phy & 0x01U) != 0U);
}

void BSP_W5500_SetStaticNet(const uint8_t ip[4], const uint8_t gw[4],
                            const uint8_t mask[4], const uint8_t mac[6])
{
    if (ip == NULL || gw == NULL || mask == NULL || mac == NULL) {
        return;
    }
    w5500_write_buf(REG_GAR,  W5500_BSB_COMMON, gw,   4);
    w5500_write_buf(REG_SUBR, W5500_BSB_COMMON, mask, 4);
    w5500_write_buf(REG_SHAR, W5500_BSB_COMMON, mac,  6);
    w5500_write_buf(REG_SIPR, W5500_BSB_COMMON, ip,   4);
}

void BSP_W5500_TcpClose(void)
{
    uint8_t sr = w5500_read_u8(Sn_SR, W5500_BSB_S0_REG);
    if (sr == SOCK_ESTABLISHED || sr == SOCK_CLOSE_WAIT) {
        w5500_exec_cmd(Sn_CR_DISCON);
        w5500_delay_ms(5);
    }
    w5500_exec_cmd(Sn_CR_CLOSE);
    w5500_write_u8(Sn_IR, W5500_BSB_S0_REG, 0xFFU);
}

bool BSP_W5500_TcpConnect(const uint8_t ip[4], uint16_t port, uint32_t timeout_ms)
{
    if (ip == NULL || port == 0U) {
        return false;
    }

    BSP_W5500_TcpClose();

    /* 打开 TCP Socket 0 */
    w5500_write_u8(Sn_MR, W5500_BSB_S0_REG, Sn_MR_TCP);
    w5500_write_u16(Sn_PORT, W5500_BSB_S0_REG, s_local_port++);
    if (s_local_port > 60000U) {
        s_local_port = 50000U;
    }
    w5500_exec_cmd(Sn_CR_OPEN);

    if (w5500_read_u8(Sn_SR, W5500_BSB_S0_REG) != SOCK_INIT) {
        BSP_W5500_TcpClose();
        return false;
    }

    w5500_write_buf(Sn_DIPR, W5500_BSB_S0_REG, ip, 4);
    w5500_write_u16(Sn_DPORT, W5500_BSB_S0_REG, port);
    w5500_exec_cmd(Sn_CR_CONNECT);

    uint32_t start = HAL_GetTick();
    while ((HAL_GetTick() - start) < timeout_ms) {
        uint8_t sr = w5500_read_u8(Sn_SR, W5500_BSB_S0_REG);
        if (sr == SOCK_ESTABLISHED) {
            return true;
        }
        if (sr == SOCK_CLOSED) {
            return false;
        }
        w5500_delay_ms(5);
    }

    BSP_W5500_TcpClose();
    return false;
}

int32_t BSP_W5500_TcpSend(const uint8_t *data, uint16_t len)
{
    if (data == NULL || len == 0U) {
        return -1;
    }
    if (w5500_read_u8(Sn_SR, W5500_BSB_S0_REG) != SOCK_ESTABLISHED) {
        return -1;
    }

    /* 等待 TX 缓冲区有足够空间 */
    uint32_t start = HAL_GetTick();
    while (w5500_read_u16(Sn_TX_FSR, W5500_BSB_S0_REG) < len) {
        if (w5500_read_u8(Sn_SR, W5500_BSB_S0_REG) != SOCK_ESTABLISHED) {
            return -1;
        }
        if ((HAL_GetTick() - start) > 200U) {
            return 0;
        }
        w5500_delay_ms(2);
    }

    uint16_t ptr = w5500_read_u16(Sn_TX_WR, W5500_BSB_S0_REG);
    w5500_write_buf(ptr, W5500_BSB_S0_TX, data, len);
    w5500_write_u16(Sn_TX_WR, W5500_BSB_S0_REG, (uint16_t)(ptr + len));
    w5500_exec_cmd(Sn_CR_SEND);
    return (int32_t)len;
}

int32_t BSP_W5500_TcpRecv(uint8_t *buf, uint16_t max_len, uint32_t timeout_ms)
{
    if (buf == NULL || max_len == 0U) {
        return -1;
    }

    uint32_t start = HAL_GetTick();
    while (1) {
        uint16_t rsr = w5500_read_u16(Sn_RX_RSR, W5500_BSB_S0_REG);
        if (rsr > 0U) {
            uint16_t rd_len = (rsr > max_len) ? max_len : rsr;
            uint16_t ptr = w5500_read_u16(Sn_RX_RD, W5500_BSB_S0_REG);
            w5500_read_buf(ptr, W5500_BSB_S0_RX, buf, rd_len);
            w5500_write_u16(Sn_RX_RD, W5500_BSB_S0_REG, (uint16_t)(ptr + rd_len));
            w5500_exec_cmd(Sn_CR_RECV);
            return (int32_t)rd_len;
        }

        uint8_t sr = w5500_read_u8(Sn_SR, W5500_BSB_S0_REG);
        if (sr != SOCK_ESTABLISHED && sr != SOCK_CLOSE_WAIT) {
            return -1;
        }
        if ((HAL_GetTick() - start) >= timeout_ms) {
            return 0;
        }
        w5500_delay_ms(2);
    }
}
