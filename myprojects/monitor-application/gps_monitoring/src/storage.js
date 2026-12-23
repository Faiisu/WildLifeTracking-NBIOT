import { mkdirSync } from "node:fs";
import { readFile } from "node:fs/promises";
import { dirname } from "node:path";
import { DatabaseSync } from "node:sqlite";
import pg from "pg";
import { DEFAULT_DATABASE_CONFIG, formatErrorMessage } from "./config.js";

const { Pool } = pg;

function safeParseJson(text) {
  if (!text) return null;
  try {
    return JSON.parse(text);
  } catch {
    return null;
  }
}

export class SqliteLocationStore {
  constructor(file) {
    this.file = file;
    this.db = null;
    this.insertStmt = null;
  }

  open() {
    if (this.db) return;
    mkdirSync(dirname(this.file), { recursive: true, mode: 0o700 });
    this.db = new DatabaseSync(this.file);
    this.db.exec(`
      PRAGMA journal_mode = WAL;
      CREATE TABLE IF NOT EXISTS gps_locations (
        id TEXT PRIMARY KEY,
        latitude REAL NOT NULL,
        longitude REAL NOT NULL,
        altitude REAL NOT NULL,
        accuracy REAL NOT NULL,
        device_time TEXT NOT NULL,
        received_at TEXT NOT NULL,
        topic TEXT NOT NULL,
        device_id TEXT NOT NULL DEFAULT '',
        source TEXT NOT NULL DEFAULT '',
        uptime_ms INTEGER,
        lte_json TEXT
      );
      CREATE INDEX IF NOT EXISTS idx_gps_locations_received_at
        ON gps_locations (received_at);
    `);

    const columns = new Set(
      this.db.prepare("PRAGMA table_info(gps_locations)").all().map((column) => column.name),
    );
    if (!columns.has("device_id")) {
      this.db.exec("ALTER TABLE gps_locations ADD COLUMN device_id TEXT NOT NULL DEFAULT ''");
    }
    if (!columns.has("source")) {
      this.db.exec("ALTER TABLE gps_locations ADD COLUMN source TEXT NOT NULL DEFAULT ''");
    }
    if (!columns.has("uptime_ms")) {
      this.db.exec("ALTER TABLE gps_locations ADD COLUMN uptime_ms INTEGER");
    }
    if (!columns.has("lte_json")) {
      this.db.exec("ALTER TABLE gps_locations ADD COLUMN lte_json TEXT");
    }

    this.insertStmt = this.db.prepare(`
      INSERT OR IGNORE INTO gps_locations
        (id, latitude, longitude, altitude, accuracy, device_time, received_at, topic, device_id, source, uptime_ms, lte_json)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    `);
  }

  insert(location) {
    if (!this.db) this.open();
    this.insertStmt.run(
      location.id,
      location.lat,
      location.lon,
      location.alt,
      location.acc,
      location.deviceTime,
      location.receivedAt,
      location.topic,
      location.deviceId || "",
      location.source || "",
      Number.isFinite(location.uptimeMs) ? Math.trunc(location.uptimeMs) : null,
      location.lte ? JSON.stringify(location.lte) : null,
    );
  }

  loadRecent(limit = 5_000) {
    if (!this.db) this.open();
    const rows = this.db.prepare(`
      SELECT id, latitude, longitude, altitude, accuracy, device_time, received_at,
             topic, device_id, source, uptime_ms, lte_json
      FROM (
        SELECT rowid, id, latitude, longitude, altitude, accuracy, device_time, received_at,
               topic, device_id, source, uptime_ms, lte_json
        FROM gps_locations
        ORDER BY rowid DESC
        LIMIT ?
      )
      ORDER BY rowid ASC
    `).all(limit);

    return rows.map((row) => ({
      id: row.id,
      lat: row.latitude,
      lon: row.longitude,
      alt: row.altitude,
      acc: row.accuracy,
      deviceTime: row.device_time,
      receivedAt: row.received_at,
      topic: row.topic,
      deviceId: row.device_id || "",
      source: row.source || "",
      uptimeMs: row.uptime_ms === null || row.uptime_ms === undefined ? null : Number(row.uptime_ms),
      lte: safeParseJson(row.lte_json),
    }));
  }

