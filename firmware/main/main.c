/*
 * CapaSense · Firmware del nodo IoT (ESP32)
 * Universidad del Valle de Guatemala · Grupo CapaSense
 *
 * QUÉ HACE
 *   1. Cuenta entradas con el HC-SR04 y salidas con la barrera IR QT30CM, y calcula la ocupación.
 *      Con la barrera cerrada, quien llega a la entrada no se cuenta (evento entrada_rechazada).
 *   2. Con esa ocupación decide, en el mismo ESP32 y sin depender de la red:
 *        semáforo   verde por debajo del 80 %, amarillo del 80 % al 99 %, rojo al 100 %
 *        alarma     el buzzer suena de forma intermitente mientras la sala está llena y no hay anulación
 *        barrera    el servo cierra (0°) al llegar a la capacidad y abre (90°) al bajar
 *   3. El personal usa S2 para anular o restaurar la restricción de acceso y S3 para corregir
 *      el conteo (pulsación corta resta 1, pulsación de 2 s o más suma 1).
 *   4. Lee la puerta (reed), la actividad (PIR), temperatura y humedad (DHT22), la luz (LDR),
 *      el ruido (módulo de sonido) y el voltaje de la fuente del servo (FZ0430).
 *   5. Marca cada mensaje con la hora del RTC DS3231.
 *   6. Publica por MQTT hacia el broker Mosquitto de la computadora del broker y recibe órdenes
 *      de ella. Esa computadora reenvía los mensajes a AWS IoT Core con un puente de Mosquitto.
 *      Si se pierde la conexión, guarda los eventos en una cola y los envía al reconectar.
 *
 * ANTES DE CARGARLO
 *   1. Escribir WIFI_SSID, WIFI_PASS y BROKER_URI. BROKER_URI lleva la IP de la computadora que
 *      corre Mosquitto (en Windows, comando ipconfig, dato "Dirección IPv4" del adaptador Wi-Fi).
 *      El ESP32 y esa computadora deben estar en la misma red Wi-Fi de 2.4 GHz.
 *   2. Copiar CMakeLists.txt e idf_component.yml en la carpeta main del proyecto capasense.
 *   3. Revisar la sección "Calibración" (umbral de ruido, corrección del voltaje).
 *   4. FZ0430_CONECTADO en 1 solo si el FZ0430 está conectado. En 0, la telemetría envía
 *      "fuente": "sin_sensor" y no se generan eventos de fuente.
 *
 * TEMAS MQTT  (TEMA_BASE = seccion30/equipo05/capasense)
 *   TEMA_BASE/telemetria   nodo -> broker   cada 10 s, QoS 0
 *   TEMA_BASE/evento       nodo -> broker   en cada evento, QoS 1, con cola local si no hay conexión
 *   TEMA_BASE/estado       nodo -> broker   al conectar, QoS 1 retenido. Testamento al desconectarse
 *   TEMA_BASE/cmd          broker -> nodo   órdenes en JSON, QoS 1 (las escribe el suscriptor)
 *     {"cmd":"anulacion","valor":true}           anula o restaura la restricción
 *     {"cmd":"capacidad","valor":20}             cambia la capacidad (1 a 25), queda guardada
 *     {"cmd":"hora","fecha":"2026-11-02T17:30:00"}  ajusta el RTC (hora de Guatemala)
 *     {"cmd":"telemetria"}                       pide una telemetría inmediata
 *
 * TAREAS
 *   control   (núcleo 1, cada 10 ms)   conteo, botones, puerta, órdenes y salidas
 *   ambiente  (núcleo 1, cada 100 ms)  PIR, sonido, DHT22, LDR y voltaje
 *   envio     (núcleo 0)               publica la cola de mensajes cuando hay conexión
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/i2c_master.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "nvs.h"

#include "mqtt_client.h"
#include "cJSON.h"

static const char *TAG = "CAPASENSE";

/* ============================================================================================
 * 1. Red y MQTT
 * ========================================================================================== */
#define WIFI_SSID           "NOMBRE_DE_LA_RED"
#define WIFI_PASS           "CONTRASENA_DE_LA_RED"
#define BROKER_URI          "mqtt://IP_DE_LA_COMPUTADORA:1883"   // ejemplo "mqtt://192.168.0.10:1883"
#define DEVICE_ID           "capasense01"
#define TEMA_BASE           "seccion30/equipo05/capasense" // seccion30/# lo reenvía el MQTT Bridge a AWS
#define TEMA_TELEMETRIA     TEMA_BASE "/telemetria"
#define TEMA_EVENTO         TEMA_BASE "/evento"
#define TEMA_ESTADO         TEMA_BASE "/estado"
#define TEMA_CMD            TEMA_BASE "/cmd"

/* ============================================================================================
 * 2. Reglas del sistema
 * ========================================================================================== */
#define CAPACIDAD_INICIAL       20      // personas
#define CAPACIDAD_MAXIMA        25      // límite para la orden remota y para la capacidad guardada
#define OCUPACION_MAXIMA        25      // el contador no pasa de aquí,
                                        // 25 para la maqueta
#define PORCENTAJE_AMARILLO     80      // el semáforo pasa a amarillo desde este porcentaje
#define ANGULO_ABIERTO          90      // grados, barrera abierta
#define ANGULO_CERRADO          0       // grados, barrera cerrada
#define S3_PULSACION_LARGA_MS   2000    // S3 sostenido este tiempo o más suma 1
// Maqueta. El HC-SR04 apunta hacia afuera, sobre la puerta de entrada, y detecta a quien llega.
// Con la barrera cerrada nadie puede pasar, así que quien llega no se cuenta como entrada.
// Se registra el evento "entrada_rechazada". Con la anulación activa la barrera está abierta y sí se cuenta.
#define CONTAR_CON_BARRERA_CERRADA 0    // 0: no cuenta con la barrera cerrada. 1: cuenta siempre

// El personal calla la alarma con la anulación de S2, igual que libera la
// barrera, porque una alarma continua estorba en una emergencia. El semáforo sigue en rojo.
#define BUZZER_DURANTE_ANULACION 0      // 0: la alarma se silencia con la anulación. 1: sigue sonando
// El patrón es de dos estados.
#define BUZZER_PERIODO_MS        500    // la alarma suena 500 ms y calla 500 ms

/* ============================================================================================
 * 3. Calibración (ajustar con las pruebas de la maqueta)
 * ========================================================================================== */
#define DIST_ENTRADA_CM         15      // a 15 cm o menos hay una persona en la entrada.
                                        // En la maqueta el sensor apunta hacia afuera, sobre la
                                        // puerta. Delante de él no debe quedar nada a 15 cm o menos
#define DIST_MAXIMA_CM          50      // más lejos de esto se toma como paso libre. Acorta la espera
                                        // del eco a unos 3 ms (antes hasta 30 ms) para no retrasar
                                        // la lectura de los botones
