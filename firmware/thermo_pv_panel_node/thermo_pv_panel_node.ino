/*
 * ThermoPV Edge - Firmware Nodo de Borde (Panel Solar) v4.1 (Calibrado + 1-Wire Hardware)
 * Placa objetivo: MuseLab nanoESP32-C6 V1.0 (SoC ESP32-C6, RISC-V)
 * Dominio ISO/IEC 30141: SCD (Sensing & Controlling Domain)
 *
 * Pinout validado y calibrado:
 *  - GPIO0  (ADC1_CH0): Fotorresistencia LDR (calibrada 0 - 1000 W/m2)
 *  - GPIO1  (ADC1_CH1): Potenciometro 10k (calibrado 0 - 100% con banda muerta)
 *  - GPIO2  (1-Wire)  : Sensor Temperatura DS18B20 (pull-up 4.7k a 3V3)
 *  - GPIO11 (Digital) : Pulsador Modo Auto/Manual (conectado a GND, INPUT_PULLUP)
 *  - GPIO7  (PWM)     : LED Azul / Ventilador (Actuador PWM 0-100%, 5 kHz)
 *  - GPIO3  (Digital) : LED Verde (Indicador Modo Automatico activo)
 *  - GPIO18 (Digital) : LED Amarillo (Indicador Modo Manual o Pre-alerta >=48 C)
 *  - GPIO20 (Digital) : LED Rojo (Alerta Critica >=60 C o Falla de Sensor)
 *
 * Entorno: Arduino IDE 2.x + esp32 core v3.x (Board: ESP32C6 Dev Module)
 */

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <math.h>
#include "soc/gpio_reg.h"

// --- Definicion de Pines Validados ---
constexpr uint8_t PIN_LDR        = 0;   // ADC1_CH0
constexpr uint8_t PIN_POT        = 1;   // ADC1_CH1
constexpr uint8_t PIN_DS18B20    = 2;   // Bus 1-Wire (con pull-up externo 4.7k a 3V3)
constexpr uint8_t PIN_BTN_MODE   = 11;  // Pulsador a GND
constexpr uint8_t PIN_LED_BLUE   = 7;   // PWM Ventilador
constexpr uint8_t PIN_LED_GREEN  = 3;   // Modo Auto
constexpr uint8_t PIN_LED_YELLOW = 18;  // Modo Manual / Pre-alerta
constexpr uint8_t PIN_LED_RED    = 20;  // Alerta Critica / Falla

// --- Calibracion ADC Real del ESP32-C6 (12 bits: 0 - 4095) ---
constexpr uint16_t RAW_LDR_MIN   = 145;   // Tapada completamente -> 0 W/m2
constexpr uint16_t RAW_LDR_MAX   = 3235;  // Iluminacion maxima -> 1000 W/m2
constexpr uint16_t RAW_POT_MIN   = 160;   // Banda muerta inferior -> 0% PWM (LED azul apagado)
constexpr uint16_t RAW_POT_MAX   = 3200;  // Tope superior -> 100% PWM

// --- Configuracion PWM Hardware (ESP32 Arduino Core 3.x) ---
constexpr uint32_t PWM_FREQ_HZ   = 5000;
constexpr uint8_t  PWM_RES_BITS  = 8;     // 0 - 255

// --- Parametros del Modelo Termico Fotovoltaico (Panel Ref. 400 Wp) ---
constexpr float PANEL_NOMINAL_W     = 400.0f;
constexpr float TEMP_COEFF_PER_C    = 0.004f; // -0.4% por grado sobre 25 C
constexpr float TEMP_OPTIMAL_C      = 25.0f;
constexpr float TEMP_START_COOL_C   = 30.0f;  // Arranque lineal en 1% PWM
constexpr float TEMP_PRE_ALERT_C    = 48.0f;  // Pre-alerta termica (LED Amarillo)
constexpr float TEMP_CRITICAL_C     = 60.0f;  // Limite critico -> 100% PWM + LED Rojo
constexpr float FAN_MAX_POWER_W     = 12.0f;
constexpr float MIN_IRRADIANCE_WM2  = 50.0f;  // Bloquea enfriamiento solo en oscuridad nocturna (<50 W/m2)

