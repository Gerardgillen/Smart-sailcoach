"""Small external MQTT connectivity test for the Azure-hosted broker.

Install the client library once:
    python -m pip install paho-mqtt

The script does not contain credentials. Configure them with environment
variables before running it:
    $env:MQTT_USERNAME = "..."
    $env:MQTT_PASSWORD = "..."

TLS is disabled by default because the broker listens on plain port 1883.
Enable it only when the broker is configured for TLS:
    $env:MQTT_TLS = "true"
    $env:MQTT_PORT = "8883"
"""

from __future__ import annotations

import json
import os
import ssl
import sys
import time
import uuid
from threading import Event

import paho.mqtt.client as mqtt


BROKER_HOST = os.getenv(
    "MQTT_HOST", "gerard-mqtt-11377.northeurope.azurecontainer.io"
)
BROKER_PORT = int(os.getenv("MQTT_PORT", "1883"))
MQTT_TOPIC = os.getenv("MQTT_TOPIC", "smartboat/telemetry").strip("/")
CLIENT_ID = os.getenv("MQTT_CLIENT_ID", f"smartboat-python-{uuid.uuid4().hex[:8]}")
KEEPALIVE_SECONDS = int(os.getenv("MQTT_KEEPALIVE", "60"))
TEST_DURATION_SECONDS = int(os.getenv("MQTT_TEST_DURATION", "30"))
USE_TLS = os.getenv("MQTT_TLS", "false").strip().lower() in {"1", "true", "yes"}
USERNAME = os.getenv("MQTT_USERNAME")
PASSWORD = os.getenv("MQTT_PASSWORD")
CA_CERTIFICATE = os.getenv("MQTT_CA_CERTIFICATE")

connected = Event()
connection_failed = Event()


def on_connect(
    client: mqtt.Client,
    _userdata: object,
    _flags: dict[str, int],
    reason_code: mqtt.ReasonCode,
    _properties: mqtt.Properties | None = None,
) -> None:
    """Subscribe after the broker accepts the connection."""
    if reason_code.is_failure:
        print(f"Broker rejected the connection: {reason_code}", file=sys.stderr)
        connection_failed.set()
        return

    print(f"Connected to {BROKER_HOST}:{BROKER_PORT}")
    result, _message_id = client.subscribe(MQTT_TOPIC, qos=1)
    if result != mqtt.MQTT_ERR_SUCCESS:
        print(f"Could not subscribe to {MQTT_TOPIC}: {mqtt.error_string(result)}")
        connection_failed.set()
        return

    print(f"Subscribed to {MQTT_TOPIC}")
    connected.set()


def on_message(
    _client: mqtt.Client,
    _userdata: object,
    message: mqtt.MQTTMessage,
) -> None:
    """Print received payloads so the external path can be verified."""
    try:
        payload: object = json.loads(message.payload.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        payload = message.payload.decode("utf-8", errors="replace")
    print(f"Received [{message.topic}]: {json.dumps(payload, default=str)}")


def on_disconnect(
    _client: mqtt.Client,
    _userdata: object,
    _disconnect_flags: object,
    reason_code: mqtt.ReasonCode,
    _properties: mqtt.Properties | None = None,
) -> None:
    if reason_code != mqtt.MQTT_ERR_SUCCESS:
        print(f"Disconnected unexpectedly: {reason_code}", file=sys.stderr)


def create_client() -> mqtt.Client:
    client = mqtt.Client(
        callback_api_version=mqtt.CallbackAPIVersion.VERSION2,
        client_id=CLIENT_ID,
        protocol=mqtt.MQTTv5,
    )
    client.on_connect = on_connect
    client.on_message = on_message
    client.on_disconnect = on_disconnect

    if USERNAME is not None:
        client.username_pw_set(USERNAME, PASSWORD or "")

    if USE_TLS:
        if CA_CERTIFICATE:
            client.tls_set(
                ca_certs=CA_CERTIFICATE,
                cert_reqs=ssl.CERT_REQUIRED,
                tls_version=ssl.PROTOCOL_TLS_CLIENT,
            )
        else:
            client.tls_set(
                cert_reqs=ssl.CERT_REQUIRED,
                tls_version=ssl.PROTOCOL_TLS_CLIENT,
            )
    return client


def main() -> int:
    if not MQTT_TOPIC:
        print("MQTT_TOPIC must not be empty.", file=sys.stderr)
        return 2
    if USE_TLS and BROKER_PORT == 1880:
        print(
            "Warning: TLS is enabled on port 1880; verify that this is the "
            "broker's TLS listener.",
            file=sys.stderr,
        )

    client = create_client()
    try:
        print(
            f"Connecting to {BROKER_HOST}:{BROKER_PORT} "
            f"(TLS={'on' if USE_TLS else 'off'}, client_id={CLIENT_ID})"
        )
        client.connect(BROKER_HOST, BROKER_PORT, KEEPALIVE_SECONDS)
        client.loop_start()

        if not connected.wait(timeout=10):
            if connection_failed.is_set():
                return 1
            print("Timed out waiting for the broker connection.", file=sys.stderr)
            return 1

        test_payload = {
            "source": "python-external-test",
            "timestamp_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
            "message": "External MQTT connection test",
        }
        result = client.publish(MQTT_TOPIC, json.dumps(test_payload), qos=1)
        if result.rc != mqtt.MQTT_ERR_SUCCESS:
            print(f"Publish failed: {mqtt.error_string(result.rc)}", file=sys.stderr)
            return 1
        print(f"Published test message to {MQTT_TOPIC}")
        print(f"Listening for messages for {TEST_DURATION_SECONDS} seconds...")
        time.sleep(TEST_DURATION_SECONDS)
        return 0
    except (OSError, ValueError) as error:
        print(f"MQTT connection test failed: {error}", file=sys.stderr)
        return 1
    finally:
        if client.is_connected():
            client.disconnect()
        client.loop_stop()


if __name__ == "__main__":
    raise SystemExit(main())