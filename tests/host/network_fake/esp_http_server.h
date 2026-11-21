#pragma once
#include "esp_err.h"
#include <cstddef>
#include <string>
using httpd_handle_t=void*;
enum httpd_method_t {HTTP_GET,HTTP_POST};
using httpd_err_code_t=int;
constexpr int HTTPD_404_NOT_FOUND=404,HTTPD_405_METHOD_NOT_ALLOWED=405;
constexpr int HTTPD_SOCK_ERR_TIMEOUT=-2;
struct httpd_req_t {
 void* user_ctx=nullptr;const char* uri=nullptr;httpd_method_t method=HTTP_GET;
 size_t content_len=0;std::string input,response,status;size_t read=0;
};
struct httpd_config_t {int max_open_sockets=7,max_uri_handlers=0,stack_size=0,recv_wait_timeout=0,send_wait_timeout=0;bool lru_purge_enable=false;};
#define HTTPD_DEFAULT_CONFIG() httpd_config_t{}
struct httpd_uri_t {const char* uri;httpd_method_t method;esp_err_t(*handler)(httpd_req_t*);void* user_ctx;};
int httpd_start(httpd_handle_t*,const httpd_config_t*);
int httpd_stop(httpd_handle_t);
int httpd_register_uri_handler(httpd_handle_t,const httpd_uri_t*);
int httpd_register_err_handler(httpd_handle_t,int,esp_err_t(*)(httpd_req_t*,httpd_err_code_t));
int httpd_resp_set_status(httpd_req_t*,const char*);
int httpd_resp_set_type(httpd_req_t*,const char*);
int httpd_resp_set_hdr(httpd_req_t*,const char*,const char*);
int httpd_resp_sendstr(httpd_req_t*,const char*);
int httpd_resp_send(httpd_req_t*,const char*,int);
int httpd_req_recv(httpd_req_t*,char*,size_t);
int httpd_req_get_url_query_str(httpd_req_t*,char*,size_t);
int httpd_query_key_value(const char*,const char*,char*,size_t);
