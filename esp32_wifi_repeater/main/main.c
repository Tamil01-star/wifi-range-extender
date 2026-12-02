#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "lwip/ip4_addr.h"
#include "lwip/lwip_napt.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "wifi_repeater";

#define NVS_NAMESPACE "repeater_cfg"
#define DEFAULT_STA_SSID "Hall_WiFi"
#define DEFAULT_STA_PASS "HallPassword123"
#define DEFAULT_AP_SSID  "Room_Extender"
#define DEFAULT_AP_PASS  "RoomPass1234"
#define AP_MAX_CONN      4

static esp_netif_t *s_sta_netif = NULL;
static esp_netif_t *s_ap_netif = NULL;
static bool s_napt_enabled = false;
static bool s_sta_connected = false;
static char s_sta_ip_str[16] = "Not connected";

typedef struct {
    char sta_ssid[33];
    char sta_pass[65];
    char ap_ssid[33];
    char ap_pass[65];
} repeater_config_t;

static repeater_config_t s_cfg;

static void url_decode(char *dst, const char *src, size_t dst_size) {
    size_t i = 0;
    while (*src && i + 1 < dst_size) {
        if (*src == '%' && isxdigit((unsigned char)src[1]) && isxdigit((unsigned char)src[2])) {
            char hex[3] = { src[1], src[2], '\0' };
            dst[i++] = (char)strtol(hex, NULL, 16);
            src += 3;
        } else if (*src == '+') {
            dst[i++] = ' ';
            src++;
        } else {
            dst[i++] = *src++;
        }
    }
    dst[i] = '\0';
}

