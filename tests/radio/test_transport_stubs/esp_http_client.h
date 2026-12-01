#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_HTTP_EAGAIN 0x7007
#define HTTP_EVENT_ON_HEADER 1
typedef struct fake_http_client *esp_http_client_handle_t;
typedef struct { int event_id; void *user_data; char *header_key; char *header_value; } esp_http_client_event_t;
typedef struct {
    const char *url; int timeout_ms; int buffer_size; bool disable_auto_redirect;
    int max_redirection_count; int (*crt_bundle_attach)(void *); const char *user_agent;
    esp_err_t (*event_handler)(esp_http_client_event_t *); void *user_data;
} esp_http_client_config_t;
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *);
int esp_http_client_set_header(esp_http_client_handle_t, const char *, const char *);
int esp_http_client_set_timeout_ms(esp_http_client_handle_t, int);
int esp_http_client_open(esp_http_client_handle_t, int);
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t);
int esp_http_client_get_status_code(esp_http_client_handle_t);
int esp_http_client_set_redirection(esp_http_client_handle_t);
int esp_http_client_get_url(esp_http_client_handle_t, char *, int);
int esp_http_client_read(esp_http_client_handle_t, char *, int);
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t);
int esp_http_client_close(esp_http_client_handle_t);
int esp_http_client_cleanup(esp_http_client_handle_t);
