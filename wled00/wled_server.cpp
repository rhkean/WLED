#include "wled.h"

#ifndef WLED_DISABLE_OTA
  #include "ota_update.h"  
#endif
#include "html_ui.h"
#include "html_settings.h"
#include "html_other.h"
#include "js_iro.h"
#ifdef WLED_ENABLE_GIF
  #include "js_omggif.h"
#endif
#ifdef WLED_ENABLE_PIXART
  #include "html_pixart.h"
#endif
#ifdef WLED_ENABLE_PXMAGIC
  #include "html_pxmagic.h"
#endif
#ifndef WLED_DISABLE_PIXELFORGE
  #include "html_pixelforge.h"
#endif
#include "html_cpal.h"
#include "html_edit.h"

// forward declarations
static void createEditHandler();

// Runtime state private to this file - previously WLED_GLOBAL, a leftover from
// when all state lived in one big extern block regardless of who used it.
static AsyncWebHandler *editHandler = nullptr;
static String messageHead, messageSub;
static byte optionType;


// define flash strings once (saves flash memory)
static const char s_redirecting[] PROGMEM = "Redirecting...";
static const char s_content_enc[] PROGMEM = "Content-Encoding";
static const char s_unlock_ota [] PROGMEM = "Please unlock OTA in security settings!";
static const char s_unlock_cfg [] PROGMEM = "Please unlock settings using PIN code!";
static const char s_rebooting  [] PROGMEM = "Rebooting now...";
static const char s_notimplemented[] PROGMEM = "Not implemented";
static const char s_accessdenied[]   PROGMEM = "Access Denied";
static const char s_not_found[]      PROGMEM = "Not found";
static const char s_wsec[]           PROGMEM = "wsec.json";
static const char s_func[]           PROGMEM = "func";
static const char s_list[]           PROGMEM = "list";
static const char s_path[]           PROGMEM = "path";
static const char s_cache_control[]  PROGMEM = "Cache-Control";
static const char s_no_store[]       PROGMEM = "no-store";
static const char s_expires[]        PROGMEM = "Expires";
static const char _common_js[]       PROGMEM = "/common.js";
static const char _iro_js[]          PROGMEM = "/iro.js";
#ifdef WLED_ENABLE_GIF
static const char _omggif_js[]       PROGMEM = "/omggif.js";
#endif
static const char _style_css[]       PROGMEM = "/style.css";
static const char _favicon_ico[]     PROGMEM = "/favicon.ico";
static const char _cpal_htm[]        PROGMEM = "/cpal.htm";
static const char _pixart_htm[]      PROGMEM = "/pixart.htm";
static const char _pxmagic_htm[]     PROGMEM = "/pxmagic.htm";
static const char _pixelforge_htm[]  PROGMEM = "/pixelforge.htm";
static const char _settings[]        PROGMEM = "/settings";
static const char _welcome[]         PROGMEM = "/welcome";
static const char _root[]            PROGMEM = "/";
static const char _index_htm[]       PROGMEM = "/index.htm";
static const char s_content_type_ico[] PROGMEM = "image/x-icon";

//Is this an IP?
static bool isIp(const String &str) {
  for (size_t i = 0; i < str.length(); i++) {
    int c = str.charAt(i);
    if (c != '.' && (c < '0' || c > '9')) {
      return false;
    }
  }
  return true;
}

static bool inSubnet(const IPAddress &ip, const IPAddress &subnet, const IPAddress &mask) {
  return (((uint32_t)ip & (uint32_t)mask) == ((uint32_t)subnet & (uint32_t)mask));
}

static bool inSameSubnet(const IPAddress &client) {
  return inSubnet(client, WLEDNetwork.localIP(), WLEDNetwork.subnetMask());
}

static bool inLocalSubnet(const IPAddress &client) {
  return  inSubnet(client, IPAddress(10,0,0,0),    IPAddress(255,0,0,0))                  // 10.x.x.x
      ||  inSubnet(client, IPAddress(192,168,0,0), IPAddress(255,255,0,0))                // 192.168.x.x
      ||  inSubnet(client, IPAddress(172,16,0,0),  IPAddress(255,240,0,0))                // 172.16.x.x
      || (inSubnet(client, IPAddress(4,3,2,0),     IPAddress(255,255,255,0)) && apActive) // WLED AP
      ||  inSameSubnet(client);                                                           // same subnet as WLED device
}

/*
 * Integrated HTTP web server page declarations
 */

void generateEtag(char *etag, uint16_t eTagSuffix) {
  sprintf_P(etag, PSTR("%u-%02x-%04x"), WEB_BUILD_TIME, cacheInvalidate, eTagSuffix);
}

static void setStaticContentCacheHeaders(AsyncWebServerResponse *response, int code, uint16_t eTagSuffix = 0) {
  // Only send ETag for 200 (OK) responses
  if (code != 200) return;

  // https://medium.com/@codebyamir/a-web-developers-guide-to-browser-caching-cc41f3b73e7c
  #ifndef WLED_DEBUG
  // this header name is misleading, "no-cache" will not disable cache,
  // it just revalidates on every load using the "If-None-Match" header with the last ETag value
  response->addHeader(FPSTR(s_cache_control), F("no-cache"));
  #else
  response->addHeader(FPSTR(s_cache_control), F("no-store,max-age=0"));  // prevent caching if debug build
  #endif
  char etag[32];
  generateEtag(etag, eTagSuffix);
  response->addHeader(F("ETag"), etag);
}