  async importJsonlIfEmpty(jsonlFile) {
    if (!this.db) this.open();
    const { count } = this.db.prepare("SELECT COUNT(*) AS count FROM gps_locations").get();
    if (count > 0) return 0;

    let content;
    try {
      content = await readFile(jsonlFile, "utf8");
    } catch (error) {
      if (error.code === "ENOENT") return 0;
      throw error;
    }

    let imported = 0;
    for (const line of content.split("\n").filter(Boolean)) {
      try {
        const entry = JSON.parse(line);
        if (!entry || typeof entry.id !== "string" || !Number.isFinite(entry.lat) || !Number.isFinite(entry.lon)) {
          continue;
        }
        this.insert({
          id: entry.id,
          lat: Number(entry.lat),
          lon: Number(entry.lon),
          alt: Number.isFinite(entry.alt) ? Number(entry.alt) : 0,
          acc: Number.isFinite(entry.acc) ? Number(entry.acc) : 0,
          deviceTime: String(entry.deviceTime || entry.receivedAt || new Date().toISOString()),
          receivedAt: String(entry.receivedAt || entry.deviceTime || new Date().toISOString()),
          topic: String(entry.topic || ""),
          deviceId: String(entry.deviceId || entry.device_id || ""),
          source: String(entry.source || ""),
          uptimeMs: Number.isFinite(entry.uptimeMs) ? Math.trunc(entry.uptimeMs) : null,
          lte: entry.lte && typeof entry.lte === "object" ? entry.lte : null,
        });
        imported += 1;
      } catch {
        console.warn("Skipped a malformed legacy JSONL history line");
      }
    }
    return imported;
  }

  clear() {
    if (!this.db) this.open();
    this.db.exec("DELETE FROM gps_locations");
  }

  close() {
    if (this.db) {
      this.db.close();
      this.db = null;
      this.insertStmt = null;
    }
  }
}

function postgresPoolOptions(config) {
  return {
    host: config.host,
    port: config.port,
    database: config.database,
    user: config.username,
    password: config.password || undefined,
    ssl: config.ssl ? { rejectUnauthorized: true } : undefined,
    connectionTimeoutMillis: 10_000,
  };
}

export class PostgresLocationStore {
  constructor(config = DEFAULT_DATABASE_CONFIG, poolFactory = (options) => new Pool(options)) {
    this.config = config;
    this.poolFactory = poolFactory;
    this.pool = null;
    this.lastError = "";
  }

  get enabled() {
    return Boolean(this.config.host);
  }

  status() {
    return { enabled: this.enabled, lastError: this.lastError };
  }

  async configure(config) {
    await this.close();
    this.config = config;
    this.lastError = "";
    if (!this.enabled) return;
    this.pool = this.poolFactory(postgresPoolOptions(config));
    try {
      await this.pool.query(`
        CREATE TABLE IF NOT EXISTS gps_locations (
          id TEXT PRIMARY KEY,
          latitude DOUBLE PRECISION NOT NULL,
          longitude DOUBLE PRECISION NOT NULL,
          altitude DOUBLE PRECISION NOT NULL,
          accuracy DOUBLE PRECISION NOT NULL,
          device_time TIMESTAMPTZ NOT NULL,
          received_at TIMESTAMPTZ NOT NULL,
          topic TEXT NOT NULL
        )
      `);
      this.lastError = "";
    } catch (error) {
      this.lastError = formatErrorMessage(error);
    }
  }

  async insert(location) {
    if (!this.pool) return;
    try {
      await this.pool.query(
        `INSERT INTO gps_locations
          (id, latitude, longitude, altitude, accuracy, device_time, received_at, topic)
         VALUES ($1, $2, $3, $4, $5, $6, $7, $8)
         ON CONFLICT (id) DO NOTHING`,
        [
          location.id,
          location.lat,
          location.lon,
          location.alt,
          location.acc,
          location.deviceTime,
          location.receivedAt,
          location.topic,
        ],
      );
      this.lastError = "";
    } catch (error) {
      this.lastError = formatErrorMessage(error);
      throw error;
    }
  }

  async clear() {
    if (!this.pool) return;
    try {
      await this.pool.query("DELETE FROM gps_locations");
      this.lastError = "";
    } catch (error) {
      this.lastError = formatErrorMessage(error);
      throw error;
    }
  }

  async close() {
    if (this.pool) await this.pool.end();
    this.pool = null;
  }
}

export async function testPostgresConnection(config, poolFactory = (options) => new Pool(options)) {
  if (!config.host) throw new Error("Enter a PostgreSQL host before testing the database");
  const pool = poolFactory(postgresPoolOptions(config));
  try {
    await pool.query("SELECT 1");
    return { ok: true, message: "PostgreSQL connection succeeded." };
  } finally {
    await pool.end();
  }
}
