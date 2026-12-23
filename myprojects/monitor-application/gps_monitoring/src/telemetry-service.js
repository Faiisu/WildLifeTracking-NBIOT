import { join } from "node:path";
import mqtt from "mqtt";
import {
  DEFAULT_CELL_GEO_CONFIG,
  DEFAULT_DATABASE_CONFIG,
  formatErrorMessage,
  publicCellGeoConfig,
  publicDatabaseConfig,
  publicMqttConfig,
  validateCellGeoConfig,
  validateDatabaseConfig,
  validateMqttConfig,
  writeJsonAtomic,
} from "./config.js";
import { CellGeolocator, testCellGeolocation } from "./cell-geolocation.js";
import {
  extractInspectorPreview,
  generateRecordId,
  isCellReportPayload,
  isPlainObject,
  isUnifiedPayload,
  validateLocation,
  validateUnifiedEnvelope,
} from "./payload.js";
import { PostgresLocationStore, SqliteLocationStore, testPostgresConnection } from "./storage.js";

export const MAX_MEMORY_HISTORY = 5_000;
export const MAX_INSPECTOR_MESSAGES = 200;
const MAX_RAW_PREVIEW_CHARS = 4_096;

export function testMqttConnection(config, connect = mqtt.connect) {
  const testClientId = `${config.clientId.slice(0, 100)}-test-${Math.random().toString(36).slice(2, 10)}`;
  const client = connect(`${config.protocol}://${config.host}:${config.port}`, {
    clientId: testClientId,
    clean: true,
    reconnectPeriod: 0,
    connectTimeout: 15_000,
    username: config.username || undefined,
    password: config.password || undefined,
    rejectUnauthorized: config.rejectUnauthorized,
  });

  return new Promise((resolve, reject) => {
    let complete = false;
    const finish = (error) => {
      if (complete) return;
      complete = true;
      clearTimeout(timeout);
      client.removeAllListeners();
      client.end(true);
      if (error) reject(error);
      else resolve({ ok: true, message: "MQTT connection succeeded." });
    };
    const timeout = setTimeout(() => finish(new Error("MQTT connection timed out")), 15_500);
    client.once("connect", () => finish());
    client.once("error", (error) => finish(new Error(`MQTT connection failed: ${error.message}`)));
  });
}

export class LocationService {
  constructor(
    config,
    history,
    databaseConfig = DEFAULT_DATABASE_CONFIG,
    database = new PostgresLocationStore(databaseConfig),
    localStore = null,
    cellGeoConfig = DEFAULT_CELL_GEO_CONFIG,
    cellGeolocator = null,
    options = {},
  ) {
    this.dataDir = options.dataDir || "";
    this.configFile = options.configFile || (this.dataDir ? join(this.dataDir, "mqtt-config.json") : "");
    this.databaseConfigFile = options.databaseConfigFile || (this.dataDir ? join(this.dataDir, "postgres-config.json") : "");
    this.cellGeoConfigFile = options.cellGeoConfigFile || (this.dataDir ? join(this.dataDir, "cell-geo-config.json") : "");
    this.mqttConnect = options.mqttConnect || mqtt.connect;

    this.config = config;
    this.history = Array.isArray(history) ? history : [];
    this.messages = [];
    this.client = null;
    this.listeners = new Set();
    this.listenerHeartbeats = new Map();
    this.state = "disconnected";
    this.lastError = "";
    this.invalidMessages = 0;

    this.databaseConfig = databaseConfig;
    this.database = database;
    this.localStore = localStore || new SqliteLocationStore(join(this.dataDir || ".", "locations.sqlite"));
    this.cellGeoConfig = cellGeoConfig;
    this.cellGeolocator = cellGeolocator || new CellGeolocator(cellGeoConfig, { cacheDir: this.dataDir || null });
  }

  deviceCount() {
    const ids = new Set();
    for (const point of this.history) {
      ids.add(point.deviceId || "unknown");
    }
    return ids.size;
  }

  status() {
    return {
      state: this.state,
      lastError: this.lastError,
      invalidMessages: this.invalidMessages,
      pointsStored: this.history.length,
      deviceCount: this.deviceCount(),
      inspectorCount: this.messages.length,
      inspectorErrors: this.messages.filter((entry) => entry.status === "error").length,
      database: this.database.status(),
      databaseConfig: publicDatabaseConfig(this.databaseConfig),
      cellGeo: this.cellGeolocator.status(),
      cellGeoConfig: publicCellGeoConfig(this.cellGeoConfig),
      config: publicMqttConfig(this.config),
    };
  }

