#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ArduinoOTA.h>
#include <PubSubClient.h>
#include <EEPROM.h>
#include <Wire.h>
#include <Adafruit_INA228.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>
#include <Adafruit_MCP4725.h>
#include <sys/time.h>
#include <time.h>
#include "secrets.h"
#include "startanimation.h"

#ifndef WIFI_SSID_2
#define WIFI_SSID_2 ""
#endif

#ifndef WIFI_PASSWORD_2
#define WIFI_PASSWORD_2 ""
#endif

const char FIRMWARE_VERSION[] = "1.1";

// ================= WLAN, OTA & MQTT EINSTELLUNGEN =================
const char *ota_hostname = "BOSYTRO-PSU";
const uint32_t WIFI_CONNECT_TIMEOUT_MS = 15000UL;

const bool USE_MQTT = true;                 // Auf false setzen, falls kein MQTT genutzt wird
const int mqtt_port = 1883;
const char *mqtt_base = "bosytro/psu";
const char *ntp_server = "pool.ntp.org";
const uint32_t NTP_UPDATE_INTERVAL_MS = 12UL * 60UL * 60UL * 1000UL;

extern "C" uint32_t sntp_update_delay_MS_rfc_not_less_than_15000()
{
  return NTP_UPDATE_INTERVAL_MS;
}

// ================= KALIBRIERUNG & LIMITS =================
const float VCC_LOGIK = 3.283;   // Gemessene 3V3-Spannung am Wemos
const float MAX_CTRL_V = 2.482; // 2482 mV = exakt 60,0 V am Ausgang

const float MIN_OUTPUT_V = 11.0; // Untere Grenze im Webinterface (11.0 V)
const float MAX_OUTPUT_V = 60.0; // Obere Grenze (60.0 V)
const float MIN_OUTPUT_A = 1.0;  // Minimaler Strom (1.0 A)
const float MAX_OUTPUT_A = 6.0;  // Maximaler Strom (6.0 A)

const float KP_CURRENT = 0.40;
const float KP_VOLTAGE = 0.50;
const float MAX_STEP_UP = 0.25;
const float MAX_STEP_DOWN = 1.00;

// ================= EEPROM STRUKTUR =================
#define EEPROM_SIZE 24
#define EEPROM_MAGIC 0x45
#define WIFI_PREFERENCE_ADDRESS (EEPROM_SIZE - 1)

const char *const wifiSsids[] = {ssid, WIFI_SSID_2};
const char *const wifiPasswords[] = {password, WIFI_PASSWORD_2};
const uint8_t WIFI_PROFILE_COUNT = sizeof(wifiSsids) / sizeof(wifiSsids[0]);

struct Settings
{
  uint8_t magic;
  float volt;
  float curr;
  uint16_t absMin;
};

// ================= OBJEKTE & VARIABLEN =================
Adafruit_SH1106G display(128, 64, &Wire, -1);
Adafruit_INA228 ina228;
Adafruit_MCP4725 dacVolt; // Adresse 0x60

ESP8266WebServer server(80);
WiFiClient espClient;
PubSubClient mqtt(espClient);

float setVolt = 55.2;
float setCurr = 3.0;
uint16_t absMinutes = 0;

float actualVolt = 0.0;
bool outputOn = false;

// Zustände: 0 = OFF, 1 = CC/CV (Aktiv), 2 = ABS (Absorption läuft), 4 = DONE (Abgeschaltet nach Absorption)
uint8_t chargeState = 0;
unsigned long absStartMillis = 0;

float measVolt = 0.0;
float measCurr = 0.0;
float measPower = 0.0;
double chargedAh = 0.0; // Geladene Kapazität in Ah
double chargedWh = 0.0; // Geladene Energie in Wh
String regMode = "OFF";
bool timeSynchronized = false;

// ================= DAC AUSGABE =================
void writeDacVoltage(float targetV)
{
  targetV = constrain(targetV, 0.0, MAX_OUTPUT_V);
  float ctrlV = (targetV / MAX_OUTPUT_V) * MAX_CTRL_V;
  uint16_t maxDacV = (uint16_t)((MAX_CTRL_V / VCC_LOGIK) * 4095.0);
  uint16_t dacValV = constrain((uint16_t)((ctrlV / VCC_LOGIK) * 4095.0), 0, maxDacV);
  dacVolt.setVoltage(dacValV, false);
}

