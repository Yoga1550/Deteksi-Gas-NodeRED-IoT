#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <ESP32Servo.h>

// ===================== KONFIGURASI WIFI & MQTT =====================
const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";
const char* MQTT_HOST = "broker.hivemq.com";
const uint16_t MQTT_PORT = 1883;

const char* TOPIC_TELEMETRY     = "deteksigas/yoga1550/gas/telemetry";
const char* TOPIC_STATUS        = "deteksigas/yoga1550/gas/status";
const char* TOPIC_LOG           = "deteksigas/yoga1550/gas/log";
const char* TOPIC_CMD_THRESHOLD = "deteksigas/yoga1550/gas/cmd/threshold";
const char* TOPIC_CMD_VALVE     = "deteksigas/yoga1550/gas/cmd/valve";
const char* TOPIC_CMD_RESET     = "deteksigas/yoga1550/gas/cmd/reset";

// ===================== PIN DEFINITIONS =====================
const int GAS_AOUT_PIN  = 34; // ADC1 (aman digunakan bersamaan dengan WiFi)
const int GAS_DOUT_PIN  = 35;
const int SERVO_PIN     = 18;
const int BUZZER_PIN    = 23;
const int LED_RED_PIN   = 26;
const int LED_GREEN_PIN = 27;

// ===================== CONSTANTS & STATE =====================
const int VALVE_CLOSED_ANGLE  = 0;
const int VALVE_OPEN_ANGLE    = 90;
const int BUZZER_LEDC_CHANNEL = 4; // Timer 2 terpisah dari Timer 0 ESP32Servo

WiFiClient espClient;
PubSubClient mqtt(espClient);
Servo valveServo;

int gasThreshold      = 400;   // Default threshold bahaya (ppm)
int currentRaw        = 0;
int currentPpm        = 0;
bool valveOpen        = true;
bool alarmLatched     = false;
String currentStatus  = "AMAN";
String lastEventText  = "Sistem deteksi gas aktif";

// Filter rata-rata bergerak
const int SAMPLE_COUNT = 5;
int rawSamples[SAMPLE_COUNT] = {0};
int sampleIdx = 0;
bool samplesFilled = false;

// Timer non-blocking
unsigned long lastWifiAttempt   = 0;
unsigned long lastMqttAttempt   = 0;
unsigned long lastSensorRead    = 0;
unsigned long lastTelemetryPub  = 0;
unsigned long lastAlertToggle   = 0;
bool alertBlinkState            = false;
unsigned long confirmBeepUntil  = 0;

// ===================== HELPER BUZZER (KOMPATIBEL ESP32 CORE v2 & v3) =====================
void buzzerInit(int pin) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttachChannel(pin, 2000, 8, BUZZER_LEDC_CHANNEL);
#else
  ledcSetup(BUZZER_LEDC_CHANNEL, 2000, 8);
  ledcAttachPin(pin, BUZZER_LEDC_CHANNEL);
#endif
}

void buzzerTone(int pin, uint32_t freq) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWriteTone(pin, freq);
#else
  ledcWriteTone(BUZZER_LEDC_CHANNEL, freq);
#endif
}

void triggerConfirmBeep(uint32_t freq, unsigned long ms) {
  if (currentStatus == "BAHAYA" || currentStatus == "WASPADA") return;
  buzzerTone(BUZZER_PIN, freq);
  confirmBeepUntil = millis() + ms;
}

// ===================== AKTUATOR KATUP =====================
void setValve(bool openState) {
  valveOpen = openState;
  valveServo.write(valveOpen ? VALVE_OPEN_ANGLE : VALVE_CLOSED_ANGLE);
}

// ===================== MQTT PUBLISH =====================
void publishTelemetry(const String& eventMsg = "") {
  if (eventMsg.length() > 0) {
    lastEventText = eventMsg;
  }
  if (!mqtt.connected()) return;

  StaticJsonDocument<320> doc;
  doc["ppm"]       = currentPpm;
  doc["raw"]       = currentRaw;
  doc["threshold"] = gasThreshold;
  doc["status"]    = currentStatus;
  doc["valve"]     = valveOpen ? "OPEN" : "CLOSED";
  doc["alarm"]     = alarmLatched;
  doc["event"]     = lastEventText;

  char payload[320];
  serializeJson(doc, payload, sizeof(payload));
  mqtt.publish(TOPIC_TELEMETRY, payload);
  mqtt.publish(TOPIC_STATUS, currentStatus.c_str());

  if (eventMsg.length() > 0) {
    mqtt.publish(TOPIC_LOG, eventMsg.c_str());
  }
}

