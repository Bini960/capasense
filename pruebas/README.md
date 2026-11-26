# Programas de prueba del hardware

Cada componente de CapaSense se verificó con un programa independiente antes de integrar el firmware completo. Todos usan los mismos pines del firmware final. Muchos encienden un LED del semáforo según el resultado y escriben los valores en el monitor serie con una etiqueta propia.

Para usar un programa, crear un proyecto de ESP-IDF (por ejemplo con `idf.py create-project capasense`), reemplazar todo el contenido de `main/main.c` por el archivo elegido y cargarlo en la placa. Los programas del RTC, del ADC y del servo requieren los componentes `esp_driver_i2c`, `esp_adc` y `esp_driver_ledc` en `REQUIRES` de `main/CMakeLists.txt` (el archivo de `firmware/main` ya los incluye).

| Archivo | Programa | Pines | Qué verifica |
|---|---|---|---|
| [`01_leds.c`](01_leds.c) | LED del semáforo | D16, D17, D4 | Enciende cada LED durante 1 s en secuencia |
| [`02_buzzer.c`](02_buzzer.c) | Buzzer | D18 | Distingue entre nivel bajo, nivel alto y tono de 2 kHz para confirmar que el buzzer es pasivo |
| [`03_botones_buzzer.c`](03_botones_buzzer.c) | Pulsadores, LED y buzzer | D13, D23, D16, D17, D4, D18 | Cada pulsador y la combinación de ambos activan un LED y un tono distinto |
| [`04_ldr.c`](04_ldr.c) | Módulo LDR | D34 | Muestra el nivel de la salida digital con confirmación de 5 lecturas |
| [`05_sonido.c`](05_sonido.c) | Módulo de sonido | D35 | Calcula la línea base con 1 s de silencio y compara cada ventana de 50 ms contra ella |
| [`06_ultrasonico.c`](06_ultrasonico.c) | Ultrasónico HC-SR04 | D26, D27 | Mide la distancia cada 100 ms y la contrasta con una regla |
| [`07_pir.c`](07_pir.c) | PIR HC-SR501 | D32 | Espera la estabilización y muestra el movimiento detectado |
| [`08_barrera_nivel.c`](08_barrera_nivel.c) | Salida de la barrera IR | D33 | Comprueba con el haz libre que la salida sea de colector abierto y no entregue voltaje propio |
| [`09_barrera.c`](09_barrera.c) | Barrera infrarroja QT30CM | D33 | Registra el nivel con el haz libre y con el haz tapado |
| [`10_reed.c`](10_reed.c) | Interruptor magnético | D25 | Registra el cambio al acercar y alejar el imán |
| [`11_conteo_puerta_pir.c`](11_conteo_puerta_pir.c) | Conteo, puerta y PIR | D26, D27, D33, D25, D32 | Integra los cuatro sensores y muestra el conteo con el semáforo para una capacidad de prueba de 5 |
| [`12_servo.c`](12_servo.c) | Servo SG90 | D19, D13 | Alterna entre 0° y 90° cada 3 s con la fuente externa. El pulsador S2 pausa el movimiento |
| [`13_voltaje.c`](13_voltaje.c) | Sensor de voltaje FZ0430 | VP (GPIO36) | Promedia 64 lecturas y clasifica la fuente en correcta, baja, sin fuente o voltaje alto |
| [`14_fuente_servo.c`](14_fuente_servo.c) | Fuente y servo juntos | D19, D13, VP | Abre y cierra la barrera con S2 mientras vigila la fuente y omite la lectura durante el movimiento |
| [`15_rtc.c`](15_rtc.c) | RTC DS3231 | D21, D22 | Busca el dispositivo en el bus I2C, lee fecha y hora, comprueba que los segundos avancen y que la pila conserve la hora |
| [`16_dht22.c`](16_dht22.c) | DHT22 | D14 | Lee temperatura y humedad cada 3 s y distingue entre falta de respuesta, datos incompletos y suma de control incorrecta |

Los programas 12 y 13 corresponden al montaje definitivo, con la fuente externa de 5 V en los rieles J+ y J−. El programa 14 comprueba que, al desconectar esa fuente, el ESP32 sigue funcionando porque se alimenta por USB y el sistema informa la falla.