// ================= EEPROM =================
void saveSettings()
{
  Settings current;
  EEPROM.get(0, current);
  if (current.magic != EEPROM_MAGIC ||
      abs(current.volt - setVolt) > 0.001 ||
      abs(current.curr - setCurr) > 0.001 ||
      current.absMin != absMinutes)
  {
    Settings data = {EEPROM_MAGIC, setVolt, setCurr, absMinutes};
    EEPROM.put(0, data);
    EEPROM.commit();
  }
}

void loadSettings()
{
  Settings data;
  EEPROM.get(0, data);
  if (data.magic == EEPROM_MAGIC &&
      !isnan(data.volt) && data.volt >= MIN_OUTPUT_V && data.volt <= MAX_OUTPUT_V &&
      !isnan(data.curr) && data.curr >= MIN_OUTPUT_A && data.curr <= MAX_OUTPUT_A)
  {
    setVolt = data.volt;
    setCurr = data.curr;
    absMinutes = data.absMin;
  }
  else
  {
    setVolt = 55.2;
    setCurr = 3.0;
    absMinutes = 0;
    saveSettings();
  }
}

uint8_t loadPreferredWifiProfile()
{
  uint8_t profile = EEPROM.read(WIFI_PREFERENCE_ADDRESS);
  return profile < WIFI_PROFILE_COUNT ? profile : 0;
}

void savePreferredWifiProfile(uint8_t profile)
{
  if (EEPROM.read(WIFI_PREFERENCE_ADDRESS) == profile)
    return;

  EEPROM.write(WIFI_PREFERENCE_ADDRESS, profile);
  if (!EEPROM.commit())
    Serial.println(F("WLAN-Praeferenz konnte nicht gespeichert werden"));
}

void connectToWifi()
{
  uint8_t preferredProfile = loadPreferredWifiProfile();

  while (WiFi.status() != WL_CONNECTED)
  {
    for (uint8_t attempt = 0; attempt < WIFI_PROFILE_COUNT; attempt++)
    {
      uint8_t profile = (preferredProfile + attempt) % WIFI_PROFILE_COUNT;
      if (wifiSsids[profile] == nullptr || wifiSsids[profile][0] == '\0')
        continue;

      Serial.print(F("Verbinde mit WLAN-Profil "));
      Serial.println(profile + 1);
      WiFi.disconnect();
      WiFi.begin(wifiSsids[profile], wifiPasswords[profile]);

      unsigned long startedAt = millis();
      while (WiFi.status() != WL_CONNECTED &&
             millis() - startedAt < WIFI_CONNECT_TIMEOUT_MS)
      {
        updateStartAnimation(display, FIRMWARE_VERSION);
        delay(10);
      }

      if (WiFi.status() == WL_CONNECTED)
      {
        Serial.print(F("WLAN verbunden: "));
        Serial.println(WiFi.localIP());
        savePreferredWifiProfile(profile);
        return;
      }

      Serial.print(F("WLAN-Profil "));
      Serial.print(profile + 1);
      Serial.println(F(" fehlgeschlagen"));
    }

    Serial.println(F("Kein WLAN verbunden; erneuter Versuch"));
  }
}

void resetEnergyCounters()
{
  chargedAh = 0.0;
  chargedWh = 0.0;
}

void startCharging(bool resetCounters = true)
{
  setVolt = constrain(setVolt, MIN_OUTPUT_V, MAX_OUTPUT_V);
  setCurr = constrain(setCurr, MIN_OUTPUT_A, MAX_OUTPUT_A);
  chargeState = 1; // Aktiv

  if (resetCounters)
  {
    resetEnergyCounters();
  }

  if (!outputOn)
  {
    float vNow = ina228.readBusVoltage();
    actualVolt = (vNow >= MIN_OUTPUT_V) ? min(vNow, setVolt) : MIN_OUTPUT_V;
  }
  outputOn = true;
}

void stopCharging(uint8_t newState = 0)
{
  outputOn = false;
  chargeState = newState; // 0 = OFF, 4 = DONE
  actualVolt = 0.0;
  writeDacVoltage(0.0);
}

