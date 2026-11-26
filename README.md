# CapaSense

Sistema IoT de control de capacidad para salas de espera. Un ESP32 cuenta las personas que entran y salen, controla el acceso con un semáforo, una alarma sonora y una barrera, y envía los datos por MQTT a AWS IoT Core, Amazon DynamoDB y Amazon CloudWatch.

Sitio del proyecto: https://bini960.github.io/capasense/

## Descripción

### Objetivo

CapaSense está pensado para la sala de espera de un centro de salud de atención primaria. El objetivo es que el personal sepa en todo momento cuántas personas hay dentro, evitar que se supere la capacidad definida y conservar un historial de ocupación y de condiciones del ambiente. El sistema solo cuenta personas. No usa cámaras ni identifica a nadie.

### Qué hace

- Cuenta entradas con un sensor ultrasónico HC-SR04 y salidas con una barrera infrarroja QT30CM. La capacidad inicial es de 20 personas y puede cambiarse entre 1 y 25.
- Muestra la ocupación con un semáforo de tres LED. Verde por debajo del 80 %, amarillo del 80 % al 99 % y rojo al llegar a la capacidad.
- Al llegar a la capacidad suena un buzzer y un servo SG90 cierra la barrera. El personal puede anular la restricción con un pulsador y corregir el conteo con otro.
- Lee la puerta con un interruptor magnético y la actividad con un sensor PIR, que se usa para contrastar el conteo. Mide temperatura y humedad con un DHT22, la luz con un módulo LDR, el ruido con un módulo de sonido y el voltaje de la fuente del servo con un sensor FZ0430. Un RTC DS3231 aporta la hora y la fecha.
- Resuelve el control en el ESP32, sin depender de Internet. Si se pierde la conexión, los eventos se guardan en una cola de 40 mensajes y se publican al reconectar.
- Publica telemetría cada 10 segundos, eventos y estado en formato JSON por MQTT, y recibe órdenes por el tema `cmd` para anular la restricción, cambiar la capacidad, ajustar la hora y pedir una telemetría inmediata.
- Una computadora con Windows ejecuta Mosquitto como broker local y reenvía los mensajes a AWS IoT Core con un puente MQTT sobre TLS y certificado X.509. En la misma computadora, un suscriptor en Python muestra los mensajes, guarda copias en CSV y envía órdenes.
- En AWS, reglas de IoT guardan la telemetría y los eventos en DynamoDB y envían métricas y registros a CloudWatch. Un dashboard muestra la ocupación, la temperatura, la humedad, la fuente y los últimos eventos, y una alarma indica cuándo la sala está llena.

### Arquitectura

```
Edge Computing   ESP32 con sensores y actuadores
      |  Wi-Fi 2.4 GHz, MQTT, puerto 1883
      v
Fog Computing    Computadora con Windows, Mosquitto y suscriptor en Python
      |  puente MQTT sobre TLS, puerto 8883, certificado X.509
      v
Cloud Computing  AWS IoT Core, DynamoDB y CloudWatch (us-east-2)
```

El control de acceso se ejecuta en el Edge, el Fog conecta la red local con AWS y el Cloud guarda el historial y lo muestra en un dashboard.

### Alcance

Es un prototipo a escala, montado en una maqueta. No está instalado en un centro de salud ni se probó con personas reales en una sala de espera.

## Dónde encontrar la información

| Se busca | Dónde está |
|---|---|
| Explicación completa con imágenes, tablas y resultados | Sitio del proyecto, [index.html](index.html) |
| Documentación técnica en PDF | [docs/CapaSense_Documentacion_Tecnica.pdf](docs/CapaSense_Documentacion_Tecnica.pdf) |
| Firmware del ESP32 | [firmware/main/main.c](firmware/main/main.c) |
| Configuración de Mosquitto y el bridge hacia AWS | [broker/capasense.conf](broker/capasense.conf) |
| Suscriptor en Python | [broker/capasense_suscriptor.py](broker/capasense_suscriptor.py) |
| Programas de prueba de cada componente | [pruebas/](pruebas/) y su [README](pruebas/README.md) |
| Código con resaltado de sintaxis | [codigo.html](codigo.html) |
| Temas MQTT, formato de los mensajes y órdenes | Secciones Mensajes y AWS del sitio |

## Estructura del repositorio

```
capasense/
├── index.html, codigo.html   sitio del proyecto (GitHub Pages)
├── assets/                   estilos e imágenes del sitio
├── docs/                     documentación técnica en PDF
├── firmware/                 proyecto de ESP-IDF para el ESP32
│   ├── CMakeLists.txt
│   └── main/                 main.c, CMakeLists.txt e idf_component.yml
├── broker/                   computadora del broker
│   ├── capasense.conf        Mosquitto, broker local y bridge hacia AWS IoT Core
│   └── capasense_suscriptor.py
├── pruebas/                  16 programas de prueba del hardware
├── LICENSE                   licencia MIT
└── README.md
```

## Cómo usarlo

### Firmware

Requiere ESP-IDF 6.0.2 y un ESP32 DevKit con los componentes conectados según la documentación.

1. Abrir `firmware/main/main.c` y escribir `WIFI_SSID`, `WIFI_PASS` y `BROKER_URI`. `BROKER_URI` lleva la dirección IP de la computadora que ejecuta Mosquitto, por ejemplo `mqtt://192.168.0.10:1883`.
2. El ESP32 y esa computadora deben estar en la misma red Wi-Fi de 2.4 GHz.
3. Desde la carpeta `firmware`, ejecutar `idf.py set-target esp32` y después `idf.py build flash monitor`. La primera compilación descarga `espressif/mqtt` y `espressif/cjson`, por lo que necesita Internet.

### Computadora del broker

1. Instalar Mosquitto 2.x y copiar `broker/capasense.conf` a su carpeta de configuración.
2. Reemplazar `PUNTO_DE_ENLACE` por el endpoint de datos de AWS IoT Core y ajustar las rutas de `bridge_cafile`, `bridge_certfile` y `bridge_keyfile` a los archivos del certificado de la cosa.
3. Iniciar Mosquitto con ese archivo de configuración.
4. Instalar la biblioteca con `python -m pip install paho-mqtt` y ejecutar `python capasense_suscriptor.py`. El suscriptor guarda `telemetria.csv` y `eventos.csv` junto al script y permite escribir órdenes en la terminal.

### Programas de prueba

Cada archivo de `pruebas/` reemplaza el contenido de `main/main.c` de un proyecto de ESP-IDF y verifica un componente. La lista está en [pruebas/README.md](pruebas/README.md).

## Seguridad

El repositorio no incluye certificados, llaves privadas, claves de acceso ni datos de la red. El archivo `.gitignore` excluye certificados, llaves y archivos CSV. Los datos de red y el endpoint del código aparecen como marcadores. El tramo entre el ESP32 y Mosquitto usa MQTT sin cifrado ni credenciales y debe usarse solo en una red privada.

## Tecnologías

C, ESP-IDF 6.0.2, FreeRTOS, MQTT, JSON, Mosquitto 2.x, Python 3 con paho-mqtt, AWS IoT Core, IAM, DynamoDB y CloudWatch.

## Autoría

Proyecto del curso Internet of Things de la Universidad del Valle de Guatemala, 2026.

- Andrés Castro Morales, quien configuró la integración con AWS.
- Estuardo García de León.

## Licencia

El código se publica con licencia MIT. El texto completo está en [LICENSE](LICENSE).
