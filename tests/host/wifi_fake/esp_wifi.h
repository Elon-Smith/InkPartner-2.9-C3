#pragma once
#include "esp_event.h"
constexpr int WIFI_AUTH_OPEN=0, WIFI_AUTH_WEP=1, WIFI_CONNECT_AP_BY_SIGNAL=0, WIFI_FAST_SCAN=0,
 WIFI_MODE_STA=1, WIFI_MODE_APSTA=2, WIFI_IF_STA=0, WIFI_SCAN_TYPE_ACTIVE=0;
constexpr int WIFI_REASON_AUTH_FAIL=202, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT=15,
 WIFI_REASON_HANDSHAKE_TIMEOUT=204, WIFI_REASON_AUTH_EXPIRE=2, WIFI_REASON_NO_AP_FOUND=201;
struct wifi_event_sta_disconnected_t { uint16_t reason; };
struct wifi_event_sta_scan_done_t { uint32_t status; };
struct wifi_config_t {
 struct { uint8_t ssid[32]{},password[64]{},bssid[6]{},channel=0; bool bssid_set=false;
   int sort_method=0,scan_method=0; struct {int authmode=0;} threshold; } sta;
};
struct wifi_scan_config_t {uint8_t* ssid=nullptr;uint8_t channel=0;bool show_hidden=false;int scan_type=0;
 struct {struct {uint32_t min=0,max=0;} active;} scan_time;};
struct wifi_ap_record_t {uint8_t primary=0,bssid[6]{};};
esp_err_t esp_wifi_disconnect();
esp_err_t esp_wifi_set_mode(int);
esp_err_t esp_wifi_set_config(int,const wifi_config_t*);
esp_err_t esp_wifi_start();
esp_err_t esp_wifi_connect();
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t*,bool);
esp_err_t esp_wifi_scan_stop();
esp_err_t esp_wifi_clear_ap_list();
esp_err_t esp_wifi_scan_get_ap_num(uint16_t*);
esp_err_t esp_wifi_scan_get_ap_records(uint16_t*,wifi_ap_record_t*);
