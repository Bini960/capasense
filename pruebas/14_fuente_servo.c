// Prueba de la fuente externa, el servo y el sensor de voltaje juntos. CapaSense.
//   Servo (D19)         barrera de acceso, alimentada por la fuente externa (rieles J+ y J−)
//   FZ0430 (VP, GPIO36) voltaje de esa misma fuente
//   S2 (D13)            cada pulsación abre o cierra la barrera
//
// LED según el voltaje de la fuente (se mide cada segundo):
//   LED verde      4.8 V o más   fuente correcta
//   LED amarillo   de 1.0 a 4.8 V   fuente baja
//   LED rojo       menos de 1.0 V   fuente desconectada
// La lectura se omite durante 1 segundo después de cada movimiento del servo, porque al moverse
// consume corriente y el voltaje baja por un momento.
//
// Prueba sugerida
//   1. Con la fuente enchufada, presionar S2 varias veces. El servo pasa de abierto (90°) a
//      cerrado (0°) y el LED queda en verde.
//   2. Desenchufar la fuente. El LED pasa a rojo y el monitor avisa "sin fuente". El ESP32 sigue
//      funcionando porque se alimenta por USB. Esa es la razón de usar una fuente separada para el servo.
//   3. Volver a enchufar la fuente. El LED regresa a verde.
// Todo se escribe en el monitor serie, con la etiqueta FUENTE.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "FUENTE";

#define SERVO           GPIO_NUM_19
#define BTN_S2          GPIO_NUM_13
#define VOLTAJE_GPIO    36
#define LED_VERDE       GPIO_NUM_16
#define LED_AMARILLO    GPIO_NUM_17
#define LED_ROJO        GPIO_NUM_4

#define ANGULO_ABIERTO  90       // abierto 90°
#define ANGULO_CERRADO  0        // cerrado 0°
#define PULSO_MIN_US    500
#define PULSO_MAX_US    2400

#define FACTOR_DIVISOR  5.0f
#define CORRECCION_V    0.0f
#define LIMITE_BAJO_V   4.8f
#define LIMITE_SIN_V    1.0f

static adc_oneshot_unit_handle_t adc;
static adc_channel_t canal;
static adc_cali_handle_t cali = NULL;

static void servo_angulo(int grados)
{
    uint32_t pulso = PULSO_MIN_US + (uint32_t)grados * (PULSO_MAX_US - PULSO_MIN_US) / 180;
    uint32_t duty = pulso * (1 << 14) / 20000;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

static float leer_fuente(void)
{
    int suma = 0;
    for (int i = 0; i < 64; i++) {
        int lectura = 0;
        adc_oneshot_read(adc, canal, &lectura);
        suma += lectura;
    }
    int crudo = suma / 64;
    int mv = 0;
    if (cali != NULL) {
        adc_cali_raw_to_voltage(cali, crudo, &mv);
    } else {
        mv = crudo * 1250 / 4095;
    }
    return mv * FACTOR_DIVISOR / 1000.0f + CORRECCION_V;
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

    // Servo, 50 Hz con 14 bits.
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_14_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 50,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    ledc_channel_config_t ch = {
        .gpio_num = SERVO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ch));

    // FZ0430 en el ADC1 con atenuación de 2.5 dB y calibración de fábrica.
    adc_unit_t unidad;
    ESP_ERROR_CHECK(adc_oneshot_io_to_channel(VOLTAJE_GPIO, &unidad, &canal));
    adc_oneshot_unit_init_cfg_t cfg_unidad = { .unit_id = unidad, .ulp_mode = ADC_ULP_MODE_DISABLE };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&cfg_unidad, &adc));
    adc_oneshot_chan_cfg_t cfg_canal = { .atten = ADC_ATTEN_DB_2_5, .bitwidth = ADC_BITWIDTH_12 };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, canal, &cfg_canal));
    adc_cali_line_fitting_config_t cfg_cali = {
        .unit_id = unidad,
        .atten = ADC_ATTEN_DB_2_5,
        .bitwidth = ADC_BITWIDTH_12,
#if CONFIG_IDF_TARGET_ESP32
        .default_vref = 1100,
#endif
    };
    if (adc_cali_create_scheme_line_fitting(&cfg_cali, &cali) != ESP_OK) {
        cali = NULL;
    }

    int cerrada = 0;
    servo_angulo(ANGULO_ABIERTO);
    int64_t ultimo_movimiento = esp_timer_get_time();
    int64_t ultima_lectura = 0;
    int s2_anterior = 1;
    int estado_fuente = -1;   // 0 correcta, 1 baja, 2 sin fuente
    ESP_LOGI(TAG, "Inicio. Barrera abierta. Presionar S2 para cerrar o abrir.");

    while (1) {
        int64_t ahora = esp_timer_get_time();

        // S2 con confirmación de 30 ms para evitar rebotes.
        int s2 = gpio_get_level(BTN_S2);
        if (s2 == 0 && s2_anterior == 1) {
            vTaskDelay(pdMS_TO_TICKS(30));
            if (gpio_get_level(BTN_S2) == 0) {
                cerrada = !cerrada;
                servo_angulo(cerrada ? ANGULO_CERRADO : ANGULO_ABIERTO);
                ultimo_movimiento = esp_timer_get_time();
                ESP_LOGI(TAG, "Barrera %s (%d grados)", cerrada ? "cerrada" : "abierta",
                         cerrada ? ANGULO_CERRADO : ANGULO_ABIERTO);
            }
        }
        s2_anterior = s2;

        // Voltaje cada segundo, fuera del segundo que sigue a un movimiento.
        if (ahora - ultima_lectura >= 1000000 && ahora - ultimo_movimiento >= 1000000) {
            ultima_lectura = ahora;
            float v = leer_fuente();
            int estado = (v < LIMITE_SIN_V) ? 2 : (v < LIMITE_BAJO_V ? 1 : 0);
            gpio_set_level(LED_VERDE, estado == 0);
            gpio_set_level(LED_AMARILLO, estado == 1);
            gpio_set_level(LED_ROJO, estado == 2);
            if (estado != estado_fuente) {
                const char *texto[3] = { "correcta", "baja", "sin fuente" };
                ESP_LOGI(TAG, "Fuente %s", texto[estado]);
                estado_fuente = estado;
            }
            ESP_LOGI(TAG, "fuente = %.2f V", v);
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
