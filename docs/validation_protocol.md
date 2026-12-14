# Protocolo de Validación en Banco y Seguridad Fail-Closed

Este documento define las pruebas de verificación funcional para validar el comportamiento del nodo de borde, el enlace inalámbrico ESP-NOW y la consola web antes de su despliegue en campo.

---

## 1. Matriz de Pruebas en Banco

| ID Prueba | Escenario Evaluado | Estímulo Aplicado | Resultado Esperado en Hardware y Dashboard |
| :--- | :--- | :--- | :--- |
| **`VAL-01`** | Arranque y detección de sensor | Energizar `PV-NODE-01` a temperatura ambiente (`~24–28 °C`). | Monitor Serie imprime `DS18B20 inicial (GPIO2): OK` y `Fault:0`. Solo **LED Verde (`GPIO3`)** encendido; ventilador en `0 % PWM`. |
| **`VAL-02`** | Calibración de irradiancia (`LDR`) | Cubrir totalmente la LDR (`GPIO0`) y luego iluminar directamente. | Irradiancia transita suavemente entre `0 W/m²` (tapada) y `1000 W/m²` (máxima luz) sin valores negativos ni desbordamientos. |
| **`VAL-03`** | Rampa térmica lineal (`AUTO`) | Aplicar calor controlado al DS18B20 desde `30 °C` hasta `62 °C`. | PWM sube linealmente de `1 %` (`30 °C`) a `100 %` (`60 °C`). **LED Amarillo** enciende a `48 °C`; **LED Rojo** enciende a `60 °C`. |
| **`VAL-04`** | Override físico y remoto (`MANUAL`) | Pulsar botón físico (`GPIO11`) o seleccionar `MANUAL` en el dashboard. | **LED Amarillo** fijo, **LED Verde** apagado. El potenciómetro (`GPIO1`) o el deslizador web regulan el PWM entre `0 %` y `100 %`. |
| **`VAL-05`** | Seguridad **Fail-Closed** por falla de sensor | Desconectar el cable de datos `GPIO2` del DS18B20 en operación. | Tras `4` ciclos de validación, `Fault:1`, se enciende **LED Rojo**, temperatura marca `FALLA SENSOR` (`null` en JSON) y PWM automático pasa a `0 %`. |
| **`VAL-06`** | Seguridad **Fail-Closed** por pérdida de enlace | Apagar o alejar el nodo panel del gateway inalámbrico. | A los `2500 ms`, el gateway emite `ESPNOW_LINK_TIMEOUT` (`status: "disconnected"`), cambia su LED RGB a rojo y el dashboard alerta la pérdida de enlace. |

---

## 2. Guía Rápida de Diagnóstico

* **El gateway muestra tramas `{"type":"hello"}` pero no recibe `inputs`:**
  * Verificar que ambos firmwares (`thermo_pv_panel_node.ino` y `thermo_pv_gateway.ino`) estén compilados en la versión `v4.1` sobre el canal `ESPNOW_CHANNEL = 1`.
  * Confirmar que `esp_wifi_set_ps(WIFI_PS_NONE)` esté activo en el gateway para evitar que el radio suspenda la recepción de paquetes broadcast.
* **El navegador no permite abrir el puerto en Web Serial:**
  * Cerrar el **Monitor Serie** de Arduino IDE antes de pulsar **Conectar Hardware** en Chrome o Microsoft Edge (el sistema operativo bloquea el acceso exclusivo a un único proceso).
* **El DS18B20 reporta `NO DETECTADO`:**
  * Confirmar que la alimentación del sensor provenga de **`3V3`** (no `5V`) y que exista una resistencia pull-up física de **`4.7 kΩ`** entre `GPIO2` y `3V3`.
