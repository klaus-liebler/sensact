//#define HTTP
#define HTTPS

//c++ lib incudes
#include <rtos/log/log.hpp>
#include <cstdio>
#include <cstring>
#include <vector>

//FreeRTOS & Lwip includes
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

//esp idf includes
#include <esp_system.h>
#include <esp_log.h>
#include <esp_littlefs.h>
#include <spi_flash_mmap.h>
#include <esp_log.h>
#include <nvs.h>
#include <nvs_flash.h>
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"
#include "tinyusb_default_config.h"

#ifdef HTTPS
#include <esp_https_server.h>
#ifndef CONFIG_ESP_HTTPS_SERVER_ENABLE
#error "Enable HTTPS_SERVER in menuconfig!"
#endif
#endif
#ifdef HTTP
#include <esp_http_server.h>
#endif

#include <lwip/sockets.h>

//klaus-liebler component components
#include <common-esp32.hh>
#include <adc_buttons.hh>
#include <webmanager.hh>
#include <webmanager_eth_only.hh>

//sensact in
#include <sensact_projectconfig.hh>
#include <can_message_builder_parser.hh>
#include <nodemaster.hh>
#include "node_canflasher.hh"
#include "pwa/pwa_routes.hh"
#include <busmaster.hh>
#include <model_node.hh>
#include <runtimeconfig_cpp/runtimeconfig.hh>
#include <station_package.hh>
#include <station_config.hh>
#include "model_node.hh"
#include <runtimeconfig_cpp/runtimeconfig_defines.hh>
#include <webmanager_plugins/systeminfo_plugin.hh>
#include <webmanager_plugins/usersettings_plugin.hh>
#include <webmanager_plugins/firmwarelog_plugin.hh>


constexpr const char* NVS_PARTITION_NAME{NVS_DEFAULT_PART_NAME};

//board specific includes
#include "hal/board_init_interface.hh"
#include <board_init.hh>
#include <cApplications.hh>

#define TAG "main"
using namespace sensact;

httpd_handle_t http_server{nullptr};

FLASH_FILE(esp32_pem_crt);
FLASH_FILE(esp32_pem_key);

// ---- USB descriptors --------------------------------------------------------
// Espressif VID 0x303A, PID 0x4001 = CDC-only (bit 0 set)
static const tusb_desc_device_t s_usb_device_desc = {
    sizeof(tusb_desc_device_t), // bLength
    TUSB_DESC_DEVICE,           // bDescriptorType
    0x0200,                     // bcdUSB  USB 2.0
    TUSB_CLASS_MISC,            // bDeviceClass    (required for IAD/CDC)
    MISC_SUBCLASS_COMMON,       // bDeviceSubClass
    MISC_PROTOCOL_IAD,          // bDeviceProtocol
    CFG_TUD_ENDPOINT0_SIZE,     // bMaxPacketSize0
    0x303Au,                    // idVendor  (Espressif)
    0x4001u,                    // idProduct (CDC-only auto-PID)
    0x0100u,                    // bcdDevice
    0x01,                       // iManufacturer
    0x02,                       // iProduct
    0x03,                       // iSerialNumber
    0x01,                       // bNumConfigurations
};

static const char *s_usb_string_desc[] = {
    "\x09\x04",           // 0: Language ID – English (0x0409)
    "Klaus Liebler",       // 1: Manufacturer
    cfg::NODE_ID,          // 2: Product
    cfg::NODE_ID,          // 3: Serial number (unique per node)
    "Sensact CDC Device",  // 4: CDC interface
    nullptr,
};

// CDC-ACM configuration descriptor (matches component default EP layout:
// EP1 IN = CDC notification, EP2 OUT/IN = CDC data)
#define SENSACT_USB_EPNUM_CDC_NOTIF  0x81
#define SENSACT_USB_EPNUM_CDC_OUT    0x02
#define SENSACT_USB_EPNUM_CDC_IN     0x82
#define SENSACT_USB_CFG_DESC_LEN     (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)
static const uint8_t s_usb_cfg_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, SENSACT_USB_CFG_DESC_LEN, 0, 100),
    TUD_CDC_DESCRIPTOR(0, 4, SENSACT_USB_EPNUM_CDC_NOTIF, 8,
                       SENSACT_USB_EPNUM_CDC_OUT, SENSACT_USB_EPNUM_CDC_IN, 64),
};
// -----------------------------------------------------------------------------

