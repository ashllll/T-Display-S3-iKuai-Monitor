#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "cJSON.h"
#include "lcd_driver.h"
#include "lv_port_disp.h"
#include "lvgl.h"
#include "screen.h"

static const char *TAG = "monitor";
#if __has_include("monitor_config.h")
#include "monitor_config.h"
#else
#include "monitor_config.example.h"
#endif

static QueueHandle_t samples;
static EventGroupHandle_t wifi;
enum { GOT_IP = BIT0, DISCONNECTED = BIT1 };

static uint32_t millis(void) {
    return esp_timer_get_time() / 1000;
}

#ifndef APP_NIGHT_START
#define APP_NIGHT_START 23
#define APP_NIGHT_END 7
#define APP_BL_DAY_PCT 50
#define APP_BL_NIGHT_PCT 8
#endif

static uint32_t wifi_backoff_ms(unsigned *attempt) {
    uint64_t delay_ms = 1000ULL << (*attempt > 4 ? 4 : *attempt);
    if (delay_ms > 30000) delay_ms = 30000;
    if (*attempt < 15) ++*attempt;
    return (uint32_t)delay_ms;
}

static void sntp_start_once(void) {
    static bool started;
    if (started) return;
    started = true;
    setenv("TZ", "CST-8", 1);
    tzset();
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "ntp.aliyun.com");
    esp_sntp_setservername(1, "ntp.tencent.com");  // 备用服务器，单点故障时自动切换
    esp_sntp_init();
}

static bool s_night_dim;
static void night_dim_tick(void) {
    time_t t = time(NULL);
    struct tm tm_;
    localtime_r(&t, &tm_);
    if (tm_.tm_year + 1900 < 2024) return;  // 未授时
    bool night = (APP_NIGHT_START > APP_NIGHT_END)
        ? (tm_.tm_hour >= APP_NIGHT_START || tm_.tm_hour < APP_NIGHT_END)
        : (tm_.tm_hour >= APP_NIGHT_START && tm_.tm_hour < APP_NIGHT_END);
    if (night != s_night_dim) {
        s_night_dim = night;
        lcd_set_backlight(night ? APP_BL_NIGHT_PCT : APP_BL_DAY_PCT);
    }
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == IP_EVENT) {
        xEventGroupSetBits(wifi, GOT_IP);
        sntp_start_once();
    } else {
        xEventGroupClearBits(wifi, GOT_IP);
        xEventGroupSetBits(wifi, DISCONNECTED);
    }
}

// 逐步检查而非 ESP_ERROR_CHECK 链：NVS/事件循环/WiFi 初始化失败时
// 记录错误并返回 false，由调用方退避重试，避免启动即重启循环。
static bool start_wifi(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err == ESP_OK) err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init: %s", esp_err_to_name(err));
        return false;
    }
#define WIFI_STEP(call) do { \
        err = (call); \
        if (err != ESP_OK) { \
            ESP_LOGE(TAG, "%s: %s", #call, esp_err_to_name(err)); \
            return false; \
        } \
    } while (0)
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    WIFI_STEP(esp_netif_init());
    WIFI_STEP(esp_event_loop_create_default());
    WIFI_STEP(esp_netif_create_default_wifi_sta() ? ESP_OK : ESP_ERR_NO_MEM);
    WIFI_STEP(esp_wifi_init(&init));
    WIFI_STEP(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    WIFI_STEP(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, wifi_event, NULL));
    WIFI_STEP(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL));
    wifi_config_t config = { .sta = { .ssid = APP_WIFI_SSID, .password = APP_WIFI_PASS } };
    WIFI_STEP(esp_wifi_set_mode(WIFI_MODE_STA));
    WIFI_STEP(esp_wifi_set_config(WIFI_IF_STA, &config));
    WIFI_STEP(esp_wifi_start());
#undef WIFI_STEP
    return true;
}

static void fetch(esp_http_client_handle_t client, char *body, metrics_t *m) {
    m->state = OFFLINE;
    if (esp_http_client_open(client, 0) != ESP_OK) return;
    int64_t size = esp_http_client_fetch_headers(client);
    if (size < 0) return;
    int status = esp_http_client_get_status_code(client);
    if (status == 401 || status == 403) m->state = AUTH_ERROR;
    if (status != 200) return;
    m->state = BAD_DATA;
    if (size > BODY_LIMIT) return;
    int n = esp_http_client_read_response(client, body, BODY_LIMIT);
    if (n <= 0 || !esp_http_client_is_complete_data_received(client)) return;
    body[n] = '\0';
    metrics_parse(body, n, m);
}

