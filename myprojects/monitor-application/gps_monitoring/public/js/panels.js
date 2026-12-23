import {
  computeRouteDistance,
  deviceColor,
  deviceKey,
  deviceLabel,
  escapeHtml,
  formatAccuracy,
  formatCoords,
  formatDateTime,
  formatLteChips,
  formatMeters,
  formatTime,
  normalizeSource,
  prettyRawJson,
  sourceBadgeClass,
} from "./format.js";

function renderEmptyState(title, subtitle) {
  return `
    <li class="empty-state">
      <strong>${escapeHtml(title)}</strong>
      <p>${escapeHtml(subtitle)}</p>
    </li>
  `;
}

export function renderFixesList(container, points, { selectedId, onSelect }) {
  if (points.length === 0) {
    container.innerHTML = renderEmptyState(
      "No fixes match this filter",
      "Valid GNSS or geolocated LTE reports will appear here.",
    );
    return;
  }

  const recent = points.slice(-150).reverse();
  container.innerHTML = recent.map((point) => {
    const color = deviceColor(point.deviceId);
    const src = normalizeSource(point.source);
    const lteChips = formatLteChips(point.lte);
    const isSelected = point.id === selectedId;

    return `
      <li class="list-card clickable ${isSelected ? "selected" : ""}" data-point-id="${escapeHtml(point.id)}">
        <div class="card-row-top">
          <div class="card-row-left">
            <span class="device-dot" style="background:${color}"></span>
            <span class="device-tag">${escapeHtml(deviceLabel(point.deviceId))}</span>
            <span class="${sourceBadgeClass(src)}">${src}</span>
          </div>
          <span class="card-time">${escapeHtml(formatTime(point.deviceTime))}</span>
        </div>
        <div class="card-coords">${escapeHtml(formatCoords(point.lat, point.lon))}</div>
        <div class="card-meta">
          <span>Acc ${escapeHtml(formatAccuracy(point.acc))}</span>
          <span>Alt ${Number(point.alt || 0).toFixed(1)} m</span>
          <span>${escapeHtml(point.topic || "—")}</span>
        </div>
        ${lteChips.length > 0 ? `<div class="cell-chips">${lteChips.map((chip) => `<span class="cell-chip">${escapeHtml(chip)}</span>`).join("")}</div>` : ""}
      </li>
    `;
  }).join("");

  const byId = new Map(recent.map((p) => [p.id, p]));
  container.onclick = (event) => {
    const card = event.target.closest("[data-point-id]");
    if (!card) return;
    const point = byId.get(card.dataset.pointId);
    if (point && onSelect) onSelect(point);
  };
}

export function summarizeDevices(locations, inspectorMessages) {
  const map = new Map();

  const ensure = (rawId) => {
    const key = deviceKey(rawId);
    if (!map.has(key)) {
      map.set(key, {
        key,
        label: deviceLabel(rawId),
        color: deviceColor(key),
        points: [],
        latestFix: null,
        latestMessage: null,
        errorCount: 0,
      });
    }
    return map.get(key);
  };

  for (const point of locations) {
    const dev = ensure(point.deviceId);
    dev.points.push(point);
    dev.latestFix = point;
  }

  for (const msg of inspectorMessages) {
    if (!msg.deviceId && msg.status === "error") continue;
    const dev = ensure(msg.deviceId);
    dev.latestMessage = msg;
    if (msg.status === "error") dev.errorCount += 1;
  }

  return Array.from(map.values()).sort((a, b) => {
    const timeA = a.latestFix?.receivedAt || a.latestMessage?.receivedAt || "";
    const timeB = b.latestFix?.receivedAt || b.latestMessage?.receivedAt || "";
    return timeB.localeCompare(timeA);
  });
}

