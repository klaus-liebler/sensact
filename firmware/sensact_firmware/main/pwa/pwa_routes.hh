#pragma once
// Installierbare mobile Bedienung (PWA) und Sensact-Logo (auch /favicon.ico): oeffentliche Routen OHNE Login.
//
// Chrome bietet "Installieren" (statt nur "Zum Startbildschirm hinzufuegen") nur mit einem Web-App-
// Manifest samt Icons 192/512 px, ueber HTTPS. Das Manifest laedt der Browser ohne Cookies
// (CORS-Modus "omit"), ebenso iOS das apple-touch-icon - hinter dem Login des Catch-all-Handlers
// "/*" bekaeme er das Login-Formular. Deshalb eigene Routen, VOR wm->RegisterHTTPDHandlers()
// registriert (esp_http_server prueft die Handler in Registrierungsreihenfolge). Sie liefern nur
// Konstanten aus, nichts Schuetzenswertes.
//
// Icons: main/pwa/make_icons.py (Geometrie des Logos an einer Stelle), eingebettet ueber
// main/CMakeLists.txt. Die mobile Seite bindet Manifest, Icon und Service Worker ein
// (web/mobile/mobile_app.ts, prepareDocument()).
#include <esp_http_server.h>
#include <cstdint>

extern const uint8_t sensact_192_png_start[] asm("_binary_sensact_192_png_start");
extern const uint8_t sensact_192_png_end[] asm("_binary_sensact_192_png_end");
extern const uint8_t sensact_512_png_start[] asm("_binary_sensact_512_png_start");
extern const uint8_t sensact_512_png_end[] asm("_binary_sensact_512_png_end");
extern const uint8_t sensact_maskable_512_png_start[] asm("_binary_sensact_maskable_512_png_start");
extern const uint8_t sensact_maskable_512_png_end[] asm("_binary_sensact_maskable_512_png_end");

namespace sensact::pwa
{
    // scope "/": Login-Formular und Desktop-Oberflaeche bleiben in der App (keine URL-Leiste).
    constexpr const char MANIFEST[] = R"({
  "id": "/mobil",
  "name": "Sensact",
  "short_name": "Sensact",
  "description": "Lampen und Rollläden des Hauses",
  "start_url": "/mobil",
  "scope": "/",
  "display": "standalone",
  "orientation": "portrait",
  "background_color": "#070f1c",
  "theme_color": "#070f1c",
  "icons": [
    {"src": "/sensact-192.png", "sizes": "192x192", "type": "image/png", "purpose": "any"},
    {"src": "/sensact-512.png", "sizes": "512x512", "type": "image/png", "purpose": "any"},
    {"src": "/sensact-maskable-512.png", "sizes": "512x512", "type": "image/png", "purpose": "maskable"}
  ]
})";

    // Minimaler Service Worker: aeltere Chrome-Versionen verlangen fuer "Installieren" einen mit
    // fetch-Handler. Kein Offline-Cache (die Bedienung braucht ohnehin die Station); Seitenaufrufe
    // gehen unveraendert ans Netz, alles andere (WebSocket, Dateien) faengt er gar nicht ab.
    constexpr const char SERVICE_WORKER[] = R"(self.addEventListener("install", () => self.skipWaiting());
self.addEventListener("activate", (e) => e.waitUntil(self.clients.claim()));
self.addEventListener("fetch", (e) => {
  if (e.request.mode === "navigate") e.respondWith(fetch(e.request));
});
)";

    inline esp_err_t send(httpd_req_t *req, const char *type, const char *cache, const void *data, size_t len)
    {
        httpd_resp_set_type(req, type);
        httpd_resp_set_hdr(req, "Cache-Control", cache);
        return httpd_resp_send(req, static_cast<const char *>(data), len);
    }

    /// Vor wm->RegisterHTTPDHandlers() aufrufen. Belegt 6 der max_uri_handlers.
    inline void RegisterRoutes(httpd_handle_t server)
    {
        static const httpd_uri_t routes[] = {
            {"/mobil.webmanifest", HTTP_GET, [](httpd_req_t *r)
             { return send(r, "application/manifest+json", "no-cache", MANIFEST, sizeof(MANIFEST) - 1); }, nullptr, false, false, nullptr},
            // Der Service Worker darf nicht aus dem Cache kommen, sonst greifen Aenderungen erst spaet.
            {"/sensact-sw.js", HTTP_GET, [](httpd_req_t *r)
             { return send(r, "text/javascript", "no-cache", SERVICE_WORKER, sizeof(SERVICE_WORKER) - 1); }, nullptr, false, false, nullptr},
            // Login-Formular (Webmanager) und Wartungsseite haben kein eigenes Icon: der Browser fragt
            // /favicon.ico an - ein PNG darunter verstehen alle Browser.
            {"/favicon.ico", HTTP_GET, [](httpd_req_t *r)
             { return send(r, "image/png", "max-age=86400", sensact_192_png_start, sensact_192_png_end - sensact_192_png_start); }, nullptr, false, false, nullptr},
            {"/sensact-192.png", HTTP_GET, [](httpd_req_t *r)
             { return send(r, "image/png", "max-age=86400", sensact_192_png_start, sensact_192_png_end - sensact_192_png_start); }, nullptr, false, false, nullptr},
            {"/sensact-512.png", HTTP_GET, [](httpd_req_t *r)
             { return send(r, "image/png", "max-age=86400", sensact_512_png_start, sensact_512_png_end - sensact_512_png_start); }, nullptr, false, false, nullptr},
            {"/sensact-maskable-512.png", HTTP_GET, [](httpd_req_t *r)
             { return send(r, "image/png", "max-age=86400", sensact_maskable_512_png_start, sensact_maskable_512_png_end - sensact_maskable_512_png_start); }, nullptr, false, false, nullptr},
        };
        for (const auto &r : routes)
        {
            ESP_ERROR_CHECK(httpd_register_uri_handler(server, &r));
        }
    }
}
