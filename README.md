# ESP32 Spotify Controller & Macropad

<p align="center">
  <img width="400" height="300" alt="20261220_200903" src="https://github.com/user-attachments/assets/0d734c7c-0fde-4d68-b9f0-79f6a082005a" />
</p>

An ESP32-based desktop companion featuring a **macropad**, **real-time Spotify display** with synced lyrics, and a **BME680 weather station** in a 3-mode carousel.

## Overview

The device acts as a PC macropad with preset shortcuts triggered by pressing the physical buttons or turning the rotary encoder. It also integrates with Spotify to display the currently playing track, artist, and album artwork over an animated color gradient sampled from the cover art, alongside real-time synced lyrics for supported tracks.

- **Macropad:** Connect the ESP32 to your PC over USB and run `pc_bridge.py` to handle shortcuts, media controls, and automatic sleep-state sync.
- **Spotify Integration:** Connect the ESP32 to Wi-Fi. For real-time synced lyrics, install the Spotify desktop app with **Spicetify**, the **Spicy Lyrics** extension, and the custom `esp-lyrics-bridge.js` extension to forward lyrics to `pc_bridge.py`.
- **Switching Modes:** Hold the **Middle button** and tap either the **Left** or **Right** button to cycle through the carousel (`Spotify` ↔ `Weather Station` ↔ `Macropad`).

## Wiring & Pinout

*Platform:* ESP32 DevKit V1

| Component | Pin | ESP32 GPIO |
| :--- | :--- | :--- |
| **KY-040 Rotary Encoder** | `CLK` | `GPIO 13` |
| | `DT` | `GPIO 27` |
| | `SW` | `GPIO 14` |
| **Mechanical Buttons** | Left | `GPIO 32` |
| | Middle (Mode Modifier) | `GPIO 33` |
| | Right | `GPIO 25` |
| **BME680 Sensor (I2C)** | `SDA` | `GPIO 21` |
| | `SCL` | `GPIO 22` |
| **1.8" ST7735 TFT (160×128)** | `LED` (Backlight PWM) | `GPIO 4` |
| | `CS`, `DC`, `RST`, `MOSI`, `SCK` | See `User_Setup.h` |

> **Wiring Diagram:**
<img width="390" height="578" alt="wiring" src="https://github.com/user-attachments/assets/277c0263-8e9a-4e49-bd2b-dbae1f764424" />

## Code Overview

The project consists of three main code files plus two configuration files:

- **`main.cpp`** — ESP32 firmware handling the ST7735 display UI, animated gradients, BME680 readings, encoder/button inputs, Wi-Fi/Spotify polling, and PC-linked sleep mode.
- **`pc_bridge.py`** — Local Python bridge running on your PC to connect the ESP32 over USB serial, execute keyboard/media shortcuts, send heartbeats for sleep sync, and stream lyrics.
- **`esp-lyrics-bridge.js`** — Custom Spicetify extension that captures live word-by-word lyrics from Spicy Lyrics and forwards them to `pc_bridge.py`.
- **`User_Setup.h`** — Preconfigured display setup file for the `TFT_eSPI` library.
- **`platformio.ini`** — PlatformIO IDE configuration and library dependencies.

All source files are included directly in this repository alongside this README.

## Setup

1. Create a **Spotify Developer App** and obtain your **Client ID**, **Client Secret**, and **Refresh Token**.
2. Insert your Wi-Fi credentials and Spotify API tokens into `main.cpp` and `pc_bridge.py`.
3. Place `User_Setup.h` in your `TFT_eSPI` configuration, then build and flash `main.cpp` to the ESP32 using PlatformIO (`platformio.ini`).
4. Copy `esp-lyrics-bridge.js` into your Spicetify `Extensions` folder, enable it, and run `spicetify apply`.
5. Run `pc_bridge.py` on your PC with the ESP32 connected via USB.
