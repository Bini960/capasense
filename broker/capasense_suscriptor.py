#!/usr/bin/env python3
"""
CapaSense · Suscriptor MQTT de la computadora del broker

Qué hace
  1. Se conecta al broker Mosquitto de la misma computadora (localhost:1883).
  2. Se suscribe a todos los temas del nodo (seccion30/equipo05/capasense/#).
  3. Muestra cada mensaje en pantalla y lo guarda en telemetria.csv o eventos.csv,
     en la misma carpeta de este archivo, con la hora de recepción, para comparar lo
     enviado con lo recibido.
  4. Revisa el número de secuencia de los eventos y avisa si falta alguno.
  5. Cuando el nodo se conecta, le envía la hora de esta computadora para ajustar el RTC.
     Por eso la computadora debe tener la zona horaria de Guatemala (UTC-06:00).
  6. Permite enviar órdenes al nodo escribiéndolas en la terminal.

Instalación (una sola vez)
  Windows        py -m pip install paho-mqtt
  macOS o Linux  python3 -m pip install paho-mqtt

Ejecución (con Mosquitto ya encendido)
  Windows        py capasense_suscriptor.py
  macOS o Linux  python3 capasense_suscriptor.py

Órdenes que se pueden escribir mientras corre
  anular            activa la anulación de la restricción de acceso
  restaurar         desactiva la anulación
  capacidad 5       cambia la capacidad máxima (1 a 25). En la demostración se usa 5
  hora              envía la hora actual de esta computadora al RTC del nodo
  telemetria        pide una telemetría inmediata
  salir             termina el programa
"""

import csv
import json
import os
import sys
from datetime import datetime

import warnings

import paho.mqtt.client as mqtt

warnings.filterwarnings("ignore", category=DeprecationWarning)

BROKER = "localhost"
PUERTO = 1883
TEMA_BASE = "seccion30/equipo05/capasense"
TEMA_CMD = TEMA_BASE + "/cmd"
CARPETA = os.path.dirname(os.path.abspath(__file__))

CAMPOS_TELEMETRIA = [
    "recibido", "device_id", "seq", "hora", "hora_valida", "uptime_s", "ocupacion", "capacidad",
    "porcentaje", "semaforo", "barrera", "anulacion", "alarma", "puerta", "pir_listo",
    "pir_actividad", "temperatura_c", "humedad_pct", "dht22_ok", "luz", "ruido_pp",
    "ruido_base", "ruido_alto", "fuente_v", "fuente", "eventos_en_cola", "eventos_perdidos",
]
CAMPOS_EVENTO = [
    "recibido", "device_id", "seq", "hora", "hora_valida", "uptime_s", "evento",
    "ocupacion", "capacidad", "detalle",
]

ultimo_seq_evento = {}


def ahora_texto():
    return datetime.now().strftime("%Y-%m-%dT%H:%M:%S")


def guardar_csv(nombre, campos, datos):
    ruta = os.path.join(CARPETA, nombre)
    nuevo = not os.path.exists(ruta)
    with open(ruta, "a", newline="", encoding="utf-8") as archivo:
        escritor = csv.DictWriter(archivo, fieldnames=campos, extrasaction="ignore")
        if nuevo:
            escritor.writeheader()
        escritor.writerow(datos)


def enviar_orden(cliente, orden):
    texto = json.dumps(orden)
    cliente.publish(TEMA_CMD, texto, qos=1)
    print(f"[{ahora_texto()}] Orden enviada a {TEMA_CMD}: {texto}")


def enviar_hora(cliente):
    enviar_orden(cliente, {"cmd": "hora", "fecha": ahora_texto()})


def al_conectar(cliente, datos_usuario, banderas, codigo):
    if codigo == 0:
        print(f"[{ahora_texto()}] Conectado al broker {BROKER}:{PUERTO}")
        cliente.subscribe(TEMA_BASE + "/#", qos=1)
        print(f"Suscrito a {TEMA_BASE}/#")
    else:
        print(f"No se pudo conectar al broker, codigo {codigo}")


