/**
 * @file    net_manager.c
 * @brief   双链路统一传输抽象层实现 (ETH 主 + WiFi 备 + OFFLINE 降级)
 *          零动态内存分配，支持 W5500 物理链路检测与 ESP32-C3 连续 3 次失败硬复位
 */
#include "net_manager.h"
#include "sys_config.h"
#include "bsp_w5500.h"
#include "bsp_esp32c3.h"
#include <stddef.h>
#include <string.h>

#define NET_WIFI_MAX_FAIL_BEFORE_RESET  3U
#define NET_W5500_CONNECT_TIMEOUT_MS    3000U

static NetLinkState_t s_link_state    = NET_LINK_OFFLINE;
static uint8_t        s_wifi_fail_cnt = 0U;
static char           s_last_ip[24]   = {0};
static uint16_t       s_last_port     = 0U;

static bool parse_ipv4(const char *str, uint8_t out_ip[4])
{
    unsigned int parts[4] = {0};
    int idx = 0;
    const char *p = str;

    if (str == NULL || out_ip == NULL) {
        return false;
    }
    while (*p != '\0' && idx < 4) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        unsigned int val = 0U;
        while (*p >= '0' && *p <= '9') {
            val = val * 10U + (unsigned int)(*p - '0');
            if (val > 255U) {
                return false;
            }
            p++;
        }
        parts[idx++] = val;
        if (*p == '.') {
            p++;
        } else if (*p != '\0') {
            return false;
        }
    }
    if (idx != 4 || *p != '\0') {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        out_ip[i] = (uint8_t)parts[i];
    }
    return true;
}

static void net_set_state(NetLinkState_t st)
{
    if (s_link_state != st) {
        const char *name = "OFFLINE";
        if (st == NET_LINK_ETH) {
            name = "ETH";
        } else if (st == NET_LINK_WIFI) {
            name = "WIFI";
        }
        App_Log("[NET] 链路状态切换 -> %s", name);
        s_link_state = st;
    }
    g_net_state = st;
}

void NetMgr_Init(void)
{
    s_link_state    = NET_LINK_OFFLINE;
    s_wifi_fail_cnt = 0U;
    s_last_ip[0]    = '\0';
    s_last_port     = 0U;
    g_net_state     = NET_LINK_OFFLINE;
}

NetLinkState_t NetMgr_EnsureConnected(const char *broker_ip, uint16_t port)
{
    SysConfig_t cfg;
    bool target_changed = false;

    if (broker_ip == NULL || broker_ip[0] == '\0' || port == 0U) {
        net_set_state(NET_LINK_OFFLINE);
        return NET_LINK_OFFLINE;
    }

    if (strncmp(s_last_ip, broker_ip, sizeof(s_last_ip) - 1U) != 0 || s_last_port != port) {
        target_changed = true;
    }

    /* 若已连接且目标未变，检查物理链路存活状态 */
    if (!target_changed) {
        if (s_link_state == NET_LINK_ETH && BSP_W5500_IsPhyLinkUp()) {
            return NET_LINK_ETH;
        }
        if (s_link_state == NET_LINK_WIFI) {
            /* 若以太网重新插回网线，优先切换回主链路 ETH */
            if (BSP_W5500_IsPhyLinkUp()) {
                App_Log("[NET] 检测到以太网网线恢复，尝试切回主链路 ETH");
                BSP_ESP32_TcpClose();
                net_set_state(NET_LINK_OFFLINE);
            } else {
                return NET_LINK_WIFI;
            }
        }
    } else {
        NetMgr_Close();
    }

    (void)strncpy(s_last_ip, broker_ip, sizeof(s_last_ip) - 1U);
    s_last_ip[sizeof(s_last_ip) - 1U] = '\0';
    s_last_port = port;

    /* 1. 优先尝试主链路：W5500 以太网 */
    if (BSP_W5500_IsPhyLinkUp()) {
        uint8_t ip4[4] = {0};
        if (parse_ipv4(broker_ip, ip4) &&
            BSP_W5500_TcpConnect(ip4, port, NET_W5500_CONNECT_TIMEOUT_MS)) {
            s_wifi_fail_cnt = 0U;
            net_set_state(NET_LINK_ETH);
            return NET_LINK_ETH;
        }
        App_Log("[NET] W5500 TCP 连接 %s:%u 失败，降级尝试 WiFi", broker_ip, port);
    }

    /* 2. 降级尝试备用链路：ESP32-C3 WiFi */
    SysConfig_GetCopy(&cfg);
    if (BSP_ESP32_ConnectWiFi(cfg.wifi_ssid, cfg.wifi_pass) &&
        BSP_ESP32_TcpConnect(broker_ip, port)) {
        s_wifi_fail_cnt = 0U;
        net_set_state(NET_LINK_WIFI);
        return NET_LINK_WIFI;
    }

    /* 3. WiFi 失败计数，连续 3 次触发硬件 RST 脚复位恢复 */
    s_wifi_fail_cnt++;
    App_Log("[NET] ESP32-C3 WiFi TCP 连接失败 (%u/%u)",
            s_wifi_fail_cnt, NET_WIFI_MAX_FAIL_BEFORE_RESET);
    if (s_wifi_fail_cnt >= NET_WIFI_MAX_FAIL_BEFORE_RESET) {
        App_Log("[NET] 连续 %u 次 WiFi 失败，执行 BSP_ESP32_HardReset()",
                NET_WIFI_MAX_FAIL_BEFORE_RESET);
        BSP_ESP32_HardReset();
        s_wifi_fail_cnt = 0U;
    }

    net_set_state(NET_LINK_OFFLINE);
    return NET_LINK_OFFLINE;
}

bool NetMgr_Send(const uint8_t *data, uint16_t len)
{
    bool ok = false;

    if (data == NULL || len == 0U) {
        return false;
    }

    if (s_link_state == NET_LINK_ETH) {
        if (!BSP_W5500_IsPhyLinkUp()) {
            net_set_state(NET_LINK_OFFLINE);
            return false;
        }
        ok = BSP_W5500_TcpSend(data, len);
    } else if (s_link_state == NET_LINK_WIFI) {
        ok = BSP_ESP32_TcpSend(data, len);
    } else {
        return false;
    }

    if (!ok) {
        App_Log("[NET] TCP 发送失败 (len=%u)，标记链路离线", len);
        NetMgr_Close();
    }
    return ok;
}

int NetMgr_Recv(uint8_t *buf, uint16_t max_len, uint32_t timeout_ms)
{
    int ret = -1;

    if (buf == NULL || max_len == 0U) {
        return -1;
    }

    if (s_link_state == NET_LINK_ETH) {
        if (!BSP_W5500_IsPhyLinkUp()) {
            net_set_state(NET_LINK_OFFLINE);
            return -1;
        }
        ret = BSP_W5500_TcpRecv(buf, max_len, timeout_ms);
    } else if (s_link_state == NET_LINK_WIFI) {
        ret = BSP_ESP32_TcpRecv(buf, max_len, timeout_ms);
    } else {
        return -1;
    }

    if (ret < 0) {
        App_Log("[NET] TCP 接收异常或远端断开，标记链路离线");
        NetMgr_Close();
    }
    return ret;
}

void NetMgr_Close(void)
{
    if (s_link_state == NET_LINK_ETH) {
        BSP_W5500_TcpClose();
    } else if (s_link_state == NET_LINK_WIFI) {
        BSP_ESP32_TcpClose();
    }
    net_set_state(NET_LINK_OFFLINE);
}

NetLinkState_t NetMgr_GetState(void)
{
    return s_link_state;
}