#define LECTURAS_ENTRADA        2       // lecturas seguidas para confirmar que alguien llegó o se fue
#define BARRERA_TAPADA_NIVEL    0       // haz libre lee 1, haz tapado lee 0
#define PUERTA_CERRADA_NIVEL    0       // imán cerca, contacto cerrado, D25 lee 0
#define LDR_POCA_LUZ_NIVEL      1       // sin luz DO = 1
#define BRILLO_CON_LUZ          255     // de 0 a 255 (PWM de 8 bits)
#define BRILLO_POCA_LUZ         64      // con poca luz basta un brillo menor
#define TEMP_MIN_C              18.0f   // rango de temperatura
#define TEMP_MAX_C              24.0f
#define HUM_MIN_PCT             40.0f
#define HUM_MAX_PCT             60.0f
#define RUIDO_UMBRAL            150     // cuentas de ADC sobre la línea base. Ajustar con la sala
#define RUIDO_VENTANAS          3       // ventanas seguidas (6 s) para considerar el ruido sostenido
#define FZ0430_CONECTADO        1       // 1: el FZ0430 está conectado y se vigila la fuente.
                                        // 0: sin FZ0430. VP queda al aire y no se lee, para no
                                        // generar eventos de fuente falsos. Montaje final,
                                        // fuente externa de 5 V en J+ y J− con el FZ0430 conectado
#define FUENTE_MIN_V            4.8f    // voltaje mínimo de la fuente
#define FUENTE_HISTERESIS_V     0.1f    // vuelve a "correcta" desde 4.9 V
#define FUENTE_AUSENTE_V        1.0f    // por debajo, la fuente está desconectada
#define FUENTE_CORRECCION_V     0.0f    // diferencia contra un multímetro, cuando se tenga
#define PIR_ARRANQUE_MS         120000  // unos 2 minutos de estabilización
#define PIR_SIN_ACTIVIDAD_MIN   10      // aviso si hay ocupación y no hay movimiento en este tiempo

/* ============================================================================================
 * 4. Intervalos de captura y envío
 * ========================================================================================== */
#define INTERVALO_ULTRASONICO_MS   100
#define INTERVALO_PIR_MS           1000
#define INTERVALO_SONIDO_MS        2000
#define INTERVALO_DHT_MS           5000
#define INTERVALO_LDR_MS           5000
#define INTERVALO_VOLTAJE_MS       5000
#define INTERVALO_TELEMETRIA_MS    10000

/* ============================================================================================
 * 5. Pines (con el LDR de salida digital)
 * ========================================================================================== */
#define PIN_LED_VERDE       GPIO_NUM_16
#define PIN_LED_AMARILLO    GPIO_NUM_17
#define PIN_LED_ROJO        GPIO_NUM_4
#define PIN_BUZZER          GPIO_NUM_18
#define PIN_SERVO           GPIO_NUM_19
#define PIN_S2              GPIO_NUM_13
#define PIN_S3              GPIO_NUM_23
#define PIN_TRIG            GPIO_NUM_26
#define PIN_ECHO            GPIO_NUM_27
#define PIN_BARRERA         GPIO_NUM_33
#define PIN_REED            GPIO_NUM_25
#define PIN_PIR             GPIO_NUM_32
#define PIN_DHT             GPIO_NUM_14
#define PIN_LDR_DO          GPIO_NUM_34
#define PIN_SDA             GPIO_NUM_21
#define PIN_SCL             GPIO_NUM_22
#define GPIO_SONIDO         35          // ADC1
#define GPIO_VOLTAJE        36          // VP, ADC1

// Canales del controlador LEDC
#define CANAL_VERDE         LEDC_CHANNEL_0  // temporizador 0, 5 kHz, 8 bits
#define CANAL_AMARILLO      LEDC_CHANNEL_1
#define CANAL_ROJO          LEDC_CHANNEL_2
#define CANAL_BUZZER        LEDC_CHANNEL_3  // temporizador 1, 2 kHz, salida invertida
#define CANAL_SERVO         LEDC_CHANNEL_4  // temporizador 2, 50 Hz, 14 bits
#define BUZZER_FRECUENCIA   2000

/* ============================================================================================
 * Tipos y variables globales
 * ========================================================================================== */
#define MENSAJE_MAX         768
#define COLA_ENVIO_LARGO    40
#define ORDEN_MAX           200
#define BIT_WIFI            BIT0
#define BIT_MQTT            BIT1

typedef enum { DESTINO_TELEMETRIA = 0, DESTINO_EVENTO = 1 } destino_t;

typedef struct {
    destino_t destino;
    int qos;
    char texto[MENSAJE_MAX];
} mensaje_t;

typedef struct {
    char texto[ORDEN_MAX];
} orden_t;

typedef enum { FUENTE_CORRECTA = 0, FUENTE_BAJA = 1, FUENTE_SIN_ENERGIA = 2 } estado_fuente_t;

typedef struct {
    int ocupacion;
    int capacidad;
    bool anulacion;
    bool lleno;
    bool alarma;
    bool barrera_cerrada;
    bool puerta_cerrada;
    bool pir_listo;
    bool pir_activo;
    bool pir_visto;             // hubo movimiento desde la última telemetría
    bool dht_ok;
    float temperatura;
    float humedad;
    bool poca_luz;
    int ruido_base;
    int ruido_pp;
    bool ruido_alto;
    float fuente_v;
    estado_fuente_t fuente;
    bool rtc_ok;
    uint32_t eventos_perdidos;
} estado_t;

static estado_t est;
static SemaphoreHandle_t mutex;
static SemaphoreHandle_t mutex_evento;
static QueueHandle_t cola_envio;
static QueueHandle_t cola_ordenes;
static EventGroupHandle_t grupo;
static esp_mqtt_client_handle_t cliente;
static char ip_texto[20] = "sin_ip";
static uint32_t seq_evento = 0;
static uint32_t seq_telemetria = 0;
static volatile uint32_t ultimo_movimiento_servo_ms = 0;

static i2c_master_bus_handle_t bus_i2c;
static i2c_master_dev_handle_t rtc;
static adc_oneshot_unit_handle_t adc1;
static adc_channel_t canal_sonido;
static adc_channel_t canal_voltaje;
static adc_cali_handle_t cali_voltaje = NULL;
static portMUX_TYPE dht_mux = portMUX_INITIALIZER_UNLOCKED;

#define BLOQUEAR()  xSemaphoreTakeRecursive(mutex, portMAX_DELAY)
#define LIBERAR()   xSemaphoreGiveRecursive(mutex)

static uint32_t ms_ahora(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static double redondear(float valor, double factor)
{
    return round((double)valor * factor) / factor;
}

/* ============================================================================================
 * RTC DS3231 (I2C, dirección 0x68)
 * ========================================================================================== */
#define RTC_DIRECCION 0x68

static uint8_t bcd_a_dec(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 0x0F)); }
static uint8_t dec_a_bcd(int v)     { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

static bool rtc_iniciar(void)
{
    i2c_master_bus_config_t cfg_bus = {
        .i2c_port = -1,
        .sda_io_num = PIN_SDA,
        .scl_io_num = PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&cfg_bus, &bus_i2c) != ESP_OK) {
        return false;
    }
    if (i2c_master_probe(bus_i2c, RTC_DIRECCION, 100) != ESP_OK) {
        ESP_LOGW(TAG, "RTC DS3231 no responde, los mensajes saldran sin hora");
        return false;
    }
    i2c_device_config_t cfg_dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = RTC_DIRECCION,
        .scl_speed_hz = 100000,
    };
    return i2c_master_bus_add_device(bus_i2c, &cfg_dev, &rtc) == ESP_OK;
}

