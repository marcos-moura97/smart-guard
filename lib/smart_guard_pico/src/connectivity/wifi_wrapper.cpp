
#ifdef PICO_BOARD_PICO2_W   
#include "connectivity/wifi_wrapper.hpp" 
#include "lwip/netif.h"

WifiWrapper::WifiWrapper(): initialized_(false),attempts_(10) {} 

bool WifiWrapper::init() { 
    if (this->initialized_) 
        return true; 
            
    this->initialized_ = true; 
    return true; 
}
WifiWrapper::~WifiWrapper() { 
    if (this->initialized_) { 
        cyw43_arch_deinit(); 
    } 
} 

void WifiWrapper::enableSta() { 
    cyw43_arch_enable_sta_mode();
} 

bool WifiWrapper::connect(const char* ssid, const char* pass, uint32_t timeout_ms)
{
    std::printf("Connecting to Wi-Fi...\n"); 
    for(int i=0; i<this->attempts_; i++)
    {
        int rc = cyw43_arch_wifi_connect_timeout_ms( ssid, pass, CYW43_AUTH_WPA2_AES_PSK, timeout_ms ); 
        if(rc)
        { 
            std::printf("Wi-Fi: failed to connect (rc=%d). Retrying ...\n", rc); 
            continue;
        } 
        std::printf("Wi-Fi: connected to network %s.\n", ssid); 
        return true;
    } 
    return false;
}

bool WifiWrapper::connectAsync(const char* ssid, const char* pass)
{
    std::printf("Wi-Fi: connecting to '%s'...\n", ssid);
    // WPA2-PSK, which also joins WPA2/WPA3 transition networks (the mixed mode gives spurious auth failures)
    const int rc {cyw43_arch_wifi_connect_async(ssid, pass, CYW43_AUTH_WPA2_AES_PSK)};
    if(rc != 0)
    {
        std::printf("Wi-Fi: could not start connecting (rc=%d)\n", rc);
        return false;
    }
    return true;
}

int WifiWrapper::linkStatus() const
{
    return cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
}

bool WifiWrapper::isConnected() const
{
    return this->linkStatus() == CYW43_LINK_UP;
}

const char* WifiWrapper::linkStatusName(int status)
{
    switch(status)
    {
        case CYW43_LINK_DOWN:    return "down";
        case CYW43_LINK_JOIN:    return "joining";
        case CYW43_LINK_NOIP:    return "joined, waiting for an IP address";
        case CYW43_LINK_UP:      return "up";
        case CYW43_LINK_FAIL:    return "connection failed";
        case CYW43_LINK_NONET:   return "network not found";
        case CYW43_LINK_BADAUTH: return "authentication failed (wrong password?)";
        default:                 return "unknown";
    }
}

int32_t WifiWrapper::rssi() const
{
    int32_t value {0};
    if(cyw43_wifi_get_rssi(&cyw43_state, &value) != 0)
    {
        return 0;
    }
    return value;
}

const char* WifiWrapper::ipAddress() const
{
    return ip4addr_ntoa(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA]));
}
#endif
