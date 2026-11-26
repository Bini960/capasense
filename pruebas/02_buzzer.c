// Prueba del buzzer. CapaSense.
// Requiere D18 conectado a la entrada de señal del buzzer.
// Cada vuelta dura unos 8 segundos y tiene cuatro momentos. El LED indica cuál es:
//   LED verde    D18 en nivel bajo continuo (un buzzer activo de nivel bajo suena aquí)
//   LED amarillo D18 en nivel alto continuo (debe estar en silencio)
//   LED rojo     D18 con un tono de 2 kHz (suena un buzzer activo o uno pasivo)
//   Ninguno      pausa en silencio
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"

#define LED_VERDE    GPIO_NUM_16
#define LED_AMARILLO GPIO_NUM_17
#define LED_ROJO     GPIO_NUM_4
#define BUZZER       GPIO_NUM_18

static void leds(int verde, int amarillo, int rojo)
{
    gpio_set_level(LED_VERDE, verde);
    gpio_set_level(LED_AMARILLO, amarillo);
    gpio_set_level(LED_ROJO, rojo);
}

// Deja el pin del buzzer como salida normal con un nivel fijo.
static void buzzer_nivel(int nivel)
{
    gpio_reset_pin(BUZZER);
    gpio_set_direction(BUZZER, GPIO_MODE_OUTPUT);
    gpio_set_level(BUZZER, nivel);
}

// Envía una señal de 2 kHz al pin del buzzer.
static void buzzer_tono(void)
{
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 2000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&timer);

    ledc_channel_config_t canal = {
        .gpio_num = BUZZER,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0,
        .duty = 512,
        .hpoint = 0,
    };
    ledc_channel_config(&canal);
}

void app_main(void)
{
    const gpio_num_t pines_led[3] = { LED_VERDE, LED_AMARILLO, LED_ROJO };
    for (int i = 0; i < 3; i++) {
        gpio_reset_pin(pines_led[i]);
        gpio_set_direction(pines_led[i], GPIO_MODE_OUTPUT);
        gpio_set_level(pines_led[i], 0);
    }

    while (1) {
        leds(1, 0, 0);
        buzzer_nivel(0);
        vTaskDelay(pdMS_TO_TICKS(1500));

        leds(0, 1, 0);
        buzzer_nivel(1);
        vTaskDelay(pdMS_TO_TICKS(1500));

        leds(0, 0, 1);
        buzzer_tono();
        vTaskDelay(pdMS_TO_TICKS(1500));
        ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 1);

        leds(0, 0, 0);
        buzzer_nivel(1);
        vTaskDelay(pdMS_TO_TICKS(2500));
    }
}