// Escribe la hora en formato AAAA-MM-DDTHH:MM:SS. Devuelve false si no hay RTC o si su
// oscilador se detuvo alguna vez (bandera OSF), porque entonces la hora no es confiable.
static bool hora_actual(char *texto, size_t largo)
{
    if (!est.rtc_ok) {
        snprintf(texto, largo, "sin_rtc");
        return false;
    }
    uint8_t reg = 0x00;
    uint8_t d[7];
    if (i2c_master_transmit_receive(rtc, &reg, 1, d, sizeof(d), 50) != ESP_OK) {
        snprintf(texto, largo, "sin_rtc");
        return false;
    }
    uint8_t reg_estado = 0x0F;
    uint8_t estado = 0x80;
    i2c_master_transmit_receive(rtc, &reg_estado, 1, &estado, 1, 50);

    int seg = bcd_a_dec(d[0] & 0x7F);
    int min = bcd_a_dec(d[1] & 0x7F);
    int hora;
    if (d[2] & 0x40) {      // formato de 12 horas
        hora = bcd_a_dec(d[2] & 0x1F) % 12 + ((d[2] & 0x20) ? 12 : 0);
    } else {                // formato de 24 horas
        hora = bcd_a_dec(d[2] & 0x3F);
    }
    int dia = bcd_a_dec(d[4] & 0x3F);
    int mes = bcd_a_dec(d[5] & 0x1F);
    int anio = 2000 + bcd_a_dec(d[6]);
    snprintf(texto, largo, "%04d-%02d-%02dT%02d:%02d:%02d", anio, mes, dia, hora, min, seg);
    return (estado & 0x80) == 0;
}

static bool rtc_ajustar(int anio, int mes, int dia, int hora, int min, int seg)
{
    if (!est.rtc_ok) {
        return false;
    }
    uint8_t datos[8] = {
        0x00, dec_a_bcd(seg), dec_a_bcd(min), dec_a_bcd(hora), 1,
        dec_a_bcd(dia), dec_a_bcd(mes), dec_a_bcd(anio - 2000)
    };
    if (i2c_master_transmit(rtc, datos, sizeof(datos), 50) != ESP_OK) {
        return false;
    }
    // Se borra la bandera OSF para marcar la hora como válida.
    uint8_t reg_estado = 0x0F;
    uint8_t estado = 0;
    if (i2c_master_transmit_receive(rtc, &reg_estado, 1, &estado, 1, 50) != ESP_OK) {
        return false;
    }
    uint8_t escritura[2] = { 0x0F, (uint8_t)(estado & 0x7F) };
    return i2c_master_transmit(rtc, escritura, sizeof(escritura), 50) == ESP_OK;
}

/* ============================================================================================
 * Cola de envío y mensajes
 * ========================================================================================== */
// Agrega un mensaje a la cola sin esperar. Si la cola está llena, descarta el más antiguo.
static void encolar(const mensaje_t *m)
{
    if (xQueueSend(cola_envio, m, 0) != pdTRUE) {
        mensaje_t descartado;
        if (xQueueReceive(cola_envio, &descartado, 0) == pdTRUE) {
            BLOQUEAR();
            est.eventos_perdidos++;
            LIBERAR();
        }
        xQueueSend(cola_envio, m, 0);
    }
}

static void crear_evento(const char *evento, const char *detalle)
{
    char hora[32];
    bool hora_ok = hora_actual(hora, sizeof(hora));

    cJSON *r = cJSON_CreateObject();
    BLOQUEAR();
    cJSON_AddStringToObject(r, "device_id", DEVICE_ID);
    cJSON_AddNumberToObject(r, "seq", ++seq_evento);
    cJSON_AddStringToObject(r, "hora", hora);
    cJSON_AddBoolToObject(r, "hora_valida", hora_ok);
    cJSON_AddNumberToObject(r, "uptime_s", ms_ahora() / 1000);
    cJSON_AddStringToObject(r, "evento", evento);
    cJSON_AddNumberToObject(r, "ocupacion", est.ocupacion);
    cJSON_AddNumberToObject(r, "capacidad", est.capacidad);
    if (detalle != NULL && detalle[0] != '\0') {
        cJSON_AddStringToObject(r, "detalle", detalle);
    }
    LIBERAR();

    static mensaje_t m;     // estática para no ocupar la pila de las tareas, protegida por mutex_evento
    xSemaphoreTake(mutex_evento, portMAX_DELAY);
    m.destino = DESTINO_EVENTO;
    m.qos = 1;
    bool ok = cJSON_PrintPreallocated(r, m.texto, sizeof(m.texto), false);
    if (ok) {
        ESP_LOGI(TAG, "Evento: %s", m.texto);
        encolar(&m);
    }
    xSemaphoreGive(mutex_evento);
    cJSON_Delete(r);
}

static void registrar_evento(const char *evento)
{
    crear_evento(evento, NULL);
}

__attribute__((format(printf, 2, 3)))
static void registrar_evento_det(const char *evento, const char *formato, ...)
{
    char detalle[100];
    va_list args;
    va_start(args, formato);
    vsnprintf(detalle, sizeof(detalle), formato, args);
    va_end(args);
    crear_evento(evento, detalle);
}

static const char *color_semaforo(int ocupacion, int capacidad)
{
    if (ocupacion >= capacidad) {
        return "rojo";
    }
    if (ocupacion * 100 >= PORCENTAJE_AMARILLO * capacidad) {
        return "amarillo";
    }
    return "verde";
}

static void enviar_telemetria(void)
{
    // Sin conexión no se acumula telemetría. La siguiente reemplaza a la anterior.
    if ((xEventGroupGetBits(grupo) & BIT_MQTT) == 0) {
        return;
    }
    char hora[32];
    bool hora_ok = hora_actual(hora, sizeof(hora));
    cJSON *r = cJSON_CreateObject();
    BLOQUEAR();
    cJSON_AddStringToObject(r, "device_id", DEVICE_ID);
    cJSON_AddNumberToObject(r, "seq", ++seq_telemetria);
    cJSON_AddStringToObject(r, "hora", hora);
    cJSON_AddBoolToObject(r, "hora_valida", hora_ok);
    cJSON_AddNumberToObject(r, "uptime_s", ms_ahora() / 1000);
    cJSON_AddNumberToObject(r, "ocupacion", est.ocupacion);
    cJSON_AddNumberToObject(r, "capacidad", est.capacidad);
    cJSON_AddNumberToObject(r, "porcentaje", est.ocupacion * 100 / est.capacidad);
    cJSON_AddStringToObject(r, "semaforo", color_semaforo(est.ocupacion, est.capacidad));
    cJSON_AddStringToObject(r, "barrera", est.barrera_cerrada ? "cerrada" : "abierta");
    cJSON_AddBoolToObject(r, "anulacion", est.anulacion);
    cJSON_AddBoolToObject(r, "alarma", est.alarma);
    cJSON_AddStringToObject(r, "puerta", est.puerta_cerrada ? "cerrada" : "abierta");
    cJSON_AddBoolToObject(r, "pir_listo", est.pir_listo);
    cJSON_AddBoolToObject(r, "pir_actividad", est.pir_visto);
    if (est.dht_ok) {
        cJSON_AddNumberToObject(r, "temperatura_c", redondear(est.temperatura, 10.0));
        cJSON_AddNumberToObject(r, "humedad_pct", redondear(est.humedad, 10.0));
    } else {
        cJSON_AddNullToObject(r, "temperatura_c");
        cJSON_AddNullToObject(r, "humedad_pct");
    }
    cJSON_AddBoolToObject(r, "dht22_ok", est.dht_ok);
    cJSON_AddStringToObject(r, "luz", est.poca_luz ? "baja" : "normal");
    cJSON_AddNumberToObject(r, "ruido_pp", est.ruido_pp);
    cJSON_AddNumberToObject(r, "ruido_base", est.ruido_base);
    cJSON_AddBoolToObject(r, "ruido_alto", est.ruido_alto);
    if (FZ0430_CONECTADO) {
        const char *fuente_texto[3] = { "correcta", "baja", "sin_energia" };
        cJSON_AddNumberToObject(r, "fuente_v", redondear(est.fuente_v, 100.0));
        cJSON_AddStringToObject(r, "fuente", fuente_texto[est.fuente]);
    } else {
        cJSON_AddNullToObject(r, "fuente_v");
        cJSON_AddStringToObject(r, "fuente", "sin_sensor");
    }
    cJSON_AddNumberToObject(r, "eventos_en_cola", uxQueueMessagesWaiting(cola_envio));
    cJSON_AddNumberToObject(r, "eventos_perdidos", est.eventos_perdidos);
    est.pir_visto = est.pir_activo;
    LIBERAR();

    static mensaje_t m;     // solo la tarea de control envía telemetría
    m.destino = DESTINO_TELEMETRIA;
    m.qos = 0;
    // La telemetría nunca desplaza eventos. Si la cola tiene poco espacio, se omite.
    if (cJSON_PrintPreallocated(r, m.texto, sizeof(m.texto), false) &&
        uxQueueSpacesAvailable(cola_envio) > 5) {
        xQueueSend(cola_envio, &m, 0);
    }
    cJSON_Delete(r);
}

