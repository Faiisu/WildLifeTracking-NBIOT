import test from "node:test";
import assert from "node:assert/strict";
import { mkdtemp, writeFile } from "node:fs/promises";
import { join } from "node:path";
import { tmpdir } from "node:os";
import { EventEmitter } from "node:events";
import { DatabaseSync } from "node:sqlite";
import {
  CellGeolocator,
  createApplication,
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
  validateConfig,
  validateDatabaseConfig,
  validateLocation,
} from "../server.js";

test("uses test/nrf91/# as default MQTT topic to receive both GNSS and LTE cell reports", () => {
  assert.equal(DEFAULT_MQTT_CONFIG.topic, "test/nrf91/#");
});

test("validates and normalizes legacy flat GNSS and unified payloads", () => {
  const flat = validateLocation(
    '{"lat":13.846494,"lon":100.568683,"alt":0.9,"acc":22.4,"time":"2026-08-08T11:24:09Z"}',
    "asset/7/location",
  );
  assert.equal(flat.lat, 13.846494);
  assert.equal(flat.lon, 100.568683);
  assert.equal(flat.deviceTime, "2026-08-08T11:24:09.000Z");
  assert.equal(flat.topic, "asset/7/location");
  assert.equal(flat.source, "gnss");
  assert.equal(flat.lte, null);

  const hybrid = validateLocation(
    {
      device_id: "WLTK01",
      uptime_ms: 51400,
      source: "hybrid",
      gnss: { lat: 13.7563, lon: 100.5018, alt: 12.5, acc: 3.2, time: "2026-11-25T13:30:00Z" },
      lte: { mcc: 520, mnc: 3, tac: 950, cid: 159260272, earfcn: 3650, pci: 242, rsrp: -80, rsrq: 12, ncells: [] },
    },
    "test/nrf91",
  );
  assert.equal(hybrid.deviceId, "WLTK01");
  assert.equal(hybrid.uptimeMs, 51400);
  assert.equal(hybrid.source, "hybrid");
  assert.equal(hybrid.lte.mcc, 520);
  assert.equal(hybrid.lte.cid, 159260272);
});

test("rejects malformed or unsafe location values", () => {
  assert.throws(() => validateLocation("not json"), /valid JSON/);
  assert.throws(() => validateLocation({ lat: 91, lon: 0, alt: 0, acc: 1, time: new Date().toISOString() }), /lat/);
  assert.throws(() => validateLocation({ lat: 1, lon: 2, alt: 0, acc: -1, time: new Date().toISOString() }), /acc/);
  assert.throws(
    () => validateLocation({ device_id: "WLTK01", source: "gnss", gnss: null, lte: null }),
    /neither gnss nor lte/,
  );
});

test("validates MQTT, PostgreSQL, and Cell Geolocation configs and preserves secrets", () => {
  const mqttCfg = validateConfig({
    protocol: "mqtts",
    host: "broker.example.com",
    port: 8883,
    topic: "test/nrf91/#",
    clientId: "dashboard",
    username: "operator",
    password: "",
    qos: 1,
    rejectUnauthorized: true,
  }, { password: "saved-secret" });
  assert.equal(mqttCfg.password, "saved-secret");
  assert.throws(() => validateConfig({ ...mqttCfg, host: "mqtt://bad" }, mqttCfg), /Host/);

  const dbCfg = validateDatabaseConfig(
    { dbHost: "db.example.com", dbPort: 5432, dbDatabase: "gps", dbUsername: "operator", dbPassword: "", dbSsl: true },
    { password: "saved-db-secret" },
  );
  assert.equal(dbCfg.password, "saved-db-secret");
  assert.throws(() => validateDatabaseConfig({ ...dbCfg, dbHost: "postgres://bad" }, dbCfg), /host/);

  const geoCfg = validateCellGeoConfig(
    { cellGeoProvider: "unwiredlabs", cellGeoApiKey: "", cellGeoEndpoint: "https://ap1.unwiredlabs.com/v2/process.php" },
    { apiKey: "saved-token" },
  );
  assert.equal(geoCfg.apiKey, "saved-token");
  assert.throws(() => validateCellGeoConfig({ cellGeoProvider: "google", cellGeoApiKey: "" }, {}), /API key/);
  assert.throws(() => validateCellGeoConfig({ cellGeoProvider: "opencellid_local", cellGeoLocalDbPath: "" }, {}), /local CSV or SQLite/);
  assert.throws(() => validateCellGeoConfig({ cellGeoProvider: "nrfcloud", cellGeoApiKey: "k", cellGeoEndpoint: "ftp://bad" }, {}), /http or https/);
});