static void extract_form_field(const char *body, const char *key, char *out, size_t out_size) {
    size_t key_len = strlen(key);
    const char *p = body;
    while (p && *p) {
        if (strncmp(p, key, key_len) == 0 && p[key_len] == '=') {
            const char *val_start = p + key_len + 1;
            const char *val_end = strchr(val_start, '&');
            size_t raw_len = val_end ? (size_t)(val_end - val_start) : strlen(val_start);
            char *raw = malloc(raw_len + 1);
            if (raw) {
                memcpy(raw, val_start, raw_len);
                raw[raw_len] = '\0';
                url_decode(out, raw, out_size);
                free(raw);
            }
            return;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
}

static void load_config(void) {
    strncpy(s_cfg.sta_ssid, DEFAULT_STA_SSID, sizeof(s_cfg.sta_ssid) - 1);
    strncpy(s_cfg.sta_pass, DEFAULT_STA_PASS, sizeof(s_cfg.sta_pass) - 1);
    strncpy(s_cfg.ap_ssid, DEFAULT_AP_SSID, sizeof(s_cfg.ap_ssid) - 1);
    strncpy(s_cfg.ap_pass, DEFAULT_AP_PASS, sizeof(s_cfg.ap_pass) - 1);

    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        size_t len;
        len = sizeof(s_cfg.sta_ssid);
        nvs_get_str(handle, "sta_ssid", s_cfg.sta_ssid, &len);
        len = sizeof(s_cfg.sta_pass);
        nvs_get_str(handle, "sta_pass", s_cfg.sta_pass, &len);
        len = sizeof(s_cfg.ap_ssid);
        nvs_get_str(handle, "ap_ssid", s_cfg.ap_ssid, &len);
        len = sizeof(s_cfg.ap_pass);
        nvs_get_str(handle, "ap_pass", s_cfg.ap_pass, &len);
        nvs_close(handle);
    }
}

static esp_err_t save_config(const repeater_config_t *cfg) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    nvs_set_str(handle, "sta_ssid", cfg->sta_ssid);
    nvs_set_str(handle, "sta_pass", cfg->sta_pass);
    nvs_set_str(handle, "ap_ssid", cfg->ap_ssid);
    nvs_set_str(handle, "ap_pass", cfg->ap_pass);
    err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

static void update_ap_dns_from_sta(void) {
    esp_netif_dns_info_t dns;
    if (esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns) != ESP_OK ||
        dns.ip.u_addr.ip4.addr == 0) {
        IP4_ADDR(&dns.ip.u_addr.ip4, 8, 8, 8, 8);
        dns.ip.type = ESP_IPADDR_TYPE_V4;
    }

    esp_netif_dhcps_stop(s_ap_netif);
    dhcps_offer_t offer_dns = OFFER_DNS;
    esp_netif_dhcps_option(
        s_ap_netif,
        ESP_NETIF_OP_SET,
        ESP_NETIF_DOMAIN_NAME_SERVER,
        &offer_dns,
        sizeof(offer_dns)
    );
    esp_netif_set_dns_info(s_ap_netif, ESP_NETIF_DNS_MAIN, &dns);
    esp_netif_dhcps_start(s_ap_netif);

    ESP_LOGI(TAG, "Updated SoftAP DHCP DNS to " IPSTR, IP2STR(&dns.ip.u_addr.ip4));
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data) {
    if (event_base == WIFI_EVENT) {
        switch (event_id) {
            case WIFI_EVENT_STA_START:
                ESP_LOGI(TAG, "STA started, connecting to '%s'...", s_cfg.sta_ssid);
                esp_wifi_connect();
                break;

            case WIFI_EVENT_STA_DISCONNECTED:
                s_sta_connected = false;
                snprintf(s_sta_ip_str, sizeof(s_sta_ip_str), "Reconnecting...");
                ESP_LOGW(TAG, "STA disconnected, retrying in 2s...");
                vTaskDelay(pdMS_TO_TICKS(2000));
                esp_wifi_connect();
                break;

            case WIFI_EVENT_AP_START: {
                esp_netif_ip_info_t ap_ip;
                if (esp_netif_get_ip_info(s_ap_netif, &ap_ip) == ESP_OK && !s_napt_enabled) {
                    ip_napt_enable(ap_ip.ip.addr, 1);
                    s_napt_enabled = true;
                    ESP_LOGI(TAG, "NAPT enabled on SoftAP (" IPSTR ")", IP2STR(&ap_ip.ip));
                }
                break;
            }

            case WIFI_EVENT_AP_STACONNECTED: {
                wifi_event_ap_staconnected_t *ev = (wifi_event_ap_staconnected_t *)event_data;
                ESP_LOGI(TAG, "Client connected to Room AP (AID=%d)", ev->aid);
                break;
            }

            case WIFI_EVENT_AP_STADISCONNECTED: {
                wifi_event_ap_stadisconnected_t *ev = (wifi_event_ap_stadisconnected_t *)event_data;
                ESP_LOGI(TAG, "Client disconnected from Room AP (AID=%d)", ev->aid);
                break;
            }

            default:
                break;
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        s_sta_connected = true;
        snprintf(s_sta_ip_str, sizeof(s_sta_ip_str), IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "STA got IP: %s", s_sta_ip_str);
        update_ap_dns_from_sta();
    }
}

static esp_err_t root_get_handler(httpd_req_t *req) {
    char html[1800];
    snprintf(
        html,
        sizeof(html),
        "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
        "<title>ESP32 Wi-Fi Repeater</title>"
        "<style>body{font-family:sans-serif;max-width:440px;margin:30px auto;padding:0 16px}"
        "input{width:100%%;padding:8px;margin:6px 0 14px;box-sizing:border-box}"
        "button{width:100%%;padding:10px;background:#0b57d0;color:#fff;border:0;border-radius:4px;font-size:16px}"
        ".box{background:#f3f4f6;padding:12px;border-radius:6px;margin-bottom:16px}</style></head><body>"
        "<h2>ESP32 Wi-Fi Repeater</h2>"
        "<div class='box'><b>Upstream Status:</b> %s<br><b>WAN IP:</b> %s</div>"
        "<form method='POST' action='/save'>"
        "<h3>Hall Wi-Fi / Mobile Hotspot (Upstream)</h3>"
        "<label>SSID</label><input name='sta_ssid' value='%s' maxlength='32' required>"
        "<label>Password</label><input name='sta_pass' type='password' value='%s' maxlength='64'>"
        "<h3>Room Extender Wi-Fi (AP)</h3>"
        "<label>SSID</label><input name='ap_ssid' value='%s' maxlength='32' required>"
        "<label>Password (min 8 chars)</label><input name='ap_pass' type='password' value='%s' minlength='8' maxlength='64' required>"
        "<button type='submit'>Save &amp; Reboot</button>"
        "</form></body></html>",
        s_sta_connected ? "Connected" : "Disconnected",
        s_sta_ip_str,
        s_cfg.sta_ssid,
        s_cfg.sta_pass,
        s_cfg.ap_ssid,
        s_cfg.ap_pass
    );

    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
}

static void reboot_task(void *arg) {
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

static esp_err_t save_post_handler(httpd_req_t *req) {
    if (req->content_len <= 0 || req->content_len > 512) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid form length");
        return ESP_FAIL;
    }

    char body[513];
    int received = httpd_req_recv(req, body, req->content_len);
    if (received <= 0) {
        return ESP_FAIL;
    }
    body[received] = '\0';

    repeater_config_t new_cfg = s_cfg;
    extract_form_field(body, "sta_ssid", new_cfg.sta_ssid, sizeof(new_cfg.sta_ssid));
    extract_form_field(body, "sta_pass", new_cfg.sta_pass, sizeof(new_cfg.sta_pass));
    extract_form_field(body, "ap_ssid", new_cfg.ap_ssid, sizeof(new_cfg.ap_ssid));
    extract_form_field(body, "ap_pass", new_cfg.ap_pass, sizeof(new_cfg.ap_pass));

    if (strlen(new_cfg.ap_pass) < 8) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "AP password must be at least 8 chars");
        return ESP_FAIL;
    }

    save_config(&new_cfg);
    httpd_resp_set_type(req, "text/html");
    httpd_resp_sendstr(req, "<html><body><h3>Settings saved! Rebooting ESP32...</h3>"
                            "<p>Reconnect your laptop to the Room Wi-Fi in ~5 seconds.</p></body></html>");

    xTaskCreate(reboot_task, "reboot_task", 2048, NULL, 5, NULL);
    return ESP_OK;
}

