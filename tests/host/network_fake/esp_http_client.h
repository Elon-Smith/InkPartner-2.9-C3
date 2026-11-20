#pragma once
#include "esp_err.h"
struct Client;
using esp_http_client_handle_t=Client*;
enum {HTTP_EVENT_ON_HEADER,HTTP_EVENT_ON_DATA};
constexpr int ESP_ERR_HTTP_EAGAIN=2,ESP_ERR_HTTP_CONNECTING=3;
struct esp_http_client_event_t {
  int event_id;void* user_data;void* data;int data_len;
  const char* header_key;const char* header_value;Client* client;
};
struct esp_http_client_config_t {
 const char* url=nullptr;const char* common_name=nullptr;int timeout_ms=0;
 bool is_async=false;esp_err_t(*crt_bundle_attach)(void*)=nullptr;bool disable_auto_redirect=false;
 esp_err_t(*event_handler)(esp_http_client_event_t*)=nullptr;void* user_data=nullptr;
 int buffer_size=0,buffer_size_tx=0;
};
Client* esp_http_client_init(const esp_http_client_config_t*);
int esp_http_client_set_header(Client*,const char*,const char*);
int esp_http_client_perform(Client*);
int esp_http_client_get_status_code(Client*);
int esp_http_client_get_socket(Client*);
int esp_http_client_close(Client*);
int esp_http_client_cleanup(Client*);