export function renderDevicesList(container, devices, { selectedDevice, onSelectDevice }) {
  if (devices.length === 0) {
    container.innerHTML = renderEmptyState(
      "No devices seen yet",
      "Devices will be listed automatically as MQTT messages arrive.",
    );
    return;
  }

  container.innerHTML = devices.map((dev) => {
    const isSelected = selectedDevice === dev.key;
    const latest = dev.latestFix;
    const latestLte = latest?.lte || dev.latestMessage?.lte || null;
    const chips = formatLteChips(latestLte);
    const src = latest ? normalizeSource(latest.source) : (dev.latestMessage?.source || "");
    const lastSeen = latest?.receivedAt || dev.latestMessage?.receivedAt || "";

    return `
      <li class="list-card clickable ${isSelected ? "selected" : ""}" data-device-key="${escapeHtml(dev.key)}">
        <div class="card-row-top">
          <div class="card-row-left">
            <span class="device-dot" style="background:${dev.color}"></span>
            <span class="device-tag">${escapeHtml(dev.label)}</span>
            ${src ? `<span class="${sourceBadgeClass(src)}">${escapeHtml(src)}</span>` : ""}
          </div>
          <span class="card-time">${escapeHtml(formatTime(lastSeen))}</span>
        </div>
        <div class="card-coords">${latest ? escapeHtml(formatCoords(latest.lat, latest.lon)) : "No plotted coordinates yet"}</div>
        <div class="card-meta">
          <span>${dev.points.length} fixes</span>
          <span>Route ${escapeHtml(formatMeters(computeRouteDistance(dev.points)))}</span>
          ${dev.errorCount > 0 ? `<span style="color:#fda4af">${dev.errorCount} errors</span>` : ""}
        </div>
        ${chips.length > 0 ? `<div class="cell-chips">${chips.map((chip) => `<span class="cell-chip">${escapeHtml(chip)}</span>`).join("")}</div>` : ""}
      </li>
    `;
  }).join("");

  container.onclick = (event) => {
    const card = event.target.closest("[data-device-key]");
    if (!card || !onSelectDevice) return;
    onSelectDevice(card.dataset.deviceKey);
  };
}

export function renderInspectorList(container, messages, { filterStatus, expandedIds, onToggleExpand }) {
  const filtered = filterStatus
    ? messages.filter((msg) => msg.status === filterStatus)
    : messages;

  if (filtered.length === 0) {
    container.innerHTML = renderEmptyState(
      "No MQTT messages captured",
      "Incoming raw MQTT messages — including invalid JSON or unresolved LTE cell reports — stream here live.",
    );
    return;
  }

  const recent = filtered.slice(-100).reverse();
  container.innerHTML = recent.map((msg) => {
    const isError = msg.status === "error";
    const isExpanded = expandedIds.has(msg.id);
    const lteChips = formatLteChips(msg.lte);
    const statusBadge = isError
      ? `<span class="badge badge-error">Error</span>`
      : `<span class="${sourceBadgeClass(msg.source || "gnss")}">Plotted · ${escapeHtml((msg.source || "gnss").toUpperCase())}</span>`;

    return `
      <li class="list-card ${isError ? "is-error" : ""}" data-msg-id="${escapeHtml(msg.id)}">
        <div class="card-row-top">
          <div class="card-row-left">
            ${statusBadge}
            ${msg.deviceId ? `<span class="device-tag">${escapeHtml(msg.deviceId)}</span>` : ""}
          </div>
          <span class="card-time">${escapeHtml(formatDateTime(msg.receivedAt))}</span>
        </div>
        <div class="card-meta">
          <span>Topic: ${escapeHtml(msg.topic || "—")}</span>
          ${msg.coords ? `<span>${escapeHtml(formatCoords(msg.coords.lat, msg.coords.lon))}</span>` : ""}
        </div>
        ${isError && msg.error ? `<div class="inspector-error">${escapeHtml(msg.error)}</div>` : ""}
        ${lteChips.length > 0 ? `<div class="cell-chips">${lteChips.map((chip) => `<span class="cell-chip">${escapeHtml(chip)}</span>`).join("")}</div>` : ""}
        <div class="inspector-raw-wrap">
          <div class="inspector-raw-actions">
            <button type="button" class="link-btn" data-action="toggle-raw" data-msg-id="${escapeHtml(msg.id)}">
              ${isExpanded ? "Hide raw JSON" : "Show raw JSON"}
            </button>
            <button type="button" class="link-btn" data-action="copy-raw" data-msg-id="${escapeHtml(msg.id)}">
              Copy
            </button>
          </div>
          ${isExpanded ? `<pre class="raw-pre">${escapeHtml(prettyRawJson(msg.raw))}</pre>` : ""}
        </div>
      </li>
    `;
  }).join("");

  const byId = new Map(recent.map((m) => [m.id, m]));
  container.onclick = async (event) => {
    const btn = event.target.closest("[data-action]");
    if (!btn) return;
    const id = btn.dataset.msgId;
    if (btn.dataset.action === "toggle-raw") {
      if (onToggleExpand) onToggleExpand(id);
    } else if (btn.dataset.action === "copy-raw") {
      const msg = byId.get(id);
      if (msg && navigator.clipboard) {
        try {
          await navigator.clipboard.writeText(msg.raw || "");
          btn.textContent = "Copied";
          setTimeout(() => { btn.textContent = "Copy"; }, 1200);
        } catch {
          btn.textContent = "Copy failed";
        }
      }
    }
  };
}