static bool handleIfNoneMatchCacheHeader(AsyncWebServerRequest *request, int code, uint16_t eTagSuffix = 0) {
  // Only send 304 (Not Modified) if response code is 200 (OK)
  if (code != 200) return false;

  AsyncWebHeader *header = request->getHeader(F("If-None-Match"));
  char etag[32];
  generateEtag(etag, eTagSuffix);
  if (header && header->value() == etag) {
    AsyncWebServerResponse *response = request->beginResponse(304);
    setStaticContentCacheHeaders(response, code, eTagSuffix);
    request->send(response);
    return true;
  }
  return false;
}

/**
 * Handles the request for a static file.
 * If the file was found in the filesystem, it will be sent to the client.
 * Otherwise it will be checked if the browser cached the file and if so, a 304 response will be sent.
 * If the file was not found in the filesystem and not in the browser cache, the request will be handled as a 200 response with the content of the page.
 *
 * @param request The request object
 * @param path If a file with this path exists in the filesystem, it will be sent to the client. Set to "" to skip this check.
 * @param code The HTTP status code
 * @param contentType The content type of the web page
 * @param content Content of the web page
 * @param len Length of the content
 * @param gzip Optional. Defaults to true. If false, the gzip header will not be added.
 * @param eTagSuffix Optional. Defaults to 0. A suffix that will be added to the ETag header. This can be used to invalidate the cache for a specific page.
 */
static void handleStaticContent(AsyncWebServerRequest *request, const String &path, int code, const String &contentType, const uint8_t *content, size_t len, bool gzip = true, uint16_t eTagSuffix = 0) {
  if (path != "" && handleFileRead(request, path)) return;
  if (handleIfNoneMatchCacheHeader(request, code, eTagSuffix)) return;
  AsyncWebServerResponse *response = request->beginResponse_P(code, contentType, content, len);
  if (gzip) response->addHeader(FPSTR(s_content_enc), F("gzip"));
  setStaticContentCacheHeaders(response, code, eTagSuffix);
  request->send(response);
}

#ifdef WLED_ENABLE_DMX
static String dmxProcessor(const String& var)
{
  String mapJS;
  if (var == F("DMXVARS")) {
    mapJS += F("\nCN=");
    mapJS += String(DMXChannels);
    mapJS += F(";\nCS=");
    mapJS += String(DMXStart);
    mapJS += F(";\nCG=");
    mapJS += String(DMXGap);
    mapJS += F(";\nLC=");
    mapJS += String(strip.getLengthTotal());
    mapJS += F(";\nvar CH=[");
    for (int i=0; i<15; i++) {
      mapJS += String(DMXFixtureMap[i]) + ',';
    }
    mapJS += F("0];");
  }
  return mapJS;
}
#endif

// The text that replaces %MSG% in PAGE_msg
static String messageText(const String& headl, const String& subl, uint32_t optt)
{
    String messageBody = headl;
    messageBody += F("</h2>");
    messageBody += subl;

    if (optt < 60) //redirect to settings after optionType seconds
    {
      messageBody += F("<script>setTimeout(RS,");
      messageBody += String(optt*1000);
      messageBody += F(")</script>");
    } else if (optt < 120) //redirect back after optionType-60 seconds, unused
    {
      //messageBody += "<script>setTimeout(B," + String((optt-60)*1000) + ")</script>";
    } else if (optt < 180) //reload parent after optionType-120 seconds
    {
      messageBody += F("<script>setTimeout(RP,");
      messageBody += String((optt-120)*1000);
      messageBody += F(")</script>");
    } else if (optt == 253)
    {
      messageBody += F("<br><br><form action=/settings><button class=\"bt\" type=submit>Back</button></form>"); //button to settings
    } else if (optt == 254)
    {
      messageBody += F("<br><br><button type=\"button\" class=\"bt\" onclick=\"B()\">Back</button>");
    }
    return messageBody;
}

static String msgProcessor(const String& var)
{
  if (var == "MSG") return messageText(messageHead, messageSub, optionType);
  return String();
}


static void handleUpload(AsyncWebServerRequest *request, const String& filename, size_t index, uint8_t *data, size_t len, bool isFinal) {
  if (!correctPIN) {
    if (isFinal) request->send(401, FPSTR(CONTENT_TYPE_PLAIN), FPSTR(s_unlock_cfg));
    return;
  }
  if (!index) {
    String finalname = filename;
    if (finalname.charAt(0) != '/') {
      finalname = '/' + finalname; // prepend slash if missing
    }

    request->_tempFile = WLED_FS.open(finalname, "w");
    DEBUG_PRINTF_P(PSTR("Uploading %s\n"), finalname.c_str());
    if (finalname.equals(FPSTR(getPresetsFileName()))) presetsModifiedTime = toki.second();
  }
  if (len) {
    request->_tempFile.write(data,len);
  }
  if (isFinal) {
    request->_tempFile.close();
    if (filename.indexOf(F("cfg.json")) >= 0) { // check for filename with or without slash
      doReboot = true;
      request->send(200, FPSTR(CONTENT_TYPE_PLAIN), F("Config restore ok.\nRebooting..."));
    } else {
      if (filename.indexOf(F("palette")) >= 0 && filename.indexOf(F(".json")) >= 0) loadCustomPalettes();
      request->send(200, FPSTR(CONTENT_TYPE_PLAIN), F("File Uploaded!"));
    }
    cacheInvalidate++;
    updateFSInfo(); // refresh memory usage info
  }
}

