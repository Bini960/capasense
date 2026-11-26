// Prueba del sensor de temperatura y humedad DHT22 (módulo de tres pines). CapaSense.
// Conexión directa, sin pasar por la protoboard.
//   DAT  a D14 del ESP32 (cable hembra-hembra)
//   VCC  al riel + de la protoboard de 3.3 V. Nunca a 5 V, porque DAT llegaría a 5 V a D14
//   GND  al riel − de la protoboard de 3.3 V
// Se conecta por los nombres impresos en el módulo, no por la posición de los pines.
// El módulo de tres pines ya trae la resistencia de 10 kΩ de la línea de datos.
//
// Cada 3 segundos lee el sensor (el DHT22 no admite lecturas a menos de 2 s).
//   LED verde      lectura correcta y dentro de los rangos (18 a 24 °C y 40 a 60 %)
//   LED amarillo   lectura correcta, pero la temperatura o la humedad están fuera del rango
//   LED rojo       el sensor no responde o los datos llegaron con error
// El amarillo no es una falla del sensor, solo indica que la sala está fuera del rango.
//
// Qué observar
//   1. Unos 3 s después de arrancar, el LED debe quedar en verde o amarillo, nunca en rojo.
//   2. Exhalar sobre el sensor durante 3 a 5 s, a unos 5 cm. La humedad sube varios puntos en
//      menos de 10 s y luego baja poco a poco.
//   3. Sostener el sensor entre los dedos unos 20 s. La temperatura sube entre 1 y 3 °C.
// Los valores se escriben en el monitor serie, con la etiqueta DHT22. Sin monitor, los pasos 2
// y 3 se ven solo si el LED cambia de verde a amarillo (por ejemplo, la humedad pasa de 60 %).
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "esp_log.h"

static const char *TAG = "DHT22";

#define PIN_DHT         GPIO_NUM_14
#define LED_VERDE       GPIO_NUM_16
#define LED_AMARILLO    GPIO_NUM_17
#define LED_ROJO        GPIO_NUM_4

#define TEMP_MIN_C      18.0f
#define TEMP_MAX_C      24.0f
#define HUM_MIN_PCT     40.0f
#define HUM_MAX_PCT     60.0f
#define INTERVALO_MS    3000

typedef enum {
    DHT_OK = 0,
    DHT_SIN_RESPUESTA,      // el sensor no contestó a la señal de inicio
    DHT_DATOS_INCOMPLETOS,  // contestó, pero se cortó antes de los 40 bits
    DHT_SUMA_INCORRECTA     // llegaron los 40 bits, pero la suma de control no coincide
} dht_resultado_t;

static portMUX_TYPE dht_mux = portMUX_INITIALIZER_UNLOCKED;

static void leds(int verde, int amarillo, int rojo)
{
    gpio_set_level(LED_VERDE, verde);
    gpio_set_level(LED_AMARILLO, amarillo);
    gpio_set_level(LED_ROJO, rojo);
}

// Espera a que la línea llegue al nivel indicado. Devuelve los µs que tardó o -1.
static int dht_esperar(int nivel, int maximo_us)
{
    int64_t inicio = esp_timer_get_time();
    while (gpio_get_level(PIN_DHT) != nivel) {
        if (esp_timer_get_time() - inicio > maximo_us) {
            return -1;
        }
    }
    return (int)(esp_timer_get_time() - inicio);
}

