const VALID_UNIFIED_SOURCES = new Set(["lte", "gnss", "hybrid"]);

export function isPlainObject(value) {
  return Boolean(value && !Array.isArray(value) && typeof value === "object");
}

export function isUnifiedPayload(value) {
  return isPlainObject(value) && (Object.hasOwn(value, "gnss") || Object.hasOwn(value, "lte"));
}

function hasServingCellFields(value) {
  return Boolean(
    isPlainObject(value)
    && value.lat === undefined
    && value.mcc !== undefined
    && value.mnc !== undefined
    && value.cid !== undefined,
  );
}

export function isCellReportPayload(value) {
  if (!isPlainObject(value)) return false;
  if (isUnifiedPayload(value)) {
    return value.gnss == null && hasServingCellFields(value.lte);
  }
  return hasServingCellFields(value);
}

function optionalInt(value, min, max, label) {
  if (value === null || value === undefined) return null;
  const num = Number(value);
  if (!Number.isInteger(num) || num < min || num > max) {
    throw new Error(`${label} must be an integer from ${min} to ${max}`);
  }
  return num;
}

function optionalNumber(value, label) {
  if (value === null || value === undefined) return null;
  const num = Number(value);
  if (!Number.isFinite(num)) {
    throw new Error(`${label} must be a finite number`);
  }
  return num;
}

function parseOptionalUptime(value) {
  if (value === null || value === undefined) return null;
  const num = Number(value);
  if (!Number.isFinite(num) || num < 0) return null;
  return Math.trunc(num);
}

export function validateCellReport(value) {
  if (!isPlainObject(value)) {
    throw new Error("Cell report must be a JSON object");
  }

  const target = (value.mcc === undefined && isPlainObject(value.lte)) ? value.lte : value;

  const mcc = optionalInt(target.mcc, 100, 999, "mcc");
  const mnc = optionalInt(target.mnc, 0, 999, "mnc");
  const cid = optionalInt(target.cid, 0, 268_435_455, "cid");
  if (mcc === null) throw new Error("mcc is required");
  if (mnc === null) throw new Error("mnc is required");
  if (cid === null) throw new Error("cid is required");

  const tac = optionalInt(target.tac, 0, 65_535, "tac");
  const earfcn = optionalInt(target.earfcn, 0, 262_143, "earfcn");
  const pci = optionalInt(target.pci, 0, 503, "pci");
  const rsrp = optionalNumber(target.rsrp, "rsrp");
  const rsrq = optionalNumber(target.rsrq, "rsrq");

  const ncells = [];
  if (Array.isArray(target.ncells)) {
    for (const entry of target.ncells) {
      if (!isPlainObject(entry)) continue;
      ncells.push({
        earfcn: optionalInt(entry.earfcn, 0, 262_143, "ncell.earfcn"),
        pci: optionalInt(entry.pci, 0, 503, "ncell.pci"),
        rsrp: optionalNumber(entry.rsrp, "ncell.rsrp"),
        rsrq: optionalNumber(entry.rsrq, "ncell.rsrq"),
        cid: optionalInt(entry.cid, 0, 268_435_455, "ncell.cid"),
        tac: optionalInt(entry.tac, 0, 65_535, "ncell.tac"),
      });
    }
  }

  return { mcc, mnc, tac, cid, earfcn, pci, rsrp, rsrq, ncells };
}

export function tryValidateCellReport(value) {
  try {
    return validateCellReport(value);
  } catch {
    return null;
  }
}

export function validateUnifiedEnvelope(value) {
  if (value.gnss !== undefined && value.gnss !== null && !isPlainObject(value.gnss)) {
    throw new Error("gnss must be a JSON object or null");
  }
  if (value.lte !== undefined && value.lte !== null && !isPlainObject(value.lte)) {
    throw new Error("lte must be a JSON object or null");
  }
  if (value.device_id !== undefined && value.device_id !== null && typeof value.device_id !== "string") {
    throw new Error("device_id must be a string");
  }

  let source = "";
  if (value.source !== undefined && value.source !== null) {
    if (typeof value.source !== "string") {
      throw new Error("source must be lte, gnss, or hybrid");
    }
    source = value.source.trim().toLowerCase();
    if (!VALID_UNIFIED_SOURCES.has(source)) {
      throw new Error("source must be lte, gnss, or hybrid");
    }
  } else if (value.gnss != null && value.lte != null) {
    source = "hybrid";
  } else if (value.gnss != null) {
    source = "gnss";
  } else if (value.lte != null) {
    source = "lte";
  }

  return {
    deviceId: typeof value.device_id === "string" ? value.device_id.trim() : "",
    uptimeMs: parseOptionalUptime(value.uptime_ms),
    source,
    gnss: value.gnss ?? null,
    lte: value.lte ?? null,
  };
}