test("migrates existing v1 SQLite database and persists uptimeMs and LTE metadata", async () => {
  const directory = await mkdtemp(join(tmpdir(), "gps-monitoring-migrate-"));
  const dbFile = join(directory, "locations.sqlite");

  const legacyDb = new DatabaseSync(dbFile);
  legacyDb.exec(`
    CREATE TABLE gps_locations (
      id TEXT PRIMARY KEY,
      latitude REAL NOT NULL,
      longitude REAL NOT NULL,
      altitude REAL NOT NULL,
      accuracy REAL NOT NULL,
      device_time TEXT NOT NULL,
      received_at TEXT NOT NULL,
      topic TEXT NOT NULL,
      device_id TEXT NOT NULL DEFAULT '',
      source TEXT NOT NULL DEFAULT ''
    );
    INSERT INTO gps_locations VALUES
      ('legacy-1', 13.75, 100.5, 5, 10, '2026-11-25T10:00:00.000Z', '2026-11-25T10:00:01.000Z', 'test/nrf91', 'WLTK01', 'gnss');
  `);
  legacyDb.close();

  const store = new SqliteLocationStore(dbFile);
  store.open();
  try {
    store.insert({
      id: "lte-2",
      lat: 13.76,
      lon: 100.51,
      alt: 0,
      acc: 450,
      deviceTime: "2026-12-14T08:00:00.000Z",
      receivedAt: "2026-12-14T08:00:00.000Z",
      topic: "test/nrf91/cell",
      deviceId: "nrf-350000000000000",
      source: "lte",
      uptimeMs: 311103,
      lte: { mcc: 520, mnc: 3, tac: 950, cid: 159260272, rsrp: -83, rsrq: 5, ncells: [] },
    });

    const rows = store.loadRecent(10);
    assert.equal(rows.length, 2);
    assert.equal(rows[0].id, "legacy-1");
    assert.equal(rows[0].lte, null);
    assert.equal(rows[0].uptimeMs, null);

    assert.equal(rows[1].id, "lte-2");
    assert.equal(rows[1].uptimeMs, 311103);
    assert.equal(rows[1].lte.mcc, 520);
    assert.equal(rows[1].lte.cid, 159260272);
  } finally {
    store.close();
  }
});

test("imports legacy JSONL when SQLite is empty", async () => {
  const directory = await mkdtemp(join(tmpdir(), "gps-monitoring-jsonl-"));
  const dbFile = join(directory, "locations.sqlite");
  const jsonlFile = join(directory, "locations.jsonl");
  await writeFile(jsonlFile, [
    JSON.stringify({ id: "one", lat: 13.8, lon: 100.5, alt: 1, acc: 5, deviceTime: "2026-08-08T11:24:09.000Z", receivedAt: "2026-08-08T11:24:10.000Z", topic: "test/nrf91" }),
    "malformed",
    JSON.stringify({ id: "two", lat: 13.81, lon: 100.51, alt: 2, acc: 6, deviceTime: "2026-08-08T11:25:09.000Z", receivedAt: "2026-08-08T11:25:10.000Z", topic: "test/nrf91" }),
  ].join("\n") + "\n");

  const store = new SqliteLocationStore(dbFile);
  store.open();
  try {
    const imported = await store.importJsonlIfEmpty(jsonlFile);
    assert.equal(imported, 2);
    assert.deepEqual(store.loadRecent(10).map((e) => e.id), ["one", "two"]);
    store.clear();
    assert.deepEqual(store.loadRecent(10), []);
  } finally {
    store.close();
  }
});

