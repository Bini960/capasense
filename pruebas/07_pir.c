// Prueba del sensor de movimiento PIR HC-SR501. CapaSense.
// OUT del PIR va a D32.
//   LED rojo    el PIR detecta movimiento (OUT en nivel alto)
//   LED verde   sin movimiento (OUT en nivel bajo)
// El PIR necesita cerca de un minuto después de energizarse para estabilizarse. En ese
// tiempo puede dar activaciones falsas, por eso el programa espera 60 segundos antes de
// leer. Los avisos se escriben en el monitor serie, con la etiqueta PIR.
// Con el potenciómetro de tiempo al mínimo, la salida se mantiene en alto unos 3 segundos
// después del último movimiento. Para probar, quedarse quieto frente al sensor y luego
// mover la mano.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"

static const char *TAG = "PIR";

#define PIR         GPIO_NUM_32
#define LED_VERDE   GPIO_NUM_16
#define LED_ROJO    GPIO_NUM_4

void app_main(void)
{
    gpio_reset_pin(LED_VERDE);
    gpio_set_direction(LED_VERDE, GPIO_MODE_OUTPUT);
    gpio_reset_pin(LED_ROJO);
    gpio_set_direction(LED_ROJO, GPIO_MODE_OUTPUT);
    gpio_set_level(LED_VERDE, 0);
    gpio_set_level(LED_ROJO, 0);

    gpio_reset_pin(PIR);
    gpio_set_direction(PIR, GPIO_MODE_INPUT);

    ESP_LOGI(TAG, "Esperando 60 s a que el PIR se estabilice. No moverse frente al sensor.");
    vTaskDelay(pdMS_TO_TICKS(60000));
    ESP_LOGI(TAG, "Listo. Se puede probar.");

    int anterior = -1;
    while (1) {
        int nivel = gpio_get_level(PIR);
        if (nivel != anterior) {
            gpio_set_level(LED_ROJO, nivel);
            gpio_set_level(LED_VERDE, !nivel);
            ESP_LOGI(TAG, "%s", nivel ? "Movimiento detectado" : "Sin movimiento");
            anterior = nivel;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