static const char _edit_htm[] PROGMEM = "/edit.htm";

static void createEditHandler() {
  if (editHandler != nullptr) server.removeHandler(editHandler);

  editHandler = &server.on(F("/edit"), static_cast<WebRequestMethod>(HTTP_GET), [](AsyncWebServerRequest *request) {
    // PIN check for GET/DELETE, for POST it is done in handleUpload()
    if (!correctPIN) {
      serveMessage(request, 401, FPSTR(s_accessdenied), FPSTR(s_unlock_cfg), 254);
      return;
    }
    const String& func = request->arg(FPSTR(s_func));
    bool legacyList = false;
    if (request->hasArg(FPSTR(s_list))) {
      legacyList = true; // support for '?list=/'
    }

    if(func.length() == 0 && !legacyList) {
      // default: serve the editor page
      handleStaticContent(request, FPSTR(_edit_htm), 200, FPSTR(CONTENT_TYPE_HTML), PAGE_edit, PAGE_edit_length);
      return;
    }

    if (func == FPSTR(s_list) || legacyList) {
      bool first = true;
      AsyncResponseStream* response = request->beginResponseStream(FPSTR(CONTENT_TYPE_JSON));
      response->addHeader(FPSTR(s_cache_control), FPSTR(s_no_store));
      response->addHeader(FPSTR(s_expires), F("0"));
      response->write('[');

      File rootdir = WLED_FS.open("/", "r");
      File rootfile = rootdir.openNextFile();
      while (rootfile) {
        String name = rootfile.name();
        if (name.indexOf(FPSTR(s_wsec)) >= 0) {
          rootfile = rootdir.openNextFile(); // skip wsec.json
          continue;
        }
        if (!first) response->write(',');
        first = false;
        response->printf_P(PSTR("{\"name\":\"%s\",\"type\":\"file\",\"size\":%u}"), name.c_str(), rootfile.size());
        rootfile = rootdir.openNextFile();
      }
      rootfile.close();
      rootdir.close();
      response->write(']');
      request->send(response);
      return;
    }

    String path = request->arg(FPSTR(s_path)); // remaining functions expect a path

    if (path.length() == 0) {
      request->send(400, FPSTR(CONTENT_TYPE_PLAIN), F("Missing path"));
      return;
    }

    if (path.charAt(0) != '/') {
      path = '/' + path; // prepend slash if missing
    }

    if (!WLED_FS.exists(path)) {
      request->send(404, FPSTR(CONTENT_TYPE_PLAIN), FPSTR(s_not_found));
      return;
    }

    if (path.indexOf(FPSTR(s_wsec)) >= 0) {
      request->send(403, FPSTR(CONTENT_TYPE_PLAIN), FPSTR(s_accessdenied)); // skip wsec.json
      return;
    }

    if (func == "edit") {
      request->send(WLED_FS, path);
      return;
    }

    if (func == "download") {
      request->send(WLED_FS, path, String(), true);
      return;
    }

    if (func == "delete") {
      if (!WLED_FS.remove(path))
        request->send(500, FPSTR(CONTENT_TYPE_PLAIN), F("Delete failed"));
      else
        request->send(200, FPSTR(CONTENT_TYPE_PLAIN), F("File deleted"));
      updateFSInfo(); // refresh memory usage info
      return;
    }

    // unrecognized func
    request->send(400, FPSTR(CONTENT_TYPE_PLAIN), F("Invalid function"));
  });
}

static bool captivePortal(AsyncWebServerRequest *request)
{
  if (!apActive) return false; //only serve captive in AP mode
  if (!request->hasHeader(F("Host"))) return false;

  String hostH = request->getHeader(F("Host"))->value();
  if (!isIp(hostH) && hostH.indexOf(F("wled.me")) < 0 && hostH.indexOf(cmDNS) < 0 && hostH.indexOf(':') < 0) {
    DEBUG_PRINTLN(F("Captive portal"));
    AsyncWebServerResponse *response = request->beginResponse(302);
    response->addHeader(F("Location"), F("http://4.3.2.1"));
    request->send(response);
    return true;
  }
  return false;
}

// AI: below section was generated by an AI
// RequestData for a request to the web server
class HttpRequestData : public RequestData {
  public:
    HttpRequestData(AsyncWebServerRequest* request) : _request(request) {}
    const String& path() const override { return _request->url(); }
    bool hasArg(const __FlashStringHelper* name) const override { return _request->hasArg(name); }
    String arg(const __FlashStringHelper* name) const override { return _request->arg(name); }
    void send(const StaticPage& page) override {
      handleStaticContent(_request, page.file ? String(FPSTR(page.file)) : String(), page.code, FPSTR(page.type), page.data, page.len, page.gzip);
    }
    Print& beginText(int code, const char* type) override {
      _text = _request->beginResponseStream(FPSTR(type));
      _text->setCode(code);
      _text->addHeader(FPSTR(s_cache_control), FPSTR(s_no_store));
      _text->addHeader(FPSTR(s_expires), F("0"));
      return *_text;
    }
    void endText() override { _request->send(_text); }
    AsyncWebServerRequest* http() override { return _request; }
  private:
    AsyncWebServerRequest* _request;
    AsyncResponseStream* _text = nullptr;
};

