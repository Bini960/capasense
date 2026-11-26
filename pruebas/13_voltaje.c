// Prueba del sensor de voltaje FZ0430 con el montaje final. CapaSense.
// Conexiones
//   Bornera azul del FZ0430 (entrada), VCC desde J+ y GND desde J−.
//   Salida del FZ0430, S a la columna de VP y − a tierra. Capacitor de 0.1 µF entre S y −.
//   VP (GPIO36) al pin S. El pin + de la salida queda libre.
//   J+ y J− reciben la fuente de pared de 5 V por el adaptador de jack a bornera.
// El FZ0430 divide el voltaje entre 5. Con 5 V en la fuente llegan 1.00 V al pin VP.
// Se lee con atenuación de 2.5 dB, que mide hasta 1.25 V, es decir 6.25 V en la fuente.
//
// Cada segundo promedia 64 lecturas y calcula el voltaje de la fuente.
//   LED verde                de 4.8 a 5.5 V   fuente correcta
//   LED amarillo             de 1.0 a 4.8 V   fuente baja
//   LED rojo fijo            menos de 1.0 V   fuente desconectada o apagada
//   LED rojo intermitente    más de 5.5 V     voltaje alto para el servo (máximo 6 V).
//                                             Desenchufar la fuente y revisar su etiqueta
//
// Qué observar
//   1. Con el USB conectado y la fuente desenchufada, LED rojo fijo y unos 0 V.
//   2. Al enchufar la fuente, LED verde y un valor cercano a 5 V.
//   3. Al desenchufarla, vuelve a rojo en 1 a 2 segundos.
// Si con la fuente enchufada el LED sigue en rojo fijo, desenchufarla de inmediato. Puede que los
// cables del adaptador estén invertidos (borne + en J−). Así el capacitor de 470 µF queda al revés
// y se daña. Revisar la polaridad antes de volver a enchufar.
// Sin multímetro, el error esperado es de unos ±0.15 V. Si con la fuente enchufada sale amarillo
// con un valor entre 4.6 y 4.8 V, la fuente puede estar bien y el error venir de la lectura. Con un
// multímetro se mide la fuente y la diferencia se escribe en CORRECCION_V (y en
// FUENTE_CORRECCION_V de main.c).
// Los valores se escriben en el monitor serie, con la etiqueta VOLTAJE.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"

static const char *TAG = "VOLTAJE";

#define VOLTAJE_GPIO    36
#define LED_VERDE       GPIO_NUM_16
#define LED_AMARILLO    GPIO_NUM_17
#define LED_ROJO        GPIO_NUM_4

#define FACTOR_DIVISOR  5.0f     // 30 kΩ y 7.5 kΩ
#define CORRECCION_V    0.0f     // diferencia contra el multímetro, en voltios
#define LIMITE_ALTO_V   5.5f
#define LIMITE_BAJO_V   4.8f     // límite de fuente baja
#define LIMITE_SIN_V    1.0f

void app_main(void)
{
    const gpio_num_t pines_led[3] = { LED_VERDE, LED_AMARILLO, LED_ROJO };
    for (int i = 0; i < 3; i++) {
        gpio_reset_pin(pines_led[i]);
        gpio_set_direction(pines_led[i], GPIO_MODE_OUTPUT);
        gpio_set_level(pines_led[i], 0);
    }

    adc_unit_t unidad;
    adc_channel_t canal;
    ESP_ERROR_CHECK(adc_oneshot_io_to_channel(VOLTAJE_GPIO, &unidad, &canal));

    adc_oneshot_unit_handle_t adc;
    adc_oneshot_unit_init_cfg_t cfg_unidad = {
        .unit_id = unidad,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&cfg_unidad, &adc));

    adc_oneshot_chan_cfg_t cfg_canal = {
        .atten = ADC_ATTEN_DB_2_5,
        .bitwidth = ADC_BITWIDTH_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, canal, &cfg_canal));

    // Calibración de fábrica del ADC (esquema de ajuste lineal, el que usa el ESP32).
    adc_cali_handle_t cali = NULL;
    adc_cali_line_fitting_config_t cfg_cali = {
        .unit_id = unidad,
        .atten = ADC_ATTEN_DB_2_5,
        .bitwidth = ADC_BITWIDTH_12,
#if CONFIG_IDF_TARGET_ESP32
        .default_vref = 1100,    // solo se usa si el chip no trae su referencia grabada
#endif
    };
    if (adc_cali_create_scheme_line_fitting(&cfg_cali, &cali) != ESP_OK) {
        cali = NULL;
        ESP_LOGW(TAG, "Sin calibracion de fabrica, se usa una conversion aproximada");
    }

    bool parpadeo = false;
    while (1) {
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
        float fuente_v = mv * FACTOR_DIVISOR / 1000.0f + CORRECCION_V;

        const char *estado;
        if (fuente_v < LIMITE_SIN_V) {
            estado = "sin fuente";
            gpio_set_level(LED_VERDE, 0);
            gpio_set_level(LED_AMARILLO, 0);
            gpio_set_level(LED_ROJO, 1);
        } else if (fuente_v < LIMITE_BAJO_V) {
            estado = "fuente baja";
            gpio_set_level(LED_VERDE, 0);
            gpio_set_level(LED_AMARILLO, 1);
            gpio_set_level(LED_ROJO, 0);
        } else if (fuente_v <= LIMITE_ALTO_V) {
            estado = "fuente correcta";
            gpio_set_level(LED_VERDE, 1);
            gpio_set_level(LED_AMARILLO, 0);
            gpio_set_level(LED_ROJO, 0);
        } else {
            estado = "VOLTAJE ALTO, desenchufar la fuente y revisar su etiqueta";
            parpadeo = !parpadeo;
            gpio_set_level(LED_VERDE, 0);
            gpio_set_level(LED_AMARILLO, 0);
            gpio_set_level(LED_ROJO, parpadeo);
        }

        ESP_LOGI(TAG, "crudo = %d, entrada = %d mV, fuente = %.2f V (%s)", crudo, mv, fuente_v, estado);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
