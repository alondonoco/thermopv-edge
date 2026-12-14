/*
 * ThermoPV Edge - Firmware Gateway Inalambrico (Bridge ESP-NOW <-> JSON Lines v1) v4.1
 * Placa objetivo: MuseLab nanoESP32-C6 V1.0 / SuperMini ESP32-C6 (SoC ESP32-C6)
 * Dominios ISO/IEC 30141: SCD (IoT Gateway) + RAID (Interchange)
 *
 * Entorno: Arduino IDE 2.x + esp32 core v3.x (Board: ESP32C6 Dev Module)
 * Libreria requerida: ArduinoJson (v7.x)
 */

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <ArduinoJson.h>

#if defined(ARDUINO_USB_CDC_ON_BOOT) && (ARDUINO_USB_CDC_ON_BOOT == 1)
  #define GATEWAY_DUAL_SERIAL 1
#else
  #define GATEWAY_DUAL_SERIAL 0
#endif

constexpr uint8_t ESPNOW_CHANNEL = 1;
constexpr unsigned long LINK_TIMEOUT_MS = 2500;
constexpr unsigned long HELLO_INTERVAL_MS = 1000;
uint8_t BROADCAST_MAC[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Debe coincidir exactamente (49 bytes) con el struct del Nodo Panel
typedef struct __attribute__((packed)) {
  uint8_t  msgType;
  char     nodeId[16];
  uint32_t sequence;
  uint32_t uptimeMs;
  float    temperatureC;
  float    lightProxy;
  float    irradianceWm2;
  uint8_t  potPercent;
  uint8_t  fanPwmPercent;
  float    netPowerGainW;
  bool     isManualMode;
  bool     sensorFault;
  bool     ledBluePwm;
  bool     ledGreenAuto;
  bool     ledYellowManual;
  bool     ledRedAlert;
} TelemetryPacket;

typedef struct __attribute__((packed)) {
  uint8_t msgType;
  uint8_t commandMode;      // 0 = Sin cambio, 1 = AUTO, 2 = MANUAL
  uint8_t remotePwmPercent; // 0 - 100
} CommandPacket;

portMUX_TYPE rxMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool newPacketAvailable = false;
volatile uint32_t lastPacketRxMs = 0;
volatile uint32_t totalRxPackets = 0;
TelemetryPacket latestPacket;

bool linkCurrentlyActive = false;
uint32_t gatewaySeq = 0;
unsigned long lastHelloMs = 0;

void setGatewayRgb(uint8_t r, uint8_t g, uint8_t b) {
#ifdef RGB_BUILTIN
  neopixelWrite(RGB_BUILTIN, r, g, b);
#else
  (void)r; (void)g; (void)b;
#endif
}

void writeGatewayJson(const JsonDocument &doc) {
  serializeJson(doc, Serial);
  Serial.println();
#if GATEWAY_DUAL_SERIAL
  serializeJson(doc, Serial0);
  Serial0.println();
#endif
}

void initGatewaySerial() {
  Serial.begin(115200);
  Serial.setTimeout(20);
#if GATEWAY_DUAL_SERIAL
  Serial0.begin(115200);
  Serial0.setTimeout(20);
#endif
}

// Callback de recepcion ESP-NOW (ESP32 Arduino Core 3.x)
void onEspNowRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  (void)info;
  if (len == sizeof(TelemetryPacket)) {
    portENTER_CRITICAL_ISR(&rxMux);
    memcpy(&latestPacket, data, sizeof(TelemetryPacket));
    newPacketAvailable = true;
    lastPacketRxMs = millis();
    totalRxPackets++;
    portEXIT_CRITICAL_ISR(&rxMux);
  }
}

void emitHelloJson() {
  JsonDocument doc;
  doc["type"] = "hello";
  doc["protocolVersion"] = 1;
  doc["role"] = "gateway";
  doc["device"] = "nanoESP32-C6-Gateway";
  doc["mac"] = WiFi.macAddress();
  doc["channel"] = ESPNOW_CHANNEL;
  doc["uptimeMs"] = millis();
  doc["rxPackets"] = totalRxPackets;
  doc["status"] = "valid";
  writeGatewayJson(doc);
}

