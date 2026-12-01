#pragma once
#include "service_fake.h"
typedef unsigned nvs_handle_t;
#define NVS_READONLY 0
#define NVS_READWRITE 1
esp_err_t svc_nvs_open(const char *,int,nvs_handle_t *);
esp_err_t svc_nvs_get_str(nvs_handle_t,const char *,char *,size_t *);
esp_err_t svc_nvs_set_str(nvs_handle_t,const char *,const char *);
esp_err_t svc_nvs_commit(nvs_handle_t);
void svc_nvs_close(nvs_handle_t);
