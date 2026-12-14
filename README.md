# DeskPet-S3 (`esp32-s3-desk-pet`)

An interactive **ESP32-S3** smart desk companion featuring a 128×64 I2C OLED display with parametric eye morphing, MPU6050 motion sensing, internal capacitive touch, haptic & audio feedback, a real-time WebSocket PWA dashboard, Wi-Fi Captive Portal, live weather/NTP sync, and authenticated Web OTA updates.

---

## Features

- **Expressive OLED Animation Engine (`50 FPS`)**
  - **28 `PetMood` states** (`NORMAL`, `HAPPY`, `DIZZY`, `ANGRY`, `SLEEPING`, `FOCUSED`, `LOVE`, `CURIOUS`, `SURPRISED`, `BORED`, `COOL`, `WINK`, `SAD`, `GIGGLE`, `YAWN`, `SNEEZE`, `HICCUP`, `DOZING`, `FLY_CHASE`, `LOOK_UP`, `STUDY`, `GUARD`, `GUARD_ALERT`, `EXCITED`, `ALARM_RING`, `GRUDGE`, `EATING`, `COFFEE`).
  - Smooth **`EyeMorphState`** parametric interpolation (eye widths, heights, vertical offsets, corner radii, top-lid droop, angry/sad slants) combined with micro-saccades and a two-phase blink-curtain transition.
  - Animated OLED weather overlays, notification banners, Pomodoro progress bar, and OTA progress screen.
- **Needs, Personality & Caffeine Engine**
  - Tracks persistent stats (`energy`, `fullness`, `happiness`, `grudge`, `playfulness`, `affection`, `curiosity`, `bondLevel`, `totalPets`, `totalFeeds`) and 24-hour `hourlyVisits` habit history in NVS (`Preferences`) with a `0x50455432` (`PET2`) magic header.
  - Multi-cup **Caffeine Wakefulness** system that boosts alertness and triggers hyper-active behavior.
- **Special Modes**
  - **Study Mode** & **Pomodoro Timer** (e.g. 25-minute focus sessions with on-screen progress bar and completion chime).
  - **Guard Mode** using MPU6050 motion/tamper detection with visual/audio alerts and a 1.5-second touch-hold unlock bar.
  - **Alarm Clock** synchronized via NTP (`pool.ntp.org`, GMT+3:30) with animated ringing and remote/touch dismissal.
  - **Eco / Power-Save Mode** for reduced power consumption.
- **Real-Time WebSocket PWA Dashboard**
  - Served directly from ESP32-S3 flash (`PROGMEM`) on HTTP port `80` with live telemetry pushed over **WebSockets** (port `81`) every `600 ms` (or immediately on state changes).
  - Installable **Progressive Web App (PWA)** (`/manifest.json`, `/icon.svg`), accessible via IP or `http://deskpet.local` (mDNS).
- **Captive Portal & Web OTA**
  - Automatic fallback AP (`DeskPet-S3-Setup`) with `DNSServer` captive redirect, Wi-Fi network scanner, and optional Static IP / Gateway configuration (`/wifi`).
  - Password-protected **Web OTA** (`/ota`) with `.bin` validation and live OLED upload progress.
- **Live Weather Integration**
  - Fetches current weather and temperature from **Open-Meteo** (no API key required).

---

## Hardware & Pinout

| Component | Interface / Details | ESP32-S3 Pin | Notes |
| :--- | :--- | :--- | :--- |
| **OLED Display (SSD1306)** | I2C (`0x3C`, 128×64) | `GPIO 8` (SDA), `GPIO 9` (SCL) | I2C Fast Mode (`400 kHz`) |
| **IMU (MPU6050)** | I2C (Accel/Gyro) | `GPIO 8` (SDA), `GPIO 9` (SCL) | `±8G`, `±500°/s`, `21 Hz` DLPF |
| **Buzzer** | Digital / Tone (`BUZZER_PIN`) | `GPIO 4` | Driven asynchronously via FreeRTOS queue |
| **Capacitive Touch** | Internal Touch (`TOUCH_PIN`) | `GPIO 5` | Auto-calibrated baseline (`TOUCH_SENSITIVITY = 3000`) |
| **Vibration Motor** | PWM (`VIBRO_PIN`) | `GPIO 6` | Driven via transistor + `1 kΩ` resistor |
| **Battery ADC (Optional)** | `ADC1_CH0` (`BATTERY_PIN`) | `GPIO 1` | Disabled by default (`BATTERY_ADC_ENABLED = false`); requires `2 × 100 kΩ` voltage divider (`BATTERY_DIVIDER_RATIO = 2.0f`) |

