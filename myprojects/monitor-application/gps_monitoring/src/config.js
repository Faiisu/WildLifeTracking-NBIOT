import { mkdir, readFile, rename, writeFile } from "node:fs/promises";
import { dirname } from "node:path";

export const CELL_GEO_PROVIDERS = Object.freeze([
  "none",
  "unwiredlabs",
  "google",
  "nrfcloud",
  "opencellid_local",
]);

export const DEFAULT_CELL_GEO_ENDPOINTS = Object.freeze({
  unwiredlabs: "https://us1.unwiredlabs.com/v2/process.php",
  google: "https://www.googleapis.com/geolocation/v1/geolocate",
  nrfcloud: "https://api.nrfcloud.com/v1/location/ground-fix",
});

export const DEFAULT_MQTT_CONFIG = Object.freeze({
  protocol: "mqtt",
  host: "broker.hivemq.com",
  port: 1883,
  topic: "test/nrf91/#",
  clientId: "gps-monitoring-web",
  username: "",
  password: "",
  qos: 1,
  rejectUnauthorized: true,
});

export const DEFAULT_DATABASE_CONFIG = Object.freeze({
  host: "",
  port: 5432,
  database: "",
  username: "",
  password: "",
  ssl: true,
});

export const DEFAULT_CELL_GEO_CONFIG = Object.freeze({
  provider: "none",
  apiKey: "",
  endpoint: "",
  localDbPath: "",
});

export function envCellGeoConfig() {
  const provider = String(process.env.CELL_GEO_PROVIDER || "").trim().toLowerCase();
  if (!provider) return { ...DEFAULT_CELL_GEO_CONFIG };
  return {
    provider,
    apiKey: String(process.env.CELL_GEO_API_KEY || ""),
    endpoint: String(process.env.CELL_GEO_ENDPOINT || "").trim(),
    localDbPath: String(process.env.CELL_GEO_DB_PATH || "").trim(),
  };
}

export function validateMqttConfig(input, previous = DEFAULT_MQTT_CONFIG) {
  if (!input || Array.isArray(input) || typeof input !== "object") {
    throw new Error("Configuration must be a JSON object");
  }

  const protocol = String(input.protocol || "").toLowerCase();
  if (!["mqtt", "mqtts", "ws", "wss"].includes(protocol)) {
    throw new Error("Protocol must be mqtt, mqtts, ws, or wss");
  }

  const host = String(input.host || "").trim();
  if (!host || host.length > 253 || /[\s/:]/.test(host)) {
    throw new Error("Host must be a hostname or IP address without a scheme or port");
  }

  const port = Number(input.port);
  if (!Number.isInteger(port) || port < 1 || port > 65535) {
    throw new Error("Port must be an integer from 1 to 65535");
  }

  const topic = String(input.topic || "").trim();
  if (!topic || topic.length > 512 || topic.includes("\0")) {
    throw new Error("Topic is required and must be 512 characters or fewer");
  }

  const clientId = String(input.clientId || "").trim();
  if (!clientId || clientId.length > 128) {
    throw new Error("Client ID is required and must be 128 characters or fewer");
  }

  const qos = Number(input.qos);
  if (![0, 1, 2].includes(qos)) {
    throw new Error("QoS must be 0, 1, or 2");
  }

  let password = previous?.password || "";
  if (input.clearPassword === true) password = "";
  if (typeof input.password === "string" && input.password.length > 0) password = input.password;
  if (password.length > 1024) throw new Error("Password is too long");

  return {
    protocol,
    host,
    port,
    topic,
    clientId,
    username: String(input.username || "").trim().slice(0, 512),
    password,
    qos,
    rejectUnauthorized: input.rejectUnauthorized !== false,
  };
}

export function publicMqttConfig(config) {
  const { password: _password, ...safe } = config;
  return { ...safe, passwordSet: Boolean(config.password) };
}

