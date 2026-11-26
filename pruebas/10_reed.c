// Prueba del interruptor magnético (reed). CapaSense.
// Un extremo del reed va a D25 y el otro a tierra. Se lee con la resistencia interna a 3.3 V.
// Con el imán cerca el contacto se cierra y D25 se lee en nivel bajo.
//   LED verde   imán cerca (contacto cerrado)
//   LED rojo    imán lejos (contacto abierto)
// El cambio se escribe en el monitor serie, con la etiqueta REED. Acercar y alejar el imán
// del vidrio y anotar a qué distancia cambia.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"

static const char *TAG = "REED";

#define REED        GPIO_NUM_25
#define LED_VERDE   GPIO_NUM_16
#define LED_ROJO    GPIO_NUM_4

void app_main(void)
{
    gpio_reset_pin(LED_VERDE);
    gpio_set_direction(LED_VERDE, GPIO_MODE_OUTPUT);
    gpio_reset_pin(LED_ROJO);
    gpio_set_direction(LED_ROJO, GPIO_MODE_OUTPUT);

    gpio_reset_pin(REED);
    gpio_set_direction(REED, GPIO_MODE_INPUT);
    gpio_set_pull_mode(REED, GPIO_PULLUP_ONLY);

    int anterior = -1;
    while (1) {
        int nivel = gpio_get_level(REED);
        if (nivel != anterior) {
            gpio_set_level(LED_VERDE, nivel == 0);
            gpio_set_level(LED_ROJO, nivel == 1);
            ESP_LOGI(TAG, "%s", nivel == 0 ? "Iman cerca (cerrado)" : "Iman lejos (abierto)");
            anterior = nivel;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