/* ============================================================================================
 * Salidas: semáforo, buzzer y servo (LEDC)
 * ========================================================================================== */
static uint32_t duty_servo(int grados)
{
    uint32_t pulso_us = 500 + (uint32_t)grados * (2400 - 500) / 180;   // 500 a 2400 µs
    return pulso_us * (1 << 14) / 20000;
}

static void salidas_iniciar(void)
{
    ledc_timer_config_t t_leds = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LEDC_TIMER_0, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config_t t_buzzer = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_1, .freq_hz = BUZZER_FRECUENCIA, .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config_t t_servo = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_14_BIT,
        .timer_num = LEDC_TIMER_2, .freq_hz = 50, .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&t_leds));
    ESP_ERROR_CHECK(ledc_timer_config(&t_buzzer));
    ESP_ERROR_CHECK(ledc_timer_config(&t_servo));

    const gpio_num_t pines[3] = { PIN_LED_VERDE, PIN_LED_AMARILLO, PIN_LED_ROJO };
    const ledc_channel_t canales[3] = { CANAL_VERDE, CANAL_AMARILLO, CANAL_ROJO };
    for (int i = 0; i < 3; i++) {
        ledc_channel_config_t c = {
            .gpio_num = pines[i], .speed_mode = LEDC_LOW_SPEED_MODE, .channel = canales[i],
            .timer_sel = LEDC_TIMER_0, .duty = 0, .hpoint = 0,
        };
        ESP_ERROR_CHECK(ledc_channel_config(&c));
    }

    // Buzzer pasivo con disparo por nivel bajo. La salida se invierte para que con duty 0 el pin
    // quede en alto (silencio y transistor apagado) y con duty de 50 % suene el tono.
    ledc_channel_config_t c_buzzer = {
        .gpio_num = PIN_BUZZER, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = CANAL_BUZZER,
        .timer_sel = LEDC_TIMER_1, .duty = 0, .hpoint = 0, .flags.output_invert = 1,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&c_buzzer));

    ledc_channel_config_t c_servo = {
        .gpio_num = PIN_SERVO, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = CANAL_SERVO,
        .timer_sel = LEDC_TIMER_2, .duty = duty_servo(ANGULO_ABIERTO), .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&c_servo));
    ultimo_movimiento_servo_ms = ms_ahora();
}

static void canal_duty(ledc_channel_t canal, uint32_t duty)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, canal, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, canal);
}

static void semaforo(uint32_t verde, uint32_t amarillo, uint32_t rojo)
{
    static uint32_t v_ant = 999, a_ant = 999, r_ant = 999;
    if (verde != v_ant)       { canal_duty(CANAL_VERDE, verde);       v_ant = verde; }
    if (amarillo != a_ant)    { canal_duty(CANAL_AMARILLO, amarillo); a_ant = amarillo; }
    if (rojo != r_ant)        { canal_duty(CANAL_ROJO, rojo);         r_ant = rojo; }
}

static void buzzer(bool alarma)
{
    static bool sonando = false;
    bool debe_sonar = alarma && ((ms_ahora() / BUZZER_PERIODO_MS) % 2 == 0);
    if (debe_sonar != sonando) {
        canal_duty(CANAL_BUZZER, debe_sonar ? 512 : 0);
        sonando = debe_sonar;
    }
}

// Decide semáforo, alarma y barrera a partir del estado actual. Se llama cada 10 ms.
static void actualizar_salidas(void)
{
    BLOQUEAR();
    int ocupacion = est.ocupacion;
    int capacidad = est.capacidad;
    bool lleno = ocupacion >= capacidad;
    bool lleno_antes = est.lleno;
    bool cerrar = lleno && !est.anulacion;
    bool cambio_barrera = (cerrar != est.barrera_cerrada);
    bool alarma = lleno && (!est.anulacion || BUZZER_DURANTE_ANULACION);
    uint32_t brillo = est.poca_luz ? BRILLO_POCA_LUZ : BRILLO_CON_LUZ;
    est.lleno = lleno;
    est.barrera_cerrada = cerrar;
    est.alarma = alarma;
    LIBERAR();

    const char *color = color_semaforo(ocupacion, capacidad);
    semaforo(color[0] == 'v' ? brillo : 0, color[0] == 'a' ? brillo : 0, color[0] == 'r' ? brillo : 0);
    buzzer(alarma);

    if (cambio_barrera) {
        canal_duty(CANAL_SERVO, duty_servo(cerrar ? ANGULO_CERRADO : ANGULO_ABIERTO));
        ultimo_movimiento_servo_ms = ms_ahora();
        registrar_evento(cerrar ? "barrera_cerrada" : "barrera_abierta");
    }
    if (lleno && !lleno_antes) {
        registrar_evento("capacidad_alcanzada");
    } else if (!lleno && lleno_antes) {
        registrar_evento("capacidad_liberada");
    }
}

/* ============================================================================================
 * Entradas
 * ========================================================================================== */
typedef struct {
    int estable;
    int candidato;
    int cuenta;
} antirrebote_t;

static void antirrebote_iniciar(antirrebote_t *a, int nivel)
{
    a->estable = nivel;
    a->candidato = nivel;
    a->cuenta = 0;
}

// Devuelve true cuando el nivel cambia y se mantiene durante n lecturas seguidas.
static bool antirrebote(antirrebote_t *a, int lectura, int n)
{
    if (lectura == a->candidato) {
        if (a->cuenta < n) {
            a->cuenta++;
        }
    } else {
        a->candidato = lectura;
        a->cuenta = 0;
    }
    if (a->cuenta >= n && a->estable != a->candidato) {
        a->estable = a->candidato;
        return true;
    }
    return false;
}

static void entrada_gpio(gpio_num_t pin, gpio_pull_mode_t pull)
{
    gpio_reset_pin(pin);
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    if (pull != GPIO_FLOATING) {
        gpio_set_pull_mode(pin, pull);
    }
}

