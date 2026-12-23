import {
  deviceColor,
  deviceKey,
  deviceLabel,
  escapeHtml,
  formatAccuracy,
  formatCoords,
  formatDateTime,
  formatLteChips,
  normalizeSource,
} from "./format.js";

function buildPopupHtml(point) {
  const color = deviceColor(point.deviceId);
  const src = normalizeSource(point.source).toUpperCase();
  const chips = formatLteChips(point.lte);
  const cellLine = chips.length > 0
    ? `<div class="popup-mono" style="margin-top:4px">${escapeHtml(chips.join(" · "))}</div>`
    : "";

  return `
    <div class="popup-title">
      <span class="device-dot" style="background:${color}"></span>
      <span>${escapeHtml(deviceLabel(point.deviceId))}</span>
      <span class="badge badge-${normalizeSource(point.source)}">${src}</span>
    </div>
    <div class="popup-mono">${escapeHtml(formatCoords(point.lat, point.lon))}</div>
    <div class="popup-mono">Acc ${escapeHtml(formatAccuracy(point.acc))} · Alt ${Number(point.alt || 0).toFixed(1)} m</div>
    <div class="popup-mono">${escapeHtml(formatDateTime(point.deviceTime))} · ${escapeHtml(point.topic || "—")}</div>
    ${cellLine}
  `;
}

export class MapController {
  constructor(elementId, { onSelectPoint } = {}) {
    this.onSelectPoint = onSelectPoint;
    this.follow = true;
    this.showCircles = true;
    this.hasCentered = false;

    this.map = L.map(elementId, {
      zoomControl: false,
      attributionControl: true,
    }).setView([13.7563, 100.5018], 12);

    const osmStandard = L.tileLayer("https://tile.openstreetmap.org/{z}/{x}/{y}.png", {
      attribution: "&copy; OpenStreetMap contributors",
      maxZoom: 19,
    });

    const openTopo = L.tileLayer("https://{s}.tile.opentopomap.org/{z}/{x}/{y}.png", {
      attribution: "&copy; OpenStreetMap contributors, SRTM | Map style: &copy; OpenTopoMap (CC-BY-SA)",
      maxZoom: 17,
      subdomains: "abc",
    });

    const cartoDark = L.tileLayer("https://{s}.basemaps.cartocdn.com/dark_all/{z}/{x}/{y}{r}.png", {
      attribution: "&copy; OpenStreetMap contributors &copy; CARTO",
      maxZoom: 19,
      subdomains: "abcd",
    });

    osmStandard.addTo(this.map);

    L.control.layers(
      {
        "OpenStreetMap": osmStandard,
        "OpenTopoMap": openTopo,
        "Dark (CARTO)": cartoDark,
      },
      null,
      { position: "topright", collapsed: true },
    ).addTo(this.map);

    L.control.zoom({ position: "topright" }).addTo(this.map);

    this.routesLayer = L.layerGroup().addTo(this.map);
    this.circlesLayer = L.layerGroup().addTo(this.map);
    this.pointsLayer = L.layerGroup().addTo(this.map);
    this.latestLayer = L.layerGroup().addTo(this.map);

    this.markerById = new Map();
    this.allPoints = [];
  }

  setFollow(enabled) {
    this.follow = Boolean(enabled);
  }

  setShowCircles(enabled) {
    this.showCircles = Boolean(enabled);
    if (this.showCircles) {
      if (!this.map.hasLayer(this.circlesLayer)) this.circlesLayer.addTo(this.map);
    } else if (this.map.hasLayer(this.circlesLayer)) {
      this.map.removeLayer(this.circlesLayer);
    }
  }

  render(points, { focusLatest = false } = {}) {
    this.allPoints = points;
    this.routesLayer.clearLayers();
    this.circlesLayer.clearLayers();
    this.pointsLayer.clearLayers();
    this.latestLayer.clearLayers();
    this.markerById.clear();

    if (points.length === 0) return;

    const grouped = new Map();
    for (const point of points) {
      const key = deviceKey(point.deviceId);
      if (!grouped.has(key)) grouped.set(key, []);
      grouped.get(key).push(point);
    }

    for (const [key, list] of grouped.entries()) {
      const color = deviceColor(key);

      if (list.length > 1) {
        L.polyline(
          list.map((p) => [p.lat, p.lon]),
          { color, weight: 2.5, opacity: 0.72 },
        ).addTo(this.routesLayer);
      }

      const lastIndex = list.length - 1;
      for (let i = 0; i < list.length; i += 1) {
        const point = list[i];
        const isLatest = i === lastIndex;

        if (isLatest) {
          if (Number.isFinite(point.acc) && point.acc > 0) {
            L.circle([point.lat, point.lon], {
              radius: point.acc,
              color,
              weight: 1,
              opacity: 0.55,
              fillColor: color,
              fillOpacity: 0.12,
            }).addTo(this.circlesLayer);
          }

          const marker = L.circleMarker([point.lat, point.lon], {
            radius: 7.5,
            color: "#08111a",
            weight: 2.5,
            fillColor: color,
            fillOpacity: 1,
          })
            .bindPopup(buildPopupHtml(point))
            .addTo(this.latestLayer);

          marker.on("click", () => {
            if (this.onSelectPoint) this.onSelectPoint(point);
          });
          this.markerById.set(point.id, marker);
        } else {
          const dot = L.circleMarker([point.lat, point.lon], {
            radius: 3.5,
            color,
            weight: 1,
            fillColor: color,
            fillOpacity: 0.55,
          })
            .bindPopup(buildPopupHtml(point))
            .addTo(this.pointsLayer);

          dot.on("click", () => {
            if (this.onSelectPoint) this.onSelectPoint(point);
          });
          this.markerById.set(point.id, dot);
        }
      }
    }

    const latest = points[points.length - 1];
    if (latest && (focusLatest || !this.hasCentered)) {
      if (!this.hasCentered && points.length > 1) {
        this.fitAll();
      } else if (this.follow || !this.hasCentered) {
        const zoom = Math.max(this.map.getZoom(), 15);
        this.map.setView([latest.lat, latest.lon], zoom, { animate: this.hasCentered });
      }
      this.hasCentered = true;
    }
  }

  focusPoint(point) {
    if (!point) return;
    const zoom = Math.max(this.map.getZoom(), 16);
    this.map.setView([point.lat, point.lon], zoom, { animate: true });
    const marker = this.markerById.get(point.id);
    if (marker) marker.openPopup();
  }

  fitAll() {
    if (this.allPoints.length === 0) return;
    if (this.allPoints.length === 1) {
      const only = this.allPoints[0];
      this.map.setView([only.lat, only.lon], 15, { animate: true });
      return;
    }
    const bounds = L.latLngBounds(this.allPoints.map((p) => [p.lat, p.lon]));
    this.map.fitBounds(bounds, { padding: [56, 56], maxZoom: 17 });
  }
}