// ===================== EVALUASI KEAMANAN GAS =====================
void evaluateGasSafety() {
  int warningThreshold = (int)(gasThreshold * 0.7f);
  String prevStatus = currentStatus;
  String eventMsg = "";

  if (currentPpm >= gasThreshold) {
    currentStatus = "BAHAYA";
    if (!alarmLatched) {
      alarmLatched = true;
      eventMsg = "BAHAYA! Gas " + String(currentPpm) + " ppm >= " + String(gasThreshold) + " ppm";
    }
    if (valveOpen) {
      setValve(false);
      eventMsg = "BAHAYA! Gas " + String(currentPpm) + " ppm melewati threshold -> Katup DITUTUP otomatis!";
    }
  } else if (alarmLatched) {
    // Tetap BAHAYA sampai operator menekan Reset Alarm setelah kadar gas turun
    currentStatus = "BAHAYA";
  } else if (currentPpm >= warningThreshold) {
    currentStatus = "WASPADA";
    if (prevStatus != "WASPADA") {
      eventMsg = "WASPADA: Kadar gas meningkat (" + String(currentPpm) + " ppm)";
    }
  } else {
    currentStatus = "AMAN";
    if (prevStatus != "AMAN") {
      eventMsg = "AMAN: Kadar gas kembali normal (" + String(currentPpm) + " ppm)";
    }
  }

  if (currentStatus != prevStatus || eventMsg.length() > 0) {
    Serial.println("[GAS] " + currentStatus + " | " + String(currentPpm) + " ppm | " + eventMsg);
    publishTelemetry(eventMsg);
  }
}

// ===================== UPDATE LED & BUZZER NON-BLOCKING =====================
void updateIndicators() {
  unsigned long now = millis();

  if (currentStatus == "BAHAYA") {
    digitalWrite(LED_GREEN_PIN, LOW);
    if (now - lastAlertToggle >= 200) {
      lastAlertToggle = now;
      alertBlinkState = !alertBlinkState;
      digitalWrite(LED_RED_PIN, alertBlinkState ? HIGH : LOW);
      buzzerTone(BUZZER_PIN, alertBlinkState ? 2000 : 1200);
    }
  } else if (currentStatus == "WASPADA") {
    digitalWrite(LED_GREEN_PIN, LOW);
    if (now - lastAlertToggle >= 600) {
      lastAlertToggle = now;
      alertBlinkState = !alertBlinkState;
      digitalWrite(LED_RED_PIN, alertBlinkState ? HIGH : LOW);
      buzzerTone(BUZZER_PIN, alertBlinkState ? 1000 : 0);
    }
  } else {
    digitalWrite(LED_GREEN_PIN, HIGH);
    digitalWrite(LED_RED_PIN, LOW);
    if (confirmBeepUntil > 0 && now >= confirmBeepUntil) {
      buzzerTone(BUZZER_PIN, 0);
      confirmBeepUntil = 0;
    } else if (confirmBeepUntil == 0) {
      buzzerTone(BUZZER_PIN, 0);
    }
  }
}

// ===================== MQTT CALLBACK =====================
void onMqttMessage(char* topic, byte* payload, unsigned int length) {
  String t(topic);
  String msg;
  msg.reserve(length);
  for (unsigned int i = 0; i < length; i++) {
    msg += (char)payload[i];
  }
  msg.trim();

  Serial.print("[MQTT RX] ");
  Serial.print(t);
  Serial.print(" => ");
  Serial.println(msg);

  if (t == TOPIC_CMD_THRESHOLD) {
    int newThreshold = msg.toInt();
    if (newThreshold >= 100 && newThreshold <= 950) {
      gasThreshold = newThreshold;
      evaluateGasSafety();
      publishTelemetry("Dashboard: Threshold gas diubah menjadi " + String(gasThreshold) + " ppm");
    }
  } else if (t == TOPIC_CMD_VALVE) {
    String upper = msg;
    upper.toUpperCase();
    if (upper == "OPEN" || upper == "BUKA" || upper == "1") {
      if (currentPpm >= gasThreshold) {
        publishTelemetry("DITOLAK: Tidak dapat membuka katup, kadar gas masih BAHAYA (" + String(currentPpm) + " ppm)!");
      } else {
        setValve(true);
        triggerConfirmBeep(1800, 120);
        publishTelemetry("Dashboard: Katup gas DIBUKA");
      }
    } else if (upper == "CLOSE" || upper == "TUTUP" || upper == "0") {
      setValve(false);
      triggerConfirmBeep(1100, 120);
      publishTelemetry("Dashboard: Katup gas DITUTUP manual");
    }
  } else if (t == TOPIC_CMD_RESET) {
    if (currentPpm >= gasThreshold) {
      publishTelemetry("Reset ditunda: Kadar gas masih >= threshold (" + String(currentPpm) + " ppm)");
    } else {
      alarmLatched = false;
      buzzerTone(BUZZER_PIN, 0);
      evaluateGasSafety();
      triggerConfirmBeep(1600, 150);
      publishTelemetry("Dashboard: Alarm berhasil di-reset");
    }
  }
}