static void entradas_iniciar(void)
{
    gpio_reset_pin(PIN_TRIG);
    gpio_set_direction(PIN_TRIG, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_TRIG, 0);
    entrada_gpio(PIN_ECHO, GPIO_FLOATING);
    entrada_gpio(PIN_BARRERA, GPIO_PULLUP_ONLY);    // salida NPN de colector abierto
    entrada_gpio(PIN_REED, GPIO_PULLUP_ONLY);
    entrada_gpio(PIN_S2, GPIO_PULLUP_ONLY);
    entrada_gpio(PIN_S3, GPIO_PULLUP_ONLY);
    entrada_gpio(PIN_PIR, GPIO_PULLDOWN_ONLY);      // si el PIR se desconecta, lee "sin movimiento"
    entrada_gpio(PIN_LDR_DO, GPIO_FLOATING);        // GPIO34 no tiene resistencias internas

    // DHT22. Línea de un hilo en drenador abierto con resistencia a 3.3 V.
    gpio_reset_pin(PIN_DHT);
    gpio_set_direction(PIN_DHT, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_pull_mode(PIN_DHT, GPIO_PULLUP_ONLY);
    gpio_set_level(PIN_DHT, 1);

    est.puerta_cerrada = (gpio_get_level(PIN_REED) == PUERTA_CERRADA_NIVEL);
    est.poca_luz = (gpio_get_level(PIN_LDR_DO) == LDR_POCA_LUZ_NIVEL);
}

static void adc_iniciar(void)
{
    adc_unit_t unidad;
    adc_unit_t unidad_voltaje;
    ESP_ERROR_CHECK(adc_oneshot_io_to_channel(GPIO_SONIDO, &unidad, &canal_sonido));
    ESP_ERROR_CHECK(adc_oneshot_io_to_channel(GPIO_VOLTAJE, &unidad_voltaje, &canal_voltaje));

    adc_oneshot_unit_init_cfg_t cfg_unidad = { .unit_id = unidad, .ulp_mode = ADC_ULP_MODE_DISABLE };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&cfg_unidad, &adc1));

    adc_oneshot_chan_cfg_t cfg_sonido = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12 };
    adc_oneshot_chan_cfg_t cfg_voltaje = { .atten = ADC_ATTEN_DB_2_5, .bitwidth = ADC_BITWIDTH_12 };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc1, canal_sonido, &cfg_sonido));
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc1, canal_voltaje, &cfg_voltaje));

    adc_cali_line_fitting_config_t cfg_cali = {
        .unit_id = unidad_voltaje,
        .atten = ADC_ATTEN_DB_2_5,
        .bitwidth = ADC_BITWIDTH_12,
#if CONFIG_IDF_TARGET_ESP32
        .default_vref = 1100,
#endif
    };
    if (adc_cali_create_scheme_line_fitting(&cfg_cali, &cali_voltaje) != ESP_OK) {
        cali_voltaje = NULL;
        ESP_LOGW(TAG, "Sin calibracion de fabrica del ADC, el voltaje es aproximado");
    }
}

// HC-SR04. Devuelve la distancia en cm, o -1 si no volvió el eco.
static int distancia_cm(void)
{
    gpio_set_level(PIN_TRIG, 0);
    esp_rom_delay_us(2);
    gpio_set_level(PIN_TRIG, 1);
    esp_rom_delay_us(10);
    gpio_set_level(PIN_TRIG, 0);

    int64_t espera = esp_timer_get_time();
    while (gpio_get_level(PIN_ECHO) == 0) {
        if (esp_timer_get_time() - espera > 5000) {     // el eco empieza a menos de 1 ms del disparo
            return -1;
        }
    }
    int64_t inicio = esp_timer_get_time();
    while (gpio_get_level(PIN_ECHO) == 1) {
        if (esp_timer_get_time() - inicio > DIST_MAXIMA_CM * 58) {   // 58 µs por cm, ida y vuelta
            return -1;                                  // nada dentro de DIST_MAXIMA_CM
        }
    }
    return (int)((esp_timer_get_time() - inicio) / 58);
}

// Módulo de sonido. Valor pico a pico de una ventana de 50 ms.
static int sonido_pico_a_pico(void)
{
    int minimo = 4095;
    int maximo = 0;
    int64_t inicio = esp_timer_get_time();
    while (esp_timer_get_time() - inicio < 50000) {
        int lectura = 0;
        adc_oneshot_read(adc1, canal_sonido, &lectura);
        if (lectura < minimo) minimo = lectura;
        if (lectura > maximo) maximo = lectura;
    }
    return maximo - minimo;
}

// FZ0430. Voltaje de la fuente externa del servo, en voltios.
static float voltaje_fuente(void)
{
    int suma = 0;
    for (int i = 0; i < 64; i++) {
        int lectura = 0;
        adc_oneshot_read(adc1, canal_voltaje, &lectura);
        suma += lectura;
    }
    int crudo = suma / 64;
    int mv = 0;
    if (cali_voltaje != NULL) {
        adc_cali_raw_to_voltage(cali_voltaje, crudo, &mv);
    } else {
        mv = crudo * 1250 / 4095;
    }
    return mv * 5.0f / 1000.0f + FUENTE_CORRECCION_V;   // el FZ0430 divide entre 5
}

// DHT22. Espera a que la línea llegue al nivel indicado. Devuelve los µs que tardó o -1.
static int dht_esperar(int nivel, int maximo_us)
{
    int64_t inicio = esp_timer_get_time();
    while (gpio_get_level(PIN_DHT) != nivel) {
        if (esp_timer_get_time() - inicio > maximo_us) {
            return -1;
        }
    }
    return (int)(esp_timer_get_time() - inicio);
}

static bool dht22_leer(float *temperatura, float *humedad)
{
    uint8_t d[5] = { 0 };
    bool ok = true;

    // Señal de inicio. Línea en bajo 1.5 ms y luego se libera.
    gpio_set_level(PIN_DHT, 0);
    esp_rom_delay_us(1500);

    // La respuesta y los 40 bits duran unos 5 ms. Se leen sin interrupciones para no perder
    // la medición de tiempo de cada bit.
    portENTER_CRITICAL(&dht_mux);
    gpio_set_level(PIN_DHT, 1);
    if (dht_esperar(0, 100) < 0 || dht_esperar(1, 100) < 0 || dht_esperar(0, 100) < 0) {
        ok = false;
    }
    for (int i = 0; ok && i < 40; i++) {
        if (dht_esperar(1, 80) < 0) {           // fin de los 50 µs en bajo
            ok = false;
            break;
        }
        int alto = dht_esperar(0, 100);         // 26 a 28 µs es un 0, 70 µs es un 1
        if (alto < 0) {
            ok = false;
            break;
        }
        d[i / 8] = (uint8_t)((d[i / 8] << 1) | (alto > 45 ? 1 : 0));
    }
    portEXIT_CRITICAL(&dht_mux);

    if (!ok || d[4] != (uint8_t)(d[0] + d[1] + d[2] + d[3])) {
        return false;
    }
    *humedad = ((d[0] << 8) | d[1]) / 10.0f;
    float t = (((d[2] & 0x7F) << 8) | d[3]) / 10.0f;
    *temperatura = (d[2] & 0x80) ? -t : t;
    return true;
}

/* ============================================================================================
 * Lógica de conteo, anulación y órdenes
 * ========================================================================================== */
