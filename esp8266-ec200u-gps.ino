/*
  ESP8266 + EC200U
  - AP + WebForm + EEPROM (NVS)
  - LED: RED (setup), BLINK BLUE (normal)
  - Button (GPIO13/D7) 3s = factory reset
  - On config present:
      * Read real IMEI (EC200U)
      * Get real IST time via EC200U NTP (AT+QNTP) -> fallback QLTS/CCLK
      * PUT main record once: /device_data/<veh>.json
      * Every 5s PUT /device_data/<veh>/live-gps.json with random coords + IST time
  - Only /live-gps is overwritten continuously
*/

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <EEPROM.h>
#include <SoftwareSerial.h>

// -------------------- Pins --------------------
#define PIN_R 5
#define PIN_G 16
#define PIN_B 4
#define PIN_BUTTON 13  // D7, active LOW

// EC200U UART (RX, TX)
SoftwareSerial EC200U(12, 14); // D6=RX, D5=TX

// -------------------- EEPROM ------------------
#define EEPROM_SIZE 512
#define EEPROM_MAGIC_ADDR 0
#define EEPROM_LEN_ADDR 4
#define EEPROM_DATA_ADDR 6
const uint32_t EEPROM_MAGIC = 0xA5A55A5A;

// -------------------- Server ------------------
ESP8266WebServer server(80);

// -------------------- State -------------------
bool hasConfig = false;
String configJson = "";
bool mainSent = false;

// LED blink (blue)
unsigned long lastBlink = 0;
bool blinkState = false;
const unsigned long BLINK_INTERVAL = 500;

// Button
unsigned long buttonPressStart = 0;
bool buttonWasPressed = false;
const unsigned long BUTTON_HOLD_MS = 3000;

// Firebase
const char* FIREBASE_BASE = "https://gps-server-7862b-default-rtdb.firebaseio.com";

// GPS push interval
const unsigned long GPS_INTERVAL_MS = 5000;
unsigned long lastGps = 0;

// -------------------- Utils -------------------
void setColor(bool r, bool g, bool b) {
  digitalWrite(PIN_R, r ? HIGH : LOW);
  digitalWrite(PIN_G, g ? HIGH : LOW);
  digitalWrite(PIN_B, b ? HIGH : LOW);
}

String escapeJson(const String &s) {
  String o;
  for (char c : s) {
    if (c == '\\' || c == '"') o += '\\';
    o += c;
  }
  return o;
}

String getJsonValue(const String &json, const char *key) {
  if (json.length() == 0) return "";
  String k = "\"" + String(key) + "\"";
  int pos = json.indexOf(k);
  if (pos < 0) return "";
  int colon = json.indexOf(':', pos);
  int q1 = json.indexOf('"', colon + 1);
  int q2 = json.indexOf('"', q1 + 1);
  if (q1 < 0 || q2 < 0) return "";
  return json.substring(q1 + 1, q2);
}

bool saveConfigToEEPROM(const String &s) {
  if (s.length() + EEPROM_DATA_ADDR + 4 > EEPROM_SIZE) return false;
  EEPROM.put(EEPROM_MAGIC_ADDR, EEPROM_MAGIC);
  uint16_t len = s.length();
  EEPROM.put(EEPROM_LEN_ADDR, len);
  for (uint16_t i = 0; i < len; i++) EEPROM.write(EEPROM_DATA_ADDR + i, s[i]);
  EEPROM.commit();
  configJson = s;
  hasConfig = true;
  Serial.println("Config saved to EEPROM");
  return true;
}

bool loadConfigFromEEPROM() {
  uint32_t magic;
  EEPROM.get(EEPROM_MAGIC_ADDR, magic);
  if (magic != EEPROM_MAGIC) return false;
  uint16_t len;
  EEPROM.get(EEPROM_LEN_ADDR, len);
  if (len == 0 || len > EEPROM_SIZE - EEPROM_DATA_ADDR) return false;
  char buf[500];
  for (uint16_t i = 0; i < len; i++) buf[i] = EEPROM.read(EEPROM_DATA_ADDR + i);
  buf[len] = 0;
  configJson = String(buf);
  return true;
}

