import {
  computeRouteDistance,
  deviceColor,
  deviceKey,
  deviceLabel,
  escapeHtml,
  formatAccuracy,
  formatCoords,
  formatDateTime,
  formatMeters,
  formatUptime,
  normalizeSource,
  sourceBadgeClass,
} from "./format.js";
import { MapController } from "./map-controller.js";
import {
  renderDevicesList,
  renderFixesList,
  renderInspectorList,
  summarizeDevices,
} from "./panels.js";
import { initSettingsDialog } from "./settings.js";

const state = {
  status: null,
  locations: [],
  messages: [],
  deviceFilter: "",
  sourceFilter: "",
  inspectorFilter: "",
  activeTab: "fixes",
  selectedPointId: null,
  expandedMessageIds: new Set(),
};

const els = {
  deviceFilter: document.getElementById("deviceFilter"),
  sourceFilterGroup: document.getElementById("sourceFilterGroup"),
  cellGeoPill: document.getElementById("cellGeoPill"),
  cellGeoLabel: document.getElementById("cellGeoLabel"),
  connectionPill: document.getElementById("connectionPill"),
  connectionLabel: document.getElementById("connectionLabel"),
  settingsButton: document.getElementById("settingsButton"),

  fixEyebrow: document.getElementById("fixEyebrow"),
  fixSourceBadge: document.getElementById("fixSourceBadge"),
  fixDeviceTag: document.getElementById("fixDeviceTag"),
  assetPosition: document.getElementById("assetPosition"),
  assetSubline: document.getElementById("assetSubline"),
  liveErrorBanner: document.getElementById("liveErrorBanner"),
  liveErrorText: document.getElementById("liveErrorText"),
  jumpInspectorBtn: document.getElementById("jumpInspectorBtn"),

  followButton: document.getElementById("followButton"),
  circlesButton: document.getElementById("circlesButton"),
  fitButton: document.getElementById("fitButton"),

  altitudeValue: document.getElementById("altitudeValue"),
  accuracyValue: document.getElementById("accuracyValue"),
  deviceTimeValue: document.getElementById("deviceTimeValue"),
  uptimeValue: document.getElementById("uptimeValue"),
  topicValue: document.getElementById("topicValue"),

  lteStrip: document.getElementById("lteTelemetryStrip"),
  ltePlmnValue: document.getElementById("ltePlmnValue"),
  lteTacValue: document.getElementById("lteTacValue"),
  lteCidValue: document.getElementById("lteCidValue"),
  lteRadioValue: document.getElementById("lteRadioValue"),
  lteSignalValue: document.getElementById("lteSignalValue"),
  lteNcellsValue: document.getElementById("lteNcellsValue"),

  fixesTabCount: document.getElementById("fixesTabCount"),
  devicesTabCount: document.getElementById("devicesTabCount"),
  inspectorTabCount: document.getElementById("inspectorTabCount"),
  inspectorErrorCount: document.getElementById("inspectorErrorCount"),

  distanceValue: document.getElementById("distanceValue"),
  invalidValue: document.getElementById("invalidValue"),
  deviceTotalValue: document.getElementById("deviceTotalValue"),
  historyList: document.getElementById("historyList"),
  devicesList: document.getElementById("devicesList"),
  inspectorList: document.getElementById("inspectorList"),

  clearLogsButton: document.getElementById("clearLogsButton"),
  showAllDevicesBtn: document.getElementById("showAllDevicesBtn"),
  clearMessagesButton: document.getElementById("clearMessagesButton"),
  inspectorFilterGroup: document.getElementById("inspectorFilterGroup"),
};

const mapController = new MapController("map", {
  onSelectPoint(point) {
    state.selectedPointId = point.id;
    renderTelemetry(point);
    renderPanels();
  },
});

const settingsDialog = initSettingsDialog({
  onStatusUpdated(nextStatus) {
    applyStatus(nextStatus);
  },
});