static void cambiar_ocupacion(int cambio, const char *evento, const char *origen)
{
    BLOQUEAR();
    int antes = est.ocupacion;
    int nueva = antes + cambio;
    if (nueva < 0) nueva = 0;
    if (nueva > OCUPACION_MAXIMA) nueva = OCUPACION_MAXIMA;
    est.ocupacion = nueva;
    LIBERAR();

    if (nueva == antes) {
        registrar_evento_det(evento, "%s, sin cambio en el contador (limite %d)", origen, nueva);
    } else {
        registrar_evento_det(evento, "%s", origen);
    }
}

static void cambiar_anulacion(bool activar, const char *origen)
{
    BLOQUEAR();
    bool antes = est.anulacion;
    est.anulacion = activar;
    LIBERAR();
    if (antes != activar) {
        registrar_evento_det(activar ? "anulacion_activada" : "anulacion_desactivada", "%s", origen);
    }
}

static int capacidad_guardada(void)
{
    nvs_handle_t h;
    uint8_t valor = CAPACIDAD_INICIAL;
    if (nvs_open("capasense", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "capacidad", &valor);
        nvs_close(h);
    }
    if (valor < 1 || valor > CAPACIDAD_MAXIMA) {
        valor = CAPACIDAD_INICIAL;
    }
    return valor;
}