  addListener(response, heartbeat = null) {
    this.listeners.add(response);
    if (heartbeat) {
      this.listenerHeartbeats.set(response, heartbeat);
    }
  }

  removeListener(response) {
    const heartbeat = this.listenerHeartbeats.get(response);
    if (heartbeat) {
      clearInterval(heartbeat);
      this.listenerHeartbeats.delete(response);
    }
    this.listeners.delete(response);
  }

  closeListeners() {
    for (const response of Array.from(this.listeners)) {
      this.removeListener(response);
      try {
        response.end();
      } catch {
        // Ignore already-closed stream
      }
    }
  }

  broadcast(type, data) {
    const event = `event: ${type}\ndata: ${JSON.stringify(data)}\n\n`;
    for (const response of this.listeners) {
      response.write(event);
    }
  }

  setState(state, lastError = "") {
    this.state = state;
    this.lastError = lastError;
    this.broadcast("status", this.status());
  }

  recordInspectorMessage(entry) {
    this.messages.push(entry);
    if (this.messages.length > MAX_INSPECTOR_MESSAGES) {
      this.messages.shift();
    }
    this.broadcast("mqtt-message", entry);
  }

  getLocations({ limit = 500, deviceId = "", source = "" } = {}) {
    const normalizedLimit = Number.isFinite(limit) ? Math.min(Math.max(limit, 1), MAX_MEMORY_HISTORY) : 500;
    const normalizedDevice = String(deviceId || "").trim();
    const normalizedSource = String(source || "").trim().toLowerCase();

    let items = this.history;
    if (normalizedDevice) {
      items = items.filter((item) => (item.deviceId || "unknown") === normalizedDevice);
    }
    if (normalizedSource) {
      items = items.filter((item) => (item.source || "gnss").toLowerCase() === normalizedSource);
    }
    return items.slice(-normalizedLimit);
  }

  getMessages({ limit = 100, status = "" } = {}) {
    const normalizedLimit = Number.isFinite(limit) ? Math.min(Math.max(limit, 1), MAX_INSPECTOR_MESSAGES) : 100;
    const normalizedStatus = String(status || "").trim().toLowerCase();

    let items = this.messages;
    if (normalizedStatus === "plotted" || normalizedStatus === "error") {
      items = items.filter((entry) => entry.status === normalizedStatus);
    }
    return items.slice(-normalizedLimit);
  }

  async saveConfig(input) {
    this.config = validateMqttConfig(input, this.config);
    this.databaseConfig = validateDatabaseConfig(input, this.databaseConfig);

    if (input && typeof input === "object" && (input.cellGeoProvider !== undefined || input.provider !== undefined)) {
      this.cellGeoConfig = validateCellGeoConfig(input, this.cellGeoConfig);
      if (this.cellGeoConfigFile) {
        await writeJsonAtomic(this.cellGeoConfigFile, this.cellGeoConfig);
      }
      this.cellGeolocator.configure(this.cellGeoConfig);
    }

    if (this.configFile) {
      await writeJsonAtomic(this.configFile, this.config);
    }
    if (this.databaseConfigFile) {
      await writeJsonAtomic(this.databaseConfigFile, this.databaseConfig);
    }
    await this.database.configure(this.databaseConfig);
    this.connect();
    return this.status();
  }

  async testMqtt(input) {
    return testMqttConnection(validateMqttConfig(input, this.config), this.mqttConnect);
  }

  async testDatabase(input) {
    return testPostgresConnection(validateDatabaseConfig(input, this.databaseConfig));
  }

  async testCellGeo(input) {
    return testCellGeolocation(validateCellGeoConfig(input, this.cellGeoConfig), {
      cacheDir: this.dataDir || null,
    });
  }

  async resolvePayload(parsed, topic) {
    if (!isPlainObject(parsed)) {
      throw new Error("Payload must be a JSON object");
    }

    if (isUnifiedPayload(parsed)) {
      const envelope = validateUnifiedEnvelope(parsed);
      if (envelope.gnss !== null) {
        return validateLocation(parsed, topic);
      }
      if (envelope.lte !== null) {
        return this.cellGeolocator.resolve(envelope.lte, topic, {
          deviceId: envelope.deviceId,
          source: envelope.source || "lte",
          uptimeMs: envelope.uptimeMs,
        });
      }
      throw new Error("Unified payload contains neither gnss nor lte data");
    }

    if (isCellReportPayload(parsed)) {
      return this.cellGeolocator.resolve(parsed, topic, { deviceId: "", source: "lte" });
    }

    return validateLocation(parsed, topic);
  }