extern "C" void app_main(void)
{
    // Firmware-Log im Browser (Arbeitsbereich Terminal): so frueh wie moeglich, damit auch die
    // Startmeldungen im Puffer landen; angemeldet wird es unten mit den anderen Plugins.
    auto *firmwareLogPlugin = new FirmwareLogPlugin(48);
    //ESP_LOGI(TAG, "\n%s", cfg::BANNER);
    RTOS_LOG_INFO("%s is booting up. Firmware build at %s on Git %s", cfg::NODE_ID, cfg::CREATION_DT_STR, cfg::GIT_SHORT_HASH);

    sensact::BoardInit boardInit;

    // Configure NVS and SPIFFS
    size_t total = 0, used = 0;
    esp_vfs_littlefs_conf_t conf = {"/spiffs", "storage", nullptr, 0,0,0,0};
    ESP_ERROR_CHECK(esp_vfs_littlefs_register(&conf));
    ESP_ERROR_CHECK(esp_littlefs_info(conf.partition_label, &total, &used));
    RTOS_LOG_INFO("LittleFS Partition successfully mounted: total: %dbyte, used: %dbyte", total, used);
    nvs_stats_t nvsStats;
    ESP_ERROR_CHECK(nvs_flash_init_and_erase_lazily(NVS_PARTITION_NAME, &nvsStats));
    RTOS_LOG_INFO("NVS flash initialized. Namespace count: %d, total entries: %d, used entries: %d, free entries: %d, available entries: %d", nvsStats.namespace_count, nvsStats.total_entries, nvsStats.used_entries, nvsStats.free_entries, nvsStats.available_entries);
    
    //Configure USB
    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    tusb_cfg.descriptor.device = &s_usb_device_desc;
    tusb_cfg.descriptor.string = s_usb_string_desc;
    tusb_cfg.descriptor.string_count = 5; // indices 0-4
    tusb_cfg.descriptor.full_speed_config = s_usb_cfg_desc;
    tusb_cfg.phy.self_powered = true;
    tusb_cfg.phy.vbus_monitor_io = boardInit.VbusSensePin();
    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_cfg));
    tinyusb_config_cdcacm_t acm_cfg = {}; // the configuration uses default values
    ESP_ERROR_CHECK(tinyusb_cdcacm_init(&acm_cfg));
    RTOS_LOG_INFO("USB initialization completed. Device IDs are VID=0x%04X PID=0x%04X", s_usb_device_desc.idVendor, s_usb_device_desc.idProduct);

    //Install Temperature sensor. Temperature Sensor is used in generic hal for generic use _AND_ is used in the SystemPlugin
    //this is why the handly is created here and passed to both the hal and the plugin
    temperature_sensor_handle_t tempHandle;
    temperature_sensor_config_t temp_sensor_config = {-10, 80, TEMPERATURE_SENSOR_CLK_SRC_DEFAULT, {0}};
    ESP_ERROR_CHECK(temperature_sensor_install(&temp_sensor_config, &tempHandle));
    ESP_ERROR_CHECK(temperature_sensor_enable(tempHandle));
    RTOS_LOG_INFO("Temperature sensor initialized and enabled");
    
    std::vector<webmanager::iWebmanagerPlugin*> plugins;
    plugins.push_back(new SystemInfoPlugin(tempHandle));
    plugins.push_back(firmwareLogPlugin);
    UsersettingsPlugin* usersettingsPlugin = new UsersettingsPlugin(NVS_PARTITION_NAME);
    plugins.push_back(usersettingsPlugin);

    // Empfaengt beide CAN-ID-Schemata; in welchem gesendet wird, steht in der Stationskonfiguration
    // (Hausmodell, Attribut canIds; s. docs/konzepte/04-kommunikation.md)
    auto* canDual = new cCANMessageBuilderParserDual();
    aCANMessageBuilderParser* canMBP = canDual;
    // UDP-Bruecke (udp_bridge.hh): Blatt oder Gateway laut Stationskonfiguration, sonst nullptr
    cUdpBridge* udpBridge{nullptr};

    // Stationskonfiguration (Busse, Apps) aus dem Stationspaket im LittleFS -- datengetriebene Basis,
    // s. docs/concept-modular-firmware.md. Ohne gueltige Konfiguration: Sicherheitsmodus (keine Apps,
    // Webinterface/OTA/Paket-Upload funktionieren).
    {
        static std::vector<uint8_t> stationConfigData; // bleibt bestehen: Namen der Apps zeigen hinein
        bool found = false;
        auto r = webmanager::station_package::ReadSection("/spiffs/station.pkg", cfg::NODE_ID, cfg::STATION_COMPAT_ID,
                                                           webmanager::station_package::SectionType::STATION_CONFIG, stationConfigData, found);
        std::string error;
        if (r != webmanager::station_package::CheckResult::OK || !found)
        {
            RTOS_LOG_WARN("No usable station package (%s) -- SAFE MODE without apps. Upload a station package via the web interface.",
                     r != webmanager::station_package::CheckResult::OK ? webmanager::station_package::ToString(r) : "package has no station configuration");
        }
        else if (!sensact::config::LoadStationConfig(stationConfigData.data(), stationConfigData.size(), error))
        {
            RTOS_LOG_ERROR("Station configuration rejected: %s -- SAFE MODE without apps", error.c_str());
        }
        else
        {
            sensact::model::node::ApplyStationConfig();
            canDual->SetSendNew(sensact::config::Station.sendNewCanIds);
            RTOS_LOG_INFO("CAN: receiving old and new CAN-ID scheme, sending %s", canDual->SendsNew() ? "new" : "old");
            RTOS_LOG_INFO("Station configuration loaded: %s, %u apps (house \"%s\", created %s)", sensact::config::Station.nodeName.c_str(),
                     (unsigned)sensact::apps::cApplications::Local().size(), sensact::config::Station.houseName.c_str(), sensact::config::Station.created.c_str());
            UdpBridgeConfig bridgeCfg;
            std::string bridgeError;
            if (!LoadUdpBridgeConfig(stationConfigData.data(), stationConfigData.size(), (uint16_t)sensact::config::Station.nodeAppId, bridgeCfg, bridgeError))
            {
                RTOS_LOG_ERROR("UDP bridge configuration rejected: %s -- no UDP bridge", bridgeError.c_str());
            }
            else if (bridgeCfg.role != eUdpRole::NONE)
            {
                udpBridge = new cUdpBridge(std::move(bridgeCfg));
            }
        }
    }

    IInitializationContext initCtx{tempHandle, canMBP, NVS_PARTITION_NAME, cfg::HOSTNAME, &plugins, usersettingsPlugin};
    std::vector<AbstractBusmaster*> busmasters;
    iHAL* halobj = boardInit.CreateHalAndBusmasters(initCtx, busmasters);
    assert(halobj);

    cNodemaster* nodemaster = new cNodemaster(halobj, &busmasters, canMBP);
    nodemaster->SetUdpBridge(udpBridge);
    plugins.push_back(nodemaster);
    std::vector<sensact::iHost *> hosts;

    boardInit.CreateHosts(initCtx, nodemaster, hosts);
    // Gateway zum Flashen der CAN-Bus-Stationen (STM32F103/F407) ueber CAN (Web-UI "CAN-Bus-Stationen flashen"), fuer
    // alle Boards: ohne CAN-Bus bricht ein Versuch mit einer Meldung ab
    auto* canFlasher = new sensact::cCanFlasherHost(halobj);
    hosts.push_back(canFlasher);
    plugins.push_back(canFlasher);
    nodemaster->Setup(hosts);
    
    //Configure Network -- Boards mit funktionierendem Ethernet koennen WiFi per sensact.json
    //("board_settings": {"firmware": {"WIFI_ENABLED": false}}) abschalten; main.cc waehlt dann
    //webmanager_eth_only::M statt webmanager::M (gemeinsame Basisklasse aWebmanagerBase fuer den
    //Rest dieser Funktion, s. webmanager_base.hh).
    webmanager::aWebmanagerBase* wm;
    if (cfg::WIFI_ENABLED)
    {
        auto* wifiWm = webmanager::M::GetSingleton();
        // AP-SSID = Stationskennung, Hostname (DHCP/mDNS) = cfg::HOSTNAME: nur der ist ein gueltiger
        // DNS-Name (keine Unterstriche) und steht im Zertifikat der Station (s. GenerateCertificates).
        ESP_ERROR_CHECK(wifiWm->Begin(cfg::NODE_ID, "sensact1", cfg::HOSTNAME, false, &plugins, true, false, ESP_LOG_WARN,
#ifdef __WEBMANAGER_AUTH_USERNAME__
            cfg::WEBMANAGER_AUTH_USERNAME,
#else
            "admin",
#endif
#ifdef __WEBMANAGER_AUTH_PASSWORD__
            cfg::WEBMANAGER_AUTH_PASSWORD,
#else
            "password",
#endif
#ifdef __WIFIMANAGER_AP_FALLBACK_TIMEOUT_MS__
            (time_t)cfg::WIFIMANAGER_AP_FALLBACK_TIMEOUT_MS * 1000
#else
            webmanager::FAR_FUTURE
#endif
        ));
        wm = wifiWm;
    }
    else
    {
        // Ethernet ist zu diesem Zeitpunkt bereits ueber die Board-HAL hochgefahren (inkl. eigenem
        // esp_netif_init()/Event-Loop, s. Kommentar bei initETH_W5500 in den hal_*.hh-Dateien) --
        // init_netif_and_create_event_loop bleibt deshalb false (Default).
        auto* ethWm = webmanager_eth_only::M::GetSingleton();
        ESP_ERROR_CHECK(ethWm->Begin(cfg::HOSTNAME, &plugins, false,
#ifdef __WEBMANAGER_AUTH_USERNAME__
            cfg::WEBMANAGER_AUTH_USERNAME,
#else
            "admin",
#endif
#ifdef __WEBMANAGER_AUTH_PASSWORD__
            cfg::WEBMANAGER_AUTH_PASSWORD
#else
            "password"
#endif
        ));
        wm = ethWm;
    }

    // Login der Weboberflaeche abschaltbar (Builder: WEBMANAGER_AUTH_DISABLED, zentral in GenerateRuntimeConfig).
    // Abgeschaltet gilt jeder Zugriff als Admin; die gespeicherten Nutzer bleiben erhalten und gelten wieder,
    // sobald der Login eingeschaltet ist.
