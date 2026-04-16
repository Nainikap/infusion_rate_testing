#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>
#include <esp_wifi.h>

// ── Config ──────────────────────────────────────
const char* SSID     = "Naina";
const char* PASSWORD = "8109190300";

const int   ADC_PIN         = 34;
const int   SAMPLES         = 30;       // average over 30 readings
const int   SAMPLE_DELAY_MS = 50;       // ms between samples

// Hardcoded target: what the drip SHOULD read
// You calibrate this by running pure saline and noting the ADC value
const float TARGET_RATIO    = 1.0;      // ratio of drug A to carrier
const float TOLERANCE_PCT   = 10.0;    // ±10% acceptable deviation

WebServer server(80);

// ── Globals ─────────────────────────────────────
float g_adc_raw    = 0;
float g_adc_norm   = 0;   // 0.0–1.0 (normalised)
float g_deviation  = 0;   // % deviation from target
bool  g_alarm      = false;

// Baseline captured at startup (pure carrier reading)
float g_baseline   = 0;
bool  g_calibrated = false;

// ── Helpers ─────────────────────────────────────
float readADC() {
  long sum = 0;
  for (int i = 0; i < SAMPLES; i++) {
    sum += analogRead(ADC_PIN);
    delay(SAMPLE_DELAY_MS);
  }
  return (float)sum / SAMPLES;
}

float toNorm(float raw) {
  // ESP32 ADC is 12-bit: 0–4095
  return raw / 4095.0;
}

// ── HTTP handlers ────────────────────────────────
void handleData() {
  StaticJsonDocument<256> doc;
  doc["adc_raw"]    = (int)g_adc_raw;
  doc["adc_norm"]   = g_adc_norm;
  doc["deviation"]  = g_deviation;
  doc["alarm"]      = g_alarm;
  doc["calibrated"] = g_calibrated;
  doc["baseline"]   = g_baseline;
  doc["target"]     = TARGET_RATIO;
  doc["tolerance"]  = TOLERANCE_PCT;

  String out;
  serializeJson(doc, out);
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", out);
}

void handleCalibrate() {
  // Call this endpoint with pure carrier (saline) flowing
  g_baseline   = readADC();
  g_calibrated = true;
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "text/plain", "Calibrated. Baseline=" + String(g_baseline));
}

void handleRoot() {
  server.send(200, "text/plain", "ESP32 IV monitor. GET /data or /calibrate");
}

// ── Setup ────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n--- WiFi Diagnostic Boot ---");

   // 1. Hardware Reset of WiFi
  WiFi.disconnect(true, true);
  WiFi.mode(WIFI_OFF);
  delay(2000);
  
  // 2. Scan for your Hotspot (Proof of life)
  WiFi.mode(WIFI_STA);
  Serial.println("Scanning for networks...");
  int n = WiFi.scanNetworks();
  bool found = false;
  for (int i = 0; i < n; ++i) {
    Serial.println(WiFi.SSID(i));
    if (WiFi.SSID(i) == String(SSID)) found = true;
  }

  if (!found) {
    Serial.println("CRITICAL: SSID 'Naina' not found in scan! Check your phone.");
  } else {
    Serial.println("SSID 'Naina' found! Attempting connection...");
  }

  // 3. Optimized Connection Settings
  esp_wifi_set_ps(WIFI_PS_NONE); // Disable power save
  
  // Connect
  WiFi.begin(SSID, PASSWORD);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(1000);
    int status = WiFi.status();
    
    // Log the actual status meanings
    if (status == 6) Serial.print("(Idle/Searching) \n");
    else if (status == 4) Serial.print("(Connection Failed) ");
    else if (status == 5) Serial.print("(Connection Lost) ");
    else Serial.print(".");

    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nSUCCESS! IP: " + WiFi.localIP().toString());
  } else {
    Serial.println("\nFAILED. Check if phone's 'Maximize Compatibility' is ON.");
  }

  // Routes
  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/calibrate", handleCalibrate);
  // server.on("/release",   handleRelease);
  // server.on("/clamp",     handleClamp);
  // server.enableCORS();

  server.onNotFound([]() {
    if (server.method() == HTTP_OPTIONS) {
      server.sendHeader("Access-Control-Allow-Origin", "*");
      server.sendHeader("Access-Control-Max-Age", "10000");
      server.sendHeader("Access-Control-Allow-Methods", "GET,OPTIONS");
      server.sendHeader("Access-Control-Allow-Headers", "*");
      server.send(204);
    } else {
      server.send(404, "text/plain", "Not Found");
    }
  });
  
  server.begin();
}

// ── Loop ─────────────────────────────────────────

unsigned long lastSampleTime = 0;
int currentSampleCount = 0;
long adcSum = 0;
void loop() {
  server.handleClient();

  if (millis() - lastSampleTime >= SAMPLE_DELAY_MS) {
    lastSampleTime = millis();
    adcSum += analogRead(ADC_PIN);
    currentSampleCount++;

    // Once we hit 30 samples, update the global variables
    if (currentSampleCount >= SAMPLES) {
      g_adc_raw = (float)adcSum / SAMPLES;
      g_adc_norm = toNorm(g_adc_raw);

      if (g_calibrated && g_baseline > 0) {
        float ratio = g_baseline / g_adc_raw;
        g_deviation = abs(ratio - TARGET_RATIO) / TARGET_RATIO * 100.0;
        g_alarm = (g_deviation > TOLERANCE_PCT);
      }
      else {
        g_deviation = 0;
        g_alarm     = false;
      }
      
      // Reset for next average
      adcSum = 0;
      currentSampleCount = 0;
    }
    
  // Serial.printf("ADC:%.0f norm:%.3f dev:%.1f%% alarm:%d clamped:%d debounce:%lus\n",
  //   g_adc_raw, g_adc_norm, g_deviation, g_alarm);

  }
}