export function generateRecordId() {
  return `${Date.now()}-${Math.random().toString(36).slice(2, 9)}`;
}

export function validateLocation(payload, topic = "") {
  let value;
  try {
    value = typeof payload === "string" ? JSON.parse(payload) : payload;
  } catch {
    throw new Error("Payload is not valid JSON");
  }

  if (!isPlainObject(value)) {
    throw new Error("Payload must be a JSON object");
  }

  let target = value;
  let deviceId = typeof value.device_id === "string" ? value.device_id.trim() : "";
  let uptimeMs = parseOptionalUptime(value.uptime_ms);
  let source = "gnss";
  let lte = null;

  if (isUnifiedPayload(value)) {
    const envelope = validateUnifiedEnvelope(value);
    if (envelope.gnss === null) {
      if (envelope.lte !== null) {
        throw new Error("Payload has no gnss fix; resolve lte via cell geolocation");
      }
      throw new Error("Unified payload contains neither gnss nor lte data");
    }
    target = envelope.gnss;
    deviceId = envelope.deviceId;
    uptimeMs = envelope.uptimeMs;
    source = envelope.source || (envelope.lte !== null ? "hybrid" : "gnss");
    if (envelope.lte !== null) {
      lte = tryValidateCellReport(envelope.lte);
    }
  }

  const lat = Number(target.lat);
  const lon = Number(target.lon);
  const alt = Number(target.alt);
  const acc = Number(target.acc);
  const deviceTime = new Date(target.time);

  if (!Number.isFinite(lat) || lat < -90 || lat > 90) {
    throw new Error("lat must be a number from -90 to 90");
  }
  if (!Number.isFinite(lon) || lon < -180 || lon > 180) {
    throw new Error("lon must be a number from -180 to 180");
  }
  if (!Number.isFinite(alt)) {
    throw new Error("alt must be a number");
  }
  if (!Number.isFinite(acc) || acc < 0) {
    throw new Error("acc must be a non-negative number");
  }
  if (Number.isNaN(deviceTime.getTime())) {
    throw new Error("time must be an ISO-8601 date/time");
  }

  return {
    id: generateRecordId(),
    lat,
    lon,
    alt,
    acc,
    deviceTime: deviceTime.toISOString(),
    receivedAt: new Date().toISOString(),
    topic,
    deviceId,
    source,
    uptimeMs,
    lte,
  };
}

export function extractInspectorPreview(parsed) {
  if (!isPlainObject(parsed)) {
    return { deviceId: "", source: "", uptimeMs: null, gnss: null, lte: null };
  }
  const deviceId = typeof parsed.device_id === "string" ? parsed.device_id.trim() : "";
  const uptimeMs = parseOptionalUptime(parsed.uptime_ms);
  const rawSource = typeof parsed.source === "string" ? parsed.source.trim().toLowerCase() : "";

  let lte = null;
  if (isPlainObject(parsed.lte)) {
    lte = tryValidateCellReport(parsed.lte) ?? parsed.lte;
  } else if (hasServingCellFields(parsed)) {
    lte = tryValidateCellReport(parsed) ?? parsed;
  }

  let gnss = null;
  if (isPlainObject(parsed.gnss)) {
    gnss = parsed.gnss;
  } else if (parsed.lat !== undefined && parsed.lon !== undefined) {
    gnss = { lat: parsed.lat, lon: parsed.lon, alt: parsed.alt, acc: parsed.acc, time: parsed.time };
  }

  const source = rawSource || (gnss && lte ? "hybrid" : gnss ? "gnss" : lte ? "lte" : "");
  return { deviceId, source, uptimeMs, gnss, lte };
}