test("resolves LTE cells via Unwired Labs, Google, nRF Cloud, and Local OpenCelliD CSV", async () => {
  const sample = {
    mcc: 520,
    mnc: 3,
    tac: 950,
    cid: 159260272,
    earfcn: 3650,
    pci: 242,
    rsrp: -83,
    rsrq: 5,
    ncells: [{ earfcn: 3650, pci: 23, rsrp: -72, rsrq: 26 }],
  };
  assert.equal(isCellReportPayload(sample), true);
  assert.equal(validateCellReport(sample).ncells.length, 1);

  const uw = new CellGeolocator(
    { provider: "unwiredlabs", apiKey: "tok" },
    {
      fetchImpl: async () => ({
        ok: true,
        status: 200,
        text: async () => JSON.stringify({ status: "ok", lat: 13.756, lon: 100.501, accuracy: 500 }),
      }),
    },
  );
  const uwRes = await uw.resolve(sample, "test/nrf91/cell", { deviceId: "nrf-1", uptimeMs: 12000 });
  assert.equal(uwRes.lat, 13.756);
  assert.equal(uwRes.lte.cid, 159260272);
  assert.equal(uwRes.uptimeMs, 12000);

  const google = new CellGeolocator(
    { provider: "google", apiKey: "gkey" },
    {
      fetchImpl: async () => ({
        ok: true,
        status: 200,
        text: async () => JSON.stringify({ location: { lat: 13.757, lng: 100.502 }, accuracy: 320 }),
      }),
    },
  );
  const gRes = await google.resolve(sample, "test/nrf91/cell");
  assert.equal(gRes.lon, 100.502);

  let nrfBody = null;
  const nrf = new CellGeolocator(
    { provider: "nrfcloud", apiKey: "nkey" },
    {
      fetchImpl: async (_url, init) => {
        nrfBody = JSON.parse(init.body);
        return {
          ok: true,
          status: 200,
          text: async () => JSON.stringify({ lat: 13.758, lon: 100.503, uncertainty: 180 }),
        };
      },
    },
  );
  const nRes = await nrf.resolve(sample, "test/nrf91/cell");
  assert.equal(nRes.acc, 180);
  assert.equal(nrfBody.lte[0].nmr.length, 1);

  const directory = await mkdtemp(join(tmpdir(), "gps-monitoring-oci-"));
  const csvPath = join(directory, "520.csv");
  await writeFile(csvPath, [
    "radio,mcc,net,area,cell,unit,lon,lat,range,samples,changeable,created,updated,averageSignal",
    "LTE,520,3,950,159260272,242,100.501765,13.756331,620,12,1,1700000000,1700000100,-80",
  ].join("\n") + "\n");

  const testRes = await testCellGeolocation({ provider: "opencellid_local", localDbPath: csvPath }, { cacheDir: directory });
  assert.equal(testRes.ok, true);

  const localGeo = new CellGeolocator({ provider: "opencellid_local", localDbPath: csvPath }, { cacheDir: directory });
  try {
    const localRes = await localGeo.resolve(sample, "test/nrf91/cell");
    assert.equal(localRes.lat, 13.756331);
    assert.equal(localRes.acc, 620);
    assert.equal(localRes.lte.matchLevel, "cell");

    // Sibling sector on same eNodeB (159260272 & ~0xff === 159260160 -> e.g. 159260200)
    const enodebRes = await localGeo.resolve({ ...sample, cid: 159260200 }, "test/nrf91/cell");
    assert.equal(enodebRes.lat, 13.756331);
    assert.equal(enodebRes.lte.matchLevel, "enodeb");

    // Different eNodeB in same TAC 950 -> TAC centroid fallback
    const tacRes = await localGeo.resolve({ ...sample, cid: 159999999, tac: 950 }, "test/nrf91/cell");
    assert.equal(tacRes.lat, 13.756331);
    assert.equal(tacRes.lte.matchLevel, "tac");
    assert.ok(tacRes.acc >= 2500);
  } finally {
    localGeo.close();
  }
});

test("records plotted and failed messages in Live MQTT Inspector and filters by device/source", async () => {
  const directory = await mkdtemp(join(tmpdir(), "gps-monitoring-service-"));
  const localStore = new SqliteLocationStore(join(directory, "locations.sqlite"));
  localStore.open();

  const geolocator = new CellGeolocator({ provider: "none" });
  const service = new LocationService(
    DEFAULT_MQTT_CONFIG,
    [],
    { host: "", port: 5432, database: "", username: "", password: "", ssl: true },
    new PostgresLocationStore(),
    localStore,
    { provider: "none", apiKey: "", endpoint: "", localDbPath: "" },
    geolocator,
    { dataDir: directory },
  );

  try {
    // 1. Valid GNSS unified payload
    const plotted = await service.handleMqttMessage(
      "test/nrf91",
      JSON.stringify({
        device_id: "WLTK01",
        uptime_ms: 48210,
        source: "gnss",
        gnss: { lat: 13.7563, lon: 100.5018, alt: 12.5, acc: 3.2, time: "2026-11-25T13:30:00Z" },
        lte: null,
      }),
    );
    assert.ok(plotted);

    // 2. Malformed JSON (like the old %lld bug)
    const badJson = await service.handleMqttMessage(
      "test/nrf91/cell",
      '{"device_id":"nrf-350000000000000","uptime_ms":ld,"source":"lte"}',
    );
    assert.equal(badJson, null);

    // 3. Valid LTE cell payload while provider is "none" -> still captured in Inspector with parsed LTE preview!
    const unresolvedLte = await service.handleMqttMessage(
      "test/nrf91/cell",
      JSON.stringify({
        device_id: "nrf-350000000000000",
        uptime_ms: 311103,
        source: "lte",
        gnss: null,
        lte: { mcc: 520, mnc: 3, tac: 950, cid: 159260272, earfcn: 3650, pci: 242, rsrp: -83, rsrq: 5, ncells: [] },
      }),
    );
    assert.equal(unresolvedLte, null);

    const msgs = service.getMessages({ limit: 50 });
    assert.equal(msgs.length, 3);
    assert.equal(msgs[0].status, "plotted");
    assert.equal(msgs[1].status, "error");
    assert.match(msgs[1].error, /valid JSON/);
    assert.equal(msgs[2].status, "error");
    assert.equal(msgs[2].deviceId, "nrf-350000000000000");
    assert.equal(msgs[2].lte.mcc, 520);
    assert.equal(msgs[2].lte.cid, 159260272);
    assert.match(msgs[2].error, /configure Cell Geolocation/);

    assert.equal(service.getLocations({ deviceId: "WLTK01", source: "gnss" }).length, 1);
    assert.equal(service.getLocations({ deviceId: "other" }).length, 0);
    assert.equal(service.getMessages({ status: "error" }).length, 2);

    service.clearMessages();
    assert.equal(service.getMessages().length, 0);
  } finally {
    geolocator.close();
    localStore.close();
  }
});

