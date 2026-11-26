// Prueba de los tres LED del semáforo. CapaSense.
// Enciende cada LED durante 1 segundo, en orden: verde (D16), amarillo (D17) y rojo (D4).
// Uso: crear un proyecto con "idf.py create-project led_test" y reemplazar
// el contenido de main/led_test.c por este archivo.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"

#define LED_VERDE    GPIO_NUM_16
#define LED_AMARILLO GPIO_NUM_17
#define LED_ROJO     GPIO_NUM_4

void app_main(void)
{
    const gpio_num_t pines[3] = { LED_VERDE, LED_AMARILLO, LED_ROJO };

    for (int i = 0; i < 3; i++) {
        gpio_reset_pin(pines[i]);
        gpio_set_direction(pines[i], GPIO_MODE_OUTPUT);
        gpio_set_level(pines[i], 0);
    }

    while (1) {
        for (int i = 0; i < 3; i++) {
            gpio_set_level(pines[i], 1);
            vTaskDelay(pdMS_TO_TICKS(1000));
            gpio_set_level(pines[i], 0);
        }
    }
}