// Route handlers: page is the route's page from the table, for handlers that need one
static void serveSettings(const StaticPage* page, RequestData& req);

static void sendStaticPage(const StaticPage* page, RequestData& req) {
  req.send(*page);
}

static void serveIndex(const StaticPage* page, RequestData& req) {
  if (req.http() && captivePortal(req.http())) return;
  if (!showWelcomePage || req.hasArg(F("sliders"))) req.send(*page);
  else serveSettings(nullptr, req); // welcome page
}

struct Route {
  const char* path; // PROGMEM; also matches everything below it ("/settings/leds")
  void (*handler)(const StaticPage* page, RequestData& req);
  StaticPage page;
};

// GET routes. Every route is called the same way: handler(&page, request)
static const Route routes[] PROGMEM = {
  { _root,           serveIndex,     { PAGE_index,       PAGE_index_length,       CONTENT_TYPE_HTML, 200, true, _index_htm } },
  { _settings,       serveSettings,  {} },
  { _welcome,        serveSettings,  {} },
  { _common_js,      sendStaticPage, { JS_common,        JS_common_length,        CONTENT_TYPE_JAVASCRIPT, 200, true, _common_js } },
  { _iro_js,         sendStaticPage, { JS_iro,           JS_iro_length,           CONTENT_TYPE_JAVASCRIPT, 200, true, _iro_js } },
  { _style_css,      sendStaticPage, { PAGE_settingsCss, PAGE_settingsCss_length, CONTENT_TYPE_CSS, 200, true, _style_css } },
  { _favicon_ico,    sendStaticPage, { favicon,          favicon_length,          s_content_type_ico, 200, false, _favicon_ico } }, // not gzipped
  { _cpal_htm,       sendStaticPage, { PAGE_cpal,        PAGE_cpal_length,        CONTENT_TYPE_HTML, 200, true, _cpal_htm } },
#ifdef WLED_ENABLE_GIF
  { _omggif_js,      sendStaticPage, { JS_omggif,        JS_omggif_length,        CONTENT_TYPE_JAVASCRIPT, 200, true, _omggif_js } },
#endif
#ifndef WLED_DISABLE_2D
  #ifdef WLED_ENABLE_PIXART
  { _pixart_htm,     sendStaticPage, { PAGE_pixart,      PAGE_pixart_length,      CONTENT_TYPE_HTML, 200, true, _pixart_htm } },
  #endif
  #ifdef WLED_ENABLE_PXMAGIC
  { _pxmagic_htm,    sendStaticPage, { PAGE_pxmagic,     PAGE_pxmagic_length,     CONTENT_TYPE_HTML, 200, true, _pxmagic_htm } },
  #endif
  #ifndef WLED_DISABLE_PIXELFORGE
  { _pixelforge_htm, sendStaticPage, { PAGE_pixelforge,  PAGE_pixelforge_length,  CONTENT_TYPE_HTML, 200, true, _pixelforge_htm } },
  #endif
#endif
};

// Answer a GET request that didn't come in through the web server, from the same table.
// Returns false if no route matches.
bool handleRoute(RequestData& req) {
  const String& path = req.path();
  for (const Route& entry : routes) {
    Route route;
    memcpy_P(&route, &entry, sizeof(route)); // ESP8266: the table is in flash
    const String routePath = FPSTR(route.path);
    if (path != routePath && !path.startsWith(routePath + '/')) continue; // same rule as the web server
    route.handler(&route.page, req);
    return true;
  }
  return false;
}
// AI: end

