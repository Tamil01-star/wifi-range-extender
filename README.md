# ESP32 Wi-Fi Range Extender (NAT Repeater)

Turn an ESP32 into a 2.4 GHz Wi-Fi-to-Wi-Fi NAT router/repeater to extend coverage from a hall router or mobile hotspot to another room.

## Project Structure

- **`esp32_wifi_repeater_arduino/`** — Simple Arduino IDE sketch (uses Arduino-ESP32 v3.x `WiFi.AP.enableNAPT(true)`).
- **`esp32_wifi_repeater/`** — Full ESP-IDF v5.x firmware with NVS persistent config, automatic DNS forwarding, and a web admin portal at `http://192.168.4.1`.

## Important Notes

- **2.4 GHz only:** Standard ESP32 boards only support 2.4 GHz Wi-Fi. If using a mobile hotspot, set the hotspot band to **2.4 GHz**.
- **Power:** Use a stable 5V / 1A+ USB power supply.

## Quick Start (Arduino IDE)

1. Install **Arduino IDE** and add the ESP32 Boards Manager URL:
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json`
2. Install **esp32 by Espressif Systems** (**v3.0.0 or newer**).
3. Open `esp32_wifi_repeater_arduino/esp32_wifi_repeater_arduino.ino`.
4. Update `STA_SSID`, `STA_PASS`, `AP_SSID`, and `AP_PASS`.
5. Select your ESP32 board and COM port, then click **Upload**.

## Quick Start (ESP-IDF v5.x)

```bash
cd esp32_wifi_repeater
idf.py set-target esp32
idf.py -p COMx flash monitor
```

Connect to `Room_Extender` (`RoomPass1234`) and open `http://192.168.4.1` to configure upstream Wi-Fi credentials.
