#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>
#include <esp_wifi.h>
#include <ESP32Servo.h>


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


const int   SERVO_PIN   = 13;
const int   DEBOUNCE_SECONDS   = 10;   // alarm must persist this long before servo fires
const int   SERVO_OPEN_DEG     = 0;    // tube open
const int   SERVO_CLOSED_DEG   = 90;   // tube pinched shut

WebServer server(80);

// ── Globals ─────────────────────────────────────
float g_adc_raw    = 0;
float g_adc_norm   = 0;   // 0.0–1.0 (normalised)
float g_deviation  = 0;   // % deviation from target
bool  g_alarm      = false;

// Baseline captured at startup (pure carrier reading)
float g_baseline   = 0;
bool  g_calibrated = false;

Servo     clampServo;

bool  g_clamped    = false;

// Debounce tracking
unsigned long g_alarm_start_ms = 0;
bool          g_in_alarm_window = false;

// Manual override — doctor can release clamp from portal
bool g_manual_override = false;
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

void openTube() {
  clampServo.write(SERVO_OPEN_DEG);
  g_clamped = false;
  Serial.println("SERVO: tube opened");
}

void clampTube() {
  clampServo.write(SERVO_CLOSED_DEG);
  g_clamped = true;
  Serial.println("SERVO: tube CLAMPED");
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
  doc["clamped"]    = g_clamped;
  doc["debounce_s"] = DEBOUNCE_SECONDS;
  doc["override"]   = g_manual_override;

    // How many seconds the alarm has been active
  if (g_in_alarm_window) {
    doc["alarm_secs"] = (millis() - g_alarm_start_ms) / 1000;
  } else {
    doc["alarm_secs"] = 0;
  }

  String out;
  serializeJson(doc, out);
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", out);
}

void handleCalibrate() {
  // Call this endpoint with pure carrier (saline) flowing
  g_baseline   = readADC();
  g_calibrated = true;
  g_manual_override = false;
  openTube();
  // server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "text/plain",
    "Calibrated. Baseline=" + String(g_baseline));
}

// Doctor manually releases the clamp from the portal
void handleRelease() {
  g_manual_override = true;
  openTube();
  g_in_alarm_window = false;
  g_alarm_start_ms  = 0;
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "text/plain", "Clamp released by doctor");
}

// Doctor manually triggers clamp (emergency stop)
void handleClamp() {
  g_manual_override = false;
  clampTube();
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "text/plain", "Tube clamped by doctor");
}

void handleRoot() {
  server.send(200, "text/plain", "ESP32 IV monitor. GET /data or /calibrate");
}

// ── Setup ────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n--- WiFi Diagnostic Boot ---");

    // Servo
  clampServo.attach(SERVO_PIN);
  openTube();   // always start open


  // 1. Hardware Reset of WiFi
  WiFi.disconnect(true, true);
  WiFi.mode(WIFI_OFF);
  delay(1000);
  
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
    if (status == 6) Serial.print("(Idle/Searching) /n");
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
  server.on("/release",   handleRelease);
  server.on("/clamp",     handleClamp);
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
  server.handleClient(); // This now runs constantly without waiting

  // Take a sample every 50ms without using delay()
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
    // ── Debounce + clamp logic ──────────────────────
    if (g_alarm && !g_clamped && !g_manual_override) {
      if (!g_in_alarm_window) {
        // First detection — start timer
        g_in_alarm_window = true;
        g_alarm_start_ms  = millis();
        Serial.println("ALARM started — debounce timer running");
      } else {
        // Check if debounce window has elapsed
        unsigned long elapsed = (millis() - g_alarm_start_ms) / 1000;
        if (elapsed >= DEBOUNCE_SECONDS) {
          Serial.println("ALARM sustained — clamping tube");
          clampTube();
          g_in_alarm_window = false;
        }
    }
  } else if (!g_alarm) {
    // Alarm cleared — reset debounce
    if (g_in_alarm_window) {
      Serial.println("Alarm cleared before debounce — resetting");
    }
    g_in_alarm_window = false;
    g_alarm_start_ms  = 0;
    // Auto-reopen only if not manually clamped and was auto-clamped
    // Doctor must explicitly call /release to reopen after auto-clamp
  }

  Serial.printf("ADC:%.0f norm:%.3f dev:%.1f%% alarm:%d clamped:%d debounce:%lus\n",
    g_adc_raw, g_adc_norm, g_deviation, g_alarm, g_clamped,
    g_in_alarm_window ? (millis()-g_alarm_start_ms)/1000 : 0);

  }
}