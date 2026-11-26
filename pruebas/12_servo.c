// Prueba del servomotor SG90 con el montaje final. CapaSense.
// Conexiones
//   Fuente de pared de 5 V con adaptador de jack a bornera. Borne + al riel J+ y borne − al riel J−.
//   Servo, rojo a J+, café a J− y naranja (señal) a D19.
//   Capacitor de 470 µF entre J+ y J−, pata larga en J+ y franja en J−.
// Orden de encendido. Primero el USB del ESP32 y después la fuente de pared.
// Orden de apagado. Primero la fuente de pared y después el USB.
//
// El programa usa los mismos ángulos que el firmware final y alterna cada 3 segundos.
//   LED verde   ANGULO_ABIERTO (90°), barrera abierta
//   LED rojo    ANGULO_CERRADO (0°), barrera cerrada
// Con S2 presionado el servo se detiene en la posición actual, para revisar el brazo con calma.
// Al soltar S2 sigue alternando.
//
// Qué observar
//   1. El servo llega a cada posición sin zumbar ni temblar.
//   2. Con el brazo montado en la maqueta, en rojo la barrera tapa la puerta y en verde la deja
//      libre. Si es al revés, en main.c se intercambian ANGULO_ABIERTO y ANGULO_CERRADO.
//   3. El brazo no choca con la caja ni con la hoja de la puerta en ninguna de las dos posiciones.
//   4. El ESP32 no se reinicia al moverse el servo (los LED no se apagan de golpe).
// Si zumba fijo, el brazo está forzado contra un tope o la fuente no entrega suficiente corriente.
// Los movimientos se escriben en el monitor serie, con la etiqueta SERVO.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_log.h"

static const char *TAG = "SERVO";

#define SERVO           GPIO_NUM_19
#define BTN_S2          GPIO_NUM_13
#define LED_VERDE       GPIO_NUM_16
#define LED_AMARILLO    GPIO_NUM_17
#define LED_ROJO        GPIO_NUM_4

#define ANGULO_ABIERTO  90       // igual que en main.c
#define ANGULO_CERRADO  0
#define PERIODO_US      20000    // 50 Hz
#define PULSO_MIN_US    500      // 0°
#define PULSO_MAX_US    2400     // 180°
#define CUENTAS         (1 << 14)
#define CAMBIO_MS       3000

static void leds(int verde, int amarillo, int rojo)
{
    gpio_set_level(LED_VERDE, verde);
    gpio_set_level(LED_AMARILLO, amarillo);
    gpio_set_level(LED_ROJO, rojo);
}

static void servo_angulo(int grados)
{
    uint32_t pulso = PULSO_MIN_US + (uint32_t)grados * (PULSO_MAX_US - PULSO_MIN_US) / 180;
    uint32_t duty = pulso * CUENTAS / PERIODO_US;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    ESP_LOGI(TAG, "%s, %d grados (pulso de %lu us)", grados == ANGULO_CERRADO ? "CERRADA" : "ABIERTA",
             grados, (unsigned long)pulso);
}

void app_main(void)
{
    const gpio_num_t pines_led[3] = { LED_VERDE, LED_AMARILLO, LED_ROJO };
    for (int i = 0; i < 3; i++) {
        gpio_reset_pin(pines_led[i]);
        gpio_set_direction(pines_led[i], GPIO_MODE_OUTPUT);
        gpio_set_level(pines_led[i], 0);
    }
    gpio_reset_pin(BTN_S2);
    gpio_set_direction(BTN_S2, GPIO_MODE_INPUT);
    gpio_set_pull_mode(BTN_S2, GPIO_PULLUP_ONLY);

    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_14_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 50,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    ledc_channel_config_t canal = {
        .gpio_num = SERVO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&canal));

    bool cerrada = false;
    servo_angulo(ANGULO_ABIERTO);
    leds(1, 0, 0);
    int transcurrido = 0;
    bool pausa_anterior = false;

    while (1) {
        bool pausa = (gpio_get_level(BTN_S2) == 0);
        if (pausa != pausa_anterior) {
            ESP_LOGI(TAG, "%s", pausa ? "Pausa con S2" : "Sigue alternando");
            pausa_anterior = pausa;
        }
        if (!pausa) {
            transcurrido += 50;
            if (transcurrido >= CAMBIO_MS) {
                transcurrido = 0;
                cerrada = !cerrada;
                servo_angulo(cerrada ? ANGULO_CERRADO : ANGULO_ABIERTO);
                leds(!cerrada, 0, cerrada);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