#if defined(__WEBMANAGER_AUTH_DISABLED__)
    if (cfg::WEBMANAGER_AUTH_DISABLED)
    {
        RTOS_LOG_WARN("web auth disabled: everybody in the network has full access to the web UI");
        wm->SetAuthenticationDisabled(true);
    }
#endif

    const char *hostname = wm->GetHostname();
#if defined(HTTPS)
    httpd_ssl_config_t httpd_conf = HTTPD_SSL_CONFIG_DEFAULT();
    httpd_conf.servercert = esp32_pem_crt_start;
    httpd_conf.servercert_len = esp32_pem_crt_end-esp32_pem_crt_start;
    httpd_conf.prvtkey_pem = esp32_pem_key_start;
    httpd_conf.prvtkey_len = esp32_pem_key_end-esp32_pem_key_start;
    httpd_conf.httpd.uri_match_fn = httpd_uri_match_wildcard;
    httpd_conf.httpd.max_uri_handlers = 22;  // Webmanager 14 + PWA/Logo 6 (pwa/pwa_routes.hh) + Reserve
    // Wiederaufnahme der TLS-Sitzung (RFC 5077): der volle Handshake kostet je Verbindung viel Rechenzeit,
    // und jeder Seitenaufruf braucht mindestens zwei (Seite, WebSocket), nacheinander im httpd-Task. Mit
    // Ticket entfallen Signatur und Schluesselaustausch ab der zweiten Verbindung.
    httpd_conf.session_tickets = true;
    // Wird nach dem Handshake aufgerufen: kleine Antworten und WebSocket-Frames sofort senden, statt auf
    // das verzoegerte ACK des Browsers zu warten (Nagle)
    httpd_conf.httpd.open_fn = [](httpd_handle_t, int fd) -> esp_err_t
    {
        const int on = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
        return ESP_OK;
    };
    ESP_ERROR_CHECK(httpd_ssl_start(&http_server, &httpd_conf));
    RTOS_LOG_INFO("Secure HTTPS Server listening on https://%s:%d", hostname, httpd_conf.port_secure);
