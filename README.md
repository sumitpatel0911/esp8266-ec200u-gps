
# 🚗 PILAB-GPS ESP8266+EC200U 💡

Effortless vehicle GPS tracker with WiFi AP setup, real IMEI/IST, random live location, and Firebase cloud sync — all in one! 🔥

## ⚡ Features

- ESP8266 + EC200U Quectel LTE/CAT1 module
- **WiFi AP with WebForm** for config (vehicle, RTMP links) 🌐
- Persistent config via EEPROM (NVS) 💾
- LED status: RED (setup), BLINKING BLUE (normal) 🔴🔵
- Button: Hold GPIO13/D7 for 3s = Factory Reset 🧹
- On setup:
    - Reads real IMEI 📱
    - Fetches true IST time using NTP (AT+QNTP) ⏳
    - `PUT` device main record to Firebase `/device_data/<veh>.json` 🟢
    - Every 5 sec: `PUT` fake live GPS (`/device_data/<veh>/live-gps.json`) with random Ahmedabad-ish coords + IST ⏲️
    - `/live-gps` keeps updating – only this record is overwritten endlessly 🚀


## 🛠 How It Works

1. **No config?** Device goes to AP mode ("PILAB-GPS"), host config page 🛜
2. **Configured?** Connects modem, sends cloud records, blinks blue LED
3. **EEPROM used** for config save/load, magic and size checked 👾
4. **All POSTs** done via EC200U AT commands (`QHTTPPUT`) on LTE 📡
5. **GPS data** is randomized within ±300m Ahmedabad area 🤖

## 📋 Quick Usage

- Connect to `PILAB-GPS` WiFi AP, open in browser, fill details \& submit
- To reset everything: hold button for 3s
- Status is always visible via LEDs


## 🚦LED Codes

| Color | Mode |
| :-- | :-- |
| 🔴 Red | Setup/No config [AP] |
| 🔵 Blue | Blinking: Normal mode |

## 🆒 Cool Stuff

- Real IMEI + IST timestamps for all records 🛰️
- 100% local config, no secrets exposed
- Editable config live from browser (AP page) 💻
- Plug, play, and get continuous GPS sync!


## 🚀 Dependencies

- ESP8266 core
- Quectel EC200U CAT1 module (UART: D6/D5)
- Firebase Realtime Database (as endpoint)


## 💬 Sample Config Fields

- Vehicle Number
- 4x RTMP links (for streaming/video channels)


## 📝 Notes

- Main config is `PUT` once, live GPS keeps updating
- Button holding = safe factory reset (no wires, no fuss!)
- Code location: Ahmedabad by default, tweak `BASE_LAT`, `BASE_LON` for your city

***

**Made for fast prototyping and real-time GPS sync on the Indian highways! 🇮🇳**
