# Local MQTT TLS CA Certificate

Place your MQTT broker root CA certificate here as `ca-cert.pem` before building:

```bash
cp ../gps_mqtt_tracker/credentials/ca-cert.pem credentials/ca-cert.pem
```

`credentials/ca-cert.pem` is ignored by Git and must never be committed.