// ===================== KONEKSI WIFI & MQTT NON-BLOCKING =====================
void maintainConnections() {
  unsigned long now = millis();

  if (WiFi.status() != WL_CONNECTED) {
    if (now - lastWifiAttempt >= 5000) {
      lastWifiAttempt = now;
      Serial.println("[WiFi] Menghubungkan ke Wokwi-GUEST...");
      WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
    }
    return;
  }

  if (!mqtt.connected()) {
    if (now - lastMqttAttempt >= 3000) {
      lastMqttAttempt = now;
      String clientId = "esp32-gas-" + String((uint32_t)ESP.getEfuseMac(), HEX) + "-" + String(random(1000, 9999));
      Serial.print("[MQTT] Menghubungkan sebagai ");
      Serial.println(clientId);

      if (mqtt.connect(clientId.c_str())) {
        Serial.println("[MQTT] Terhubung ke HiveMQ!");
        mqtt.subscribe(TOPIC_CMD_THRESHOLD);
        mqtt.subscribe(TOPIC_CMD_VALVE);
        mqtt.subscribe(TOPIC_CMD_RESET);
        publishTelemetry("ESP32 Deteksi Gas terhubung ke MQTT");
      } else {
        Serial.print("[MQTT] Gagal, rc=");
        Serial.println(mqtt.state());
      }
    }
  } else {
    mqtt.loop();
  }
}

// ===================== PEMBACAAN SENSOR NON-BLOCKING =====================
void readGasSensor() {
  unsigned long now = millis();
  if (now - lastSensorRead < 250) return;
  lastSensorRead = now;

  int raw = analogRead(GAS_AOUT_PIN);
  rawSamples[sampleIdx] = raw;
  sampleIdx = (sampleIdx + 1) % SAMPLE_COUNT;
  if (sampleIdx == 0) samplesFilled = true;

  int count = samplesFilled ? SAMPLE_COUNT : sampleIdx;
  long sum = 0;
  for (int i = 0; i < count; i++) sum += rawSamples[i];
  currentRaw = (count > 0) ? (int)(sum / count) : raw;
  currentPpm = map(constrain(currentRaw, 0, 4095), 0, 4095, 0, 1000);

  evaluateGasSafety();
}

// ===================== SETUP & LOOP =====================
void setup() {
  Serial.begin(115200);
  randomSeed(micros());

  pinMode(GAS_DOUT_PIN, INPUT);
  pinMode(LED_RED_PIN, OUTPUT);
  pinMode(LED_GREEN_PIN, OUTPUT);
  digitalWrite(LED_RED_PIN, LOW);
  digitalWrite(LED_GREEN_PIN, HIGH);

  analogReadResolution(12);
  analogSetPinAttenuation(GAS_AOUT_PIN, ADC_11db);

  buzzerInit(BUZZER_PIN);

  ESP32PWM::allocateTimer(0);
  valveServo.setPeriodHertz(50);
  valveServo.attach(SERVO_PIN, 500, 2400);
  setValve(true); // Katup default terbuka saat kondisi awal aman

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
  lastWifiAttempt = millis();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(512);
  mqtt.setCallback(onMqttMessage);
}

void loop() {
  maintainConnections();
  readGasSensor();
  updateIndicators();

  unsigned long now = millis();
  if (mqtt.connected() && now - lastTelemetryPub >= 1500) {
    lastTelemetryPub = now;
    publishTelemetry();
  }
}
