export function initSettingsDialog({ onStatusUpdated }) {
  const dialog = document.getElementById("settingsDialog");
  const form = document.getElementById("settingsForm");
  const feedback = document.getElementById("formFeedback");

  const closeBtn = document.getElementById("closeDialogBtn");
  const cancelBtn = document.getElementById("cancelSettingsBtn");
  const testMqttBtn = document.getElementById("testMqttButton");
  const disconnectMqttBtn = document.getElementById("disconnectMqttButton");
  const testCellGeoBtn = document.getElementById("testCellGeoButton");
  const testPostgresBtn = document.getElementById("testPostgresButton");
  const saveBtn = document.getElementById("saveSettingsBtn");

  const providerSelect = document.getElementById("cellGeoProvider");
  const apiKeyWrap = document.getElementById("cellGeoApiKeyWrap");
  const endpointWrap = document.getElementById("cellGeoEndpointWrap");
  const localDbWrap = document.getElementById("cellGeoLocalDbWrap");
  const clearKeyWrap = document.getElementById("cellGeoClearKeyWrap");

  function setFeedback(text, kind = "") {
    feedback.textContent = text;
    feedback.className = `form-feedback ${kind}`.trim();
  }

  function updateProviderFields() {
    const provider = providerSelect.value;
    const isApi = provider === "unwiredlabs" || provider === "google" || provider === "nrfcloud";
    const isLocal = provider === "opencellid_local";

    apiKeyWrap.classList.toggle("hidden", !isApi);
    endpointWrap.classList.toggle("hidden", !isApi);
    clearKeyWrap.classList.toggle("hidden", !isApi);
    localDbWrap.classList.toggle("hidden", !isLocal);
  }

  providerSelect.addEventListener("change", updateProviderFields);

  function readFormPayload() {
    return {
      protocol: document.getElementById("protocol").value,
      port: Number(document.getElementById("port").value),
      host: document.getElementById("host").value.trim(),
      topic: document.getElementById("topic").value.trim(),
      clientId: document.getElementById("clientId").value.trim(),
      qos: Number(document.getElementById("qos").value),
      username: document.getElementById("username").value.trim(),
      password: document.getElementById("password").value,
      rejectUnauthorized: document.getElementById("rejectUnauthorized").checked,
      clearPassword: document.getElementById("clearPassword").checked,

      cellGeoProvider: providerSelect.value,
      cellGeoApiKey: document.getElementById("cellGeoApiKey").value,
      cellGeoEndpoint: document.getElementById("cellGeoEndpoint").value.trim(),
      cellGeoLocalDbPath: document.getElementById("cellGeoLocalDbPath").value.trim(),
      clearCellGeoApiKey: document.getElementById("clearCellGeoApiKey").checked,

      dbHost: document.getElementById("dbHost").value.trim(),
      dbPort: Number(document.getElementById("dbPort").value || 5432),
      dbDatabase: document.getElementById("dbDatabase").value.trim(),
      dbUsername: document.getElementById("dbUsername").value.trim(),
      dbPassword: document.getElementById("dbPassword").value,
      dbSsl: document.getElementById("dbSsl").checked,
      clearDbPassword: document.getElementById("clearDbPassword").checked,
    };
  }

  function populate(status) {
    if (!status) return;
    const cfg = status.config || {};
    document.getElementById("protocol").value = cfg.protocol || "mqtt";
    document.getElementById("port").value = cfg.port || 1883;
    document.getElementById("host").value = cfg.host || "";
    document.getElementById("topic").value = cfg.topic || "test/nrf91/#";
    document.getElementById("clientId").value = cfg.clientId || "gps-monitoring-web";
    document.getElementById("qos").value = String(cfg.qos ?? 1);
    document.getElementById("username").value = cfg.username || "";
    document.getElementById("password").value = "";
    document.getElementById("passwordHint").textContent = cfg.passwordSet ? "saved" : "optional";
    document.getElementById("rejectUnauthorized").checked = cfg.rejectUnauthorized !== false;
    document.getElementById("clearPassword").checked = false;

    const geo = status.cellGeoConfig || {};
    providerSelect.value = geo.provider || "none";
    document.getElementById("cellGeoApiKey").value = "";
    document.getElementById("cellGeoKeyHint").textContent = geo.apiKeySet ? "saved" : "required";
    document.getElementById("cellGeoEndpoint").value = geo.endpoint || "";
    document.getElementById("cellGeoLocalDbPath").value = geo.localDbPath || "";
    document.getElementById("clearCellGeoApiKey").checked = false;
    updateProviderFields();

    const db = status.databaseConfig || {};
    document.getElementById("dbHost").value = db.host || "";
    document.getElementById("dbPort").value = db.port || 5432;
    document.getElementById("dbDatabase").value = db.database || "";
    document.getElementById("dbUsername").value = db.username || "";
    document.getElementById("dbPassword").value = "";
    document.getElementById("dbPasswordHint").textContent = db.passwordSet ? "saved" : "optional";
    document.getElementById("dbSsl").checked = db.ssl !== false;
    document.getElementById("clearDbPassword").checked = false;

    setFeedback("");
  }

  async function runAction(button, label, fn) {
    const original = button.textContent;
    button.disabled = true;
    button.textContent = label;
    setFeedback("");
    try {
      const result = await fn();
      setFeedback(result.message || "Done.", "ok");
      return result;
    } catch (error) {
      setFeedback(error.message || "Action failed", "err");
      return null;
    } finally {
      button.disabled = false;
      button.textContent = original;
    }
  }

  async function apiJson(url, method, body) {
    const response = await fetch(url, {
      method,
      headers: { "Content-Type": "application/json" },
      body: body === undefined ? undefined : JSON.stringify(body),
    });
    const data = await response.json().catch(() => ({}));
    if (!response.ok) {
      throw new Error(data.error || `Request failed (${response.status})`);
    }
    return data;
  }

  testMqttBtn.addEventListener("click", () => {
    runAction(testMqttBtn, "Testing…", () => apiJson("/api/test/mqtt", "POST", readFormPayload()));
  });

  disconnectMqttBtn.addEventListener("click", () => {
    runAction(disconnectMqttBtn, "Disconnecting…", async () => {
      const next = await apiJson("/api/disconnect", "POST");
      if (onStatusUpdated) onStatusUpdated(next);
      return { message: "MQTT disconnected." };
    });
  });

  testCellGeoBtn.addEventListener("click", () => {
    runAction(testCellGeoBtn, "Testing…", () => apiJson("/api/test/cell-geo", "POST", readFormPayload()));
  });

  testPostgresBtn.addEventListener("click", () => {
    runAction(testPostgresBtn, "Testing…", () => apiJson("/api/test/postgres", "POST", readFormPayload()));
  });

  form.addEventListener("submit", async (event) => {
    event.preventDefault();
    const saved = await runAction(saveBtn, "Saving…", async () => {
      const next = await apiJson("/api/config", "PUT", readFormPayload());
      if (onStatusUpdated) onStatusUpdated(next);
      return { message: "Configuration saved and reconnecting." };
    });
    if (saved) {
      setTimeout(() => dialog.close(), 350);
    }
  });

  closeBtn.addEventListener("click", () => dialog.close());
  cancelBtn.addEventListener("click", () => dialog.close());

  return {
    open(status) {
      populate(status);
      dialog.showModal();
    },
  };
}