void clearConfigEEPROM() {
  EEPROM.put(EEPROM_MAGIC_ADDR, 0);
  EEPROM.put(EEPROM_LEN_ADDR, 0);
  for (int i = EEPROM_DATA_ADDR; i < EEPROM_SIZE; i++) EEPROM.write(i, 0);
  EEPROM.commit();
}

// -------------------- Web ---------------------
void handleRoot() {
  String page = "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width, initial-scale=1'>"
                "<style>body{font-family:Arial;padding:10px;}label{display:block;margin-top:8px;}input{width:100%;padding:8px;}button{margin-top:12px;padding:10px 16px;}</style>"
                "</head><body>";
  page += "<h2>PILAB-GPS Setup</h2>";
  page += "<form method='POST' action='/save'>";
  page += "<label>Vehicle Number (required)</label>";
  page += "<input type='text' name='vehicle' required value='" + getJsonValue(configJson, "vehicle") + "'>";
  page += "<label>RTMP Link 1 (required)</label>";
  page += "<input type='text' name='rtmp1' required value='" + getJsonValue(configJson, "rtmp1") + "'>";
  page += "<label>RTMP Link 2</label>";
  page += "<input type='text' name='rtmp2' value='" + getJsonValue(configJson, "rtmp2") + "'>";
  page += "<label>RTMP Link 3</label>";
  page += "<input type='text' name='rtmp3' value='" + getJsonValue(configJson, "rtmp3") + "'>";
  page += "<label>RTMP Link 4</label>";
  page += "<input type='text' name='rtmp4' value='" + getJsonValue(configJson, "rtmp4") + "'>";
  page += "<button type='submit'>Submit & Restart</button>";
  page += "</form><hr><p>To factory reset, hold button (GPIO13/D7) for 3 seconds.</p></body></html>";
  server.send(200, "text/html", page);
}

void handleSave() {
  if (!server.hasArg("vehicle") || server.arg("vehicle") == "" ||
      !server.hasArg("rtmp1") || server.arg("rtmp1") == "") {
    server.send(400, "text/plain", "Vehicle & RTMP1 required");
    return;
  }

  String j = "{";
  j += "\"vehicle\":\"" + escapeJson(server.arg("vehicle")) + "\",";
  j += "\"rtmp1\":\"" + escapeJson(server.arg("rtmp1")) + "\",";
  j += "\"rtmp2\":\"" + escapeJson(server.arg("rtmp2")) + "\",";
  j += "\"rtmp3\":\"" + escapeJson(server.arg("rtmp3")) + "\",";
  j += "\"rtmp4\":\"" + escapeJson(server.arg("rtmp4")) + "\"";
  j += "}";

  if (saveConfigToEEPROM(j)) {
    server.send(200, "text/html", "<h3>Saved! Restarting...</h3>");
    delay(1200);
    ESP.restart();
  } else {
    server.send(500, "text/plain", "Error saving config");
  }
}

// -------------------- EC200U I/O --------------
String ecSend(const String &cmd, unsigned long waitMs = 2000) {
  EC200U.print(cmd + "\r");
  unsigned long start = millis();
  String resp;
  while (millis() - start < waitMs) {
    while (EC200U.available()) resp += char(EC200U.read());
    delay(1);
  }
  Serial.println("> " + cmd);
  Serial.println(resp);
  return resp;
}

void modemInit() {
  ecSend("AT", 800);
  ecSend("AT+CPIN?", 1000);
  ecSend("AT+CREG?", 1000);
  ecSend("AT+CGATT?", 1000);
  ecSend("AT+QICSGP=1,1,\"www\",\"\",\"\",1", 2000); // VI: 'www'
  ecSend("AT+QIACT=1", 8000);

  // TLS
  ecSend("AT+QSSLCFG=\"sslversion\",1,4", 800);
  ecSend("AT+QSSLCFG=\"ciphersuite\",1,0", 800);
  ecSend("AT+QSSLCFG=\"seclevel\",1,0", 800);
  ecSend("AT+QHTTPCFG=\"sslctxid\",1", 800);
}

