import { createServer } from "node:http";
import { createReadStream } from "node:fs";
import { extname, join, normalize } from "node:path";
import { formatErrorMessage } from "./config.js";

const MAX_REQUEST_BYTES = 64 * 1024;

const MIME_TYPES = {
  ".css": "text/css; charset=utf-8",
  ".html": "text/html; charset=utf-8",
  ".js": "text/javascript; charset=utf-8",
  ".json": "application/json; charset=utf-8",
  ".png": "image/png",
  ".svg": "image/svg+xml",
  ".woff2": "font/woff2",
};

function jsonResponse(response, status, value) {
  response.writeHead(status, {
    "Content-Type": "application/json; charset=utf-8",
    "Cache-Control": "no-store",
    "X-Content-Type-Options": "nosniff",
  });
  response.end(JSON.stringify(value));
}

function readJsonBody(request) {
  return new Promise((resolve, reject) => {
    const chunks = [];
    let total = 0;
    request.on("data", (chunk) => {
      total += chunk.length;
      if (total > MAX_REQUEST_BYTES) {
        reject(Object.assign(new Error("Request body is too large"), { status: 413 }));
        request.destroy();
        return;
      }
      chunks.push(chunk);
    });
    request.on("end", () => {
      try {
        resolve(JSON.parse(Buffer.concat(chunks).toString("utf8")));
      } catch {
        reject(Object.assign(new Error("Request body must be valid JSON"), { status: 400 }));
      }
    });
    request.on("error", reject);
  });
}

function resolveStaticFile(pathname, appDir, publicDir) {
  if (pathname.startsWith("/vendor/leaflet/")) {
    const relative = pathname.slice("/vendor/leaflet/".length);
    const root = join(appDir, "node_modules", "leaflet", "dist");
    const file = normalize(join(root, relative));
    return file.startsWith(root) ? file : null;
  }
  const relative = pathname === "/" ? "index.html" : pathname.slice(1);
  const file = normalize(join(publicDir, relative));
  return file.startsWith(publicDir) ? file : null;
}

function serveStatic(pathname, response, appDir, publicDir) {
  const file = resolveStaticFile(pathname, appDir, publicDir);
  if (!file) return jsonResponse(response, 404, { error: "Not found" });

  const stream = createReadStream(file);
  stream.on("error", (error) => {
    if (!response.headersSent) {
      jsonResponse(response, error.code === "ENOENT" ? 404 : 500, { error: "File unavailable" });
    } else {
      response.destroy(error);
    }
  });
  stream.on("open", () => {
    response.writeHead(200, {
      "Content-Type": MIME_TYPES[extname(file)] || "application/octet-stream",
      "Cache-Control": pathname.startsWith("/vendor/") ? "public, max-age=86400" : "no-cache",
      "X-Content-Type-Options": "nosniff",
    });
    stream.pipe(response);
  });
  return undefined;
}

export function createHttpServer(service, { appDir, publicDir }) {
  return createServer(async (request, response) => {
    const url = new URL(request.url, "http://localhost");
    try {
      if (request.method === "GET" && url.pathname === "/api/status") {
        return jsonResponse(response, 200, service.status());
      }

      if (request.method === "GET" && url.pathname === "/api/locations") {
        const limit = Number.parseInt(url.searchParams.get("limit") || "500", 10);
        const deviceId = url.searchParams.get("deviceId") || "";
        const source = url.searchParams.get("source") || "";
        return jsonResponse(response, 200, service.getLocations({ limit, deviceId, source }));
      }

      if (request.method === "GET" && url.pathname === "/api/messages") {
        const limit = Number.parseInt(url.searchParams.get("limit") || "100", 10);
        const status = url.searchParams.get("status") || "";
        return jsonResponse(response, 200, service.getMessages({ limit, status }));
      }

      if (request.method === "PUT" && url.pathname === "/api/config") {
        const status = await service.saveConfig(await readJsonBody(request));
        return jsonResponse(response, 200, status);
      }

      if (request.method === "POST" && url.pathname === "/api/test/mqtt") {
        return jsonResponse(response, 200, await service.testMqtt(await readJsonBody(request)));
      }

      if (request.method === "POST" && url.pathname === "/api/test/postgres") {
        return jsonResponse(response, 200, await service.testDatabase(await readJsonBody(request)));
      }

      if (request.method === "POST" && url.pathname === "/api/test/cell-geo") {
        return jsonResponse(response, 200, await service.testCellGeo(await readJsonBody(request)));
      }

      if (request.method === "POST" && url.pathname === "/api/connect") {
        service.connect();
        return jsonResponse(response, 202, service.status());
      }

      if (request.method === "POST" && url.pathname === "/api/disconnect") {
        service.disconnect();
        return jsonResponse(response, 200, service.status());
      }

      if (request.method === "POST" && url.pathname === "/api/locations/clear") {
        const status = await service.clearHistory();
        return jsonResponse(response, 200, status);
      }

      if (request.method === "POST" && url.pathname === "/api/messages/clear") {
        const status = service.clearMessages();
        return jsonResponse(response, 200, status);
      }

      if (request.method === "GET" && url.pathname === "/api/events") {
        response.writeHead(200, {
          "Content-Type": "text/event-stream",
          "Cache-Control": "no-cache",
          Connection: "keep-alive",
        });
        response.write(`event: status\ndata: ${JSON.stringify(service.status())}\n\n`);
        const heartbeat = setInterval(() => response.write(": heartbeat\n\n"), 25_000);
        heartbeat.unref?.();
        service.addListener(response, heartbeat);
        request.on("close", () => {
          service.removeListener(response);
        });
        return undefined;
      }

      if (request.method !== "GET") {
        return jsonResponse(response, 404, { error: "Not found" });
      }

      return serveStatic(url.pathname, response, appDir, publicDir);
    } catch (error) {
      console.error(error);
      return jsonResponse(response, error.status || 400, {
        error: formatErrorMessage(error) || "Request failed",
      });
    }
  });
}