// --- Configuracion ESP-NOW ---
constexpr uint8_t ESPNOW_CHANNEL = 1;
uint8_t GATEWAY_MAC[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

typedef struct __attribute__((packed)) {
  uint8_t  msgType;         // 1 = Telemetria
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
  uint8_t msgType;          // 2 = Comando remoto
  uint8_t commandMode;      // 0 = Sin cambio, 1 = AUTO, 2 = MANUAL
  uint8_t remotePwmPercent; // 0 a 100 %
} CommandPacket;

// ============================================================================
// DRIVER NATIVO 1-WIRE + DS18B20 POR REGISTROS OPEN-DRAIN (ESP32-C6 RISC-V)
// ============================================================================
inline void owDriveLow(uint8_t pin) {
  REG_WRITE(GPIO_OUT_W1TC_REG, (1UL << pin));
  REG_WRITE(GPIO_ENABLE_W1TS_REG, (1UL << pin));
}

inline void owRelease(uint8_t pin) {
  REG_WRITE(GPIO_ENABLE_W1TC_REG, (1UL << pin));
}

inline uint8_t owReadPin(uint8_t pin) {
  return (uint8_t)((REG_READ(GPIO_IN_REG) >> pin) & 0x01UL);
}

void ds18b20InitBus(uint8_t pin) {
  pinMode(pin, INPUT_PULLUP);
  REG_WRITE(GPIO_OUT_W1TC_REG, (1UL << pin));
  owRelease(pin);
}

bool ds18b20Reset(uint8_t pin) {
  owRelease(pin);
  delayMicroseconds(10);

  owDriveLow(pin);
  delayMicroseconds(480);

  noInterrupts();
  owRelease(pin);
  delayMicroseconds(70);
  bool presence = (owReadPin(pin) == 0);
  interrupts();

  delayMicroseconds(410);
  return presence;
}

void ds18b20WriteBit(uint8_t pin, uint8_t bitVal) {
  noInterrupts();
  owDriveLow(pin);
  if (bitVal & 0x01) {
    delayMicroseconds(6);
    owRelease(pin);
    interrupts();
    delayMicroseconds(64);
  } else {
    delayMicroseconds(60);
    owRelease(pin);
    interrupts();
    delayMicroseconds(10);
  }
}

uint8_t ds18b20ReadBit(uint8_t pin) {
  noInterrupts();
  owDriveLow(pin);
  delayMicroseconds(3);
  owRelease(pin);
  delayMicroseconds(9);
  uint8_t bitVal = owReadPin(pin);
  interrupts();
  delayMicroseconds(53);
  return bitVal;
}

void ds18b20WriteByte(uint8_t pin, uint8_t value) {
  for (uint8_t i = 0; i < 8; i++) {
    ds18b20WriteBit(pin, value & 0x01);
    value >>= 1;
  }
}

uint8_t ds18b20ReadByte(uint8_t pin) {
  uint8_t value = 0;
  for (uint8_t i = 0; i < 8; i++) {
    value >>= 1;
    if (ds18b20ReadBit(pin)) {
      value |= 0x80;
    }
  }
  return value;
}

uint8_t ds18b20Crc8(const uint8_t *data, uint8_t len) {
  uint8_t crc = 0;
  for (uint8_t i = 0; i < len; i++) {
    uint8_t inbyte = data[i];
    for (uint8_t j = 0; j < 8; j++) {
      uint8_t mix = (crc ^ inbyte) & 0x01;
      crc >>= 1;
      if (mix) crc ^= 0x8C;
      inbyte >>= 1;
    }
  }
  return crc;
}

bool ds18b20StartConversion(uint8_t pin) {
  for (uint8_t attempt = 0; attempt < 3; attempt++) {
    if (ds18b20Reset(pin)) {
      ds18b20WriteByte(pin, 0xCC); // Skip ROM
      ds18b20WriteByte(pin, 0x44); // Convert T
      return true;
    }
    delayMicroseconds(200);
  }
  return false;
}

float ds18b20ReadCelsius(uint8_t pin) {
  for (uint8_t attempt = 0; attempt < 3; attempt++) {
    if (!ds18b20Reset(pin)) {
      delayMicroseconds(200);
      continue;
    }
    ds18b20WriteByte(pin, 0xCC); // Skip ROM
    ds18b20WriteByte(pin, 0xBE); // Read Scratchpad

    uint8_t scratchpad[9];
    bool allZero = true;
    bool allOnes = true;
    for (uint8_t i = 0; i < 9; i++) {
      scratchpad[i] = ds18b20ReadByte(pin);
      if (scratchpad[i] != 0x00) allZero = false;
      if (scratchpad[i] != 0xFF) allOnes = false;
    }

    if (allZero || allOnes) continue;
    if (ds18b20Crc8(scratchpad, 8) != scratchpad[8]) continue;

    int16_t rawTemp = (int16_t)((scratchpad[1] << 8) | scratchpad[0]);
    float celsius = (float)rawTemp / 16.0f;

    // Descarta lectura de encendido por defecto (85.0 C) si hubo microcorte de alimentacion
    if (rawTemp == 0x0550) continue;

    return celsius;
  }
  return NAN;
}

// ============================================================================
// VARIABLES DE ESTADO DEL NODO PANEL
// ============================================================================
bool     isManualMode      = false;
bool     useRemotePwm      = false;
uint8_t  remotePwmValue    = 0;
uint32_t packetSequence    = 0;

bool          dsConvPending   = false;
unsigned long dsConvStartMs   = 0;
float         lastValidTempC  = 25.0f;
bool          tempSensorFault = true;
uint8_t       dsErrorStreak   = 0;

int           lastBtnReading   = HIGH;
int           stableBtnState   = HIGH;
unsigned long lastDebounceMs   = 0;
constexpr unsigned long DEBOUNCE_DELAY_MS = 50;

unsigned long lastControlMs    = 0;
unsigned long lastTxMs         = 0;
constexpr unsigned long CONTROL_INTERVAL_MS = 100;
constexpr unsigned long TX_INTERVAL_MS      = 500;

uint16_t readAdcAveraged(uint8_t pin, uint8_t samples = 12) {
  uint32_t sum = 0;
  for (uint8_t i = 0; i < samples; i++) {
    sum += analogRead(pin);
  }
  return (uint16_t)(sum / samples);
}

void onEspNowRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  (void)info;
  if (len == sizeof(CommandPacket)) {
    CommandPacket cmd;
    memcpy(&cmd, data, sizeof(CommandPacket));
    if (cmd.msgType == 2) {
      if (cmd.commandMode == 1) {
        isManualMode = false;
        useRemotePwm = false;
      } else if (cmd.commandMode == 2) {
        isManualMode = true;
        useRemotePwm = true;
        remotePwmValue = constrain(cmd.remotePwmPercent, 0, 100);
      }
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(350);

  pinMode(PIN_BTN_MODE, INPUT_PULLUP);
  ds18b20InitBus(PIN_DS18B20);
  analogReadResolution(12);

  pinMode(PIN_LED_GREEN, OUTPUT);
  pinMode(PIN_LED_YELLOW, OUTPUT);
  pinMode(PIN_LED_RED, OUTPUT);

  ledcAttach(PIN_LED_BLUE, PWM_FREQ_HZ, PWM_RES_BITS);
  ledcWrite(PIN_LED_BLUE, 0);

  // Lectura inicial antes de encender el radio Wi-Fi / ESP-NOW
  if (ds18b20StartConversion(PIN_DS18B20)) {
    delay(760);
    float t = ds18b20ReadCelsius(PIN_DS18B20);
    if (!isnan(t) && t > -20.0f && t < 125.0f) {
      lastValidTempC  = t;
      tempSensorFault = false;
    }
  }

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);

  if (esp_now_init() != ESP_OK) {
    Serial.println("[ERROR] Fallo inicializando ESP-NOW");
  } else {
    esp_now_register_recv_cb(onEspNowRecv);

    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, GATEWAY_MAC, 6);
    peerInfo.channel = ESPNOW_CHANNEL;
    peerInfo.encrypt = false;
    esp_now_add_peer(&peerInfo);
  }

  Serial.println("====================================================");
  Serial.println("ThermoPV Edge v4.1 - Nodo Panel Solar Calibrado");
  Serial.print("MAC Local: ");
  Serial.println(WiFi.macAddress());
  Serial.printf("DS18B20 inicial (GPIO%u): %s (%.2f C)\n",
                PIN_DS18B20,
                tempSensorFault ? "NO DETECTADO - Revisar cable DATA/4.7k" : "OK",
                lastValidTempC);
  Serial.println("====================================================");
}