test("supports PostgreSQL insert, test helpers, and HTTP API endpoints end-to-end", async () => {
  const calls = [];
  const pgStore = new PostgresLocationStore(
    { host: "db.example.com", port: 5432, database: "gps", username: "operator", password: "secret", ssl: true },
    () => ({ query: async (...args) => calls.push(args), end: async () => {} }),
  );
  await pgStore.configure(pgStore.config);
  calls.length = 0;
  const loc = validateLocation('{"lat":13.8,"lon":100.5,"alt":2,"acc":5,"time":"2026-08-08T11:24:09Z"}', "test/nrf91");
  await pgStore.insert(loc);
  assert.match(calls[0][0], /INSERT INTO gps_locations/);

  const pgTest = await testPostgresConnection(pgStore.config, () => ({ query: async () => {}, end: async () => {} }));
  assert.equal(pgTest.ok, true);

  const fakeClient = new EventEmitter();
  let closed = false;
  fakeClient.end = () => { closed = true; };
  const mqttTestPromise = testMqttConnection(
    { protocol: "mqtts", host: "broker.example.com", port: 8883, clientId: "dash", username: "u", password: "p", rejectUnauthorized: true },
    () => fakeClient,
  );
  queueMicrotask(() => fakeClient.emit("connect"));
  assert.equal((await mqttTestPromise).ok, true);
  assert.equal(closed, true);

  const directory = await mkdtemp(join(tmpdir(), "gps-monitoring-http-"));
  const app = await createApplication({ dataDir: directory });
  await new Promise((resolve) => app.server.listen(0, "127.0.0.1", resolve));
  const { port } = app.server.address();
  const baseUrl = `http://127.0.0.1:${port}`;

  try {
    const statusRes = await fetch(`${baseUrl}/api/status`);
    assert.equal(statusRes.status, 200);
    const status = await statusRes.json();
    assert.equal(status.config.topic, "test/nrf91/#");

    await app.service.handleMqttMessage(
      "test/nrf91",
      JSON.stringify({
        device_id: "WLTK01",
        uptime_ms: 1000,
        source: "gnss",
        gnss: { lat: 13.75, lon: 100.5, alt: 10, acc: 5, time: "2026-12-14T08:00:00Z" },
        lte: null,
      }),
    );

    const locsRes = await fetch(`${baseUrl}/api/locations?deviceId=WLTK01&source=gnss`);
    assert.equal(locsRes.status, 200);
    const locs = await locsRes.json();
    assert.equal(locs.length, 1);
    assert.equal(locs[0].uptimeMs, 1000);

    const msgsRes = await fetch(`${baseUrl}/api/messages`);
    assert.equal(msgsRes.status, 200);
    const msgs = await msgsRes.json();
    assert.equal(msgs.length, 1);
    assert.equal(msgs[0].status, "plotted");

    const htmlRes = await fetch(`${baseUrl}/`);
    assert.equal(htmlRes.status, 200);
    const jsRes = await fetch(`${baseUrl}/js/main.js`);
    assert.equal(jsRes.status, 200);
  } finally {
    await new Promise((resolve) => app.server.close(resolve));
    app.cellGeolocator.close();
    app.localStore.close();
    await app.database.close();
  }
});

test("identifies unified payloads accurately", () => {
  assert.equal(isUnifiedPayload({ gnss: null, lte: {} }), true);
  assert.equal(isUnifiedPayload({ lat: 13.7, lon: 100.5 }), false);
});