static void guardar_capacidad(int valor)
{
    nvs_handle_t h;
    if (nvs_open("capasense", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "capacidad", (uint8_t)valor);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void procesar_ordenes(void)
{
    orden_t o;
    while (xQueueReceive(cola_ordenes, &o, 0) == pdTRUE) {
        cJSON *r = cJSON_Parse(o.texto);
        const cJSON *cmd = cJSON_GetObjectItemCaseSensitive(r, "cmd");
        const cJSON *valor = cJSON_GetObjectItemCaseSensitive(r, "valor");

        if (!cJSON_IsString(cmd)) {
            registrar_evento_det("orden_invalida", "%.80s", o.texto);
        } else if (strcmp(cmd->valuestring, "anulacion") == 0 && cJSON_IsBool(valor)) {
            cambiar_anulacion(cJSON_IsTrue(valor), "orden remota");
        } else if (strcmp(cmd->valuestring, "capacidad") == 0 && cJSON_IsNumber(valor) &&
                   valor->valueint >= 1 && valor->valueint <= CAPACIDAD_MAXIMA) {
            BLOQUEAR();
            est.capacidad = valor->valueint;
            LIBERAR();
            guardar_capacidad(valor->valueint);
            registrar_evento_det("capacidad_cambiada", "orden remota, nueva capacidad %d", valor->valueint);
        } else if (strcmp(cmd->valuestring, "hora") == 0) {
            const cJSON *fecha = cJSON_GetObjectItemCaseSensitive(r, "fecha");
            int a = 0, me = 0, d = 0, h = 0, mi = 0, s = 0;
            if (cJSON_IsString(fecha) &&
                sscanf(fecha->valuestring, "%d-%d-%dT%d:%d:%d", &a, &me, &d, &h, &mi, &s) == 6 &&
                a >= 2000 && a <= 2099 && me >= 1 && me <= 12 && d >= 1 && d <= 31 &&
                h >= 0 && h <= 23 && mi >= 0 && mi <= 59 && s >= 0 && s <= 59 &&
                rtc_ajustar(a, me, d, h, mi, s)) {
                registrar_evento_det("hora_actualizada", "%.40s", fecha->valuestring);
            } else {
                registrar_evento("hora_no_actualizada");
            }
        } else if (strcmp(cmd->valuestring, "telemetria") == 0) {
            enviar_telemetria();
        } else {
            registrar_evento_det("orden_invalida", "%.40s", cmd->valuestring);
        }
        cJSON_Delete(r);
    }
}

/* ============================================================================================
 * Tarea de control (núcleo 1, cada 10 ms)
 * ========================================================================================== */
static void tarea_control(void *arg)
{
    antirrebote_t ab_barrera, ab_s2, ab_s3, ab_reed;
    antirrebote_iniciar(&ab_barrera, gpio_get_level(PIN_BARRERA));
    antirrebote_iniciar(&ab_s2, gpio_get_level(PIN_S2));
    antirrebote_iniciar(&ab_s3, gpio_get_level(PIN_S3));
    antirrebote_iniciar(&ab_reed, gpio_get_level(PIN_REED));

    uint32_t t_ultrasonico = 0;
    uint32_t t_telemetria = ms_ahora();
    uint32_t s3_inicio = 0;
    int lecturas_cerca = 0;
    int lecturas_lejos = 0;
    bool persona_presente = false;

    while (1) {
        uint32_t ahora = ms_ahora();

        // 1. Entrada con el HC-SR04, cada 100 ms.
        if (ahora - t_ultrasonico >= INTERVALO_ULTRASONICO_MS) {
            t_ultrasonico = ahora;
            int cm = distancia_cm();
            if (cm > 0 && cm <= DIST_ENTRADA_CM) {
                lecturas_lejos = 0;
                if (lecturas_cerca < LECTURAS_ENTRADA) {
                    lecturas_cerca++;
                }
                if (lecturas_cerca >= LECTURAS_ENTRADA && !persona_presente) {
                    persona_presente = true;
                    char origen[32];
                    snprintf(origen, sizeof(origen), "ultrasonico %d cm", cm);
                    BLOQUEAR();
                    bool barrera_cerrada = est.barrera_cerrada;
                    LIBERAR();
                    if (barrera_cerrada && !CONTAR_CON_BARRERA_CERRADA) {
                        // Alguien llegó con la sala llena y la barrera cerrada. No entra.
                        registrar_evento_det("entrada_rechazada", "%s, barrera cerrada", origen);
                    } else {
                        cambiar_ocupacion(+1, "entrada", origen);
                    }
                }
            } else {
                // Más de 15 cm o sin eco: el paso está libre. Se confirma con dos lecturas para
                // que una sola lectura falsa no cuente a la misma persona dos veces.
                lecturas_cerca = 0;
                if (lecturas_lejos < LECTURAS_ENTRADA) {
                    lecturas_lejos++;
                }
                if (lecturas_lejos >= LECTURAS_ENTRADA) {
                    persona_presente = false;
                }
            }
        }

        // 2. Salida con la barrera IR. Cuenta cuando el haz pasa de libre a tapado (30 ms).
        if (antirrebote(&ab_barrera, gpio_get_level(PIN_BARRERA), 3) &&
            ab_barrera.estable == BARRERA_TAPADA_NIVEL) {
            cambiar_ocupacion(-1, "salida", "barrera IR");
        }

        // 3. S2, anula o restaura la restricción de acceso.
        if (antirrebote(&ab_s2, gpio_get_level(PIN_S2), 3) && ab_s2.estable == 0) {
            BLOQUEAR();
            bool activar = !est.anulacion;
            LIBERAR();
            cambiar_anulacion(activar, "boton S2");
        }

        // 4. S3, corrige el conteo al soltarlo según el tiempo presionado.
        if (antirrebote(&ab_s3, gpio_get_level(PIN_S3), 3)) {
            if (ab_s3.estable == 0) {
                s3_inicio = ahora;
            } else if (ahora - s3_inicio >= S3_PULSACION_LARGA_MS) {
                cambiar_ocupacion(+1, "correccion_suma", "boton S3, pulsacion larga");
            } else {
                cambiar_ocupacion(-1, "correccion_resta", "boton S3, pulsacion corta");
            }
        }

        // 5. Puerta con el reed.
        if (antirrebote(&ab_reed, gpio_get_level(PIN_REED), 3)) {
            bool cerrada = (ab_reed.estable == PUERTA_CERRADA_NIVEL);
            BLOQUEAR();
            est.puerta_cerrada = cerrada;
            LIBERAR();
            registrar_evento(cerrada ? "puerta_cerrada" : "puerta_abierta");
        }

        // 6. Órdenes recibidas del suscriptor, a través del broker.
        procesar_ordenes();

        // 7. Semáforo, alarma y barrera.
        actualizar_salidas();

        // 8. Telemetría periódica.
        if (ahora - t_telemetria >= INTERVALO_TELEMETRIA_MS) {
            t_telemetria = ahora;
            enviar_telemetria();
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/* ============================================================================================
 * Tarea de ambiente (núcleo 1, cada 100 ms)
 * ========================================================================================== */
static void tarea_ambiente(void *arg)
{
    uint32_t inicio = ms_ahora();
    uint32_t t_pir = 0, t_sonido = 0, t_dht = 0, t_ldr = 0, t_voltaje = 0;

    uint32_t ultima_actividad = inicio;
    bool aviso_sin_actividad = false;
    bool hubo_aviso_sin_ocupacion = false;
    uint32_t ultimo_aviso_sin_ocupacion = 0;

    int ventanas_altas = 0, ventanas_bajas = 0;
    int fallas_dht = 0;
    bool dht_reportado = false;
    int temp_fuera = -1, hum_fuera = -1;        // -1 sin dato, 0 en rango, 1 fuera de rango
    int ldr_candidato = -1, ldr_repeticiones = 0;
    int fuente_anterior = -1;

    while (1) {
        uint32_t ahora = ms_ahora();

        // PIR, cada segundo, después de su tiempo de estabilización.
        if (ahora - t_pir >= INTERVALO_PIR_MS) {
            t_pir = ahora;
            bool listo = (ahora - inicio) >= PIR_ARRANQUE_MS;
            bool activo = listo && gpio_get_level(PIN_PIR) == 1;
            BLOQUEAR();
            bool listo_antes = est.pir_listo;
            est.pir_listo = listo;
            est.pir_activo = activo;
            if (activo) {
                est.pir_visto = true;
            }
            int ocupacion = est.ocupacion;
            LIBERAR();

            if (listo && !listo_antes) {
                ultima_actividad = ahora;
                registrar_evento("pir_listo");
            }
            if (listo && activo) {
                ultima_actividad = ahora;
                aviso_sin_actividad = false;
                // Verificación cruzada: movimiento con el contador en 0 (máximo un aviso cada 5 min).
                if (ocupacion == 0 && (!hubo_aviso_sin_ocupacion || ahora - ultimo_aviso_sin_ocupacion >= 300000)) {
                    hubo_aviso_sin_ocupacion = true;
                    ultimo_aviso_sin_ocupacion = ahora;
                    registrar_evento("actividad_sin_ocupacion");
                }
            } else if (listo && ocupacion > 0 && !aviso_sin_actividad &&
                       ahora - ultima_actividad >= PIR_SIN_ACTIVIDAD_MIN * 60000u) {
                // Verificación cruzada: personas contadas y ningún movimiento durante 10 min.
                aviso_sin_actividad = true;
                registrar_evento_det("ocupacion_sin_actividad", "%d min sin movimiento", PIR_SIN_ACTIVIDAD_MIN);
            }
        }

        // Sonido, ventana de 50 ms cada 2 s.
        if (ahora - t_sonido >= INTERVALO_SONIDO_MS) {
            t_sonido = ahora;
            int pp = sonido_pico_a_pico();
            BLOQUEAR();
            est.ruido_pp = pp;
            int exceso = pp - est.ruido_base;
            bool alto = est.ruido_alto;
            LIBERAR();
            if (exceso >= RUIDO_UMBRAL) {
                ventanas_altas++;
                ventanas_bajas = 0;
            } else {
                ventanas_bajas++;
                ventanas_altas = 0;
            }
            if (!alto && ventanas_altas >= RUIDO_VENTANAS) {
                BLOQUEAR(); est.ruido_alto = true; LIBERAR();
                registrar_evento_det("ruido_alto", "%d sobre la linea base", exceso);
            } else if (alto && ventanas_bajas >= RUIDO_VENTANAS) {
                BLOQUEAR(); est.ruido_alto = false; LIBERAR();
                registrar_evento("ruido_normal");
            }
        }

        // DHT22, cada 5 s. Si no responde 3 veces seguidas, se informa una sola vez.
        if (ahora - t_dht >= INTERVALO_DHT_MS) {
            t_dht = ahora;
            float t = 0.0f, h = 0.0f;
            if (dht22_leer(&t, &h)) {
                fallas_dht = 0;
                BLOQUEAR();
                est.dht_ok = true;
                est.temperatura = t;
                est.humedad = h;
                LIBERAR();
                if (dht_reportado) {
                    dht_reportado = false;
                    registrar_evento("dht22_restablecido");
                }
                int tf = (t < TEMP_MIN_C || t > TEMP_MAX_C) ? 1 : 0;
                int hf = (h < HUM_MIN_PCT || h > HUM_MAX_PCT) ? 1 : 0;
                if (tf != temp_fuera && (tf == 1 || temp_fuera == 1)) {
                    registrar_evento_det(tf ? "temperatura_fuera_de_rango" : "temperatura_en_rango", "%.1f C", t);
                }
                if (hf != hum_fuera && (hf == 1 || hum_fuera == 1)) {
                    registrar_evento_det(hf ? "humedad_fuera_de_rango" : "humedad_en_rango", "%.1f %%", h);
                }
                temp_fuera = tf;
                hum_fuera = hf;
            } else if (++fallas_dht == 3) {
                BLOQUEAR();
                est.dht_ok = false;
                LIBERAR();
                dht_reportado = true;
                registrar_evento("dht22_sin_respuesta");
            }
        }

        // LDR, cada 5 s. El cambio se confirma con dos lecturas iguales.
        if (ahora - t_ldr >= INTERVALO_LDR_MS) {
            t_ldr = ahora;
            int poca = (gpio_get_level(PIN_LDR_DO) == LDR_POCA_LUZ_NIVEL) ? 1 : 0;
            ldr_repeticiones = (poca == ldr_candidato) ? ldr_repeticiones + 1 : 0;
            ldr_candidato = poca;
            BLOQUEAR();
            bool antes = est.poca_luz;
            if (ldr_repeticiones >= 1 && (bool)poca != antes) {
                est.poca_luz = poca;
                LIBERAR();
                registrar_evento(poca ? "luz_baja" : "luz_normal");
            } else {
                LIBERAR();
            }
        }

        // Voltaje de la fuente del servo, cada 5 s, lejos de un movimiento del servo.
        if (FZ0430_CONECTADO && ahora - t_voltaje >= INTERVALO_VOLTAJE_MS &&
            ahora - ultimo_movimiento_servo_ms >= 1000) {
            t_voltaje = ahora;
            float v = voltaje_fuente();
            int nuevo;
            if (v < FUENTE_AUSENTE_V) {
                nuevo = FUENTE_SIN_ENERGIA;
            } else if (v < FUENTE_MIN_V) {
                nuevo = FUENTE_BAJA;
            } else if (fuente_anterior == FUENTE_BAJA && v < FUENTE_MIN_V + FUENTE_HISTERESIS_V) {
                nuevo = FUENTE_BAJA;
            } else {
                nuevo = FUENTE_CORRECTA;
            }
            BLOQUEAR();
            est.fuente_v = v;
            est.fuente = (estado_fuente_t)nuevo;
            LIBERAR();
            if (nuevo != fuente_anterior && (fuente_anterior != -1 || nuevo != FUENTE_CORRECTA)) {
                const char *nombre[3] = { "fuente_correcta", "fuente_baja", "fuente_sin_energia" };
                registrar_evento_det(nombre[nuevo], "%.2f V", v);
            }
            fuente_anterior = nuevo;
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* ============================================================================================
 * Tarea de envío (núcleo 0)
 * ========================================================================================== */
static void tarea_envio(void *arg)
{
    static mensaje_t m;
    const char *temas[2] = { TEMA_TELEMETRIA, TEMA_EVENTO };
    while (1) {
        xEventGroupWaitBits(grupo, BIT_MQTT, pdFALSE, pdTRUE, portMAX_DELAY);
        if (xQueuePeek(cola_envio, &m, pdMS_TO_TICKS(1000)) != pdTRUE) {
            continue;
        }
        int id = esp_mqtt_client_publish(cliente, temas[m.destino], m.texto, 0, m.qos, 0);
        if (id >= 0) {
            xQueueReceive(cola_envio, &m, 0);
            ESP_LOGI(TAG, "Publicado en %s -> %s", temas[m.destino], m.texto);
        } else {
            ESP_LOGW(TAG, "No se pudo publicar, se reintenta en 1 s");
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
}

/* ============================================================================================
 * WiFi y MQTT
 * ========================================================================================== */
static void publicar_estado(void)
{
    char texto[160];
    BLOQUEAR();
    snprintf(texto, sizeof(texto),
             "{\"device_id\":\"%s\",\"estado\":\"conectado\",\"ip\":\"%s\",\"capacidad\":%d,\"rtc_ok\":%s}",
             DEVICE_ID, ip_texto, est.capacidad, est.rtc_ok ? "true" : "false");
    LIBERAR();
    esp_mqtt_client_publish(cliente, TEMA_ESTADO, texto, 0, 1, 1);
}

static void mqtt_evento(void *arg, esp_event_base_t base, int32_t id, void *datos)
{
    esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)datos;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT conectado a %s", BROKER_URI);
        esp_mqtt_client_subscribe_single(cliente, TEMA_CMD, 1);
        publicar_estado();
        xEventGroupSetBits(grupo, BIT_MQTT);
        break;
    case MQTT_EVENT_DISCONNECTED:
        xEventGroupClearBits(grupo, BIT_MQTT);
        ESP_LOGW(TAG, "MQTT desconectado. Los eventos se guardan en la cola hasta reconectar");
        break;
    case MQTT_EVENT_DATA:
        if (e->current_data_offset == 0 && e->data_len == e->total_data_len &&
            e->topic_len == (int)strlen(TEMA_CMD) && strncmp(e->topic, TEMA_CMD, e->topic_len) == 0) {
            orden_t o;
            int n = e->data_len < (int)sizeof(o.texto) - 1 ? e->data_len : (int)sizeof(o.texto) - 1;
            memcpy(o.texto, e->data, n);
            o.texto[n] = '\0';
            ESP_LOGI(TAG, "Orden recibida: %s", o.texto);
            if (xQueueSend(cola_ordenes, &o, 0) != pdTRUE) {
                ESP_LOGW(TAG, "Cola de ordenes llena, se descarta");
            }
        }
        break;
    default:
        break;
    }
}

static void wifi_evento(void *arg, esp_event_base_t base, int32_t id, void *datos)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(grupo, BIT_WIFI);
        ESP_LOGW(TAG, "WiFi desconectado, reintentando");
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)datos;
        snprintf(ip_texto, sizeof(ip_texto), IPSTR, IP2STR(&ev->ip_info.ip));
        ESP_LOGI(TAG, "WiFi conectado, IP %s", ip_texto);
        xEventGroupSetBits(grupo, BIT_WIFI);
    }
}

static void red_iniciar(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_evento, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_evento, NULL, NULL));

    wifi_config_t wc = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASS,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);      // respuesta inmediata a las órdenes

    esp_mqtt_client_config_t mc = {
        .broker.address.uri = BROKER_URI,
        .credentials.client_id = DEVICE_ID,
        .session.keepalive = 15,
        .session.last_will = {
            .topic = TEMA_ESTADO,
            .msg = "{\"device_id\":\"" DEVICE_ID "\",\"estado\":\"desconectado\"}",
            .qos = 1,
            .retain = 1,
        },
        .network.reconnect_timeout_ms = 5000,
    };
    cliente = esp_mqtt_client_init(&mc);
    esp_mqtt_client_register_event(cliente, MQTT_EVENT_ANY, mqtt_evento, NULL);
    esp_mqtt_client_start(cliente);
}

/* ============================================================================================
 * Arranque
 * ========================================================================================== */
void app_main(void)
{
    esp_err_t r = nvs_flash_init();
    if (r == ESP_ERR_NVS_NO_FREE_PAGES || r == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        r = nvs_flash_init();
    }
    ESP_ERROR_CHECK(r);

    mutex = xSemaphoreCreateRecursiveMutex();
    mutex_evento = xSemaphoreCreateMutex();
    cola_envio = xQueueCreate(COLA_ENVIO_LARGO, sizeof(mensaje_t));
    cola_ordenes = xQueueCreate(4, sizeof(orden_t));
    grupo = xEventGroupCreate();

    est.capacidad = capacidad_guardada();
    est.fuente = FUENTE_CORRECTA;

    salidas_iniciar();
    entradas_iniciar();
    adc_iniciar();
    est.rtc_ok = rtc_iniciar();

    // Línea base del ruido: 1 s en silencio. Los tres LED encendidos indican que se está midiendo.
    semaforo(BRILLO_CON_LUZ, BRILLO_CON_LUZ, BRILLO_CON_LUZ);
    int suma = 0;
    for (int i = 0; i < 20; i++) {
        suma += sonido_pico_a_pico();
    }
    est.ruido_base = suma / 20;
    est.ruido_pp = est.ruido_base;
    semaforo(0, 0, 0);

    if (strstr(WIFI_SSID, "NOMBRE_DE_LA_RED") != NULL || strstr(BROKER_URI, "IP_DE_LA_COMPUTADORA") != NULL) {
        ESP_LOGE(TAG, "Falta escribir WIFI_SSID, WIFI_PASS o BROKER_URI. El sistema funciona sin red, "
                      "pero no publicara por MQTT");
    }

    registrar_evento_det("arranque", "capacidad %d, puerta %s, ruido base %d, rtc %s",
                         est.capacidad, est.puerta_cerrada ? "cerrada" : "abierta",
                         est.ruido_base, est.rtc_ok ? "si" : "no");

    red_iniciar();

    xTaskCreatePinnedToCore(tarea_envio, "envio", 6144, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(tarea_control, "control", 8192, NULL, 6, NULL, 1);
    xTaskCreatePinnedToCore(tarea_ambiente, "ambiente", 6144, NULL, 4, NULL, 1);
}
