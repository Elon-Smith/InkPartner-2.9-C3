#pragma once
#include <cstddef>
struct esp_vfs_littlefs_conf_t {const char* base_path;const char* partition_label;bool format_if_mount_failed;};
int esp_vfs_littlefs_register(const esp_vfs_littlefs_conf_t*);
int esp_littlefs_info(const char*,size_t*,size_t*);