static void *psram_alloc(size_t bytes) {
    return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void monitor(void *arg) {
    if (!APP_WIFI_SSID[0] || !BASALT_KEY[0]) {
        xQueueOverwrite(samples, &(metrics_t){ .state = CONFIGURE });
        vTaskDelete(NULL);
        return;
    }
    bool wifi_ready = start_wifi();
    cJSON_InitHooks(&(cJSON_Hooks){ .malloc_fn = psram_alloc, .free_fn = free });
    char *body = psram_alloc(BODY_LIMIT + 1);
    esp_http_client_config_t config = {
        .url = BASALT_URL "/metrics", .timeout_ms = 2200,
        .buffer_size = 4096, .disable_auto_redirect = true,
    };
    ESP_ERROR_CHECK(body ? ESP_OK : ESP_ERR_NO_MEM);
    // client 只创建一次并跨采样周期复用，避免每周期重建 TCP/TLS 开销
    esp_http_client_handle_t client = esp_http_client_init(&config);
    ESP_ERROR_CHECK(client ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(esp_http_client_set_header(client, "Authorization", "Bearer " BASALT_KEY));
    unsigned attempt = 0;
    for (;;) {
        if (!wifi_ready) {
            xQueueOverwrite(samples, &(metrics_t){ .state = WIFI });
            vTaskDelay(pdMS_TO_TICKS(wifi_backoff_ms(&attempt)));
            continue;
        }
        if (!(xEventGroupGetBits(wifi) & GOT_IP)) {
            xQueueOverwrite(samples, &(metrics_t){ .state = WIFI });
            xEventGroupClearBits(wifi, DISCONNECTED);
            if (esp_wifi_connect() != ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(wifi_backoff_ms(&attempt)));
                continue;
            }
            EventBits_t result = xEventGroupWaitBits(wifi, GOT_IP | DISCONNECTED,
                                                      pdFALSE, pdFALSE, pdMS_TO_TICKS(30000));
            if (!(result & GOT_IP)) {
                if (!(result & DISCONNECTED)) esp_wifi_disconnect();
                vTaskDelay(pdMS_TO_TICKS(wifi_backoff_ms(&attempt)));
                continue;
            }
            xQueueOverwrite(samples, &(metrics_t){ .state = SYNCING });
            attempt = 0;
        }
        TickType_t start = xTaskGetTickCount();
        metrics_t sample = { .state = OFFLINE };
        fetch(client, body, &sample);
        if (!(xEventGroupGetBits(wifi) & GOT_IP)) continue;
        if (xTaskGetTickCount() - start > pdMS_TO_TICKS(4000)) sample.state = OFFLINE;
        xQueueOverwrite(samples, &sample);
        bool busy = sample.state == READING || sample.state == GENERATING;
        unsigned interval = sample.state == AUTH_ERROR ? 10000 : busy ? 500 : 1000;
        vTaskDelayUntil(&start, pdMS_TO_TICKS(interval));
    }
}

void app_main(void) {
    samples = xQueueCreate(1, sizeof(metrics_t));
    wifi = xEventGroupCreate();
    ESP_ERROR_CHECK(samples && wifi ? ESP_OK : ESP_ERR_NO_MEM);
    lcd_init();
    lv_init();
    lv_tick_set_cb(millis);
    lv_port_disp_init();
    screen_init();
    lv_refr_now(NULL);
    bool lit = false;
    ESP_ERROR_CHECK(xTaskCreate(monitor, "basalt", 10240, NULL, 3, NULL) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);

    bool moving = true;
    uint32_t last = millis(), received = last;
    metrics_t sample = { .state = WIFI };
    int previous = -1;
    unsigned good = 0;
    for (;;) {
        if (!lit && lv_port_disp_first_flush_done()) {
            lcd_set_backlight(APP_BL_DAY_PCT);
            puts("QWEN LCD_READY");
            lit = true;
        }
        bool fresh = xQueueReceive(samples, &sample, pdMS_TO_TICKS(moving ? 16 : 250)) == pdTRUE;
        uint32_t now = millis();
        if (fresh) received = now;
        if (sample.state >= SYNCING && sample.state <= UNLOADED && now - received > 4000) {
            sample = (metrics_t){ .state = OFFLINE };
            fresh = true;
        }
        if (fresh) {
            bool valid = sample.state >= IDLE && sample.state <= UNLOADED;
            if (valid) ++good;
            bool completed = screen_show(&sample);
            if (completed || previous != (int)sample.state || (valid && good % 10 == 0)) {
                printf("QWEN state=%d samples=%u rate_ok=%d gpu_ok=%d slots_ok=%d time_ok=%d completed=%d\n",
                       sample.state, good, valid && sample.rate >= 0, valid && sample.gpu >= 0,
                       valid && sample.slots > 0, valid && sample.seconds >= 0, completed);
                previous = sample.state;
            }
        }
        if (fresh || moving) {
            moving = screen_step(now - last);
            lv_refr_now(NULL);
        }
        last = now;
        night_dim_tick();
    }
}