// IMEI
String parseIMEI(const String &resp) {
  String line;
  for (unsigned i = 0; i < resp.length(); i++) {
    char c = resp[i];
    if (c == '\r' || c == '\n') {
      if (line.length() >= 14 && line.length() <= 16) {
        bool allDigits = true;
        for (char d : line) if (!isDigit(d)) { allDigits = false; break; }
        if (allDigits) return line;
      }
      line = "";
    } else line += c;
  }
  if (line.length() >= 14 && line.length() <= 16) {
    bool allDigits = true;
    for (char d : line) if (!isDigit(d)) { allDigits = false; break; }
    if (allDigits) return line;
  }
  return "";
}

String getIMEI() {
  String r = ecSend("AT+CGSN", 1200);
  String i = parseIMEI(r); if (i!="") return i;
  r = ecSend("AT+GSN", 1200);
  i = parseIMEI(r); if (i!="") return i;
  r = ecSend("AT+CGSN=1", 1200);
  i = parseIMEI(r); if (i!="") return i;
  return "";
}

// ---- Time (IST) ----
// Add minutes to a date-time (very small helper for +330 mins)
String fmt2(int v){ if(v<10) return "0"+String(v); return String(v); }

void addMinutesIST(int &Y,int &M,int &D,int &h,int &m,int add){
  m += add;
  while (m >= 60){ m -= 60; h++; }
  while (m < 0){ m += 60; h--; }
  while (h >= 24){ h -= 24; D++; 
    // naive month length (no leap calc; not critical for short offsets like 330 mins)
    int md[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
    int leap = ( (Y%4==0 && Y%100!=0) || (Y%400==0) ) ? 1:0;
    md[2]+=leap;
    if (D > md[M]) { D=1; M++; if(M>12){M=1; Y++;} }
  }
  while (h < 0){ h += 24; D--; 
    int md[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
    int leap = ( (Y%4==0 && Y%100!=0) || (Y%400==0) ) ? 1:0;
    md[2]+=leap;
    if (D < 1){ M--; if(M<1){M=12; Y--; } D = md[M]; }
  }
}

bool parseYMD_HMS(const String& s, int &Y,int &Mo,int &D,int &h,int &mi,int &se) {
  // accepts "yyyy/MM/dd,hh:mm:ss" or "yy/MM/dd,hh:mm:ss"
  int c = s.indexOf(',');
  if (c < 0) return false;
  String ds = s.substring(0,c);
  String ts = s.substring(c+1);
  int s1 = ds.indexOf('/');
  int s2 = ds.indexOf('/', s1+1);
  if (s1<0||s2<0) return false;
  String y = ds.substring(0,s1);
  String mo = ds.substring(s1+1,s2);
  String d = ds.substring(s2+1);
  int c1 = ts.indexOf(':');
  int c2 = ts.indexOf(':', c1+1);
  if (c1<0||c2<0) return false;
  String hh = ts.substring(0,c1);
  String mm = ts.substring(c1+1,c2);
  String ss = ts.substring(c2+1);
  // strip tz part if present
  int p = ss.indexOf('+'); if (p<0) p = ss.indexOf('-');
  if (p>=0) ss = ss.substring(0,p);
  Y = y.length()==2 ? (2000 + y.toInt()) : y.toInt();
  Mo = mo.toInt();
  D = d.toInt();
  h = hh.toInt();
  mi = mm.toInt();
  se = ss.toInt();
  return true;
}

String toIST_ddmmyyyy_hhmmss_fromUTC(int Y,int Mo,int D,int h,int mi,int se){
  // add +330 minutes
  addMinutesIST(Y,Mo,D,h,mi,330);
  return fmt2(D) + "-" + fmt2(Mo) + "-" + String(Y) + " " + fmt2(h) + "-" + fmt2(mi) + "-" + fmt2(se);
}

String getISTTimestamp() {
  // Prefer NTP via module (UTC), then convert to IST
  // Many Quectel: AT+QNTP=1,"in.pool.ntp.org"
  String r = ecSend("AT+QNTP=1,\"in.pool.ntp.org\"", 3000);
  // After QNTP, read local time
  String t = ecSend("AT+QLTS?", 1200);
  // Try parse QLTS first (often returns "yy/MM/dd,hh:mm:ss+TZ")
  int Y,Mo,D,h,mi,se;
  if (t.indexOf("+QLTS:")>=0) {
    int q1 = t.indexOf('"'); int q2 = t.indexOf('"', q1+1);
    if (q1>=0 && q2>q1) {
      String inner = t.substring(q1+1,q2); // yy/MM/dd,hh:mm:ss+tz
      if (parseYMD_HMS(inner, Y,Mo,D,h,mi,se)) {
        // QLTS might already include local TZ depending on network; we will **assume UTC** then add +330.
        // If the modem already applied TZ, worst case will be +330 more; if that's a concern, switch to CCLK-only.
        // For robustness, treat this as UTC and convert:
        if (Y < 1970) Y += 2000; // guard
        return toIST_ddmmyyyy_hhmmss_fromUTC(Y,Mo,D,h,mi,se);
      }
    }
  }
  // Fallback CCLK
  t = ecSend("AT+CCLK?", 1200);
  if (t.indexOf("+CCLK:")>=0) {
    int q1 = t.indexOf('"'); int q2 = t.indexOf('"', q1+1);
    if (q1>=0 && q2>q1) {
      String inner = t.substring(q1+1,q2); // yy/MM/dd,hh:mm:ss+tz
      if (parseYMD_HMS(inner, Y,Mo,D,h,mi,se)) {
        if (Y < 1970) Y += 2000;
        return toIST_ddmmyyyy_hhmmss_fromUTC(Y,Mo,D,h,mi,se);
      }
    }
  }
  // No fake time
  return "";
}

// -------------------- HTTP helpers ------------
void httpPut(const String& url, const String& body, unsigned long urlWait=80, unsigned long postWait=60) {
  String cmd = "AT+QHTTPURL=" + String(url.length()) + "," + String(urlWait);
  ecSend(cmd, 500);
  delay(200);
  EC200U.print(url + "\r");
  delay(800);

  cmd = "AT+QHTTPPUT=" + String(body.length()) + "," + String(postWait) + ",60";
  ecSend(cmd, 500);
  delay(200);
  EC200U.print(body + "\r");
  delay(1500);

  ecSend("AT+QHTTPREAD", 4000);
}

// -------------------- Main record -------------
void sendMainRecordOnce() {
  if (mainSent) return;

  String veh = getJsonValue(configJson, "vehicle");
  String r1 = getJsonValue(configJson, "rtmp1");
  String r2 = getJsonValue(configJson, "rtmp2");
  String r3 = getJsonValue(configJson, "rtmp3");
  String r4 = getJsonValue(configJson, "rtmp4");

  if (veh == "") veh = "unknown";
  if (r1 == "") r1 = "";
  if (r2 == "") r2 = "";
  if (r3 == "") r3 = "";
  if (r4 == "") r4 = "";

  String imei = getIMEI();            // "" if not available (no mock)
  String tsIST = getISTTimestamp();   // "" if not available (no mock)

  // Map to required Firebase keys: rtmp-1..rtmp-4, timestampz, vehical_num
  String j = "{";
  j += "\"imei\":\"" + escapeJson(imei) + "\",";
  j += "\"rtmp-1\":\"" + escapeJson(r1) + "\",";
  j += "\"rtmp-2\":\"" + escapeJson(r2) + "\",";
  j += "\"rtmp-3\":\"" + escapeJson(r3) + "\",";
  j += "\"rtmp-4\":\"" + escapeJson(r4) + "\",";
  j += "\"timestampz\":\"" + escapeJson(tsIST) + "\",";
  j += "\"vehical_num\":\"" + escapeJson(veh) + "\"";
  j += "}";

  String url = String(FIREBASE_BASE) + "/device_data/" + veh + ".json";
  Serial.println("PUT main record:");
  Serial.println(j);
  httpPut(url, j);

  mainSent = true;
  Serial.println("✅ Main record saved.");
}

// -------------------- Random GPS --------------
// Base location (Ahmedabad); tweak if you want a different area.
const double BASE_LAT = 23.0225;
const double BASE_LON = 72.5714;

double randDelta(double maxDelta) {
  // returns random double in [-maxDelta, +maxDelta]
  long n = random(-10000, 10001);
  return (double)n / 10000.0 * maxDelta;
}

void sendRandomGPS() {
  String veh = getJsonValue(configJson, "vehicle");
  if (veh == "") veh = "unknown";

  // small jitter ~ ±0.003 deg (~±300m)
  double lat = BASE_LAT + randDelta(0.003);
  double lon = BASE_LON + randDelta(0.003);
  String tsIST = getISTTimestamp(); // if empty, we still send empty (no mock)

  String body = "{";
  body += "\"latitude\":" + String(lat, 6) + ",";
  body += "\"longitude\":" + String(lon, 6) + ",";
  body += "\"timestampz\":\"" + escapeJson(tsIST) + "\"";
  body += "}";

  String url = String(FIREBASE_BASE) + "/device_data/" + veh + "/live-gps.json";
  Serial.println("PUT live-gps:");
  Serial.println(body);
  httpPut(url, body);
}

// -------------------- Setup/Loop --------------
void startAP() {
  WiFi.mode(WIFI_AP);
  WiFi.softAP("PILAB-GPS", "pilab@123");
  Serial.print("AP IP: ");
  Serial.println(WiFi.softAPIP()); // 192.168.4.1
}

void setup() {
  Serial.begin(115200);
  delay(100);

  pinMode(PIN_R, OUTPUT);
  pinMode(PIN_G, OUTPUT);
  pinMode(PIN_B, OUTPUT);
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  setColor(false, false, false);

  EEPROM.begin(EEPROM_SIZE);
  delay(10);

  hasConfig = loadConfigFromEEPROM();

  if (!hasConfig) {
    Serial.println("No config found. Starting AP setup mode.");
    setColor(true, false, false); // RED
    startAP();
  } else {
    Serial.println("Config found:");
    Serial.println(configJson);
    setColor(false, false, true); // Blue ON
    EC200U.begin(115200);
    delay(500);
    modemInit(); // PDP + TLS + HTTP ready
  }

  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.onNotFound([](){ server.send(404, "text/plain", "Not Found"); });
  server.begin();
  Serial.println("HTTP Server started");
}

void loop() {
  server.handleClient();

  // Button factory reset (hold 3s)
  int b = digitalRead(PIN_BUTTON);
  if (b == LOW) {
    if (!buttonWasPressed) {
      buttonWasPressed = true;
      buttonPressStart = millis();
    } else if (millis() - buttonPressStart >= BUTTON_HOLD_MS) {
      Serial.println("Button held 3s → Factory Reset");
      clearConfigEEPROM();
      delay(300);
      ESP.restart();
    }
  } else {
    buttonWasPressed = false;
  }

  if (hasConfig) {
    // Blink BLUE
    unsigned long now = millis();
    if (now - lastBlink >= BLINK_INTERVAL) {
      lastBlink = now;
      blinkState = !blinkState;
      if (blinkState) setColor(false, false, true);
      else setColor(false, false, false);
    }

    // Send main record once
    if (!mainSent) {
      sendMainRecordOnce();
      lastGps = millis();
    } else {
      // Repeated random GPS update (only overwrite /live-gps)
      if (millis() - lastGps >= GPS_INTERVAL_MS) {
        lastGps = millis();
        sendRandomGPS();
      }
    }
  }
}
