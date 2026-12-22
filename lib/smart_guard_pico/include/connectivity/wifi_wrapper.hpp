#pragma once

#ifdef PICO_BOARD_PICO2_W
#include <cstdint> 
#include <cstdio> 
#include <cstring> 

#include "pico/stdlib.h" 
#include "pico/cyw43_arch.h" 
#include "lwip/ip_addr.h" 

/**
Station-mode Wi-Fi on the CYW43 chip of the Pico 2 W.

`cyw43_arch_init()` must be called before using it (the CYW43 is also needed for the on-board LED);
`init()` marks the driver as owned by this object, so it is released by the destructor.
*/
class WifiWrapper { 
public: 
    WifiWrapper(); 
    
    ~WifiWrapper(); 

    // Takes ownership of the (already initialized) CYW43 Wi-Fi stack
    bool init(); 
    // Enable STA mode 
    void enableSta(); 
    
    // Connect using WPA2 AES PSK, blocking, retrying up to 10 times. Returns true on success.
    bool connect(const char* ssid, const char* pass, uint32_t timeout_ms); 

    /**
    Starts connecting in the background (WPA2-PSK), without blocking.
    Progress is reported by `link_status()` / `is_connected()`.

    @return True if the attempt was started
    */
    bool connectAsync(const char* ssid, const char* pass);

    /// CYW43_LINK_* status of the station interface (CYW43_LINK_UP once an IP address was obtained)
    int linkStatus() const;

    /// True once associated and an IP address was obtained
    bool isConnected() const;

    /// Text for a CYW43_LINK_* status
    static const char* linkStatusName(int status);

    /// Signal strength of the access point in dBm, or 0 if unknown
    int32_t rssi() const;

    /// IP address of the station interface, as text
    const char* ipAddress() const;

    WifiWrapper(const WifiWrapper&) = delete; 
    WifiWrapper& operator=(const WifiWrapper&) = delete; 
    
private: 
    bool initialized_;
    const int attempts_;
};
#endif
