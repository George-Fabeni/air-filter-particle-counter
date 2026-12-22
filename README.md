# DIY Air Purifier with ESP32

A homemade **Corsi-Rosenthal**-style air purifier (fan + filter), controlled by an **ESP32-C3 SuperMini**. A particle sensor measures air quality, and the fan speed adjusts automatically: it spins slowly when the air is clean and speeds up when pollution rises.

A simplified **Arduino Uno** version is also included. It has no Wi-Fi and only shows data on the Serial Monitor.

## Main features

- **Air quality monitoring:** PM1.0, PM2.5 and PM10 (µg/m³) with the PMS5003 sensor.
- **Temperature and humidity:** with the DHT22 (AM2302) sensor.
- **Automatic fan control:** 25 kHz PWM on a 4-wire fan, with speed readout (rpm) from the tachometer.
- **Web dashboard:** live values, history charts, control settings and CSV export.
- **History:** one record per minute, stored in flash memory (LittleFS), covering 15 to 30 days.
- **Filter load estimate:** tracks how much PM2.5 has passed through the filter and shows when it is time to replace it.
- **Failsafe:** if the particle sensor fails, the fan runs at 50 %.

## Control logic

```
PM2.5 ≤ 10 µg/m³   →  fan at minimum speed (25 %)
PM2.5 ≥ 50 µg/m³   →  fan at 100 %
in between         →  proportional speed
```

- PM2.5 is smoothed (exponential moving average, τ = 30 s) so the fan does not react to isolated spikes.
- Speed **ramps up fast** (+2 %/s) and **ramps down slowly** (−0.2 %/s). The purifier responds quickly to pollution without constantly speeding up and slowing down.
- During the first 30 s after power-up, or if the sensor stops responding for more than 10 s, the fan holds at 50 %.
- From the web page you can switch to **manual mode** or change the thresholds (10 / 50 µg/m³) and the minimum speed. Settings are kept even after the device is powered off.

## Hardware

| Component | Role |
|---|---|
| ESP32-C3 SuperMini | microcontroller, Wi-Fi |
| PMS5003 | particle sensor (UART) |
| DHT22 / AM2302 | temperature and humidity |
| 12 V 4-wire fan | airflow (PWM + tachometer) |
| 12 V power supply + LM2596 buck converter | 12 V for the fan, 5.0 V for the board and sensors |
| 100 nF capacitor (104) | noise filter on the tachometer line |

### Pinout (ESP32-C3)

| Signal | GPIO |
|---|---|
| DHT22 DATA (powered from 3.3 V) | 4 |
| PMS5003 TX | 1 |
| Fan PWM | 3 |
| Fan TACH (+ 104 capacitor to GND) | 2 |

The full wiring for each step is in the `ESQUEMA.md` file inside each folder.

> ⚠️ Never connect 12 V to any board or sensor pin. Never use USB and the LM2596's 5 V on the 5V pin at the same time. Set and measure the LM2596 at 5.0 V **before** connecting the board. All grounds must be tied together, and the fan's ground should go straight to the power supply.

## Repository structure

```
00_fonte_LM2596/        how to set up and check the buck converter (start here)
esp32/
  01_teste_dht22/       standalone DHT22 test
  02_teste_pms5003/     standalone PMS5003 test
  03_projeto_completo/  final firmware (config.h, logic.h, webpage.h)
  04_teste_tach/        fan tachometer and PWM test
arduino/                Arduino Uno version (same tests, no Wi-Fi)
```

> Code comments, folder names and Serial messages are in Portuguese.

## Getting started

1. **Libraries** (Arduino IDE Library Manager): *DHT sensor library* (Adafruit) and *Adafruit Unified Sensor*.
2. **Board:** `ESP32C3 Dev Module`, with **USB CDC On Boot: Enabled**.
3. **Configure** `esp32/03_projeto_completo/config.h`:
   - `WIFI_SSID` / `WIFI_PASS`: your home network. With it, the clock is set over the internet (NTP).
   - Pins, PM2.5 thresholds and filter capacity, if you want to change them.
4. **Test step by step:** the LM2596 first, then tests `01` and `02`, and finally the complete project.
5. **Open the dashboard:**
   - On your home network: `http://purificador.local` or the IP shown on the Serial Monitor.
   - Without a home network: connect to the **Purificador** Wi-Fi (password `purificador123`) and open `http://192.168.4.1`.

> The ESP32 has no battery-backed clock. Without a home network, it gets the time from the browser when the page is opened. **History is only recorded after the time has been set.**

### Serial Monitor commands (115200 baud)

| Key | Action |
|---|---|
| `d` | self-test (sensors, fan, Wi-Fi, clock) |
| `f` | fan test: 25 / 50 / 75 / 100 %, 6 s each |

Every 5 s the Serial Monitor prints a status line:

```
PM1=1 PM2.5=2 PM10=2 | T=27.3 C UR=67% | fan=25% 855rpm | filtro=0.0% | hora=ok | http://192.168.4.1
```

(`UR` = relative humidity, `filtro` = filter load, `hora` = clock status.)

## License

Choose the license you prefer (e.g. MIT).
