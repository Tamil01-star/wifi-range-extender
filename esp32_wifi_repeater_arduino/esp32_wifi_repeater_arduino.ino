#include <Arduino.h>
#include <WiFi.h>

// 1. Your Phone Hotspot / Hall Wi-Fi (MUST be 2.4 GHz!)
#define STA_SSID "YOUR_HALL_WIFI_SSID"
#define STA_PASS "YOUR_HALL_WIFI_PASSWORD"

// 2. New Wi-Fi created by ESP32 for your Room Laptop
#define AP_SSID  "Room_Extender"
#define AP_PASS  "RoomPass1234"

IPAddress ap_ip(192, 168, 4, 1);
IPAddress ap_mask(255, 255, 255, 0);
IPAddress ap_leaseStart(192, 168, 4, 2);
IPAddress ap_dns(8, 8, 8, 8);

void onEvent(arduino_event_id_t event, arduino_event_info_t info) {
  switch (event) {
    case ARDUINO_EVENT_WIFI_STA_START:
      Serial.println("Connecting to Hall Wi-Fi...");
      break;

    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
      Serial.println("Connected to Hall Wi-Fi!");
      break;

    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      Serial.print("Got WAN IP: ");
      Serial.println(WiFi.localIP());
      WiFi.AP.enableNAPT(true);
      Serial.println("NAPT Enabled - Room_Extender is ready for internet!");
      break;

    case ARDUINO_EVENT_WIFI_STA_LOST_IP:
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      Serial.println("Hall Wi-Fi disconnected. Disabling NAPT and retrying...");
      WiFi.AP.enableNAPT(false);
      WiFi.reconnect();
      break;

    case ARDUINO_EVENT_WIFI_AP_STACONNECTED:
      Serial.println("Laptop/device connected to Room_Extender.");
      break;

    case ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED:
      Serial.print("Assigned IP to device: ");
      Serial.println(IPAddress(info.wifi_ap_staipassigned.ip.addr));
      break;

    default:
      break;
  }
}

void setup() {
  Serial.begin(115200);
  Network.onEvent(onEvent);

  WiFi.AP.begin();
  WiFi.AP.config(ap_ip, ap_ip, ap_mask, ap_leaseStart, ap_dns);
  WiFi.AP.create(AP_SSID, AP_PASS);

  if (!WiFi.AP.waitStatusBits(ESP_NETIF_STARTED_BIT, 1000)) {
    Serial.println("Failed to start Room_Extender AP!");
    return;
  }

  WiFi.begin(STA_SSID, STA_PASS);
}

void loop() {
  delay(10000);
}
