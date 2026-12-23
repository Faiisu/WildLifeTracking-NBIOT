import { mkdir } from "node:fs/promises";
import { dirname, join, normalize } from "node:path";
import { fileURLToPath } from "node:url";
import {
  DEFAULT_CELL_GEO_CONFIG,
  DEFAULT_DATABASE_CONFIG,
  DEFAULT_MQTT_CONFIG,
  envCellGeoConfig,
  readJsonFile,
  validateCellGeoConfig,
  validateDatabaseConfig,
  validateMqttConfig,
} from "./src/config.js";
import { CellGeolocator, isCellReportPayload, testCellGeolocation, validateCellReport } from "./src/cell-geolocation.js";
import { createHttpServer } from "./src/http-server.js";
import { isUnifiedPayload, validateLocation } from "./src/payload.js";
import { PostgresLocationStore, SqliteLocationStore, testPostgresConnection } from "./src/storage.js";
import { LocationService, MAX_MEMORY_HISTORY, testMqttConnection } from "./src/telemetry-service.js";

export {
  CellGeolocator,
  DEFAULT_CELL_GEO_CONFIG,
  DEFAULT_DATABASE_CONFIG,
  DEFAULT_MQTT_CONFIG,
  isCellReportPayload,
  isUnifiedPayload,
  LocationService,
  PostgresLocationStore,
  SqliteLocationStore,
  testCellGeolocation,
  testMqttConnection,
  testPostgresConnection,
  validateCellGeoConfig,
  validateCellReport,
  validateDatabaseConfig,
  validateLocation,
  validateMqttConfig as validateConfig,
};

const APP_DIR = dirname(fileURLToPath(import.meta.url));
const PUBLIC_DIR = join(APP_DIR, "public");
const PORT = Number.parseInt(process.env.PORT || "13000", 10);
const HOST = process.env.HOST || "127.0.0.1";

export async function createApplication(options = {}) {
  const dataDir = options.dataDir || process.env.DATA_DIR || join(APP_DIR, "data");
  const configFile = join(dataDir, "mqtt-config.json");
  const databaseConfigFile = join(dataDir, "postgres-config.json");
  const cellGeoConfigFile = join(dataDir, "cell-geo-config.json");
  const legacyHistoryFile = join(dataDir, "locations.jsonl");
  const sqliteFile = join(dataDir, "locations.sqlite");

  await mkdir(dataDir, { recursive: true, mode: 0o700 });

  const savedConfig = await readJsonFile(configFile, DEFAULT_MQTT_CONFIG);
  let mqttConfig;
  try {
    mqttConfig = validateMqttConfig(savedConfig, DEFAULT_MQTT_CONFIG);
  } catch (error) {
    console.warn(`Using default MQTT configuration: ${error.message}`);
    mqttConfig = { ...DEFAULT_MQTT_CONFIG };
  }

  const localStore = new SqliteLocationStore(sqliteFile);
  localStore.open();
  const migrated = await localStore.importJsonlIfEmpty(legacyHistoryFile);
  if (migrated > 0) {
    console.log(`Imported ${migrated} legacy location(s) into ${sqliteFile}`);
  }
  const history = localStore.loadRecent(MAX_MEMORY_HISTORY);

  const savedDatabaseConfig = await readJsonFile(databaseConfigFile, DEFAULT_DATABASE_CONFIG);
  let databaseConfig;
  try {
    databaseConfig = validateDatabaseConfig(savedDatabaseConfig, DEFAULT_DATABASE_CONFIG);
  } catch (error) {
    console.warn(`PostgreSQL configuration is disabled: ${error.message}`);
    databaseConfig = { ...DEFAULT_DATABASE_CONFIG };
  }
  const database = new PostgresLocationStore(databaseConfig);
  await database.configure(databaseConfig);

  const savedCellGeoConfig = await readJsonFile(cellGeoConfigFile, envCellGeoConfig());
  let cellGeoConfig;
  try {
    cellGeoConfig = validateCellGeoConfig(savedCellGeoConfig, DEFAULT_CELL_GEO_CONFIG);
  } catch (error) {
    console.warn(`Cell geolocation is disabled: ${error.message}`);
    cellGeoConfig = { ...DEFAULT_CELL_GEO_CONFIG };
  }
  const cellGeolocator = new CellGeolocator(cellGeoConfig, { cacheDir: dataDir });

  const service = new LocationService(
    mqttConfig,
    history,
    databaseConfig,
    database,
    localStore,
    cellGeoConfig,
    cellGeolocator,
    { dataDir, configFile, databaseConfigFile, cellGeoConfigFile },
  );

  const server = createHttpServer(service, { appDir: APP_DIR, publicDir: PUBLIC_DIR });
  return { server, service, database, localStore, cellGeolocator };
}

if (process.argv[1] && normalize(process.argv[1]) === normalize(fileURLToPath(import.meta.url))) {
  const { server, service, database, localStore, cellGeolocator } = await createApplication();
  server.listen(PORT, HOST, () => {
    console.log(`GPS Monitoring is running at http://${HOST}:${PORT}`);
    service.connect();
  });

  let shuttingDown = false;
  const shutdown = (signal) => {
    if (shuttingDown) {
      process.exit(signal === "SIGINT" ? 130 : 143);
      return;
    }
    shuttingDown = true;

    const forceTimer = setTimeout(() => {
      process.exit(0);
    }, 1_500);
    forceTimer.unref();

    service.disconnect();
    service.closeListeners();
    server.close(() => {
      cellGeolocator.close();
      localStore.close();
      database.close().finally(() => {
        clearTimeout(forceTimer);
        process.exit(0);
      });
    });
    server.closeIdleConnections?.();
    server.closeAllConnections?.();
  };
  process.on("SIGINT", () => shutdown("SIGINT"));
  process.on("SIGTERM", () => shutdown("SIGTERM"));
}