void initServer()
{
  //CORS compatiblity
  DefaultHeaders::Instance().addHeader(F("Access-Control-Allow-Origin"), "*");
  DefaultHeaders::Instance().addHeader(F("Access-Control-Allow-Methods"), "*");
  DefaultHeaders::Instance().addHeader(F("Access-Control-Allow-Headers"), "*");

#ifdef WLED_ENABLE_WEBSOCKETS
  #ifndef WLED_DISABLE_2D 
  server.on(F("/liveview2D"), HTTP_GET, [](AsyncWebServerRequest *request) {
    handleStaticContent(request, "", 200, FPSTR(CONTENT_TYPE_HTML), PAGE_liveviewws2D, PAGE_liveviewws2D_length);
  });
  #endif
#endif
  server.on(F("/liveview"), HTTP_GET, [](AsyncWebServerRequest *request) {
    handleStaticContent(request, "", 200, FPSTR(CONTENT_TYPE_HTML), PAGE_liveview, PAGE_liveview_length);
  });

  for (const Route& entry : routes) {
    server.on(FPSTR(pgm_read_ptr(&entry.path)), HTTP_GET, [&entry](AsyncWebServerRequest *request) {
      Route route;
      memcpy_P(&route, &entry, sizeof(route)); // ESP8266: the table is in flash
      HttpRequestData req(request);
      route.handler(&route.page, req);
    });
  }

  static const char _skin_css[] PROGMEM = "/skin.css";
  server.on(_skin_css, HTTP_GET, [](AsyncWebServerRequest *request) {
    if (handleFileRead(request, FPSTR(_skin_css))) return;
    AsyncWebServerResponse *response = request->beginResponse(200, FPSTR(CONTENT_TYPE_CSS));
    request->send(response);
  });

  server.on(F("/reset"), HTTP_GET, [](AsyncWebServerRequest *request){
    serveMessage(request, 200, FPSTR(s_rebooting), F("Please wait ~10 seconds."), 131);
    doReboot = true;
  });

  const static char _json[] PROGMEM = "/json";
  server.on(FPSTR(_json), HTTP_GET, [](AsyncWebServerRequest *request){
    HttpRequestData req(request);
    serveJson(req);
  });

  AsyncCallbackJsonWebHandler* handler = new AsyncCallbackJsonWebHandler(FPSTR(_json), [](AsyncWebServerRequest *request) {
    bool verboseResponse = false;
    bool isConfig = false;

    if (request->url().indexOf(F("cfg")) > -1 && !inLocalSubnet(request->client()->remoteIP())) { // settings changes only from the local subnet
      serveJsonError(request, 403, ERR_DENIED);
      return;
    }

    if (!requestJSONBufferLock(JSON_LOCK_SERVER)) {
      request->deferResponse();
      return;
    }

    DeserializationError error = deserializeJson(*pDoc, (uint8_t*)(request->_tempObject));
    JsonObject root = pDoc->as<JsonObject>();
    if (error || root.isNull()) {
      releaseJSONBufferLock();
      serveJsonError(request, 400, ERR_JSON);
      return;
    }
    if (root.containsKey("pin")) checkSettingsPIN(root["pin"].as<const char*>());

    const String& url = request->url();
    isConfig = url.indexOf(F("cfg")) > -1;
    if (!isConfig) {
      /*
      #ifdef WLED_DEBUG
        DEBUG_PRINTLN(F("Serialized HTTP"));
        serializeJson(root,Serial);
        DEBUG_PRINTLN();
      #endif
      */
      verboseResponse = deserializeState(root);
    } else {
      if (!correctPIN && strlen(settingsPIN)>0) {
        releaseJSONBufferLock();
        serveJsonError(request, 401, ERR_DENIED);
        return;
      }
      lastEditTime = millis(); // authorized settings change: restart the PIN timeout
      bool denied = false;
      verboseResponse = deserializeConfig(root, false, &denied); //use verboseResponse to determine whether cfg change should be saved immediately
      if (denied) { // OTA-protected settings without the correct OTA password: nothing was applied
        releaseJSONBufferLock();
        serveJsonError(request, 403, ERR_DENIED); // 401 means "settings PIN required" (the page asks for it)
        return;
      }
    }
    releaseJSONBufferLock();

    if (verboseResponse) {
      if (!isConfig) {
        lastInterfaceUpdate = millis(); // prevent WS update until cooldown
        interfaceUpdateCallMode = CALL_MODE_WS_SEND; // override call mode & schedule WS update
        #ifndef WLED_DISABLE_MQTT
        // publish state to MQTT as requested in wled#4643 even if only WS response selected
        publishMqtt();
        #endif
        HttpRequestData req(request);
        serveJson(req);
        return; //if JSON contains "v"
      } else {
        configNeedsWrite = true; //Save new settings to FS
      }
    }
    request->send(200, CONTENT_TYPE_JSON, F("{\"success\":true}"));
  }, JSON_BUFFER_SIZE);
  server.addHandler(handler);

  server.on(F("/version"), HTTP_GET, [](AsyncWebServerRequest *request){
    request->send(200, FPSTR(CONTENT_TYPE_PLAIN), (String)VERSION);
  });

  server.on(F("/uptime"), HTTP_GET, [](AsyncWebServerRequest *request){
    request->send(200, FPSTR(CONTENT_TYPE_PLAIN), (String)millis());
  });

  server.on(F("/freeheap"), HTTP_GET, [](AsyncWebServerRequest *request){
    request->send(200, FPSTR(CONTENT_TYPE_PLAIN), (String)getFreeHeapSize());
  });

#ifdef WLED_ENABLE_USERMOD_PAGE
  server.on("/u", HTTP_GET, [](AsyncWebServerRequest *request) {
    handleStaticContent(request, "", 200, FPSTR(CONTENT_TYPE_HTML), PAGE_usermod, PAGE_usermod_length);
  });
#endif

  server.on(F("/teapot"), HTTP_GET, [](AsyncWebServerRequest *request){
    serveMessage(request, 418, F("418. I'm a teapot."), F("(Tangible Embedded Advanced Project Of Twinkling)"), 254);
  });

  server.on(F("/upload"), HTTP_POST, [](AsyncWebServerRequest *request) {},
        [](AsyncWebServerRequest *request, const String& filename, size_t index, uint8_t *data,
                      size_t len, bool isFinal) {handleUpload(request, filename, index, data, len, isFinal);}
  );

  createEditHandler(); // initialize "/edit" handler, access is protected by "correctPIN"

  static const char _update[] PROGMEM = "/update";
#ifndef WLED_DISABLE_OTA
  //init ota page
  server.on(_update, HTTP_GET, [](AsyncWebServerRequest *request){
    if (otaLock) {
      serveMessage(request, 401, FPSTR(s_accessdenied), FPSTR(s_unlock_ota), 254);
    } else {
      HttpRequestData req(request);
      serveSettings(nullptr, req); // checks for "upd" in URL and handles PIN
    }
  });

  server.on(_update, HTTP_POST, [](AsyncWebServerRequest *request){
    if (request->_tempObject) {
      auto ota_result = getOTAResult(request);
      if (ota_result.first == OTAResultStatus::TryAgain) {
        request->deferResponse();
      } else if (ota_result.first == OTAResultStatus::Ready) {
        if (ota_result.second.length() > 0) {
          serveMessage(request, 500, F("Update failed!"), ota_result.second, 254);
        } else {
          serveMessage(request, 200, F("Update successful!"), FPSTR(s_rebooting), 131);
        }
      }
    } else {
      // No context structure - something's gone horribly wrong
      serveMessage(request, 500, F("Update failed!"), F("Internal server fault"), 254);
    }
  },[](AsyncWebServerRequest *request, String filename, size_t index, uint8_t *data, size_t len, bool isFinal){
    if (index == 0) { 
      // Allocate the context structure
      if (!initOTA(request)) {
        return; // Error will be dealt with after upload in response handler, above
      }

      // Privilege checks
      IPAddress client  = request->client()->remoteIP();
      if (((otaSameSubnet && !inSameSubnet(client)) && !strlen(settingsPIN)) || (!otaSameSubnet && !inLocalSubnet(client))) {        
        DEBUG_PRINTLN(F("Attempted OTA update from different/non-local subnet!"));
        serveMessage(request, 401, FPSTR(s_accessdenied), F("Client is not on local subnet."), 254);
        setOTAReplied(request);
        return;
      }
      if (!correctPIN) {
        serveMessage(request, 401, FPSTR(s_accessdenied), FPSTR(s_unlock_cfg), 254);
        setOTAReplied(request);
        return;
      };
      if (otaLock) {
        serveMessage(request, 401, FPSTR(s_accessdenied), FPSTR(s_unlock_ota), 254);
        setOTAReplied(request);
        return;
      }      
    }

    handleOTAData(request, index, data, len, isFinal);
  });
#else
  const auto notSupported = [](AsyncWebServerRequest *request){
    serveMessage(request, 501, FPSTR(s_notimplemented), F("This build does not support OTA update."), 254);
  };
  server.on(_update, HTTP_GET, notSupported);
  server.on(_update, HTTP_POST, notSupported, [](AsyncWebServerRequest *request, String filename, size_t index, uint8_t *data, size_t len, bool isFinal){});
#endif

#if defined(ARDUINO_ARCH_ESP32) && !defined(WLED_DISABLE_OTA)
  // ESP32 bootloader update endpoint
  server.on(F("/updatebootloader"), HTTP_POST, [](AsyncWebServerRequest *request){
    if (request->_tempObject) {
      auto bootloader_result = getBootloaderOTAResult(request);
      if (bootloader_result.first) {
        if (bootloader_result.second.length() > 0) {
          serveMessage(request, 500, F("Bootloader update failed!"), bootloader_result.second, 254);
        } else {
          serveMessage(request, 200, F("Bootloader updated successfully!"), FPSTR(s_rebooting), 131);
        }
      }
    } else {
      // No context structure - something's gone horribly wrong
      serveMessage(request, 500, F("Bootloader update failed!"), F("Internal server fault"), 254);
    }
  },[](AsyncWebServerRequest *request, String filename, size_t index, uint8_t *data, size_t len, bool isFinal){
    if (index == 0) {
      // Privilege checks
      IPAddress client = request->client()->remoteIP();
      if (((otaSameSubnet && !inSameSubnet(client)) && !strlen(settingsPIN)) || (!otaSameSubnet && !inLocalSubnet(client))) {
        DEBUG_PRINTLN(F("Attempted bootloader update from different/non-local subnet!"));
        serveMessage(request, 401, FPSTR(s_accessdenied), F("Client is not on local subnet."), 254);
        setBootloaderOTAReplied(request);
        return;
      }
      if (!correctPIN) {
        serveMessage(request, 401, FPSTR(s_accessdenied), FPSTR(s_unlock_cfg), 254);
        setBootloaderOTAReplied(request);
        return;
      }
      if (otaLock) {
        serveMessage(request, 401, FPSTR(s_accessdenied), FPSTR(s_unlock_ota), 254);
        setBootloaderOTAReplied(request);
        return;
      }

      // Allocate the context structure
      if (!initBootloaderOTA(request)) {
        return; // Error will be dealt with after upload in response handler, above
      }
    }

    handleBootloaderOTAData(request, index, data, len, isFinal);
  });
#endif

#ifdef WLED_ENABLE_DMX
  server.on(F("/dmxmap"), HTTP_GET, [](AsyncWebServerRequest *request){
    request->send_P(200, FPSTR(CONTENT_TYPE_HTML), PAGE_dmxmap, dmxProcessor);
  });
#endif

#if !defined(WLED_DISABLE_2D) && defined(WLED_DISABLE_PIXELFORGE)
  server.on("/pixelforge.htm", HTTP_GET, [](AsyncWebServerRequest *request) {
    request->send(200, "text/html",
      F("<!DOCTYPE html><html><head><title>PixelForge</title></head>"
      "<style>body{background:#000;color:#fff;font-family:sans-serif;display:flex;justify-content:center;}</style>"
      "<body><h2>Sorry, PixelForge is not supported in this build.</h2></body></html>")
    );
  });
#endif

#ifdef WLED_ENABLE_WEBSOCKETS
  server.addHandler(&ws);
#endif

  //called when the url is not defined here, ajax-in; get-settings
  server.onNotFound([](AsyncWebServerRequest *request){
    DEBUG_PRINTF_P(PSTR("Not-Found HTTP call: %s\n"), request->url().c_str());
    if (captivePortal(request)) return;

    //make API CORS compatible
    if (request->method() == HTTP_OPTIONS)
    {
      AsyncWebServerResponse *response = request->beginResponse(200);
      response->addHeader(F("Access-Control-Max-Age"), F("7200"));
      request->send(response);
      return;
    }

    if(handleSet(request, request->url())) return;
    #ifndef WLED_DISABLE_ALEXA
    if(espalexa.handleAlexaApiCall(request)) return;
    #endif
    handleStaticContent(request, request->url(), 404, FPSTR(CONTENT_TYPE_HTML), PAGE_404, PAGE_404_length);
  });
}


