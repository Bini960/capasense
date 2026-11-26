// Prueba del módulo de sonido (AO en D35). CapaSense.
// La señal AO del micrófono es una onda. Lo que importa es cuánto varía en una ventana
// de 50 ms (valor pico a pico: el máximo menos el mínimo).
// Al iniciar, el programa mide 1 segundo en silencio y guarda el promedio como línea base.
// Durante ese segundo no hay que hacer ruido.
// Después compara cada ventana de 50 ms con la línea base:
//   LED verde      cerca de la línea base (silencio)
//   LED amarillo   sobre la línea base (conversación o ruido moderado)
//   LED rojo       muy sobre la línea base (aplauso o ruido fuerte)
// Los límites de este programa son solo para la prueba. Los definitivos se fijan al calibrar.
// El valor pico a pico y la línea base se escriben en el monitor serie, con la etiqueta SONIDO.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "SONIDO";

#define SONIDO_GPIO     35
#define LED_VERDE       GPIO_NUM_16
#define LED_AMARILLO    GPIO_NUM_17
#define LED_ROJO        GPIO_NUM_4

#define VENTANA_US      50000    // 50 ms
#define LIMITE_AMARILLO 60       // sobre la línea base
#define LIMITE_ROJO     300

static adc_oneshot_unit_handle_t adc;
static adc_channel_t canal;

// Devuelve el valor pico a pico de una ventana de 50 ms.
static int pico_a_pico(void)
{
    int minimo = 4095;
    int maximo = 0;
    int64_t inicio = esp_timer_get_time();

    while (esp_timer_get_time() - inicio < VENTANA_US) {
        int lectura = 0;
        adc_oneshot_read(adc, canal, &lectura);
        if (lectura < minimo) minimo = lectura;
        if (lectura > maximo) maximo = lectura;
    }
    return maximo - minimo;
}

void app_main(void)
{
    const gpio_num_t pines_led[3] = { LED_VERDE, LED_AMARILLO, LED_ROJO };
    for (int i = 0; i < 3; i++) {
        gpio_reset_pin(pines_led[i]);
        gpio_set_direction(pines_led[i], GPIO_MODE_OUTPUT);
        gpio_set_level(pines_led[i], 0);
    }

    // GPIO35 pertenece al ADC1. Se busca su canal.
    adc_unit_t unidad;
    ESP_ERROR_CHECK(adc_oneshot_io_to_channel(SONIDO_GPIO, &unidad, &canal));

    adc_oneshot_unit_init_cfg_t cfg_unidad = {
        .unit_id = unidad,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&cfg_unidad, &adc));

    adc_oneshot_chan_cfg_t cfg_canal = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, canal, &cfg_canal));

    // Línea base. 20 ventanas de 50 ms, es decir 1 segundo en silencio.
    // Los tres LED encendidos indican que se está midiendo la línea base.
    for (int i = 0; i < 3; i++) {
        gpio_set_level(pines_led[i], 1);
    }
    int suma = 0;
    for (int i = 0; i < 20; i++) {
        suma += pico_a_pico();
    }
    int base = suma / 20;
    ESP_LOGI(TAG, "linea base = %d", base);

    while (1) {
        int valor = pico_a_pico();
        int exceso = valor - base;

        gpio_set_level(LED_VERDE, exceso < LIMITE_AMARILLO);
        gpio_set_level(LED_AMARILLO, exceso >= LIMITE_AMARILLO && exceso < LIMITE_ROJO);
        gpio_set_level(LED_ROJO, exceso >= LIMITE_ROJO);

        ESP_LOGI(TAG, "pico a pico = %d  (base %d)", valor, base);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
