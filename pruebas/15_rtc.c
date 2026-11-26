// Prueba del reloj RTC DS3231 (módulo ZS-042). CapaSense.
// SDA va a D21 y SCL a D22. Este programa comprueba tres cosas.
//   1. Que el ESP32 se comunica con el reloj (dirección 0x68).
//   2. Que el reloj cuenta el tiempo (los segundos cambian en cada lectura).
//   3. Que la pila conserva la hora cuando se corta la energía.
//
//   LED verde     el reloj responde, cuenta y su hora es válida
//   LED amarillo  el reloj responde y cuenta, pero su hora todavía no es válida
//   LED rojo      el reloj no responde o los segundos no avanzan
//
// Si la hora no es válida (reloj nuevo o sin pila), el programa la ajusta con la fecha y la hora
// en que se compiló. Queda unos segundos o minutos atrasada, eso no importa en esta prueba.
// En el firmware final la hora la envía el suscriptor de la computadora del broker.
//
// Prueba de la pila. Con el LED verde, desconectar el USB durante un minuto y volver a conectarlo.
// La hora debe seguir avanzando desde donde quedó y no debe aparecer el mensaje "Hora ajustada".
// Si aparece, la pila no está bien colocada, está agotada o el módulo no la está usando.
//
// El módulo ZS-042 también trae una memoria en la dirección 0x57. Es normal que aparezca.
// Para usarlo, reemplazar todo el contenido de main/main.c del proyecto capasense.
// Si el compilador no encuentra i2c_master.h, agregar esp_driver_i2c a REQUIRES en main/CMakeLists.txt.

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

static const char *TAG = "RTC";

#define PIN_SDA       GPIO_NUM_21
#define PIN_SCL       GPIO_NUM_22
#define LED_VERDE     GPIO_NUM_16
#define LED_AMARILLO  GPIO_NUM_17
#define LED_ROJO      GPIO_NUM_4
#define RTC_DIRECCION 0x68

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t rtc;

static void leds(int verde, int amarillo, int rojo)
{
    gpio_set_level(LED_VERDE, verde);
    gpio_set_level(LED_AMARILLO, amarillo);
    gpio_set_level(LED_ROJO, rojo);
}