function getFilteredLocations() {
  return state.locations.filter((point) => {
    if (state.deviceFilter && deviceKey(point.deviceId) !== state.deviceFilter) {
      return false;
    }
    if (state.sourceFilter && normalizeSource(point.source) !== state.sourceFilter) {
      return false;
    }
    return true;
  });
}

function getActivePoint(filtered) {
  if (state.selectedPointId) {
    const found = filtered.find((p) => p.id === state.selectedPointId);
    if (found) return found;
  }
  return filtered.length > 0 ? filtered[filtered.length - 1] : null;
}

function renderDeviceFilterOptions(devices) {
  const current = state.deviceFilter;
  const options = [`<option value="">All devices (${devices.length})</option>`];
  for (const dev of devices) {
    const selected = dev.key === current ? "selected" : "";
    options.push(
      `<option value="${escapeHtml(dev.key)}" ${selected}>${escapeHtml(dev.label)} (${dev.points.length})</option>`,
    );
  }
  els.deviceFilter.innerHTML = options.join("");
}

function renderTelemetry(point) {
  if (!point) {
    els.fixEyebrow.textContent = "Live fix";
    els.fixSourceBadge.classList.add("hidden");
    els.fixDeviceTag.classList.add("hidden");
    els.assetPosition.textContent = "Waiting for telemetry";
    const topic = state.status?.config?.topic || "test/nrf91/#";
    els.assetSubline.textContent = `Listening on ${topic}`;
    els.altitudeValue.textContent = "—";
    els.accuracyValue.textContent = "—";
    els.deviceTimeValue.textContent = "—";
    els.uptimeValue.textContent = "—";
    els.topicValue.textContent = topic;
    els.lteStrip.classList.add("hidden");
    return;
  }

  const src = normalizeSource(point.source);
  const color = deviceColor(point.deviceId);

  els.fixEyebrow.textContent = state.selectedPointId === point.id ? "Selected fix" : "Live fix";
  els.fixSourceBadge.textContent = src.toUpperCase();
  els.fixSourceBadge.className = sourceBadgeClass(src);

  els.fixDeviceTag.innerHTML = `<span class="device-dot" style="background:${color}"></span>${escapeHtml(deviceLabel(point.deviceId))}`;
  els.fixDeviceTag.classList.remove("hidden");

  els.assetPosition.textContent = formatCoords(point.lat, point.lon);
  els.assetSubline.textContent = `Updated ${formatDateTime(point.receivedAt)}`;
  els.altitudeValue.textContent = `${Number(point.alt || 0).toFixed(1)} m`;
  els.accuracyValue.textContent = formatAccuracy(point.acc);
  els.deviceTimeValue.textContent = formatDateTime(point.deviceTime);
  els.uptimeValue.textContent = formatUptime(point.uptimeMs);
  els.topicValue.textContent = point.topic || "—";

  if (point.lte && typeof point.lte === "object") {
    const lte = point.lte;
    els.lteStrip.classList.remove("hidden");
    els.ltePlmnValue.textContent = `${lte.mcc ?? "—"} / ${lte.mnc ?? "—"}`;
    els.lteTacValue.textContent = lte.tac ?? "—";
    els.lteCidValue.textContent = lte.cid ?? "—";
    els.lteRadioValue.textContent = `${lte.pci ?? "—"} / ${lte.earfcn ?? "—"}`;
    const rsrp = lte.rsrp !== null && lte.rsrp !== undefined ? `${lte.rsrp} dBm` : "—";
    const rsrq = lte.rsrq !== null && lte.rsrq !== undefined ? `${lte.rsrq}` : "—";
    els.lteSignalValue.textContent = `${rsrp} · ${rsrq}`;
    els.lteNcellsValue.textContent = Array.isArray(lte.ncells) ? `${lte.ncells.length} cells` : "0 cells";
  } else {
    els.lteStrip.classList.add("hidden");
  }
}