void handleModeButton() {
  int reading = digitalRead(PIN_BTN_MODE);
  if (reading != lastBtnReading) {
    lastDebounceMs = millis();
  }

  if ((millis() - lastDebounceMs) > DEBOUNCE_DELAY_MS) {
    if (reading != stableBtnState) {
      stableBtnState = reading;
      if (stableBtnState == LOW) {
        isManualMode = !isManualMode;
        useRemotePwm = false;
        Serial.printf("[EVENTO] Cambio de modo fisico -> %s\n",
                      isManualMode ? "MANUAL (Potenciometro GPIO1)" : "AUTOMATICO");
      }
    }
  }
  lastBtnReading = reading;
}

void updateTemperatureNonBlocking(unsigned long now) {
  if (!dsConvPending) {
    if (ds18b20StartConversion(PIN_DS18B20)) {
      dsConvPending = true;
      dsConvStartMs = now;
    } else {
      dsErrorStreak++;
      if (dsErrorStreak >= 5) {
        tempSensorFault = true;
      }
    }
  } else if (now - dsConvStartMs >= 760) {
    dsConvPending = false;
    float t = ds18b20ReadCelsius(PIN_DS18B20);
    if (!isnan(t) && t > -20.0f && t < 125.0f) {
      lastValidTempC  = t;
      tempSensorFault = false;
      dsErrorStreak   = 0;
    } else {
      dsErrorStreak++;
      if (dsErrorStreak >= 4) {
        tempSensorFault = true;
      }
    }
  }
}

