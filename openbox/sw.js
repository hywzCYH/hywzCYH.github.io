const CACHE_NAME = "openbox-web-v5";
const APP_SHELL = [
  "./", "./index.html", "./openbox.css", "./app.js", "./worker.js", "./manifest.webmanifest",
  "./pkg/tswn_wasm.js", "./pkg/tswn_wasm_bg.wasm",
  "./abcp5.html", "./DataStructure4.html", "./ort117/ort.min.js", "./ort117/ort-wasm-simd.wasm",
  "./abcp5/duo_features.js",
  "../abcp/model4.onnx", "../abcp/scale.txt",
];

self.addEventListener("install", (event) => {
  event.waitUntil(caches.open(CACHE_NAME).then((cache) => cache.addAll(APP_SHELL)));
  self.skipWaiting();
});

self.addEventListener("activate", (event) => {
  event.waitUntil(
    caches.keys().then((keys) => Promise.all(keys.filter((key) => key !== CACHE_NAME).map((key) => caches.delete(key)))),
  );
  self.clients.claim();
});

self.addEventListener("fetch", (event) => {
  const request = event.request;
  if (request.method !== "GET" || new URL(request.url).origin !== self.location.origin) return;
  event.respondWith(
    caches.match(request).then((cached) => cached || fetch(request).then((response) => {
      if (response.ok && (new URL(request.url).pathname.includes("/pkg/") ||
                           new URL(request.url).pathname.includes("/ort117/") ||
                           new URL(request.url).pathname.includes("/abcp5/") ||
                           new URL(request.url).pathname.includes("/abcp/"))) {
        const copy = response.clone();
        event.waitUntil(caches.open(CACHE_NAME).then((cache) => cache.put(request, copy)));
      }
      return response;
    })),
  );
});
