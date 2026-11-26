// Prueba del módulo LDR de tres pines (DO, VCC, GND). CapaSense.
// Este módulo no tiene salida analógica. DO es la salida de un comparador y solo
// entrega dos estados, nivel alto o nivel bajo. El potenciómetro del módulo fija
// el nivel de luz en el que DO cambia. DO va a D34 (GPIO34, solo entrada).
//
//   LED verde   DO en nivel bajo
//   LED rojo    DO en nivel alto
//
// Cada módulo cambia en un sentido distinto. Hay que tapar el sensor con la mano
// y ver qué LED enciende. Luego se gira el potenciómetro hasta que el cambio ocurra
// con la luz del lugar donde va a estar la maqueta.
// El cambio también se escribe en el monitor serie, con la etiqueta LDR.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"

static const char *TAG = "LDR";

#define LDR_DO     GPIO_NUM_34
#define LED_VERDE  GPIO_NUM_16
#define LED_ROJO   GPIO_NUM_4

void app_main(void)
{
    const gpio_num_t pines_led[2] = { LED_VERDE, LED_ROJO };
    for (int i = 0; i < 2; i++) {
        gpio_reset_pin(pines_led[i]);
        gpio_set_direction(pines_led[i], GPIO_MODE_OUTPUT);
        gpio_set_level(pines_led[i], 0);
    }

    // GPIO34 no tiene resistencia interna. El módulo ya trae la suya.
    gpio_reset_pin(LDR_DO);
    gpio_set_direction(LDR_DO, GPIO_MODE_INPUT);

    int anterior = -1;

    while (1) {
        // Se confirma el nivel con 5 lecturas seguidas para evitar cambios falsos.
        int nivel = gpio_get_level(LDR_DO);
        int estable = 1;
        for (int i = 0; i < 4; i++) {
            vTaskDelay(pdMS_TO_TICKS(5));
            if (gpio_get_level(LDR_DO) != nivel) {
                estable = 0;
            }
        }

        if (estable && nivel != anterior) {
            gpio_set_level(LED_VERDE, nivel == 0);
            gpio_set_level(LED_ROJO, nivel == 1);
            ESP_LOGI(TAG, "DO = %d", nivel);
            anterior = nivel;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