export function validateDatabaseConfig(input, previous = DEFAULT_DATABASE_CONFIG) {
  if (!input || Array.isArray(input) || typeof input !== "object") {
    return { ...DEFAULT_DATABASE_CONFIG };
  }

  const host = String(input.dbHost ?? input.host ?? "").trim();
  if (!host) return { ...DEFAULT_DATABASE_CONFIG };
  if (host.length > 253 || /[\s/:]/.test(host)) {
    throw new Error("PostgreSQL host must be a hostname or IP address without a scheme or port");
  }

  const port = Number(input.dbPort ?? input.port ?? 5432);
  if (!Number.isInteger(port) || port < 1 || port > 65535) {
    throw new Error("PostgreSQL port must be an integer from 1 to 65535");
  }

  const database = String(input.dbDatabase ?? input.database ?? "").trim();
  if (!database || database.length > 63 || !/^[A-Za-z0-9_-]+$/.test(database)) {
    throw new Error("PostgreSQL database must use letters, numbers, underscores, or hyphens");
  }

  const username = String(input.dbUsername ?? input.username ?? "").trim();
  if (!username || username.length > 63) {
    throw new Error("PostgreSQL username is required");
  }

  let password = previous?.password || "";
  if (input.clearDbPassword === true) password = "";
  const incomingPassword = input.dbPassword ?? input.password;
  if (typeof incomingPassword === "string" && incomingPassword.length > 0) {
    password = incomingPassword;
  }
  if (password.length > 1024) throw new Error("PostgreSQL password is too long");

  const sslRaw = input.dbSsl ?? input.ssl;
  return {
    host,
    port,
    database,
    username,
    password,
    ssl: sslRaw !== false,
  };
}

export function publicDatabaseConfig(config) {
  const { password: _password, ...safe } = config;
  return { ...safe, configured: Boolean(config.host), passwordSet: Boolean(config.password) };
}

export function validateCellGeoConfig(input, previous = DEFAULT_CELL_GEO_CONFIG) {
  if (!input || Array.isArray(input) || typeof input !== "object") {
    return { ...DEFAULT_CELL_GEO_CONFIG };
  }

  const rawProvider = input.cellGeoProvider ?? input.provider ?? "none";
  const provider = String(rawProvider || "none").trim().toLowerCase();
  if (!CELL_GEO_PROVIDERS.includes(provider)) {
    throw new Error(`Cell geolocation provider must be one of: ${CELL_GEO_PROVIDERS.join(", ")}`);
  }

  const endpoint = String(input.cellGeoEndpoint ?? input.endpoint ?? "").trim();
  if (endpoint) {
    let parsed;
    try {
      parsed = new URL(endpoint);
    } catch {
      throw new Error("Cell geolocation endpoint must be a valid http or https URL");
    }
    if (parsed.protocol !== "https:" && parsed.protocol !== "http:") {
      throw new Error("Cell geolocation endpoint must use http or https");
    }
  }

  const localDbPath = String(input.cellGeoLocalDbPath ?? input.localDbPath ?? "").trim();
  if (localDbPath.length > 1024 || localDbPath.includes("\0")) {
    throw new Error("Local OpenCellID path is invalid");
  }

  let apiKey = previous?.apiKey || "";
  if (input.clearCellGeoApiKey === true) apiKey = "";
  const incomingKey = input.cellGeoApiKey ?? input.apiKey;
  if (typeof incomingKey === "string" && incomingKey.length > 0) {
    apiKey = incomingKey.trim();
  }
  if (apiKey.length > 2048) {
    throw new Error("Cell geolocation API key is too long");
  }

  if (["unwiredlabs", "google", "nrfcloud"].includes(provider) && !apiKey) {
    throw new Error(`An API key / token is required for ${provider}`);
  }
  if (provider === "opencellid_local" && !localDbPath) {
    throw new Error("A local CSV or SQLite file path is required for opencellid_local");
  }

  return { provider, apiKey, endpoint, localDbPath };
}

export function publicCellGeoConfig(config) {
  const { apiKey: _apiKey, ...safe } = config;
  return {
    ...safe,
    enabled: config.provider !== "none",
    apiKeySet: Boolean(config.apiKey),
  };
}

export async function readJsonFile(file, fallback) {
  try {
    return JSON.parse(await readFile(file, "utf8"));
  } catch (error) {
    if (error.code === "ENOENT") return fallback;
    console.warn(`Could not read ${file}: ${error.message}`);
    return fallback;
  }
}

export async function writeJsonAtomic(file, value) {
  await mkdir(dirname(file), { recursive: true, mode: 0o700 });
  const temporary = `${file}.tmp`;
  await writeFile(temporary, `${JSON.stringify(value, null, 2)}\n`, { mode: 0o600 });
  await rename(temporary, file);
}

export function formatErrorMessage(error) {
  if (!error) return "Unknown error";
  if (error.message) return error.message;
  if (Array.isArray(error.errors) && error.errors.length > 0) {
    return error.errors.map((item) => item.message || item.code || String(item)).join("; ");
  }
  return error.code || String(error);
}