---

## System Architecture & Optimization Techniques

### 1. Dual-Core FreeRTOS Task Split
- **Core 1 (`loop()`)**: Runs the ~50 FPS OLED rendering pipeline, `EyeMorphState` interpolation, capacitive touch processing, MPU6050 shake/dizzy accumulation, needs/personality simulation, and deferred NVS writes.
- **Core 0 (`SoundTask`, Priority 2, Stack 4096)**: Consumes `SoundEffect` events from `soundQueue` (`xQueueCreate(10, sizeof(uint8_t))`) to play 22 distinct melodies and sound effects without blocking display frames.
- **Core 0 (`NetTask`, Priority 1, Stack 10240)**: Manages Wi-Fi / Captive Portal, `WebServer` (port 80), `WebSocketsServer` (port 81), mDNS, NTP sync, and Open-Meteo HTTP requests.

### 2. Thread Safety & Flash Wear Protection
- **Mutex Synchronization**: Shared state (`SharedData`) is protected by `dataMutex` (`xSemaphoreCreateMutex()`), with `loop()` copying a local snapshot before rendering.
- **Deferred NVS Persistence**: Dirty flags (`bondDirty`, `statsDirty`, `alarmPrefsDirty`, `powerSaveDirty`) batch writes to ESP32 NVS (`Preferences`) to avoid blocking and minimize flash wear.

### 3. Memory & Signal Optimizations
- **`PROGMEM` Web Assets**: Embedded HTML, CSS, JavaScript, SVG icon, and PWA manifest (`WEB_DASHBOARD_HTML`, `WIFI_PORTAL_HTML`, `OTA_PAGE_HTML`, `PWA_MANIFEST_JSON`, `PWA_ICON_SVG`) reside in flash memory to preserve SRAM.
- **Adaptive Touch Filtering**: `calibrateTouch()` establishes a startup baseline; runtime reads use exponential moving average (EMA) filtering and Schmitt-trigger hysteresis (release threshold at `55%` of press threshold) to prevent jitter.
- **Power-Saving Mode**: Dynamically adjusts OLED contrast (`setOledContrast`), switches Wi-Fi sleep between `WIFI_PS_MIN_MODEM` and `WIFI_PS_MAX_MODEM`, caps TX power at `15 dBm` (`WIFI_POWER_15dBm`), and reduces sleep-state frame rate (`45 ms` loop delay).

---

## Dependencies

Install the **ESP32 Arduino Core** (select **ESP32S3 Dev Module**) and the following libraries via Arduino Library Manager:

- `WebSockets` (by Markus Sattler)
- `ArduinoJson`
- `Adafruit GFX Library`
- `Adafruit SSD1306`
- `Adafruit MPU6050`
- `Adafruit Unified Sensor`

*(Built-in ESP32 core libraries used: `WiFi`, `WebServer`, `DNSServer`, `ESPmDNS`, `Update`, `HTTPClient`, `Wire`, `Preferences`, `time`.)*

---

## Configuration & Flashing

1. Open `deskpet-s3.ino` in the **Arduino IDE**.
2. Review and update the user configuration constants at the top of `deskpet-s3.ino` before flashing:
   - `DEFAULT_WIFI_SSID` / `DEFAULT_WIFI_PASS` — Default Wi-Fi credentials (or configure later via the `DeskPet-S3-Setup` captive portal).
   - `OTA_USER` / `OTA_PASS` — Credentials for `/ota` firmware updates (**change the defaults before deploying**).
   - `cityLat` / `cityLon` — Latitude and longitude for Open-Meteo weather.
   - `gmtOffset_sec` — Timezone offset in seconds (default `12600` for UTC+3:30).
   - `BATTERY_ADC_ENABLED` — Set to `true` if a `2 × 100 kΩ` resistor divider is connected to `GPIO 1`.
3. Select **ESP32S3 Dev Module** in **Tools → Board**, choose the appropriate COM/USB port, and click **Upload**.
4. Once connected to Wi-Fi, open `http://deskpet.local` (or the IP shown on the OLED) in a browser to access the dashboard or install it as a PWA.

---

## License

This project is licensed under the [MIT License](LICENSE).
