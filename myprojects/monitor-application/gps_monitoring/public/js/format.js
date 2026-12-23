const DEVICE_PALETTE = [
  "#38bdf8",
  "#22c55e",
  "#f59e0b",
  "#a855f7",
  "#fb7185",
  "#2dd4bf",
  "#f97316",
  "#818cf8",
];

export function deviceKey(deviceId) {
  return (deviceId && String(deviceId).trim()) || "unknown";
}

export function deviceLabel(deviceId) {
  return (deviceId && String(deviceId).trim()) || "Unnamed device";
}

export function deviceColor(deviceId) {
  const key = deviceKey(deviceId);
  let hash = 0;
  for (let i = 0; i < key.length; i += 1) {
    hash = ((hash << 5) - hash + key.charCodeAt(i)) | 0;
  }
  return DEVICE_PALETTE[Math.abs(hash) % DEVICE_PALETTE.length];
}

export function normalizeSource(source) {
  const val = String(source || "gnss").trim().toLowerCase();
  if (val === "lte" || val === "hybrid" || val === "gnss") return val;
  return "gnss";
}

export function sourceBadgeClass(source) {
  const normalized = normalizeSource(source);
  if (normalized === "lte") return "badge badge-lte";
  if (normalized === "hybrid") return "badge badge-hybrid";
  return "badge badge-gnss";
}

export function formatCoords(lat, lon) {
  if (!Number.isFinite(lat) || !Number.isFinite(lon)) return "—";
  return `${lat.toFixed(6)}, ${lon.toFixed(6)}`;
}

export function formatMeters(value) {
  if (!Number.isFinite(value)) return "—";
  if (value >= 1000) return `${(value / 1000).toFixed(2)} km`;
  return `${Math.round(value)} m`;
}

export function formatAccuracy(acc) {
  if (!Number.isFinite(acc)) return "—";
  if (acc >= 1000) return `±${(acc / 1000).toFixed(2)} km`;
  return `±${acc.toFixed(acc < 10 ? 1 : 0)} m`;
}

export function formatUptime(ms) {
  if (!Number.isFinite(ms) || ms < 0) return "—";
  const totalSec = Math.floor(ms / 1000);
  const hours = Math.floor(totalSec / 3600);
  const minutes = Math.floor((totalSec % 3600) / 60);
  const seconds = totalSec % 60;
  if (hours > 0) return `${hours}h ${minutes}m ${seconds}s`;
  if (minutes > 0) return `${minutes}m ${seconds}s`;
  return `${seconds}s`;
}

export function formatTime(isoString) {
  if (!isoString) return "—";
  const date = new Date(isoString);
  if (Number.isNaN(date.getTime())) return "—";
  return date.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit", second: "2-digit" });
}

export function formatDateTime(isoString) {
  if (!isoString) return "—";
  const date = new Date(isoString);
  if (Number.isNaN(date.getTime())) return "—";
  return date.toLocaleString([], {
    month: "short",
    day: "2-digit",
    hour: "2-digit",
    minute: "2-digit",
    second: "2-digit",
  });
}

export function haversineMeters(a, b) {
  const rad = Math.PI / 180;
  const dLat = (b.lat - a.lat) * rad;
  const dLon = (b.lon - a.lon) * rad;
  const lat1 = a.lat * rad;
  const lat2 = b.lat * rad;
  const h = Math.sin(dLat / 2) ** 2 + Math.cos(lat1) * Math.cos(lat2) * Math.sin(dLon / 2) ** 2;
  return 2 * 6_371_000 * Math.asin(Math.min(1, Math.sqrt(h)));
}

export function computeRouteDistance(points) {
  if (!points || points.length < 2) return 0;
  const byDevice = new Map();
  for (const point of points) {
    const key = deviceKey(point.deviceId);
    if (!byDevice.has(key)) byDevice.set(key, []);
    byDevice.get(key).push(point);
  }
  let total = 0;
  for (const list of byDevice.values()) {
    for (let i = 1; i < list.length; i += 1) {
      total += haversineMeters(list[i - 1], list[i]);
    }
  }
  return total;
}

export function escapeHtml(value) {
  return String(value ?? "")
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;")
    .replaceAll("'", "&#39;");
}

export function formatLteChips(lte) {
  if (!lte || typeof lte !== "object") return [];
  const chips = [];
  if (lte.mcc !== undefined && lte.mnc !== undefined) {
    chips.push(`PLMN ${lte.mcc}-${lte.mnc}`);
  }
  if (lte.tac !== null && lte.tac !== undefined) {
    chips.push(`TAC ${lte.tac}`);
  }
  if (lte.cid !== null && lte.cid !== undefined) {
    chips.push(`CID ${lte.cid}`);
  }
  if (lte.pci !== null && lte.pci !== undefined) {
    chips.push(`PCI ${lte.pci}`);
  }
  if (lte.rsrp !== null && lte.rsrp !== undefined) {
    chips.push(`RSRP ${lte.rsrp} dBm`);
  }
  if (Array.isArray(lte.ncells)) {
    chips.push(`${lte.ncells.length} ncells`);
  }
  if (lte.matchLevel) {
    chips.push(`Match ${lte.matchLevel}`);
  }
  return chips;
}

export function prettyRawJson(raw) {
  if (!raw) return "";
  try {
    return JSON.stringify(JSON.parse(raw), null, 2);
  } catch {
    return raw;
  }
}