function renderStatusUi() {
  const status = state.status;
  if (!status) return;

  els.connectionPill.dataset.state = status.state || "disconnected";
  const topic = status.config?.topic || "";
  const stateLabel = {
    connected: `Connected · ${topic}`,
    connecting: "Connecting…",
    disconnected: "Disconnected",
    error: "MQTT Error",
  }[status.state] || status.state;
  els.connectionLabel.textContent = stateLabel;

  const geo = status.cellGeo || {};
  els.cellGeoPill.dataset.state = geo.enabled ? (geo.lastError ? "error" : "enabled") : "disconnected";
  els.cellGeoLabel.textContent = geo.enabled ? `Cell Geo: ${geo.provider}` : "Cell Geo: Off";

  els.invalidValue.textContent = String(status.invalidMessages ?? 0);

  const errorBannerText = status.lastError || "";
  if (errorBannerText) {
    els.liveErrorText.textContent = errorBannerText;
    els.liveErrorBanner.classList.remove("hidden");
  } else {
    els.liveErrorBanner.classList.add("hidden");
  }
}

function renderPanels() {
  const filtered = getFilteredLocations();
  const devices = summarizeDevices(state.locations, state.messages);
  const errorCount = state.messages.filter((m) => m.status === "error").length;

  renderDeviceFilterOptions(devices);

  els.fixesTabCount.textContent = String(filtered.length);
  els.devicesTabCount.textContent = String(devices.length);
  els.deviceTotalValue.textContent = String(devices.length);
  els.inspectorTabCount.textContent = String(state.messages.length);
  els.inspectorErrorCount.textContent = String(errorCount);
  els.inspectorErrorCount.classList.toggle("hidden", errorCount === 0);

  els.distanceValue.textContent = formatMeters(computeRouteDistance(filtered));

  renderFixesList(els.historyList, filtered, {
    selectedId: state.selectedPointId,
    onSelect(point) {
      state.selectedPointId = point.id;
      renderTelemetry(point);
      mapController.focusPoint(point);
      renderPanels();
    },
  });

  renderDevicesList(els.devicesList, devices, {
    selectedDevice: state.deviceFilter,
    onSelectDevice(key) {
      state.deviceFilter = state.deviceFilter === key ? "" : key;
      state.selectedPointId = null;
      refreshAll({ focusLatest: true });
    },
  });

  renderInspectorList(els.inspectorList, state.messages, {
    filterStatus: state.inspectorFilter,
    expandedIds: state.expandedMessageIds,
    onToggleExpand(id) {
      if (state.expandedMessageIds.has(id)) state.expandedMessageIds.delete(id);
      else state.expandedMessageIds.add(id);
      renderPanels();
    },
  });
}

function refreshAll({ focusLatest = false } = {}) {
  const filtered = getFilteredLocations();
  const activePoint = getActivePoint(filtered);
  mapController.render(filtered, { focusLatest });
  renderTelemetry(activePoint);
  renderPanels();
}

function applyStatus(nextStatus) {
  state.status = nextStatus;
  renderStatusUi();
}

function switchTab(tabName) {
  state.activeTab = tabName;
  for (const btn of document.querySelectorAll(".tab-btn")) {
    const active = btn.dataset.tab === tabName;
    btn.classList.toggle("active", active);
    btn.setAttribute("aria-selected", String(active));
  }
  for (const pane of document.querySelectorAll(".tab-pane")) {
    pane.classList.toggle("active", pane.id === `pane-${tabName}`);
  }
}

/* Wire UI controls */
for (const btn of document.querySelectorAll(".tab-btn")) {
  btn.addEventListener("click", () => switchTab(btn.dataset.tab));
}

els.jumpInspectorBtn.addEventListener("click", () => {
  switchTab("inspector");
});

els.deviceFilter.addEventListener("change", () => {
  state.deviceFilter = els.deviceFilter.value;
  state.selectedPointId = null;
  refreshAll({ focusLatest: true });
});