void serveMessage(AsyncWebServerRequest* request, uint16_t code, const String& headl, const String& subl, byte optionT)
{
  messageHead = headl;
  messageSub = subl;
  optionType = optionT;

  request->send_P(code, FPSTR(CONTENT_TYPE_HTML), PAGE_msg, msgProcessor);
}


void serveJsonError(AsyncWebServerRequest* request, uint16_t code, uint16_t error)
{
    AsyncJsonResponse *response = new AsyncJsonResponse(64);
    if (error < ERR_NOT_IMPL) response->addHeader(F("Retry-After"), F("1"));
    response->setContentType(CONTENT_TYPE_JSON);
    response->setCode(code);
    JsonObject obj = response->getRoot();
    obj[F("error")] = error;
    response->setLength();
    request->send(response);
}


// serveMessage() for route handlers
static void serveMessage(RequestData& req, uint16_t code, const String& headl, const String& subl, byte optionT)
{
  if (req.http()) {
    serveMessage(req.http(), code, headl, subl, optionT);
    return;
  }
  String page = FPSTR(PAGE_msg);
  page.replace(F("%MSG%"), messageText(headl, subl, optionT));
  req.beginText(code, CONTENT_TYPE_HTML).print(page);
  req.endText();
}


static void serveSettingsJS(RequestData& req)
{
  if (req.path().indexOf(FPSTR(_common_js)) > 0) { // the settings pages load it relative to their own path
    req.send({ JS_common, JS_common_length, CONTENT_TYPE_JAVASCRIPT, 200, true, _common_js });
    return;
  }
  byte subPage = req.arg(F("p")).toInt();
  if (subPage > SUBPAGE_LAST) {
    req.beginText(501, CONTENT_TYPE_JAVASCRIPT).print(F("alert('Settings for this request are not implemented.');"));
  } else if (subPage > 0 && !correctPIN && strlen(settingsPIN)>0) {
    req.beginText(401, CONTENT_TYPE_JAVASCRIPT).print(F("alert('PIN incorrect.');"));
  } else {
    Print& script = req.beginText(200, CONTENT_TYPE_JAVASCRIPT);
    script.print(F("function GetV(){var d=document;"));
    getSettingsJS(subPage, script);
    script.print(F("}"));
  }
  req.endText();
}