uint32_t getElapsedAbsSeconds()
{
  if (chargeState != 2 || absMinutes == 0)
    return 0;
  uint32_t totalS = (uint32_t)absMinutes * 60UL;
  uint32_t elapsedS = (millis() - absStartMillis) / 1000UL;
  return (elapsedS > totalS) ? totalS : elapsedS;
}

uint32_t getRemainingAbsSeconds()
{
  if (chargeState != 2 || absMinutes == 0)
    return 0;
  uint32_t totalS = (uint32_t)absMinutes * 60UL;
  uint32_t elapsedS = getElapsedAbsSeconds();
  return (elapsedS >= totalS) ? 0 : (totalS - elapsedS);
}

String buildStatusJson()
{
  struct timeval tv;
  String timestamp = "null";
  if (timeSynchronized && gettimeofday(&tv, nullptr) == 0)
    timestamp = String((unsigned long long)tv.tv_sec * 1000ULL + tv.tv_usec / 1000);

  return "{\"version\":\"" + String(FIRMWARE_VERSION) +
         "\",\"time\":" + timestamp +
         ",\"v\":" + String(measVolt, 3) +
         ",\"i\":" + String(measCurr, 4) +
         ",\"p\":" + String(measPower, 2) +
         ",\"ah\":" + String(chargedAh, 3) +
         ",\"wh\":" + String(chargedWh, 2) +
         ",\"set_v\":" + String(setVolt, 2) +
         ",\"set_i\":" + String(setCurr, 2) +
         ",\"abs_min\":" + String(absMinutes) +
         ",\"abs_elap_s\":" + String(getElapsedAbsSeconds()) +
         ",\"abs_rem_s\":" + String(getRemainingAbsSeconds()) +
         ",\"mode\":\"" + regMode + "\"}";
}

// ================= OTA EINRICHTEN =================
void setupOTA()
{
  ArduinoOTA.setHostname(ota_hostname);
  if (strlen(ota_password) > 0)
    ArduinoOTA.setPassword(ota_password);

  ArduinoOTA.onStart([]()
                     {
    stopCharging(0);
    cancelStartAnimation();
    display.clearDisplay();
    display.setTextSize(1);
    display.setCursor(0, 20);
    display.println(F("OTA Update laeuft..."));
    display.display(); });

  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total)
                        {
    display.fillRect(0, 35, (progress * 128) / total, 8, SH110X_WHITE);
    display.display(); });

  ArduinoOTA.begin();
}

// ================= MQTT =================
void mqttCallback(char *topic, byte *payload, unsigned int length)
{
  String msg;
  for (unsigned int i = 0; i < length; i++)
    msg += (char)payload[i];
  String t = String(topic);

  if (t == String(mqtt_base) + "/set/volt")
  {
    float v = msg.toFloat();
    if (v <= 0.1)
    {
      stopCharging(0);
    }
    else
    {
      setVolt = constrain(v, MIN_OUTPUT_V, MAX_OUTPUT_V);
      startCharging(!outputOn); // Zähler nur nullen, wenn vorher aus war
    }
  }
  else if (t == String(mqtt_base) + "/set/curr")
  {
    setCurr = constrain(msg.toFloat(), MIN_OUTPUT_A, MAX_OUTPUT_A);
  }
  else if (t == String(mqtt_base) + "/set/abs")
  {
    absMinutes = max(0L, msg.toInt());
  }
  else if (t == String(mqtt_base) + "/set/reset_energy")
  {
    if (msg == "1" || msg == "true")
      resetEnergyCounters();
  }
  else if (t == String(mqtt_base) + "/set/save")
  {
    if (msg == "1" || msg == "true")
      saveSettings();
  }
}

void reconnectMqtt()
{
  if (!USE_MQTT || mqtt.connected())
    return;
  static unsigned long lastAttempt = 0;
  if (millis() - lastAttempt < 5000)
    return;
  lastAttempt = millis();

  String id = "BOSYTRO-" + String(ESP.getChipId(), HEX);
  bool ok = (strlen(mqtt_user) > 0) ? mqtt.connect(id.c_str(), mqtt_user, mqtt_pass) : mqtt.connect(id.c_str());
  if (ok)
    mqtt.subscribe((String(mqtt_base) + "/set/#").c_str());
}