els.sourceFilterGroup.addEventListener("click", (event) => {
  const btn = event.target.closest("[data-source]");
  if (!btn) return;
  state.sourceFilter = btn.dataset.source;
  for (const sibling of els.sourceFilterGroup.querySelectorAll(".seg-btn")) {
    sibling.classList.toggle("active", sibling === btn);
  }
  state.selectedPointId = null;
  refreshAll({ focusLatest: true });
});

els.inspectorFilterGroup.addEventListener("click", (event) => {
  const btn = event.target.closest("[data-status]");
  if (!btn) return;
  state.inspectorFilter = btn.dataset.status;
  for (const sibling of els.inspectorFilterGroup.querySelectorAll(".seg-btn")) {
    sibling.classList.toggle("active", sibling === btn);
  }
  renderPanels();
});

els.followButton.addEventListener("click", () => {
  const next = !mapController.follow;
  mapController.setFollow(next);
  els.followButton.classList.toggle("active", next);
  els.followButton.setAttribute("aria-pressed", String(next));
});

els.circlesButton.addEventListener("click", () => {
  const next = !mapController.showCircles;
  mapController.setShowCircles(next);
  els.circlesButton.classList.toggle("active", next);
  els.circlesButton.setAttribute("aria-pressed", String(next));
});

els.fitButton.addEventListener("click", () => mapController.fitAll());

els.settingsButton.addEventListener("click", () => settingsDialog.open(state.status));
els.cellGeoPill.addEventListener("click", () => settingsDialog.open(state.status));

els.showAllDevicesBtn.addEventListener("click", () => {
  state.deviceFilter = "";
  state.sourceFilter = "";
  state.selectedPointId = null;
  for (const sibling of els.sourceFilterGroup.querySelectorAll(".seg-btn")) {
    sibling.classList.toggle("active", sibling.dataset.source === "");
  }
  refreshAll({ focusLatest: true });
});

els.clearLogsButton.addEventListener("click", async () => {
  const response = await fetch("/api/locations/clear", { method: "POST" });
  if (response.ok) {
    state.locations = [];
    state.selectedPointId = null;
    applyStatus(await response.json());
    refreshAll();
  }
});

els.clearMessagesButton.addEventListener("click", async () => {
  const response = await fetch("/api/messages/clear", { method: "POST" });
  if (response.ok) {
    state.messages = [];
    state.expandedMessageIds.clear();
    applyStatus(await response.json());
    renderPanels();
  }
});

/* Initial data load + SSE live stream */
async function bootstrap() {
  const [statusRes, locRes, msgRes] = await Promise.all([
    fetch("/api/status"),
    fetch("/api/locations?limit=2000"),
    fetch("/api/messages?limit=200"),
  ]);

  if (statusRes.ok) applyStatus(await statusRes.json());
  if (locRes.ok) state.locations = await locRes.json();
  if (msgRes.ok) state.messages = await msgRes.json();

  refreshAll({ focusLatest: true });

  const stream = new EventSource("/api/events");
  stream.addEventListener("status", (event) => {
    applyStatus(JSON.parse(event.data));
  });

  stream.addEventListener("location", (event) => {
    const location = JSON.parse(event.data);
    state.locations.push(location);
    if (state.locations.length > 5_000) state.locations.shift();
    if (mapController.follow) state.selectedPointId = null;
    refreshAll({ focusLatest: mapController.follow });
  });

  stream.addEventListener("mqtt-message", (event) => {
    const entry = JSON.parse(event.data);
    state.messages.push(entry);
    if (state.messages.length > 200) state.messages.shift();
    renderPanels();
  });

  stream.addEventListener("history-cleared", () => {
    state.locations = [];
    state.selectedPointId = null;
    refreshAll();
  });

  stream.addEventListener("messages-cleared", () => {
    state.messages = [];
    state.expandedMessageIds.clear();
    renderPanels();
  });
}

bootstrap().catch((error) => {
  console.error("Failed to initialize dashboard:", error);
});
