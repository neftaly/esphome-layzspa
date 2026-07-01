# esphome-layzspa

ESPHome component for Bestway Lay-Z-SPA hot tubs (Miami 2021, 6-wire TYPE1).

ESP32-C6 man-in-the-middle between the pump controller (CIO) and display panel (DSP). The physical panel keeps working normally while adding full Home Assistant control.

## Home Assistant Entities

| Type | Entity | Purpose |
|------|--------|---------|
| Climate | Hot Tub | Current/target temp, heat on/off, action (HEATING/IDLE/OFF) |
| Switch | Pump | Toggle water pump |
| Switch | Bubbles | Toggle air bubbles |
| Switch | Power | Master power on/off |
| Switch | Locked | Toggle keypad lock |

## Hardware

### BOM

| Qty | Part | Notes |
|-----|------|-------|
| 1 | ESP32-C6 dev board | Any variant with exposed GPIOs |
| 1 | HW-221 / TXS0108E 8-channel bidirectional level shifter | Or similar 5V↔3.3V shifter |
| 2 | JST-SM 6-pin connectors | Male + female to splice into existing cable |
| — | Hookup wire, heat shrink | |

### Wiring

The ESP32-C6 sits between the pump (CIO) and display panel (DSP). All signals pass through the level shifter.

For the HW-221/TXS0108E board:

| HW-221 pin | Connect to |
|------------|------------|
| `VA` | ESP32 `3V3` |
| `VB` | Spa `5V` |
| `GND` | Common ground: spa + ESP32 |
| `OE` | ESP32 `3V3` / `VA` |
| `A1`-`A8` | ESP32 3.3V-side GPIO signals |
| `B1`-`B8` | Spa 5V-side CIO/DSP signals |

`OE` is required. If it is left floating or low, the TXS0108E outputs are disabled.

```
                    HW-221 / TXS0108E
CIO (pump)          HV           LV          ESP32-C6
──────────         ────         ────         ────────
5V ────────┬────── VB                 VA ─── 3.3V
           │                          OE ─── 3.3V
GND ───────┼────── GND               GND ─── GND
DATA ──────┼────── 1 ──────────── 1 ──────── GPIO7
CLK ───────┼────── 2 ──────────── 2 ──────── GPIO6
CS ────────┼────── 3 ──────────── 3 ──────── GPIO18
           └────── VIN (powers ESP from spa 5V)

DSP (panel)
──────────
DATA ──────────── 4 ──────────── 4 ──────── GPIO10
CLK ───────────── 5 ──────────── 5 ──────── GPIO11
CS ────────────── 6 ──────────── 6 ──────── GPIO19
```

**Power:** The ESP32-C6 is powered from the spa's 5V rail via the VIN pin. No separate USB power needed after initial flashing.

**USB flashing:** Do not use GPIO12 or GPIO13 for spa signals on ESP32-C6; they are the native USB data pins. The pinout above avoids those pins and the common ESP32-C6 strapping pins.

## Installation

1. **Clone this repo** into your ESPHome config directory:

   ```bash
   cd ~/esphome
   git clone https://github.com/YOUR_USER/esphome-layzspa.git
   ```

2. **Copy or symlink** `bestway-spa.yaml` to your ESPHome config root, or use `packages:` to include it.

3. **Install ESPHome locally**:

   ```bash
   python3 -m venv .venv
   .venv/bin/python -m pip install -r requirements.txt
   ```

4. **Edit secrets** — add `wifi_ssid`, `wifi_password`, `api_key`, `ota_password`, and `ap_password` to your `secrets.yaml`.

5. **Flash** via USB for the first time:

   ```bash
   PLATFORMIO_CORE_DIR=.platformio UV_CACHE_DIR=.uv-cache .venv/bin/esphome run bestway-spa.yaml
   ```

   Subsequent updates go over-the-air (OTA).

6. **Wire up** the ESP32-C6 between CIO and DSP as shown above, then power cycle the spa.

## Credits

Protocol details from [visualapproach/WiFi-remote-for-Bestway-Lay-Z-SPA](https://github.com/visualapproach/WiFi-remote-for-Bestway-Lay-Z-SPA) and related projects by [ximon](https://github.com/ximon/Hot-tub-remote) and [markgdev](https://github.com/markgdev/layzspa_remote).