// Misma lectura que usa el firmware final (main.c).
static dht_resultado_t dht22_leer(float *temperatura, float *humedad, uint8_t d[5])
{
    dht_resultado_t res = DHT_OK;
    for (int i = 0; i < 5; i++) {
        d[i] = 0;
    }

    // Señal de inicio. Línea en bajo 1.5 ms y luego se libera.
    gpio_set_level(PIN_DHT, 0);
    esp_rom_delay_us(1500);

    // La respuesta y los 40 bits duran unos 5 ms. Se leen sin interrupciones.
    portENTER_CRITICAL(&dht_mux);
    gpio_set_level(PIN_DHT, 1);
    if (dht_esperar(0, 100) < 0 || dht_esperar(1, 100) < 0 || dht_esperar(0, 100) < 0) {
        res = DHT_SIN_RESPUESTA;
    }
    for (int i = 0; res == DHT_OK && i < 40; i++) {
        if (dht_esperar(1, 80) < 0) {               // fin de los 50 µs en bajo
            res = DHT_DATOS_INCOMPLETOS;
            break;
        }
        int alto = dht_esperar(0, 100);             // 26 a 28 µs es un 0, 70 µs es un 1
        if (alto < 0) {
            res = DHT_DATOS_INCOMPLETOS;
            break;
        }
        d[i / 8] = (uint8_t)((d[i / 8] << 1) | (alto > 45 ? 1 : 0));
    }
    portEXIT_CRITICAL(&dht_mux);

    if (res != DHT_OK) {
        return res;
    }
    if (d[4] != (uint8_t)(d[0] + d[1] + d[2] + d[3])) {
        return DHT_SUMA_INCORRECTA;
    }
    *humedad = ((d[0] << 8) | d[1]) / 10.0f;
    float t = (((d[2] & 0x7F) << 8) | d[3]) / 10.0f;
    *temperatura = (d[2] & 0x80) ? -t : t;
    return DHT_OK;
}

void app_main(void)
{
    const gpio_num_t pines_led[3] = { LED_VERDE, LED_AMARILLO, LED_ROJO };
    for (int i = 0; i < 3; i++) {
        gpio_reset_pin(pines_led[i]);
        gpio_set_direction(pines_led[i], GPIO_MODE_OUTPUT);
        gpio_set_level(pines_led[i], 0);
    }

    // Línea de un hilo en drenador abierto. En reposo queda en alto por la resistencia del módulo.
    gpio_reset_pin(PIN_DHT);
    gpio_set_direction(PIN_DHT, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_pull_mode(PIN_DHT, GPIO_PULLUP_ONLY);
    gpio_set_level(PIN_DHT, 1);

    ESP_LOGI(TAG, "Esperando 2 s a que el sensor se estabilice");
    vTaskDelay(pdMS_TO_TICKS(2000));

    const char *texto_error[4] = {
        "",
        "sin respuesta. Revisar VCC a 3.3 V, GND, DAT en D14 y los nombres de los pines",
        "datos incompletos. Revisar que el cable de DAT esté firme",
        "suma de control incorrecta. Revisar que el cable de DAT esté firme y no sea muy largo",
    };
    int correctas = 0;
    int fallidas = 0;

    while (1) {
        float t = 0.0f;
        float h = 0.0f;
        uint8_t d[5];
        dht_resultado_t res = dht22_leer(&t, &h, d);

        if (res == DHT_OK) {
            correctas++;
            bool temp_ok = (t >= TEMP_MIN_C && t <= TEMP_MAX_C);
            bool hum_ok = (h >= HUM_MIN_PCT && h <= HUM_MAX_PCT);
            leds(temp_ok && hum_ok, !(temp_ok && hum_ok), 0);
            ESP_LOGI(TAG, "temperatura = %.1f C%s, humedad = %.1f %%%s  (correctas %d, fallidas %d)",
                     t, temp_ok ? "" : " (fuera de 18 a 24)",
                     h, hum_ok ? "" : " (fuera de 40 a 60)", correctas, fallidas);
        } else {
            fallidas++;
            leds(0, 0, 1);
            ESP_LOGW(TAG, "Lectura fallida, %s  (bytes %02X %02X %02X %02X %02X, correctas %d, fallidas %d)",
                     texto_error[res], d[0], d[1], d[2], d[3], d[4], correctas, fallidas);
        }
        vTaskDelay(pdMS_TO_TICKS(INTERVALO_MS));
    }
}
