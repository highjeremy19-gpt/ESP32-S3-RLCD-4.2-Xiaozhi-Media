#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_STATE 1
#define ESP_ERR_INVALID_ARG 2
#define ESP_ERR_NO_MEM 3
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_SPIRAM 4
#define pdTRUE 1
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(x) (x)
typedef struct { bool held; } *SemaphoreHandle_t;
typedef struct { unsigned count, head; size_t item_size; unsigned char bytes[4096]; } *QueueHandle_t;
typedef struct { size_t bytes; } StaticStreamBuffer_t;
typedef StaticStreamBuffer_t *StreamBufferHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
int xSemaphoreTake(SemaphoreHandle_t, uint32_t);
int xSemaphoreGive(SemaphoreHandle_t);
void vSemaphoreDelete(SemaphoreHandle_t);
QueueHandle_t xQueueCreate(unsigned, size_t);
int xQueueSend(QueueHandle_t, const void *, uint32_t);
int xQueueReceive(QueueHandle_t, void *, uint32_t);
void vQueueDelete(QueueHandle_t);
int xTaskCreatePinnedToCoreWithCaps(void (*)(void *), const char *, unsigned,
    void *, unsigned, void *, int, unsigned);
void vTaskDeleteWithCaps(void *);
void vTaskDelay(uint32_t);
int64_t esp_timer_get_time(void);
void *heap_caps_malloc(size_t, unsigned);
void *heap_caps_calloc(size_t, size_t, unsigned);
void heap_caps_free(void *);
StreamBufferHandle_t xStreamBufferCreateStatic(size_t, size_t, uint8_t *, StaticStreamBuffer_t *);
size_t xStreamBufferSend(StreamBufferHandle_t, const void *, size_t, uint32_t);
size_t xStreamBufferReceive(StreamBufferHandle_t, void *, size_t, uint32_t);
size_t xStreamBufferBytesAvailable(StreamBufferHandle_t);
void vStreamBufferDelete(StreamBufferHandle_t);
void audio_player_flush_pcm(void);
bool audio_player_fade_out_pcm(uint32_t);
bool audio_player_pcm_drained(void);
bool audio_player_is_muted(void);
size_t audio_player_feed_pcm(const int16_t *, size_t, int);
bool wifi_manager_is_connected(void);