def al_recibir(cliente, datos_usuario, mensaje):
    recibido = ahora_texto()
    tema = mensaje.topic
    try:
        datos = json.loads(mensaje.payload.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        print(f"[{recibido}] Mensaje no valido en {tema}: {mensaje.payload!r}")
        return
    datos["recibido"] = recibido

    if tema.endswith("/telemetria"):
        temp = datos.get("temperatura_c")
        temp_texto = "sin DHT22" if temp is None else f"{temp} C, {datos.get('humedad_pct')} %"
        volt = datos.get("fuente_v")
        fuente_texto = datos.get("fuente") if volt is None else f"{volt} V ({datos.get('fuente')})"
        print(f"[{recibido}] TELEMETRIA #{datos.get('seq')}  ocupacion {datos.get('ocupacion')}/"
              f"{datos.get('capacidad')} ({datos.get('semaforo')})  barrera {datos.get('barrera')}  "
              f"puerta {datos.get('puerta')}  PIR {datos.get('pir_actividad')}  {temp_texto}  "
              f"luz {datos.get('luz')}  ruido {datos.get('ruido_pp')}  fuente {fuente_texto}")
        guardar_csv("telemetria.csv", CAMPOS_TELEMETRIA, datos)

    elif tema.endswith("/evento"):
        nodo = datos.get("device_id", "?")
        seq = datos.get("seq")
        anterior = ultimo_seq_evento.get(nodo)
        if isinstance(seq, int) and anterior is not None and seq > anterior + 1:
            print(f"   AVISO: faltan {seq - anterior - 1} evento(s) entre el {anterior} y el {seq}")
        if isinstance(seq, int):
            ultimo_seq_evento[nodo] = seq
        detalle = f" ({datos['detalle']})" if datos.get("detalle") else ""
        print(f"[{recibido}] EVENTO #{seq} {datos.get('evento')}{detalle}  ocupacion "
              f"{datos.get('ocupacion')}/{datos.get('capacidad')}  hora del nodo {datos.get('hora')}")
        guardar_csv("eventos.csv", CAMPOS_EVENTO, datos)

    elif tema.endswith("/estado"):
        print(f"[{recibido}] ESTADO del nodo: {datos.get('estado')}  IP {datos.get('ip', '-')}")
        if datos.get("estado") == "conectado":
            enviar_hora(cliente)

    elif tema.endswith("/cmd"):
        pass    # eco de las órdenes que este mismo programa envía

    else:
        print(f"[{recibido}] {tema}: {datos}")


def crear_cliente():
    identificador = "capasense_suscriptor"
    try:
        # paho-mqtt 2.x
        return mqtt.Client(mqtt.CallbackAPIVersion.VERSION1, client_id=identificador)
    except AttributeError:
        # paho-mqtt 1.x
        return mqtt.Client(client_id=identificador)


def main():
    cliente = crear_cliente()
    cliente.on_connect = al_conectar
    cliente.on_message = al_recibir
    cliente.reconnect_delay_set(min_delay=1, max_delay=10)
    cliente.connect(BROKER, PUERTO, keepalive=30)
    cliente.loop_start()

    print("Ordenes: anular | restaurar | capacidad N | hora | telemetria | salir")
    try:
        for linea in sys.stdin:
            partes = linea.strip().lower().split()
            if not partes:
                continue
            if partes[0] == "salir":
                break
            elif partes[0] == "anular":
                enviar_orden(cliente, {"cmd": "anulacion", "valor": True})
            elif partes[0] == "restaurar":
                enviar_orden(cliente, {"cmd": "anulacion", "valor": False})
            elif partes[0] == "capacidad" and len(partes) == 2 and partes[1].isdigit():
                enviar_orden(cliente, {"cmd": "capacidad", "valor": int(partes[1])})
            elif partes[0] == "hora":
                enviar_hora(cliente)
            elif partes[0] == "telemetria":
                enviar_orden(cliente, {"cmd": "telemetria"})
            else:
                print("Orden no reconocida")
    except KeyboardInterrupt:
        pass
    finally:
        cliente.loop_stop()
        cliente.disconnect()
        print("Suscriptor detenido")


if __name__ == "__main__":
    main()
