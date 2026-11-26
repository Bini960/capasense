# CapaSense

Sistema IoT de control de capacidad para salas de espera. Un ESP32 cuenta las personas que entran y salen, controla el acceso con un semáforo, una alarma sonora y una barrera, y envía los datos por MQTT a AWS IoT Core, Amazon DynamoDB y Amazon CloudWatch.

Sitio del proyecto: https://bini960.github.io/capasense/

![Maqueta de CapaSense](assets/img/maqueta-fachada.png)

## Qué hace

- Cuenta entradas con un sensor ultrasónico y salidas con una barrera infrarroja. La capacidad inicial es de 20 personas y se puede cambiar entre 1 y 25.
- Muestra la ocupación con un semáforo. Verde por debajo del 80 %, amarillo del 80 % al 99 % y rojo al llegar a la capacidad.
- Al llegar a la capacidad suena un buzzer y un servo cierra la barrera. El personal puede anular la restricción con un pulsador.
- Lee puerta, actividad, temperatura, humedad, luz, ruido, hora y voltaje de la fuente del servo. Son diez señales de entrada y tres salidas físicas.
- Funciona sin Internet. Los eventos se guardan en una cola de 40 mensajes y se publican al reconectar.
- Publica telemetría cada 10 s, eventos y estado en JSON por MQTT, y recibe órdenes por el tema `cmd`.

## Arquitectura

```
ESP32 (borde)  --Wi-Fi, MQTT 1883-->  Computadora con Mosquitto y suscriptor (niebla)
                                         |  puente MQTT sobre TLS, puerto 8883, certificado X.509
                                         v
                                   AWS IoT Core (nube, us-east-2)
                                         |  reglas
                                         +--> DynamoDB (telemetría y eventos)
                                         +--> CloudWatch (métricas, registros, alarma y panel)
```

El proyecto no usó una Raspberry Pi. Una computadora con Windows y Mosquitto hace de nivel de niebla.

![Panel de CloudWatch](assets/img/panel-cloudwatch.png)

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
│   ├── capasense.conf        Mosquitto, broker local y puente hacia AWS IoT Core
│   └── capasense_suscriptor.py
└── pruebas/                  16 programas de prueba del hardware
```

## Cómo usarlo

### Firmware

Requiere ESP-IDF 6.0.2 y un ESP32 DevKit con los componentes conectados según la documentación.

1. Abrir `firmware/main/main.c` y escribir `WIFI_SSID`, `WIFI_PASS` y `BROKER_URI`. `BROKER_URI` lleva la dirección IP de la computadora que ejecuta Mosquitto, por ejemplo `mqtt://192.168.0.10:1883`.
2. El ESP32 y esa computadora deben estar en la misma red Wi-Fi de 2.4 GHz.
3. Desde la carpeta `firmware`, ejecutar `idf.py set-target esp32` y después `idf.py build flash monitor`. La primera compilación descarga `espressif/mqtt` y `espressif/cjson`, por lo que necesita Internet.

### Computadora del broker

1. Instalar Mosquitto 2.x y copiar `broker/capasense.conf` a su carpeta de configuración.
2. Reemplazar `PUNTO_DE_ENLACE` por el punto de enlace de datos de AWS IoT Core y ajustar las rutas de `bridge_cafile`, `bridge_certfile` y `bridge_keyfile` a los archivos del certificado de la cosa.
3. Iniciar Mosquitto con ese archivo de configuración.
4. Instalar la biblioteca con `python -m pip install paho-mqtt` y ejecutar `python capasense_suscriptor.py`. El suscriptor guarda `telemetria.csv` y `eventos.csv` junto al script y permite escribir órdenes en la terminal.

### Programas de prueba

Cada archivo de `pruebas/` reemplaza el contenido de `main/main.c` de un proyecto de ESP-IDF y verifica un componente. La lista está en [pruebas/README.md](pruebas/README.md).

## Seguridad

El repositorio no incluye certificados, llaves privadas, claves de acceso ni datos de la red. El archivo `.gitignore` excluye certificados, llaves y archivos CSV. Los datos de red y el punto de enlace del código aparecen como marcadores. El tramo entre el ESP32 y Mosquitto usa MQTT sin cifrado ni credenciales y debe usarse solo en una red privada.

## Tecnologías

C, ESP-IDF 6.0.2, FreeRTOS, MQTT, JSON, Mosquitto 2.x, Python 3 con paho-mqtt, AWS IoT Core, IAM, DynamoDB y CloudWatch.

## Autoría

Proyecto del curso Internet of Things de la Universidad del Valle de Guatemala, 2026.

- Andrés Castro Morales, quien configuró la integración con AWS.
- Estuardo García de León.

## Licencia

El código se publica con licencia MIT. El texto completo está en [LICENSE](LICENSE).
