# ThermoPV Edge

**Optimización térmica inteligente en el borde para sistemas fotovoltaicos**

[![Arquitectura](https://img.shields.io/badge/Arquitectura-ISO%2FIEC%2030141-38bdf8?style=flat-square)](docs/architecture_iso30141.md)
[![Hardware](https://img.shields.io/badge/SoC-ESP32--C6%20RISC--V-22c55e?style=flat-square)](docs/hardware_pinout_calibration.md)
[![Enlace](https://img.shields.io/badge/Enlace%20IoT-ESP--NOW%202.4%20GHz-eab308?style=flat-square)](docs/architecture_iso30141.md)
[![Licencia](https://img.shields.io/badge/Licencia-MIT-94a3b8?style=flat-square)](LICENSE)

**Autores:**
* **Laura Sofía Castaño Pineda**
* **Alejandro Londoño Correa**

---

## 1. Descripción del Proyecto

Los paneles solares fotovoltaicos pierden aproximadamente **`0.4 %` de su potencia nominal por cada grado Celsius** que superan los `25 °C` (condiciones estándar STC). En techos industriales y zonas de alta radiación, la temperatura de celda supera con frecuencia los `60 °C`, provocando pérdidas superiores al **`14 %`** de la generación eléctrica y acelerando la degradación del encapsulado.

**ThermoPV Edge** es una solución IoT de enfriamiento activo gobernada directamente en el nodo (**Edge Computing**). Cada módulo de borde mide temperatura e irradiancia en tiempo real y regula de forma autónoma la velocidad de ventilación mediante **PWM**, activándose únicamente cuando la energía eléctrica recuperada supera el consumo parásito del ventilador.

---

## 2. Arquitectura del Sistema (ISO/IEC 30141)

El sistema implementa una arquitectura desacoplada en tres dominios funcionales:

1. **Dominio de Sensado y Control (`SCD` — Nodo Panel `PV-NODE-01`):**
   * Basado en **MuseLab nanoESP32-C6 V1.0** (`ESP32-C6` RISC-V).
   * Ejecuta localmente el lazo de control térmico (`100 ms`), lectura calibrada de irradiancia (`LDR`), driver nativo `1-Wire` por registros para el sensor **DS18B20** y modulación `PWM` a `5 kHz`.
2. **Dominio de Intercambio (`RAID` — Enlace Inalámbrico ESP-NOW + Gateway):**
   * Transmisión inalámbrica directa **ESP-NOW** en el canal `1` (`2.4 GHz`) cada `500 ms` sin depender de routers externos ni conectividad a la nube.
   * Gateway inalámbrico con supervisión *Fail-Closed* (`timeout` de `2500 ms`) que traduce la telemetría binaria al contrato estándar **JSON Lines v1**.
3. **Dominio de Usuario (`USD` — Consola Web en Tiempo Real):**
   * Interfaz web interactiva (`dashboard/index.html`) con gráficas en vivo, espejo digital de los LEDs físicos de estado, control remoto bidireccional (`AUTO / MANUAL`) y estimación de retorno financiero.

---

## 3. Estructura del Repositorio

```text
thermopv-edge/
├── README.md                                  # Documentación principal y guía de despliegue
├── .gitignore                                 # Exclusión de binarios de compilación y temporales
├── LICENSE                                    # Licencia MIT
│
├── firmware/                                  # Dominio SCD (Arduino IDE 2.x + ESP32 Core v3.x)
│   ├── thermo_pv_panel_node/
│   │   └── thermo_pv_panel_node.ino           # Firmware v4.1 del nodo solar (1-Wire nativo, calibración ADC, PWM y ESP-NOW)
│   └── thermo_pv_gateway/
│       └── thermo_pv_gateway.ino              # Firmware v4.1 del gateway inalámbrico (receptor ESP-NOW, watchdog Fail-Closed)
│
├── dashboard/                                 # Dominio USD (Interfaz Web)
│   └── index.html                             # Dashboard interactivo con Web Serial API y analítica energética
│
├── docs/                                      # Documentación de Ingeniería
│   ├── architecture_iso30141.md               # Especificación de dominios ISO/IEC 30141, structs ESP-NOW y JSON Lines v1
│   ├── hardware_pinout_calibration.md         # Esquema de pines, divisor LDR, pull-up 1-Wire y calibración ADC 12 bits
│   └── validation_protocol.md                 # Matriz de pruebas en banco, modo Fail-Closed y diagnóstico
│
└── pitch/                                     # Material de Presentación
    └── ThermoPV_Edge_Pitch.pdf                # Presentación ejecutiva y técnica del proyecto
```

---

## 4. Pinout y Calibración del Nodo de Borde (`ESP32-C6`)

| GPIO | Función | Componente | Calibración / Parámetros |
| :---: | :--- | :--- | :--- |
| **`GPIO0`** | `ADC1_CH0` | Fotorresistencia **LDR** (`+ 10 kΩ`) | `145` (`0 W/m²`) → `3235` (`1000 W/m²`) |
| **`GPIO1`** | `ADC1_CH1` | Potenciómetro `10 kΩ` | `160` (`0 % PWM`, banda muerta) → `3200` (`100 % PWM`) |
| **`GPIO2`** | Bus `1-Wire` | Sensor **DS18B20** (`+ pull-up 4.7 kΩ`) | Driver nativo open-drain + CRC-8 (`-20 °C` a `125 °C`) |
| **`GPIO11`** | Entrada Digital | Pulsador `AUTO / MANUAL` | `INPUT_PULLUP` a `GND` (antirrebote `50 ms`) |
| **`GPIO7`** | Salida `PWM` | Ventilador / LED Azul | `5 kHz`, `8 bits` · Rampa lineal `30.0 °C (1 %) → 60.0 °C (100 %)` |
| **`GPIO3`** | Salida Digital | LED Verde | Modo **Automático** activo |
| **`GPIO18`** | Salida Digital | LED Amarillo | Modo **Manual** o **Pre-alerta** (`>= 48.0 °C`) |
| **`GPIO20`** | Salida Digital | LED Rojo | **Alerta crítica** (`>= 60.0 °C`) o **Falla de sensor** (`Fault:1`) |

---

## 5. Caso Financiero de Referencia (`40 kWp`)

Para una instalación comercial estándar de **`40 kWp`** (`100 módulos × 400 Wp`, `5.2 horas solares pico/día`, tarifa de `$0.18 USD/kWh`):

* **Pérdida térmica sin control (`60 °C`):** `-14.0 %` (`56 W` perdidos por módulo / `5.6 kW` en todo el arreglo).
* **Recuperación neta estimada:** Hasta **`+13.2 W` netos por módulo** descontando el consumo del ventilador (`12 W` máx.).
* **Impacto anual proyectado:** Recuperación de **`~2,500+ kWh/año`** y ahorro directo superior a **`$450 USD/año`** por cada bloque de `40 kWp`, además de extender la vida útil de los paneles al evitar estrés térmico sostenido.

---

## 6. Guía de Inicio Rápido

### Paso 1: Compilar y cargar los firmwares (`ESP32-C6`)
1. Abre **Arduino IDE 2.x** con el paquete `esp32` (`v3.x`) y la librería `ArduinoJson` (`v7.x`) instalados.
2. Selecciona la placa **`ESP32C6 Dev Module`**.
3. Carga `firmware/thermo_pv_panel_node/thermo_pv_panel_node.ino` en el nodo del panel solar (`PV-NODE-01`).
4. Carga `firmware/thermo_pv_gateway/thermo_pv_gateway.ino` en el módulo gateway inalámbrico.

### Paso 2: Abrir el Dashboard en Vivo
1. Abre `dashboard/index.html` en **Google Chrome** o **Microsoft Edge** (o publícalo directamente con **GitHub Pages**).
2. Haz clic en **Conectar Hardware** y selecciona el puerto del gateway a **`115200 baudios`**.
3. El panel mostrará en tiempo real la temperatura, irradiancia, velocidad PWM, balance energético neto y permitirá alternar entre modos **AUTO** y **MANUAL** de forma remota.
