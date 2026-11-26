// Prueba de integración. Conteo, puerta y PIR. CapaSense.
// Junta los cuatro sensores en un solo programa y muestra el conteo con el semáforo.
//
//   HC-SR04 (D26 Trig, D27 Echo)   entrada. Un objeto que se acerca a menos de 30 cm suma 1.
//   Barrera IR (D33)               salida. Al tapar el haz resta 1 (nunca baja de 0).
//   Reed (D25)                     puerta. Solo informa el cambio en el monitor serie.
//   PIR (D32)                      actividad. Solo informa el cambio en el monitor serie.
//
// Semáforo con la misma regla del sistema, aplicada a la capacidad de prueba:
//   LED verde      menos del 80 % de la capacidad
//   LED amarillo   del 80 % hasta antes de llegar a la capacidad
//   LED rojo       capacidad completa o más
// La capacidad de esta prueba es 5 para no tener que contar 20 veces. Con 5, el amarillo
// aparece en 4 y el rojo en 5. Para el sistema real se cambia CAPACIDAD a 20.
//
// Antes de usarlo, ajustar BARRERA_TAPADA_NIVEL con lo que se anotó en la prueba de la
// barrera. Es el nivel que se lee en D33 cuando el haz está tapado (0 o 1).
// Todo se escribe en el monitor serie, con la etiqueta CONTEO.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.

#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "esp_log.h"

static const char *TAG = "CONTEO";

#define TRIG        GPIO_NUM_26
#define ECHO        GPIO_NUM_27
#define PIR         GPIO_NUM_32
#define BARRERA     GPIO_NUM_33
#define REED        GPIO_NUM_25
#define LED_VERDE   GPIO_NUM_16
#define LED_AMARILLO GPIO_NUM_17
#define LED_ROJO    GPIO_NUM_4

#define CAPACIDAD            5     // sistema real: 20
#define BARRERA_TAPADA_NIVEL 0     // nivel de D33 con el haz tapado, según la prueba de la barrera
#define PUERTA_CERRADA_NIVEL 0     // nivel de D25 con el imán cerca

#define DIST_CERCA_CM   30         // a menos de esto hay una persona frente al sensor
#define DIST_LIBRE_CM   40         // a más de esto el sensor quedó libre otra vez
#define TIEMPO_MAX_US   30000

static int ocupacion = 0;

static void semaforo(void)
{
    int rojo = (ocupacion >= CAPACIDAD);
    int amarillo = (!rojo && ocupacion * 100 >= 80 * CAPACIDAD);
    int verde = (!rojo && !amarillo);
    gpio_set_level(LED_VERDE, verde);
    gpio_set_level(LED_AMARILLO, amarillo);
    gpio_set_level(LED_ROJO, rojo);
}

// Devuelve la distancia en cm, o -1 si no volvió el eco.
static int distancia_cm(void)
{
    gpio_set_level(TRIG, 0);
    esp_rom_delay_us(2);
    gpio_set_level(TRIG, 1);
    esp_rom_delay_us(10);
    gpio_set_level(TRIG, 0);

    int64_t espera = esp_timer_get_time();
    while (gpio_get_level(ECHO) == 0) {
        if (esp_timer_get_time() - espera > TIEMPO_MAX_US) return -1;
    }
    int64_t inicio = esp_timer_get_time();
    while (gpio_get_level(ECHO) == 1) {
        if (esp_timer_get_time() - inicio > TIEMPO_MAX_US) return -1;
    }
    return (int)((esp_timer_get_time() - inicio) / 58);
}

static void entrada(gpio_num_t pin, int pull_up)
{
    gpio_reset_pin(pin);
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    if (pull_up) {
        gpio_set_pull_mode(pin, GPIO_PULLUP_ONLY);
    }
}

static void salida(gpio_num_t pin)
{
    gpio_reset_pin(pin);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, 0);
}

void app_main(void)
{
    salida(LED_VERDE);
    salida(LED_AMARILLO);
    salida(LED_ROJO);
    salida(TRIG);
    entrada(ECHO, 0);
    entrada(PIR, 0);
    entrada(BARRERA, 1);
    entrada(REED, 1);

    semaforo();
    ESP_LOGI(TAG, "Inicio. Ocupacion = %d de %d. El PIR tarda cerca de 1 minuto en estabilizarse.",
             ocupacion, CAPACIDAD);

    int ultrasonico_presente = 0;     // hay un objeto frente al HC-SR04
    int cuenta_cerca = 0;             // lecturas seguidas a menos de 30 cm
    int64_t ultima_medida = 0;

    int barrera_tapada = -1;          // estado confirmado de la barrera
    int barrera_candidata = -1;
    int barrera_cuenta = 0;

    int puerta_anterior = -1;
    int pir_anterior = -1;

    while (1) {
        int64_t ahora = esp_timer_get_time();

        // Entrada con el ultrasónico, una medida cada 80 ms.
        if (ahora - ultima_medida >= 80000) {
            ultima_medida = ahora;
            int cm = distancia_cm();

            if (cm > 0 && cm <= DIST_CERCA_CM) {
                cuenta_cerca++;
                if (cuenta_cerca >= 2 && !ultrasonico_presente) {
                    ultrasonico_presente = 1;
                    ocupacion++;
                    semaforo();
                    ESP_LOGI(TAG, "ENTRADA (%d cm). Ocupacion = %d", cm, ocupacion);
                }
            } else if (cm < 0 || cm >= DIST_LIBRE_CM) {
                cuenta_cerca = 0;
                ultrasonico_presente = 0;
            }
        }

        // Salida con la barrera. Se confirma el estado con 3 lecturas seguidas (30 ms).
        int tapada = (gpio_get_level(BARRERA) == BARRERA_TAPADA_NIVEL);
        if (tapada == barrera_candidata) {
            barrera_cuenta++;
        } else {
            barrera_candidata = tapada;
            barrera_cuenta = 0;
        }
        if (barrera_cuenta >= 3 && barrera_tapada != barrera_candidata) {
            if (barrera_tapada == 0 && barrera_candidata == 1) {
                if (ocupacion > 0) ocupacion--;
                semaforo();
                ESP_LOGI(TAG, "SALIDA. Ocupacion = %d", ocupacion);
            }
            barrera_tapada = barrera_candidata;
        }

        // Puerta con el reed.
        int cerrada = (gpio_get_level(REED) == PUERTA_CERRADA_NIVEL);
        if (cerrada != puerta_anterior) {
            ESP_LOGI(TAG, "Puerta %s", cerrada ? "cerrada" : "abierta");
            puerta_anterior = cerrada;
        }

        // Actividad con el PIR.
        int movimiento = gpio_get_level(PIR);
        if (movimiento != pir_anterior) {
            ESP_LOGI(TAG, "PIR: %s (ocupacion = %d)",
                     movimiento ? "movimiento" : "sin movimiento", ocupacion);
            pir_anterior = movimiento;
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