void emitTelemetryJson(const TelemetryPacket &pkt) {
  gatewaySeq++;
  JsonDocument doc;
  doc["type"] = "inputs";
  doc["protocolVersion"] = 1;
  doc["nodeId"] = pkt.nodeId;
  doc["sequence"] = pkt.sequence;
  doc["gatewaySequence"] = gatewaySeq;
  doc["uptimeMs"] = pkt.uptimeMs;
  doc["status"] = pkt.sensorFault ? "invalid" : "valid";
  doc["linkOk"] = true;
  doc["mode"] = pkt.isManualMode ? "MANUAL" : "AUTO";

  if (pkt.sensorFault) {
    doc["temperatureC"] = nullptr;
  } else {
    doc["temperatureC"] = round(pkt.temperatureC * 10.0f) / 10.0f;
  }
  doc["lightProxy"]    = round(pkt.lightProxy * 100.0f) / 100.0f;
  doc["irradianceWm2"] = round(pkt.irradianceWm2);
  doc["potPercent"]    = pkt.potPercent;
  doc["fanPwmPercent"] = pkt.fanPwmPercent;
  doc["netPowerGainW"] = round(pkt.netPowerGainW * 10.0f) / 10.0f;
  doc["sensorFault"]   = pkt.sensorFault;

  JsonObject values = doc["values"].to<JsonObject>();
  if (pkt.sensorFault) {
    values["temperature"]["value"] = nullptr;
  } else {
    values["temperature"]["value"] = round(pkt.temperatureC * 10.0f) / 10.0f;
  }
  values["temperature"]["status"] = pkt.sensorFault ? "disconnected" : "valid";
  values["lightProxy"]["value"]   = round(pkt.lightProxy * 100.0f) / 100.0f;
  values["lightProxy"]["status"]  = "valid";
  values["potPercent"]["value"]   = pkt.potPercent;
  values["potPercent"]["status"]  = "valid";

  JsonObject leds = doc["leds"].to<JsonObject>();
  leds["bluePwm"]      = pkt.fanPwmPercent;
  leds["greenAuto"]    = pkt.ledGreenAuto;
  leds["yellowManual"] = pkt.ledYellowManual;
  leds["redAlert"]     = pkt.ledRedAlert;

  writeGatewayJson(doc);
}

void emitLinkLostJson() {
  gatewaySeq++;
  JsonDocument doc;
  doc["type"] = "error";
  doc["protocolVersion"] = 1;
  doc["sequence"] = gatewaySeq;
  doc["uptimeMs"] = millis();
  doc["status"] = "disconnected";
  doc["linkOk"] = false;
  doc["code"] = "ESPNOW_LINK_TIMEOUT";
  doc["detail"] = "Sin telemetria del nodo panel solar por mas de 2500 ms";
  writeGatewayJson(doc);
}

void processCommandLine(String line) {
  line.trim();
  if (line.length() == 0) return;

  JsonDocument cmdDoc;
  if (deserializeJson(cmdDoc, line)) return;

  const char *type = cmdDoc["type"] | "";
  if (strcmp(type, "ping") == 0) {
    emitHelloJson();
  } else if (strcmp(type, "command") == 0) {
    CommandPacket outCmd = {};
    outCmd.msgType = 2;
    const char *mode = cmdDoc["mode"] | "";
    if (strcmp(mode, "AUTO") == 0) outCmd.commandMode = 1;
    else if (strcmp(mode, "MANUAL") == 0) outCmd.commandMode = 2;
    else outCmd.commandMode = 0;
    outCmd.remotePwmPercent = (uint8_t)constrain((int)(cmdDoc["pwm"] | 0), 0, 100);
    esp_now_send(BROADCAST_MAC, (uint8_t *)&outCmd, sizeof(outCmd));
  }
}

void handleSerialCommands() {
  if (Serial.available()) {
    processCommandLine(Serial.readStringUntil('\n'));
  }
#if GATEWAY_DUAL_SERIAL
  if (Serial0.available()) {
    processCommandLine(Serial0.readStringUntil('\n'));
  }
#endif
}

void setup() {
  initGatewaySerial();
  delay(400);
  setGatewayRgb(0, 0, 16);

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  esp_wifi_set_ps(WIFI_PS_NONE);
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);

  if (esp_now_init() != ESP_OK) {
    setGatewayRgb(24, 0, 0);
    JsonDocument errDoc;
    errDoc["type"] = "error";
    errDoc["code"] = "ESPNOW_INIT_FAILED";
    writeGatewayJson(errDoc);
  } else {
    esp_now_register_recv_cb(onEspNowRecv);

    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, BROADCAST_MAC, 6);
    peerInfo.channel = ESPNOW_CHANNEL;
    peerInfo.encrypt = false;
    esp_now_add_peer(&peerInfo);
  }

  emitHelloJson();
  lastHelloMs = millis();
}

void loop() {
  unsigned long now = millis();

  // 1. Reenviar telemetria recibida del nodo panel hacia la interfaz host
  if (newPacketAvailable) {
    TelemetryPacket pktCopy;
    portENTER_CRITICAL(&rxMux);
    memcpy(&pktCopy, &latestPacket, sizeof(TelemetryPacket));
    newPacketAvailable = false;
    portEXIT_CRITICAL(&rxMux);

    linkCurrentlyActive = true;
    setGatewayRgb(0, 18, 0);
    emitTelemetryJson(pktCopy);
  }

  // 2. Supervisar timeout del enlace inalambrico (Fail-Closed)
  uint32_t lastRxSnapshot;
  portENTER_CRITICAL(&rxMux);
  lastRxSnapshot = lastPacketRxMs;
  portEXIT_CRITICAL(&rxMux);

  if (linkCurrentlyActive && (now - lastRxSnapshot > LINK_TIMEOUT_MS)) {
    linkCurrentlyActive = false;
    setGatewayRgb(24, 0, 0);
    emitLinkLostJson();
  }

  // 3. Emitir heartbeat cada 1 s mientras espera enlace con el nodo panel
  if (!linkCurrentlyActive && (now - lastHelloMs >= HELLO_INTERVAL_MS)) {
    lastHelloMs = now;
    setGatewayRgb(0, 0, 16);
    emitHelloJson();
  }

  // 4. Escuchar comandos desde el Dashboard
  handleSerialCommands();
}
