// Prueba de la barrera infrarroja QT30CM. CapaSense.
// Solo se carga después de comprobar la salida con 08_barrera_nivel.c y de conectar D33.
// La salida del receptor (cable amarillo) es de colector abierto. Se lee en D33 con la
// resistencia interna a 3.3 V, así que sin activar se lee nivel alto y activada nivel bajo.
//   LED rojo    D33 en nivel bajo (salida activada)
//   LED verde   D33 en nivel alto (salida sin activar)
// El programa no supone en qué estado del haz se activa. Hay que anotar qué pasa en cada caso:
//   1. Haz libre (emisor y receptor de frente).
//   2. Haz tapado con la mano o un cartón.
// Esa anotación define la constante BARRERA_TAPADA_NIVEL del programa final.
// El cambio de nivel se escribe en el monitor serie, con la etiqueta BARRERA.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"

static const char *TAG = "BARRERA";

#define BARRERA     GPIO_NUM_33
#define LED_VERDE   GPIO_NUM_16
#define LED_ROJO    GPIO_NUM_4

void app_main(void)
{
    gpio_reset_pin(LED_VERDE);
    gpio_set_direction(LED_VERDE, GPIO_MODE_OUTPUT);
    gpio_reset_pin(LED_ROJO);
    gpio_set_direction(LED_ROJO, GPIO_MODE_OUTPUT);

    gpio_reset_pin(BARRERA);
    gpio_set_direction(BARRERA, GPIO_MODE_INPUT);
    gpio_set_pull_mode(BARRERA, GPIO_PULLUP_ONLY);

    int anterior = -1;
    while (1) {
        int nivel = gpio_get_level(BARRERA);
        if (nivel != anterior) {
            gpio_set_level(LED_ROJO, nivel == 0);
            gpio_set_level(LED_VERDE, nivel == 1);
            ESP_LOGI(TAG, "D33 = %d", nivel);
            anterior = nivel;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