#elif defined(HTTP)
    httpd_config_t httpd_conf = HTTPD_DEFAULT_CONFIG();
    httpd_conf.uri_match_fn = httpd_uri_match_wildcard;
    httpd_conf.max_uri_handlers = 22;  // Webmanager 14 + PWA/Logo 6 (pwa/pwa_routes.hh) + Reserve
    ESP_ERROR_CHECK(httpd_start(&http_server, &httpd_conf));
    RTOS_LOG_INFO("Unsecure HTTP Server (not secure!) listening on http://%s:%d", hostname, httpd_conf.server_port);
#else
    #error "Either define HTTP or HTTPS"
#endif
    
    // Stationspaket (Web-UI passend zu dieser Firmware, s. docs/concept-modular-firmware.md):
    // Upload ueber POST /package, Ablage im LittleFS. Ohne gueltiges Paket gilt die eingebaute Web-UI.
#ifdef __STATION_COMPAT_ID__
    ESP_ERROR_CHECK(wm->EnableStationPackage(cfg::NODE_ID, cfg::STATION_COMPAT_ID, "/spiffs"));
#endif
    // Manifest, Icons und Service Worker der installierbaren mobilen Bedienung - ohne Login und vor dem
    // Catch-all "/*" des Webmanagers (s. pwa/pwa_routes.hh)
    sensact::pwa::RegisterRoutes(http_server);
    wm->RegisterHTTPDHandlers(http_server);
    wm->CallMeAfterInitializationToMarkCurrentPartitionAsValid();

    // Socket-Task der UDP-Bruecke erst mit gestartetem Netz (sie wartet selbst, bis es oben ist)
    if (udpBridge)
    {
        udpBridge->Start();
    }

    nodemaster->RunEternalLoopInTask();
    
    int counter{0};
    while (true)
    {
        wm->Supervise();
        if (++counter % 10 == 0)
        {
            RTOS_LOG_INFO("Heap %6lu nodemaster tells:\n %s", esp_get_free_heap_size(), nodemaster->GetStatusMessage());
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    
}