// ================= WEBINTERFACE & API =================
void handleRoot() {
  String html = F("<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
                  "<title>BOSYTRO Charger</title><style>body{font-family:sans-serif;background:#121212;color:#eee;max-width:420px;margin:15px auto;padding:12px}"
                  ".c{background:#1e1e1e;padding:14px;border-radius:8px;margin-bottom:12px}.v{font-size:1.5em;font-weight:bold;color:#4caf50}"
                  ".e{font-size:1.1em;color:#ffb74d;margin-top:6px;font-weight:bold}"
                  ".m{font-size:0.95em;color:#bbb;margin-top:6px}.t{font-size:0.95em;color:#4fc3f7;margin-top:4px;font-weight:bold}"
                  "label{display:block;margin-top:8px;font-size:0.9em;color:#ccc}"
                  "input,button{width:100%;padding:10px;margin:4px 0;font-size:1em;box-sizing:border-box;border-radius:5px;border:none}"
                  "button{background:#2196f3;color:#fff;cursor:pointer;margin-top:10px}.off{background:#e53935}</style></head><body>"
                  "<h3>BOSYTRO Smart Charger / PSU</h3><div class='m'>Version: ");
  html += FIRMWARE_VERSION;
  html += F("</div><div class='c'><div class='v' id='l'>Lade...</div>"
            "<div class='e' id='en'>Geladen: 0.000 Ah | 0.0 Wh</div>"
            "<div class='m' id='m'>Status: -</div><div class='t' id='tm'></div></div>"
            "<div class='c'><form action='/set' method='POST'>"
            "<label>Spannung / Ladeschluss (11.0 - 60.0 V):</label>"
            "<input type='number' step='0.05' min='11' max='60' name='v' value='");
  html += String(setVolt, 2);
  html += F("'><label>Max. Strom / Ladestrom (1.0 - 6.0 A):</label>"
            "<input type='number' step='0.05' min='1' max='6' name='i' value='");
  html += String(setCurr, 2);
  html += F("'><label>Absorptionszeit in Minuten (0 = Dauerbetrieb / PSU):</label>"
            "<input type='number' step='1' min='0' max='1440' name='abs' value='");
  html += String(absMinutes);
  html += F("'><button type='submit'>Starten & Speichern (Reset Ah/Wh)</button></form>"
            "<form action='/off' method='POST'><button class='off' type='submit'>Stopp / 0 V (Aus)</button></form></div>"
            "<script>function fmt(s){let m=Math.floor(s/60),r=s%60;return String(m).padStart(2,'0')+':'+String(r).padStart(2,'0');}"
            "setInterval(()=>fetch('/data').then(r=>r.json()).then(d=>{"
            "document.getElementById('l').innerText=d.v.toFixed(2)+' V | '+d.i.toFixed(3)+' A | '+d.p.toFixed(1)+' W';"
            "let whTxt=d.wh>=1000?(d.wh/1000).toFixed(3)+' kWh':d.wh.toFixed(1)+' Wh';"
            "document.getElementById('en').innerText='Geladen: '+d.ah.toFixed(3)+' Ah | '+whTxt;"
            "document.getElementById('m').innerText='Phase: '+d.mode+' | Ziel: '+d.set_v.toFixed(2)+' V / '+d.set_i.toFixed(2)+' A';"
            "document.getElementById('tm').innerText=(d.mode==='ABS')?('Absorption: '+fmt(d.abs_elap_s)+' vergangen | '+fmt(d.abs_rem_s)+' verbleibend'):'';"
            "}),500);</script></body></html>");
  server.send(200, "text/html", html);
}