// Settings page (SUBPAGE_...) for a path; the PIN page instead while the settings are locked
static byte getSettingsSubPage(const String& url) {
  byte subPage = 0;

  if (url.indexOf("sett") >= 0) {
    if      (url.indexOf(F(".js"))  > 0) subPage = SUBPAGE_JS;
    else if (url.indexOf(F(".css")) > 0) subPage = SUBPAGE_CSS;
    else if (url.indexOf(F("wifi")) > 0) subPage = SUBPAGE_WIFI;
    else if (url.indexOf(F("leds")) > 0) subPage = SUBPAGE_LEDS;
    else if (url.indexOf(F("ui"))   > 0) subPage = SUBPAGE_UI;
    else if (url.indexOf(  "sync")  > 0) subPage = SUBPAGE_SYNC;
    else if (url.indexOf(  "time")  > 0) subPage = SUBPAGE_TIME;
    else if (url.indexOf(F("sec"))  > 0) subPage = SUBPAGE_SEC;
#ifdef WLED_ENABLE_DMX
    else if (url.indexOf(  "dmx")   > 0) subPage = SUBPAGE_DMX;
#endif
    else if (url.indexOf(  "um")    > 0) subPage = SUBPAGE_UM;
#ifndef WLED_DISABLE_2D
    else if (url.indexOf(  "2D")    > 0) subPage = SUBPAGE_2D;
#endif
    else if (url.indexOf(F("pins")) > 0) subPage = SUBPAGE_PINS;
    else if (url.indexOf(F("lock")) > 0) subPage = SUBPAGE_LOCK;
  }
  else if (url.indexOf("/update") >= 0) subPage = SUBPAGE_UPDATE; // update page, for PIN check
  //else if (url.indexOf("/edit")   >= 0) subPage = 10;
  else subPage = SUBPAGE_WELCOME;

  bool pinRequired = !correctPIN && strlen(settingsPIN) > 0 && (subPage > (WLED_WIFI_CONFIGURED ? SUBPAGE_MENU : SUBPAGE_WIFI) && subPage < SUBPAGE_LOCK);
  if (pinRequired) subPage = SUBPAGE_PINREQ; // require PIN (the PIN page sends it via /json/cfg, then reloads)
  return subPage;
}