  async handleMqttMessage(topic, payload) {
    const receivedAt = new Date().toISOString();
    const rawText = typeof payload === "string" ? payload : payload.toString("utf8");
    const rawPreview = rawText.length > MAX_RAW_PREVIEW_CHARS
      ? `${rawText.slice(0, MAX_RAW_PREVIEW_CHARS)}…`
      : rawText;

    let parsed = null;
    let preview = { deviceId: "", source: "", uptimeMs: null, gnss: null, lte: null };

    try {
      try {
        parsed = JSON.parse(rawText);
      } catch {
        throw new Error("Payload is not valid JSON");
      }

      preview = extractInspectorPreview(parsed);
      const location = await this.resolvePayload(parsed, topic);

      this.localStore.insert(location);
      try {
        await this.database.insert(location);
      } catch (error) {
        console.error(`PostgreSQL insert failed: ${formatErrorMessage(error)}`);
      }

      this.history.push(location);
      if (this.history.length > MAX_MEMORY_HISTORY) {
        this.history.shift();
      }
      this.lastError = "";

      this.recordInspectorMessage({
        id: generateRecordId(),
        receivedAt,
        topic,
        status: "plotted",
        deviceId: location.deviceId || preview.deviceId,
        source: location.source || preview.source,
        uptimeMs: location.uptimeMs ?? preview.uptimeMs,
        gnss: preview.gnss,
        lte: location.lte || preview.lte,
        locationId: location.id,
        coords: { lat: location.lat, lon: location.lon, acc: location.acc },
        error: "",
        raw: rawPreview,
      });

      this.broadcast("location", location);
      this.broadcast("status", this.status());
      return location;
    } catch (error) {
      const errorMessage = formatErrorMessage(error);
      this.invalidMessages += 1;
      this.lastError = `Ignored message: ${errorMessage}`;

      this.recordInspectorMessage({
        id: generateRecordId(),
        receivedAt,
        topic,
        status: "error",
        deviceId: preview.deviceId,
        source: preview.source,
        uptimeMs: preview.uptimeMs,
        gnss: preview.gnss,
        lte: preview.lte,
        locationId: null,
        coords: null,
        error: errorMessage,
        raw: rawPreview,
      });

      this.broadcast("status", this.status());
      console.warn(`Ignored MQTT message on ${topic}: ${errorMessage}`);
      return null;
    }
  }

  async clearHistory() {
    this.localStore.clear();
    this.history.length = 0;
    try {
      await this.database.clear();
    } catch (error) {
      console.error(`PostgreSQL clear failed: ${formatErrorMessage(error)}`);
    }
    this.broadcast("history-cleared", {});
    this.broadcast("status", this.status());
    return this.status();
  }

  clearMessages() {
    this.messages.length = 0;
    this.broadcast("messages-cleared", {});
    this.broadcast("status", this.status());
    return this.status();
  }

  connect() {
    if (this.client) {
      this.client.removeAllListeners();
      this.client.end(true);
      this.client = null;
    }

    const config = this.config;
    this.setState("connecting");
    const url = `${config.protocol}://${config.host}:${config.port}`;
    const options = {
      clientId: config.clientId,
      clean: true,
      reconnectPeriod: 5_000,
      connectTimeout: 15_000,
      username: config.username || undefined,
      password: config.password || undefined,
      rejectUnauthorized: config.rejectUnauthorized,
    };

    this.client = this.mqttConnect(url, options);
    this.client.on("connect", () => {
      this.client.subscribe(config.topic, { qos: config.qos }, (error) => {
        if (error) {
          this.setState("error", `Subscribe failed: ${error.message}`);
          return;
        }
        this.setState("connected");
        console.log(`MQTT connected; subscribed to ${config.topic}`);
      });
    });
    this.client.on("reconnect", () => this.setState("connecting"));
    this.client.on("offline", () => this.setState("disconnected"));
    this.client.on("error", (error) => {
      this.setState("error", error.message);
      console.error(`MQTT error: ${error.message}`);
    });
    this.client.on("message", async (topic, payload) => {
      await this.handleMqttMessage(topic, payload);
    });
  }

  disconnect() {
    if (this.client) {
      this.client.removeAllListeners();
      this.client.end(true);
      this.client = null;
    }
    this.setState("disconnected");
  }
}