void handleSet()
{
  if (server.hasArg("v"))
    setVolt = constrain(server.arg("v").toFloat(), MIN_OUTPUT_V, MAX_OUTPUT_V);
  if (server.hasArg("i"))
    setCurr = constrain(server.arg("i").toFloat(), MIN_OUTPUT_A, MAX_OUTPUT_A);
  if (server.hasArg("abs"))
    absMinutes = max(0L, server.arg("abs").toInt());
  saveSettings();
  startCharging(true); // Startet und setzt Ah/Wh auf 0
  server.sendHeader("Location", "/");
  server.send(303);
}
void handleOff()
{
  stopCharging(0);
  server.sendHeader("Location", "/");
  server.send(303);
}
void handleApiSet()
{
  if (server.hasArg("v") && server.arg("v").toFloat() <= 0.1)
  {
    stopCharging(0);
    server.send(200, "application/json", buildStatusJson());
    return;
  }
  if (server.hasArg("v"))
    setVolt = constrain(server.arg("v").toFloat(), MIN_OUTPUT_V, MAX_OUTPUT_V);
  if (server.hasArg("i"))
    setCurr = constrain(server.arg("i").toFloat(), MIN_OUTPUT_A, MAX_OUTPUT_A);
  if (server.hasArg("abs"))
    absMinutes = max(0L, server.arg("abs").toInt());
  bool resetE = !outputOn || (server.hasArg("reset") && server.arg("reset") == "1");
  if (server.hasArg("save") && (server.arg("save") == "1" || server.arg("save") == "true"))
    saveSettings();
  startCharging(resetE);
  server.send(200, "application/json", buildStatusJson());
}
void handleData()
{
  server.send(200, "application/json", buildStatusJson());
}
// ================= SETUP =================
void setup()
{
  Serial.begin(115200);
  
  EEPROM.begin(EEPROM_SIZE);
  
  Wire.begin(D2, D1);
  
  loadSettings();
  
  display.begin(0x3C, true);
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);
  
  dacVolt.begin(0x60);
  stopCharging(0);
  beginStartAnimation(display);
  
  if (!ina228.begin())
  {
    Serial.println(F("INA228 Fehler!"));
    display.clearDisplay();
    display.setTextSize(1);
    display.setCursor(0, 20);
    display.println(F("INA228 Fehler!"));
    display.display();
    while (1)
      delay(10);
  }
  ina228.setShunt(0.015, 6.0);
  ina228.setAveragingCount(INA228_COUNT_16);
  
  WiFi.mode(WIFI_STA);
  connectToWifi();
  settimeofday_cb([](bool fromSntp)
                  {
    if (fromSntp)
    {
      timeSynchronized = true;
      Serial.println(F("NTP-Zeit synchronisiert"));
    } });
  configTime(0, 0, ntp_server);
  Serial.println(F("Warte auf NTP-Zeitsynchronisierung"));
  
  setupOTA();
  
  if (USE_MQTT)
  {
    mqtt.setServer(mqtt_server, mqtt_port);
    mqtt.setCallback(mqttCallback);
    if (!mqtt.setBufferSize(512))
      Serial.println(F("MQTT-Puffer konnte nicht vergroessert werden"));
  }
  
  server.on("/", handleRoot);
  server.on("/set", HTTP_POST, handleSet);
  server.on("/off", HTTP_POST, handleOff);
  server.on("/api/set", handleApiSet);
  server.on("/data", handleData);
  server.begin();
}
// ================= LOOP =================
void loop()
{
  ArduinoOTA.handle();
  
  server.handleClient();
  
  if (USE_MQTT && timeSynchronized)
  {
    if (!mqtt.connected())
      reconnectMqtt();
    mqtt.loop();
  }
  
  static unsigned long lastControl = 0;
  static unsigned long lastDisplay = 0;
  static unsigned long lastMqttPub = 0;
  static unsigned long lastHeaderSwitch = 0;
  static bool showDateTime = false;
  unsigned long now = millis();

  if (!timeSynchronized)
  {
    lastHeaderSwitch = now;
  }
  else if (now - lastHeaderSwitch >= 2000UL)
  {
    showDateTime = !showDateTime;
    lastHeaderSwitch = now;
  }
  
  // 1. Zustandsautomat, Energie-Integration & Dual-Loop CC/CV-Regler alle 100 ms
  if (now - lastControl >= 100)
  {
    unsigned long dtMs = now - lastControl;
    lastControl = now;
    measVolt = ina228.readBusVoltage();
    measCurr = ina228.readCurrent() / 1000.0;
    measPower = ina228.readPower() / 1000.0;
    if (abs(measCurr) < 0.002)
    {
      measCurr = 0.0;
      measPower = 0.0;
    }
    if (abs(measVolt) < 0.002)
    {
      measVolt = 0.0;
    }
    // Ah und Wh integrieren, sobald ein positiver Ladestrom fließt
    if (outputOn && measCurr > 0.005)
    {
      double dtHours = (double)dtMs / 3600000.0;
      chargedAh += (double)measCurr * dtHours;
      chargedWh += (double)measPower * dtHours;
    }
    if (!outputOn)
    {
      actualVolt = 0.0;
      regMode = (chargeState == 4) ? "DONE" : "OFF";
      writeDacVoltage(0.0);
    }
    else
    {
      // --- Phasenübergänge prüfen ---
      if (chargeState == 1)
      {
        if (absMinutes == 0)
        {
          regMode = (measVolt >= setVolt - 0.05 && measCurr < setCurr - 0.02) ? "CV" : "CC";
        }
        else
        {
          regMode = "CC";
          if (measVolt >= setVolt - 0.04)
          {
            chargeState = 2;
            absStartMillis = now;
          }
        }
      }
      else if (chargeState == 2)
      {
        regMode = "ABS";
        unsigned long elapsedMs = now - absStartMillis;
        if (elapsedMs >= (unsigned long)absMinutes * 60000UL)
        {
          stopCharging(4);
          return;
        }
      }
      // --- Dual-Loop Regler ---
      float errorI = setCurr - measCurr;
      float stepI = errorI * KP_CURRENT;
      float errorV = setVolt - measVolt;
      float stepV = errorV * KP_VOLTAGE;
      float deltaV = min(stepI, stepV);
      deltaV = constrain(deltaV, -MAX_STEP_DOWN, MAX_STEP_UP);
      actualVolt += deltaV;
      actualVolt = constrain(actualVolt, 8.0, MAX_OUTPUT_V);
      writeDacVoltage(actualVolt);
    }
  }
  
  // 2. OLED-Display alle 250 ms aktualisieren (inkl. W und Wh/kWh)
  if (!updateStartAnimation(display, FIRMWARE_VERSION) && now - lastDisplay >= 250)
  {
    lastDisplay = now;
    display.clearDisplay();
    display.setTextSize(1);
    display.setCursor(0, 0);
    bool dateTimeDisplayed = false;
    if (showDateTime && timeSynchronized)
    {
      time_t currentTime = time(nullptr);
      struct tm timeInfo;
      char dateTimeText[21];
      if (currentTime != (time_t)-1 &&
          localtime_r(&currentTime, &timeInfo) != nullptr &&
          strftime(dateTimeText, sizeof(dateTimeText), "%d.%m.%Y %H:%M GMT", &timeInfo) > 0)
      {
        display.print(dateTimeText);
        dateTimeDisplayed = true;
      }
    }
    if (!dateTimeDisplayed)
    {
      display.print(WiFi.localIP());
      display.print(F(" ["));
      display.print(regMode);
      display.print(F("]"));
    }
    display.println();
    display.setTextSize(2);
    display.setCursor(0, 12);
    display.print(measVolt, 2);
    display.println(F(" V"));
    display.setCursor(0, 30);
    display.print(measCurr, 3);
    display.println(F(" A"));
    // Zeile 4: Aktuelle Leistung (W) + Geladene Energie (Wh / kWh)
    display.setTextSize(1);
    display.setCursor(0, 48);
    display.print(measPower, 0);
    display.print(F("W  "));
    if (chargedWh >= 1000.0)
    {
      display.print(chargedWh / 1000.0, 2);
      display.println(F("kWh"));
    }
    else
    {
      display.print(chargedWh, 1);
      display.println(F("Wh"));
    }
    // Zeile 5: Absorptions-Restzeit oder Sollwerte
    display.setCursor(0, 56);
    if (chargeState == 2)
    {
      display.print(F("Abs Rest: "));
      display.print((getRemainingAbsSeconds() + 59) / 60);
      display.println(F(" Min"));
    }
    else
    {
      display.print(F("Ziel:"));
      display.print(setVolt, 1);
      display.print(F("V "));
      display.print(setCurr, 1);
      display.println(F("A"));
    }
    display.display();
  }
  
  // 3. MQTT Status alle 1000 ms senden (inkl. ah und wh)
  if (USE_MQTT && timeSynchronized && mqtt.connected() && (now - lastMqttPub >= 1000))
  {
    lastMqttPub = now;
    if (!mqtt.publish((String(mqtt_base) + "/status").c_str(), buildStatusJson().c_str()))
      Serial.println(F("MQTT-Status konnte nicht gesendet werden"));
  }
}
