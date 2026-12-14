# Hardware, Pinout y Calibración — Nodo Panel Solar (`PV-NODE-01`)

El nodo de borde está diseñado sobre la placa **MuseLab nanoESP32-C6 V1.0** (SoC **ESP32-C6**, núcleo RISC-V de 32 bits, ADC de 12 bits y radio IEEE 802.11ax / ESP-NOW a `2.4 GHz`).

---

## 1. Mapa de Pines Validado

| Pin ESP32-C6 | Periférico / Función | Componente Físico | Acondicionamiento Eléctrico |
| :--- | :--- | :--- | :--- |
| **`GPIO0`** | `ADC1_CH0` (Entrada Analógica) | Fotorresistencia **LDR** | Divisor de tensión: `3V3 → LDR → GPIO0 → R 10 kΩ → GND`. |
| **`GPIO1`** | `ADC1_CH1` (Entrada Analógica) | Potenciómetro lineal `10 kΩ` | Extremos a `3V3` y `GND`; cursor central a `GPIO1`. |
| **`GPIO2`** | Bus `1-Wire` Digital | Sensor Temperatura **DS18B20** | Alimentación a `3V3` (`VDD`), masa a `GND`, resistencia pull-up externa de **`4.7 kΩ`** entre `GPIO2` y `3V3`. |
| **`GPIO11`** | Entrada Digital (`INPUT_PULLUP`) | Pulsador Modo `AUTO / MANUAL` | Conectado entre `GPIO11` y `GND` (activo en bajo, antirrebote `50 ms`). |
| **`GPIO7`** | Salida `PWM` Hardware (`LEDC`) | Ventilador / LED Azul indicador | Frecuencia `5 kHz`, resolución `8 bits` (`0–255`). |
| **`GPIO3`** | Salida Digital | LED Verde | Indicador de modo **Automático** activo (`HIGH`). |
| **`GPIO18`** | Salida Digital | LED Amarillo | Indicador de modo **Manual** o **Pre-alerta térmica** (`>= 48.0 °C`). |
| **`GPIO20`** | Salida Digital | LED Rojo | Indicador de **Alerta crítica** (`>= 60.0 °C`) o **Falla de sensor** (`Fault:1`). |

---

## 2. Calibración Experimental del ADC (12 bits: `0 – 4095`)

Para compensar la no linealidad en los extremos del conversor analógico-digital del ESP32-C6 y eliminar el ruido residual en reposo, el firmware aplica límites calibrados empíricamente (`constrain` + mapeo lineal):

| Sensor / Control | Constante en Firmware | Valor Crudo ADC | Magnitud Física Mapeada | Propósito Técnico |
| :--- | :--- | :---: | :---: | :--- |
| **LDR (`GPIO0`)** | `RAW_LDR_MIN` | `145` | `0 W/m²` | Sombreado total / oscuridad nocturna. |
| **LDR (`GPIO0`)** | `RAW_LDR_MAX` | `3235` | `1000 W/m²` | Irradiancia solar estándar máxima (1 Sol STC). |
| **Potenciómetro (`GPIO1`)** | `RAW_POT_MIN` | `160` | `0 % PWM` | Banda muerta inferior para garantizar apagado total sin parpadeo. |
| **Potenciómetro (`GPIO1`)** | `RAW_POT_MAX` | `3200` | `100 % PWM` | Saturación limpia al tope superior del recorrido. |

Cada lectura analógica (`readAdcAveraged`) promedia **12 muestras consecutivas** en un lazo de control de `100 ms` (`10 Hz`).

---

## 3. Controlador Nativo 1-Wire por Registros (`soc/gpio_reg.h`)

En la arquitectura RISC-V del ESP32-C6 (Arduino Core `v3.x`), las funciones genéricas `pinMode()` introducen retardos de `20–30 µs` por bit que sacan el muestreo fuera de la ventana válida de `15 µs` del protocolo Dallas 1-Wire.

Para resolverlo de raíz, el firmware implementa un **driver open-drain directo sobre los registros de hardware**:
* `GPIO_OUT_W1TC_REG` y `GPIO_ENABLE_W1TS_REG` para llevar la línea a nivel bajo en sub-microsegundos.
* `GPIO_ENABLE_W1TC_REG` para liberar el bus hacia la resistencia pull-up de `4.7 kΩ`.
* `GPIO_IN_REG` para muestrear el bit a los `9 µs` exactos.
* Adquisición **no bloqueante** de `760 ms`, validación de integridad **CRC-8**, descarte automático del valor de reinicio `85.0 °C` (`0x0550`) y hasta **3 reintentos inmediatos** por lectura ante interferencias de radiofrecuencia ESP-NOW o conmutación PWM.

---

## 4. Modelo Termodinámico y Reglas de Control

Para un módulo fotovoltaico de referencia de **`400 Wp`** con coeficiente térmico **`-0.4 % / °C`** sobre `25.0 °C` (STC) y un sistema de ventilación de **`12.0 W`** nominales:

1. **Pérdida térmica instantánea:**
   $$P_{	ext{pérdida}} = 400 \cdot \left(rac{G}{1000}ight) \cdot 0.004 \cdot \max(0, T_{	ext{panel}} - 25.0)$$
2. **Rampa de enfriamiento automático (`Modo AUTO`):**
   * `T <= 30.0 °C`: Ventilador apagado (`0 % PWM`).
   * `30.0 °C < T < 60.0 °C`: Rampa lineal proporcional desde `1 %` hasta `100 % PWM`.
   * `T >= 48.0 °C`: Se enciende el **LED Amarillo** como pre-alerta térmica preventiva.
   * `T >= 60.0 °C`: Ventilador al `100 % PWM` y **LED Rojo** de alerta crítica activo.
3. **Bloqueo nocturno:** Si la irradiancia medida es inferior a **`50 W/m²`**, el sistema mantiene el ventilador en `0 % PWM` para evitar consumo parásito nocturno (excepto en condición de emergencia `T >= 60.0 °C`).
