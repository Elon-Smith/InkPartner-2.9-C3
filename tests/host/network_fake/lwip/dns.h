#pragma once
#include <cstdint>
using err_t=int;
constexpr int ERR_OK=0,ERR_INPROGRESS=1,ERR_MEM=-1;
constexpr int LWIP_DNS_ADDRTYPE_IPV4=0,IPADDR_STRLEN_MAX=48;
struct ip_addr_t { unsigned id=0; };
using dns_found_callback=void(*)(const char*,const ip_addr_t*,void*);
err_t dns_gethostbyname_addrtype(const char*,ip_addr_t*,dns_found_callback,void*,int);
char* ipaddr_ntoa_r(const ip_addr_t*,char*,int);