static void start_webserver(void) {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) == ESP_OK) {
        httpd_uri_t root = { .uri = "/", .method = HTTP_GET, .handler = root_get_handler };
        httpd_uri_t save = { .uri = "/save", .method = HTTP_POST, .handler = save_post_handler };
        httpd_register_uri_handler(server, &root);
        httpd_register_uri_handler(server, &save);
        ESP_LOGI(TAG, "Web config portal started at http://192.168.4.1");
    }
}

void app_main(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    load_config();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));

    wifi_config_t sta_config = { 0 };
    strncpy((char *)sta_config.sta.ssid, s_cfg.sta_ssid, sizeof(sta_config.sta.ssid));
    strncpy((char *)sta_config.sta.password, s_cfg.sta_pass, sizeof(sta_config.sta.password));
    sta_config.sta.threshold.authmode = strlen(s_cfg.sta_pass) > 0 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    wifi_config_t ap_config = { 0 };
    strncpy((char *)ap_config.ap.ssid, s_cfg.ap_ssid, sizeof(ap_config.ap.ssid));
    strncpy((char *)ap_config.ap.password, s_cfg.ap_pass, sizeof(ap_config.ap.password));
    ap_config.ap.ssid_len = strlen(s_cfg.ap_ssid);
    ap_config.ap.max_connection = AP_MAX_CONN;
    ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_config));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    start_webserver();
}
