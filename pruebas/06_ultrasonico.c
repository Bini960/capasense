// Prueba del sensor ultrasónico HC-SR04. CapaSense.
// Trig en D26. Echo en D27, a través del divisor de resistencias (el ESP32 solo soporta 3.3 V).
// Cada 100 ms envía un pulso de 10 µs por Trig, mide cuánto tarda en regresar el eco y
// calcula la distancia (1 cm equivale a unos 58 µs de eco).
//   LED verde   no hay objeto a menos de 30 cm
//   LED rojo    hay un objeto a menos de 30 cm
// La distancia se escribe en el monitor serie, con la etiqueta ULTRA. El valor -1 significa
// que no volvió eco (nada enfrente o un objeto fuera de alcance).
// Para probar, poner la mano o un cartón frente al sensor y alejarlo y acercarlo. Anotar si la
// distancia medida coincide con una regla.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "esp_log.h"

static const char *TAG = "ULTRA";

#define TRIG        GPIO_NUM_26
#define ECHO        GPIO_NUM_27
#define LED_VERDE   GPIO_NUM_16
#define LED_ROJO    GPIO_NUM_4
#define LIMITE_CM   30
#define TIEMPO_MAX_US 30000

// Devuelve la distancia en cm, o -1 si no volvió el eco.
static int distancia_cm(void)
{
    gpio_set_level(TRIG, 0);
    esp_rom_delay_us(2);
    gpio_set_level(TRIG, 1);
    esp_rom_delay_us(10);
    gpio_set_level(TRIG, 0);

    int64_t espera = esp_timer_get_time();
    while (gpio_get_level(ECHO) == 0) {
        if (esp_timer_get_time() - espera > TIEMPO_MAX_US) return -1;
    }
    int64_t inicio = esp_timer_get_time();
    while (gpio_get_level(ECHO) == 1) {
        if (esp_timer_get_time() - inicio > TIEMPO_MAX_US) return -1;
    }
    int64_t duracion = esp_timer_get_time() - inicio;
    return (int)(duracion / 58);
}

void app_main(void)
{
    gpio_reset_pin(LED_VERDE);
    gpio_set_direction(LED_VERDE, GPIO_MODE_OUTPUT);
    gpio_reset_pin(LED_ROJO);
    gpio_set_direction(LED_ROJO, GPIO_MODE_OUTPUT);

    gpio_reset_pin(TRIG);
    gpio_set_direction(TRIG, GPIO_MODE_OUTPUT);
    gpio_set_level(TRIG, 0);

    gpio_reset_pin(ECHO);
    gpio_set_direction(ECHO, GPIO_MODE_INPUT);

    while (1) {
        int cm = distancia_cm();
        int cerca = (cm > 0 && cm <= LIMITE_CM);

        gpio_set_level(LED_ROJO, cerca);
        gpio_set_level(LED_VERDE, !cerca);
        ESP_LOGI(TAG, "distancia = %d cm", cm);

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