// Content to send for a sub page from getSettingsSubPage(), except SUBPAGE_JS and SUBPAGE_LOCK (not compiled-in pages).
// Returns false if access is denied (WiFi settings while OTA is locked).
static bool getSettingsPage(byte subPage, StaticPage& page) {
  // if OTA locked fail hard
  if (subPage == SUBPAGE_WIFI && wifiLock && otaLock) return false;

  int code = 200;
  const char* contentType = CONTENT_TYPE_HTML;
  const uint8_t* content;
  size_t len;

  switch (subPage) {
    case SUBPAGE_WIFI    :  content = PAGE_settings_wifi; len = PAGE_settings_wifi_length; break;
    case SUBPAGE_LEDS    :  content = PAGE_settings_leds; len = PAGE_settings_leds_length; break;
    case SUBPAGE_UI      :  content = PAGE_settings_ui;   len = PAGE_settings_ui_length;   break;
    case SUBPAGE_SYNC    :  content = PAGE_settings_sync; len = PAGE_settings_sync_length; break;
    case SUBPAGE_TIME    :  content = PAGE_settings_time; len = PAGE_settings_time_length; break;
    case SUBPAGE_SEC     :  content = PAGE_settings_sec;  len = PAGE_settings_sec_length;  break;
#ifdef WLED_ENABLE_DMX
    case SUBPAGE_DMX     :  content = PAGE_settings_dmx;  len = PAGE_settings_dmx_length;  break;
#endif
    case SUBPAGE_UM      :  content = PAGE_settings_um;   len = PAGE_settings_um_length;   break;
#ifndef WLED_DISABLE_OTA
    case SUBPAGE_UPDATE  :  content = PAGE_update;        len = PAGE_update_length;        break;
#endif
#ifndef WLED_DISABLE_2D
    case SUBPAGE_2D      :  content = PAGE_settings_2D;   len = PAGE_settings_2D_length;   break;
#endif
    case SUBPAGE_PINS    :  content = PAGE_settings_pininfo; len = PAGE_settings_pininfo_length; break;
    case SUBPAGE_PINREQ  :  content = PAGE_settings_pin;  len = PAGE_settings_pin_length; code = 401;                 break;
    case SUBPAGE_CSS     :  content = PAGE_settingsCss;   len = PAGE_settingsCss_length;  contentType = CONTENT_TYPE_CSS; break;
    case SUBPAGE_WELCOME :  content = PAGE_welcome;       len = PAGE_welcome_length;       break;
    default:                content = PAGE_settings;      len = PAGE_settings_length;      break;
  }
  page = { content, len, contentType, code };
  return true;
}


// Route handler (see routes[]): the page depends on the path and the locks, so the table has none (page is unused)
static void serveSettings(const StaticPage*, RequestData& req) {
  const byte subPage = getSettingsSubPage(req.path());

  if (subPage == SUBPAGE_JS) {
    serveSettingsJS(req);
    return;
  }
  if (subPage == SUBPAGE_LOCK) {
    correctPIN = !strlen(settingsPIN); // lock if a pin is set
    serveMessage(req, 200, strlen(settingsPIN) > 0 ? PSTR("Settings locked") : PSTR("No PIN set"), FPSTR(s_redirecting), 1);
    return;
  }
#if defined(ARDUINO_ARCH_ESP32) && !defined(WLED_DISABLE_OTA)
  AsyncWebServerRequest* request = req.http(); // rollback: only through the web server, it depends on the client's address
  if (request && subPage == SUBPAGE_UPDATE && request->hasArg(F("revert")) && inLocalSubnet(request->client()->remoteIP()) && Update.canRollBack()) {
    doReboot = Update.rollBack();
    if (doReboot) {
      serveMessage(request, 200, F("Reverted to previous version!"), FPSTR(s_rebooting), 133);
    } else {
      serveMessage(request, 500, F("Rollback failed!"), F("Please reboot and retry."), 254);
    }
    return;
  }
#endif

  StaticPage page;
  if (!getSettingsPage(subPage, page)) {
    serveMessage(req, 401, FPSTR(s_accessdenied), FPSTR(s_unlock_ota), 254);
    return;
  }
  req.send(page);
}
