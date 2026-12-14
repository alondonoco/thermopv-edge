# Arquitectura IoT — Estándar ISO/IEC 30141

**ThermoPV Edge** implementa una arquitectura de referencia distribuida alineada con la norma **ISO/IEC 30141** (*Internet of Things — Reference Architecture*), separando de manera limpia el procesamiento en el borde, el intercambio inalámbrico y la capa de visualización.

---

## 1. Mapeo de Dominios Funcionales

| Dominio ISO/IEC 30141 | Componente en ThermoPV Edge | Responsabilidad Principal |
| :--- | :--- | :--- |
| **SCD** (*Sensing & Controlling Domain*) | Nodo Panel Solar (`PV-NODE-01`, `nanoESP32-C6`) | Adquisición de temperatura (`DS18B20`), irradiancia (`LDR`), override manual (`Potenciómetro` + `Pulsador`), cálculo del balance energético neto y modulación `PWM` (`5 kHz`) del ventilador. |
| **SCD + RAID** (*IoT Gateway & Interchange*) | Gateway Inalámbrico (`nanoESP32-C6-Gateway`) | Recepción inalámbrica de tramas **ESP-NOW** en el canal `1` (`2.4 GHz`), supervisión de latido (`watchdog` de `2500 ms` Fail-Closed), enrutamiento de comandos remotos y encapsulación en **JSON Lines v1**. |
| **USD** (*User Domain*) | Consola Web (`dashboard/index.html`) | Visualización en tiempo real mediante **Web Serial API**, gráficas de tendencia (`Temperatura`, `PWM`, `Ganancia Neta`), espejo de estado de LEDs físicos, proyección financiera (`40 kWp`) y control bidireccional. |

---

## 2. Flujo de Datos Inalámbrico (ESP-NOW)

El nodo de borde y el gateway se comunican directamente mediante **ESP-NOW** en el canal Wi-Fi `1` (`2.4 GHz`, modo `WIFI_STA`, ahorro de energía desactivado `WIFI_PS_NONE`), sin requerir puntos de acceso Wi-Fi externos ni servidores en la nube:

```text
+-----------------------------------+        ESP-NOW (2.4 GHz, Ch 1)        +-----------------------------------+
|  NODO PANEL SOLAR (PV-NODE-01)    |  ==================================>  |  GATEWAY INALÁMBRICO              |
|  MuseLab nanoESP32-C6 (RISC-V)    |   TelemetryPacket (49 B @ 500 ms)     |  nanoESP32-C6-Gateway             |
|                                   |                                       |                                   |
|  - DS18B20 (1-Wire GPIO2)         |  <==================================  |  - Watchdog enlace (2500 ms)      |
|  - LDR (ADC1 GPIO0)               |   CommandPacket (3 B bajo demanda)    |  - Encapsulador JSON Lines v1     |
|  - Control Térmico Lineal 30-60°C |                                       +-----------------+-----------------+
|  - Actuador PWM Ventilador (GPIO7)|                                                         |
+-----------------------------------+                                            Web Serial API (115200 baud)
                                                                                              |
                                                                            +-----------------v-----------------+
                                                                            |  DASHBOARD WEB (USD)              |
                                                                            |  Telemetría, Gráficas y ROI       |
                                                                            +-----------------------------------+
```

### Estructura Binaria de Paquetes ESP-NOW (`__attribute__((packed))`)

1. **Telemetría (`TelemetryPacket` — `49 bytes`, enviado cada `500 ms`):**
   * `msgType` (`uint8_t`): `1` (Telemetría).
   * `nodeId` (`char[16]`): Identificador del módulo (`"PV-NODE-01"`).
   * `sequence` (`uint32_t`): Contador incremental de tramas emitidas.
   * `uptimeMs` (`uint32_t`): Tiempo activo del nodo en milisegundos.
   * `temperatureC` (`float`): Temperatura medida en `°C` (`-99.9f` en caso de falla).
   * `lightProxy` (`float`): Índice normalizado de iluminación (`0.00` a `1.00`).
   * `irradianceWm2` (`float`): Irradiancia solar estimada (`0` a `1000 W/m²`).
   * `potPercent` (`uint8_t`): Posición calibrada del potenciómetro (`0` a `100 %`).
   * `fanPwmPercent` (`uint8_t`): Ciclo de trabajo activo del ventilador (`0` a `100 %`).
   * `netPowerGainW` (`float`): Balance energético neto en vatios (`W`).
   * `isManualMode`, `sensorFault`, `ledBluePwm`, `ledGreenAuto`, `ledYellowManual`, `ledRedAlert` (`bool`): Banderas de estado y diagnóstico físico.

2. **Comando Remoto (`CommandPacket` — `3 bytes`, enviado bajo demanda desde el Dashboard):**
   * `msgType` (`uint8_t`): `2` (Comando).
   * `commandMode` (`uint8_t`): `0` = Sin cambio, `1` = Modo `AUTO`, `2` = Modo `MANUAL`.
   * `remotePwmPercent` (`uint8_t`): Ciclo PWM solicitado (`0` a `100 %`).

---

## 3. Contrato de Intercambio JSON Lines v1

El gateway serializa cada evento en una línea JSON independiente terminada en `\n` (`115200 baudios`):

* **Latido de sincronización (`type: "hello"`):** Emitido cada `1000 ms` mientras el gateway espera tramas del nodo panel o responde a un comando `{"type":"ping"}`.
* **Telemetría activa (`type: "inputs"`):** Contiene los campos planos (`temperatureC`, `irradianceWm2`, `fanPwmPercent`, `netPowerGainW`, `mode`, `sensorFault`) y el bloque canónico `values` + `leds`.
* **Pérdida de enlace (`type: "error"`, `code: "ESPNOW_LINK_TIMEOUT"`):** Emitido automáticamente si transcurren más de `2500 ms` sin recibir paquetes del nodo panel (`status: "disconnected"`, `linkOk: false`).
