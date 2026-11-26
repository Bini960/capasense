// Comprobación de la salida de la barrera infrarroja QT30CM. CapaSense.
// Responde una sola pregunta: con el haz libre, ¿la salida queda abierta o entrega voltaje propio?
//
// D33 se configura SIN la resistencia interna a 3.3 V y CON la resistencia interna a tierra.
//   - Si la salida del receptor solo conecta a tierra (colector abierto NPN), con el haz libre
//     queda abierta y la resistencia a tierra hace que D33 lea 0.  LED verde.  Es seguro.
//   - Si el receptor trae su propia resistencia hacia 5 V, con el haz libre D33 lee 1.  LED rojo.
//     En ese caso hay que desconectar D33 de la salida del receptor, porque el pin estaría
//     recibiendo más de 3.3 V.
// Solo importa lo que se ve con el haz LIBRE (emisor y receptor de frente, sin nada en medio).
// Con el haz tapado ambos casos leen 0, eso no dice nada.
// El resultado también se escribe en el monitor serie, con la etiqueta BARRERA.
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
    gpio_set_pull_mode(BARRERA, GPIO_PULLDOWN_ONLY);

    int anterior = -1;
    while (1) {
        int nivel = gpio_get_level(BARRERA);
        if (nivel != anterior) {
            gpio_set_level(LED_VERDE, nivel == 0);
            gpio_set_level(LED_ROJO, nivel == 1);
            ESP_LOGI(TAG, "D33 = %d (%s)", nivel,
                     nivel ? "entrega voltaje propio si el haz esta libre"
                           : "salida abierta o a tierra");
            anterior = nivel;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
