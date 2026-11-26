// Prueba de S2, S3, LED y buzzer. CapaSense.
// S2 (D13) y S3 (D23) conectan el pin a tierra al presionarse, por eso se leen
// con la resistencia interna a 3.3 V y el botón presionado se lee como nivel bajo.
//
//   Sin presionar    todo apagado y el buzzer en silencio
//   S2               LED rojo y tono de 1 kHz
//   S3               LED verde y tono de 2 kHz
//   S2 y S3 juntos   LED amarillo y tono de 3 kHz
//
// El buzzer es de tipo pasivo, solo suena con una señal de tono. En reposo el pin
// D18 se deja en nivel alto, que es el nivel en que el módulo (disparo por nivel bajo) no conduce.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_log.h"

static const char *TAG = "BOTONES";

#define LED_VERDE    GPIO_NUM_16
#define LED_AMARILLO GPIO_NUM_17
#define LED_ROJO     GPIO_NUM_4
#define BUZZER       GPIO_NUM_18
#define BTN_S2       GPIO_NUM_13
#define BTN_S3       GPIO_NUM_23

static void leds(int verde, int amarillo, int rojo)
{
    gpio_set_level(LED_VERDE, verde);
    gpio_set_level(LED_AMARILLO, amarillo);
    gpio_set_level(LED_ROJO, rojo);
}

// Envía una señal cuadrada de la frecuencia indicada al pin del buzzer.
static void buzzer_tono(uint32_t frecuencia)
{
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = frecuencia,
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

    const gpio_num_t pines_btn[2] = { BTN_S2, BTN_S3 };
    for (int i = 0; i < 2; i++) {
        gpio_reset_pin(pines_btn[i]);
        gpio_set_direction(pines_btn[i], GPIO_MODE_INPUT);
        gpio_set_pull_mode(pines_btn[i], GPIO_PULLUP_ONLY);
    }

    // Buzzer en silencio, pin en nivel alto.
    gpio_reset_pin(BUZZER);
    gpio_set_direction(BUZZER, GPIO_MODE_OUTPUT);
    gpio_set_level(BUZZER, 1);

    int estado_anterior = 0;

    while (1) {
        int s2 = (gpio_get_level(BTN_S2) == 0);
        int s3 = (gpio_get_level(BTN_S3) == 0);
        int estado = s2 + 2 * s3;   // 0 nada, 1 solo S2, 2 solo S3, 3 ambos

        if (estado != estado_anterior) {
            if (estado_anterior != 0) {
                ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 1);   // silencio, pin en alto
            }
            switch (estado) {
            case 0:
                leds(0, 0, 0);
                ESP_LOGI(TAG, "Sin presionar");
                break;
            case 1:
                leds(0, 0, 1);
                buzzer_tono(1000);
                ESP_LOGI(TAG, "S2 presionado");
                break;
            case 2:
                leds(1, 0, 0);
                buzzer_tono(2000);
                ESP_LOGI(TAG, "S3 presionado");
                break;
            default:
                leds(0, 1, 0);
                buzzer_tono(3000);
                ESP_LOGI(TAG, "S2 y S3 presionados");
                break;
            }
            estado_anterior = estado;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