static uint8_t bcd_a_dec(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 0x0F)); }
static uint8_t dec_a_bcd(int v)     { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

typedef struct {
    int anio, mes, dia, hora, min, seg;
    int centi_c;        // temperatura interna del reloj, en centésimas de grado
    bool hora_valida;   // false si la bandera OSF indica que el reloj se detuvo alguna vez
} lectura_t;

// Lee los registros 0x00 a 0x12 en una sola operación.
static bool leer(lectura_t *l)
{
    uint8_t reg = 0x00;
    uint8_t d[19];
    if (i2c_master_transmit_receive(rtc, &reg, 1, d, sizeof(d), 100) != ESP_OK) {
        return false;
    }
    l->seg = bcd_a_dec(d[0] & 0x7F);
    l->min = bcd_a_dec(d[1] & 0x7F);
    if (d[2] & 0x40) {      // formato de 12 horas
        l->hora = bcd_a_dec(d[2] & 0x1F) % 12 + ((d[2] & 0x20) ? 12 : 0);
    } else {                // formato de 24 horas
        l->hora = bcd_a_dec(d[2] & 0x3F);
    }
    l->dia = bcd_a_dec(d[4] & 0x3F);
    l->mes = bcd_a_dec(d[5] & 0x1F);
    l->anio = 2000 + bcd_a_dec(d[6]);
    l->hora_valida = (d[0x0F] & 0x80) == 0;
    l->centi_c = (int8_t)d[0x11] * 100 + (d[0x12] >> 6) * 25;
    return true;
}

// Ajusta el reloj con la fecha y la hora en que se compiló este programa y borra la bandera OSF.
static bool ajustar_con_compilacion(void)
{
    static const char *meses = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mes_texto[4] = { 0 };
    int dia = 1, anio = 2026, hora = 0, min = 0, seg = 0;
    sscanf(__DATE__, "%3s %d %d", mes_texto, &dia, &anio);
    sscanf(__TIME__, "%d:%d:%d", &hora, &min, &seg);
    const char *p = strstr(meses, mes_texto);
    int mes = p ? (int)((p - meses) / 3) + 1 : 1;

    uint8_t datos[8] = {
        0x00, dec_a_bcd(seg), dec_a_bcd(min), dec_a_bcd(hora), 1,
        dec_a_bcd(dia), dec_a_bcd(mes), dec_a_bcd(anio - 2000)
    };
    if (i2c_master_transmit(rtc, datos, sizeof(datos), 100) != ESP_OK) {
        return false;
    }
    uint8_t reg_estado = 0x0F;
    uint8_t estado = 0;
    if (i2c_master_transmit_receive(rtc, &reg_estado, 1, &estado, 1, 100) != ESP_OK) {
        return false;
    }
    uint8_t escritura[2] = { 0x0F, (uint8_t)(estado & 0x7F) };
    return i2c_master_transmit(rtc, escritura, sizeof(escritura), 100) == ESP_OK;
}

void app_main(void)
{
    const gpio_num_t pines_led[3] = { LED_VERDE, LED_AMARILLO, LED_ROJO };
    for (int i = 0; i < 3; i++) {
        gpio_reset_pin(pines_led[i]);
        gpio_set_direction(pines_led[i], GPIO_MODE_OUTPUT);
        gpio_set_level(pines_led[i], 0);
    }

    i2c_master_bus_config_t cfg_bus = {
        .i2c_port = -1,
        .sda_io_num = PIN_SDA,
        .scl_io_num = PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&cfg_bus, &bus) != ESP_OK) {
        ESP_LOGE(TAG, "No se pudo iniciar el bus I2C");
        leds(0, 0, 1);
        vTaskDelay(portMAX_DELAY);
    }

    // Búsqueda de dispositivos. Se espera 0x68 (reloj) y, en el ZS-042, también 0x57 (memoria).
    bool hay_rtc = false;
    int encontrados = 0;
    for (int dir = 0x08; dir <= 0x77; dir++) {
        if (i2c_master_probe(bus, dir, 50) == ESP_OK) {
            ESP_LOGI(TAG, "Dispositivo I2C en 0x%02X%s", dir,
                     dir == RTC_DIRECCION ? " (reloj DS3231)" : "");
            encontrados++;
            if (dir == RTC_DIRECCION) {
                hay_rtc = true;
            }
        }
    }
    if (!hay_rtc) {
        ESP_LOGE(TAG, "El reloj no responde en 0x68 (dispositivos encontrados: %d).", encontrados);
        ESP_LOGE(TAG, "Revisar VCC y GND del modulo, SDA en D21 y SCL en D22.");
        while (1) {
            leds(0, 0, 1);
            vTaskDelay(pdMS_TO_TICKS(300));
            leds(0, 0, 0);
            vTaskDelay(pdMS_TO_TICKS(300));
        }
    }

    i2c_device_config_t cfg_dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = RTC_DIRECCION,
        .scl_speed_hz = 100000,
    };
    if (i2c_master_bus_add_device(bus, &cfg_dev, &rtc) != ESP_OK) {
        ESP_LOGE(TAG, "No se pudo registrar el reloj en el bus");
        leds(0, 0, 1);
        vTaskDelay(portMAX_DELAY);
    }

    lectura_t l = { 0 };
    if (leer(&l) && !l.hora_valida) {
        ESP_LOGW(TAG, "La hora del reloj no es valida (reloj nuevo o sin pila).");
        if (ajustar_con_compilacion()) {
            ESP_LOGI(TAG, "Hora ajustada con la fecha de compilacion (%s %s).", __DATE__, __TIME__);
        } else {
            ESP_LOGE(TAG, "No se pudo ajustar la hora.");
        }
    }

    int seg_anterior = -1;
    int iguales = 0;
    while (1) {
        if (!leer(&l)) {
            ESP_LOGE(TAG, "Fallo la lectura del reloj");
            leds(0, 0, 1);
        } else {
            if (l.seg == seg_anterior) {
                iguales++;
            } else {
                iguales = 0;
            }
            seg_anterior = l.seg;

            int centi_abs = l.centi_c < 0 ? -l.centi_c : l.centi_c;
            ESP_LOGI(TAG, "%04d-%02d-%02d %02d:%02d:%02d  temperatura interna %s%d.%02d C  hora %s",
                     l.anio, l.mes, l.dia, l.hora, l.min, l.seg,
                     l.centi_c < 0 ? "-" : "", centi_abs / 100, centi_abs % 100,
                     l.hora_valida ? "valida" : "NO valida");

            if (iguales >= 2) {
                ESP_LOGE(TAG, "Los segundos no avanzan, el reloj esta detenido");
                leds(0, 0, 1);
            } else if (!l.hora_valida) {
                leds(0, 1, 0);
            } else {
                leds(1, 0, 0);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
