# XIAO ESP32-C3 E-Paper Calendar & To-Do List

A sophisticated, low-power combined firmware for the **Seeed Studio XIAO ESP32-C3** and the **4.26" ePaper Display**. This project merges a productivity To-Do list with a synced Calendar view, providing a high-visibility, persistent dashboard for your daily tasks and events.

## 🚀 Features

- **Dual-Mode Display:** Seamlessly toggle between a detailed **To-Do List** and a **Monthly Calendar**.
- **Web Interface:** Built-in mobile-friendly web portal for adding, editing, reordering, and deleting tasks.
- **MQTT Sync:** Automatically receives and displays calendar events via MQTT.
- **Dynamic Rotation:** Support for 0° and 180° rotation to suit any mounting orientation.
- **Smart Power Management:** 
  - Supports both **Light Sleep** and **Deep Sleep**.
  - Optimized for battery operation with integrated monitoring.
  - Periodic wake-up and manual sleep trigger.
- **Reliable Single-Button Interaction:** Advanced hold-threshold logic for intuitive control.

## 🛠 Hardware Required

- **Microcontroller:** [Seeed Studio XIAO ESP32-C3](https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5433.html)
- **Display:** [4.26" E-Ink Display (SSD1677)](https://www.seeedstudio.com/Seeed-Studio-ePaper-Breakout-Board-for-XIAO-p-5582.html)
- **Breakout:** XIAO ePaper Breakout Board.
- **Battery:** 3.7V LiPo battery.

## 🔌 Wiring Guide (XIAO ESP32-C3)

| Pin Name | XIAO Pin | GPIO |
| :--- | :--- | :--- |
| **BUSY** | D5 | GPIO 7 |
| **CS** | D1 | GPIO 3 |
| **D/C** | D3 | GPIO 5 |
| **RST (Reset)** | D0 | GPIO 2 |
| **SCK** | D8 | GPIO 8 |
| **SDI (MOSI)** | D10 | GPIO 10 |
| **Button** | D4 | GPIO 6 |

## 🕹 Interaction

The project uses a single physical button (connected to **D4/GPIO6**) with duration-based logic:

| Action | Hold Time | Result |
| :--- | :--- | :--- |
| **Quick Click** | < 1.5s | **Toggle Mode** (Calendar <-> To-Do) |
| **Medium Hold** | 2 - 4s | **Enter Sleep** (Manual Power Off) |
| **Long Hold** | > 6s | **Rotate Display** (Toggle 180°) |

*Note: Actions trigger upon **release** of the button.*

## 💻 Software Setup

### 1. Build with PlatformIO
This project is designed for **PlatformIO**. To build and upload:

```bash
pio run --target upload
```

### 2. Configuration
Upon first boot, the device will attempt to connect to WiFi using saved preferences. You can configure the following via the Web Settings page:
- **WiFi Credentials** (SSID/Password)
- **MQTT Broker** (IP/Port/Topic)
- **Sleep Duration**
- **Timezone Offset**

### 3. MQTT Calendar Format
The device expects a JSON array on the configured MQTT topic:
```json
[
  {"d": "26-Apr", "s": "10:00", "t": "Morning Sync"},
  {"d": "27-Apr", "s": "14:30", "t": "Project Review"}
]
```

## 📚 Libraries Used

- `Adafruit GFX`: Core graphics functions.
- `Seeed_GFX`: Optimized display drivers.
- `ArduinoJson`: JSON parsing for To-Do and MQTT data.
- `PubSubClient`: MQTT connectivity.
- `QRCode`: URL generation for the local web portal.

## 📝 License
MIT License - Feel free to use and modify for your own projects!