void loop() {
  handleModeButton();
  unsigned long now = millis();
  updateTemperatureNonBlocking(now);

  if (now - lastControlMs >= CONTROL_INTERVAL_MS) {
    lastControlMs = now;

    uint16_t rawLdr = readAdcAveraged(PIN_LDR);
    uint16_t rawPot = readAdcAveraged(PIN_POT);

    // Mapeo calibrado LDR: 0 W/m2 tapada -> 1000 W/m2 iluminacion maxima
    uint16_t clampedLdr = constrain(rawLdr, RAW_LDR_MIN, RAW_LDR_MAX);
    float lightProxy    = (float)(clampedLdr - RAW_LDR_MIN) / (float)(RAW_LDR_MAX - RAW_LDR_MIN);
    float irradianceWm2 = lightProxy * 1000.0f;

    // Mapeo calibrado Potenciometro: 0% exacto al minimo -> 100% al maximo
    uint16_t clampedPot = constrain(rawPot, RAW_POT_MIN, RAW_POT_MAX);
    uint8_t potPercent  = (uint8_t)round(((float)(clampedPot - RAW_POT_MIN) / (float)(RAW_POT_MAX - RAW_POT_MIN)) * 100.0f);

    static uint8_t lastPotPercent = potPercent;
    if (isManualMode && useRemotePwm && abs((int)potPercent - (int)lastPotPercent) > 3) {
      useRemotePwm = false;
    }
    lastPotPercent = potPercent;

    float tempC = lastValidTempC;
    uint8_t fanPwmPercent = 0;
    float   netPowerGainW = 0.0f;
    bool    ledGreen      = false;
    bool    ledYellow     = false;
    bool    ledRed        = false;

    if (tempSensorFault) {
      ledRed = true;
      if (isManualMode) {
        ledYellow = true;
        fanPwmPercent = useRemotePwm ? remotePwmValue : potPercent;
      } else {
        fanPwmPercent = 0;
      }
    } else if (isManualMode) {
      ledGreen  = false;
      ledYellow = true;
      ledRed    = (tempC >= TEMP_CRITICAL_C);
      fanPwmPercent = useRemotePwm ? remotePwmValue : potPercent;

      float thermalLossW = PANEL_NOMINAL_W * (irradianceWm2 / 1000.0f) *
                           TEMP_COEFF_PER_C * max(0.0f, tempC - TEMP_OPTIMAL_C);
      float recoveredW   = thermalLossW * 0.45f * (fanPwmPercent / 100.0f);
      float fanPowerW    = FAN_MAX_POWER_W * (fanPwmPercent / 100.0f);
      netPowerGainW      = recoveredW - fanPowerW;
    } else {
      // Modo Automatico: Rampa estrictamente lineal 30.0 C (1%) -> 60.0 C (100%)
      ledGreen  = true;
      ledYellow = (tempC >= TEMP_PRE_ALERT_C && tempC < TEMP_CRITICAL_C);
      ledRed    = (tempC >= TEMP_CRITICAL_C);

      if (tempC > TEMP_START_COOL_C) {
        float ratio = (tempC - TEMP_START_COOL_C) / (TEMP_CRITICAL_C - TEMP_START_COOL_C);
        uint8_t candidatePwm = (uint8_t)constrain((int)round(ratio * 100.0f), 1, 100);

        float thermalLossW = PANEL_NOMINAL_W * (irradianceWm2 / 1000.0f) *
                             TEMP_COEFF_PER_C * max(0.0f, tempC - TEMP_OPTIMAL_C);
        float recoveredW   = thermalLossW * 0.45f * (candidatePwm / 100.0f);
        float fanPowerW    = FAN_MAX_POWER_W * (candidatePwm / 100.0f);
        float candidateNet = recoveredW - fanPowerW;

        if (irradianceWm2 >= MIN_IRRADIANCE_WM2 || tempC >= TEMP_CRITICAL_C) {
          fanPwmPercent = candidatePwm;
          netPowerGainW = candidateNet;
        } else {
          fanPwmPercent = 0;
          netPowerGainW = 0.0f;
        }
      }
    }

    uint8_t pwmDuty = (fanPwmPercent == 0) ? 0 : (uint8_t)constrain(map(fanPwmPercent, 1, 100, 3, 255), 3, 255);
    ledcWrite(PIN_LED_BLUE, pwmDuty);
    digitalWrite(PIN_LED_GREEN,  ledGreen  ? HIGH : LOW);
    digitalWrite(PIN_LED_YELLOW, ledYellow ? HIGH : LOW);
    digitalWrite(PIN_LED_RED,    ledRed    ? HIGH : LOW);

    if (now - lastTxMs >= TX_INTERVAL_MS) {
      lastTxMs = now;
      packetSequence++;

      TelemetryPacket pkt = {};
      pkt.msgType         = 1;
      strncpy(pkt.nodeId, "PV-NODE-01", sizeof(pkt.nodeId));
      pkt.sequence        = packetSequence;
      pkt.uptimeMs        = now;
      pkt.temperatureC    = tempSensorFault ? -99.9f : tempC;
      pkt.lightProxy      = lightProxy;
      pkt.irradianceWm2   = irradianceWm2;
      pkt.potPercent      = potPercent;
      pkt.fanPwmPercent   = fanPwmPercent;
      pkt.netPowerGainW   = netPowerGainW;
      pkt.isManualMode    = isManualMode;
      pkt.sensorFault     = tempSensorFault;
      pkt.ledBluePwm      = (fanPwmPercent > 0);
      pkt.ledGreenAuto    = ledGreen;
      pkt.ledYellowManual = ledYellow;
      pkt.ledRedAlert     = ledRed;

      esp_now_send(GATEWAY_MAC, (uint8_t *)&pkt, sizeof(pkt));

      Serial.printf("SEQ:%lu | T:%.2fC | Luz:%.0fW/m2 | Modo:%s | Pot:%u%% | PWM:%u%% | Neto:%+.1fW | Fault:%d\n",
                    packetSequence,
                    pkt.temperatureC,
                    irradianceWm2,
                    isManualMode ? "MANUAL" : "AUTO",
                    potPercent,
                    fanPwmPercent,
                    netPowerGainW,
                    tempSensorFault ? 1 : 0);
    }
  }
}
