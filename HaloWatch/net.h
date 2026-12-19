// net.h — the "Wi-Fi" screen (Settings → Wi-Fi): joining a network and setting the clock from it (NTP).
// (Named net.h: a file named wifi.h would collide with the core's WiFi.h on Windows, where names differ
// only by case.) Design: DESIGN-wifi.md in the repo root.
//
// The whole feature lives in this file: a small state machine (WF_*), credentials in NVS (namespace
// "halowatch": ssid/pass/tz/syn), provisioning over a SoftAP hotspot (a phone joins "HaloWatch-XXXX", a captive
// portal page opens: pick a network, type the password, pick a time zone), SNTP time sync, and the screen.
// Rules the rest of the project relies on:
//   * everything network runs only from loop() — wifi_loop() services the web server, the DNS and the async
//     scan; the frame task only consumes volatile flags (wifi_tick);
//   * while Wi-Fi is active the board must not sleep: halo_stay_awake(true/false) strictly in pairs;
//   * when the time is synced Wi-Fi turns itself off (the modem at mA would eat the Always-On night);
//     on a reboot with no network the clock falls back to the last synced time (NVS "syn"), slightly behind.
// Included from HaloWatch.ino after power.h, before settings.h (SE_ROWS references WIFI_SCREEN).

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <esp_sntp.h>

enum : uint8_t { WF_OFF, WF_PROV, WF_CONNECTING, WF_ON, WF_FAIL };
enum : uint8_t { WF_FAIL_PASS = 0, WF_FAIL_NOTIME = 1 };

// ---------- State ----------
static Preferences wf_prefs;
static uint8_t wf_state = WF_OFF, wf_fail_why = WF_FAIL_PASS;
static bool wf_have = false;             // credentials in NVS
static char wf_ssid[33] = "", wf_pass[65] = "", wf_tz[48] = "CST-8";  // POSIX time zone for configTzTime
static volatile int8_t wf_ev = 0;        // event from the Wi-Fi task: 1 = got IP, -1 = disconnected
static uint32_t wf_started_ms;           // for the 15 s connect timeout
static uint32_t wf_on_ms;                // when WF_ON began: the 60 s time-sync timeout
static volatile bool wf_sync_flag = false;  // the SNTP callback only sets this
static bool wf_time_synced = false;      // the clock is real since then
static uint32_t wf_sync_at_ms = 0;       // set when the sync is seen: the auto-off waits ~1 s (the portal answer)
static portMUX_TYPE wf_mux = portMUX_INITIALIZER_UNLOCKED;

// ---------- Provisioning (SoftAP + captive portal) ----------
static WebServer *wf_srv = nullptr;   // alive only in WF_PROV (and while connecting from the portal)
static DNSServer *wf_dns = nullptr;
static uint32_t wf_prov_ms;           // the last portal activity: the 5 min give-up timeout
static char wf_ap_name[16] = "HaloWatch-";
static String wf_scan_opts;           // <option>… for the page, built when the async scan lands

static uint8_t wifi_state() { return wf_state; }
static bool wifi_have_creds() { return wf_have; }
static const char *wifi_ssid() { return wf_ssid; }
static uint8_t wifi_fail_why() { return wf_fail_why; }

static void wifi_stay(bool on) {
  static bool held = false;
  if (on != held) halo_stay_awake(on), held = on;  // strictly in pairs
}

static void wifi_prov_teardown() {
  if (wf_dns) wf_dns->stop(), delete wf_dns, wf_dns = nullptr;
  if (wf_srv) wf_srv->stop(), delete wf_srv, wf_srv = nullptr;
}

static void wifi_off() {
  wifi_prov_teardown();
  WiFi.disconnect(false, true);  // erase the cached connection, stop the modem
  WiFi.mode(WIFI_OFF);
  portENTER_CRITICAL(&wf_mux);
  wf_ev = 0;  // our own shutdown raises a disconnect event: it is not news
  portEXIT_CRITICAL(&wf_mux);
  wifi_stay(false);
  wf_state = WF_OFF;
  LOG("wifi: off\n");
}

static void wifi_connect() {
  if (!wf_have || wf_state == WF_ON || wf_state == WF_CONNECTING) return;  // already there / on the way
  WiFi.mode(WIFI_STA);
  WiFi.begin(wf_ssid, wf_pass);
  wf_started_ms = millis(), wf_state = WF_CONNECTING;
  wifi_stay(true);
  LOG("wifi: connecting to %s\n", wf_ssid);
}

static void wifi_store(const char *ssid, const char *pass, const char *tz) {
  strncpy(wf_ssid, ssid, sizeof(wf_ssid) - 1), wf_ssid[sizeof(wf_ssid) - 1] = 0;
  strncpy(wf_pass, pass, sizeof(wf_pass) - 1), wf_pass[sizeof(wf_pass) - 1] = 0;
  wf_prefs.putString("ssid", wf_ssid), wf_prefs.putString("pass", wf_pass), wf_have = true;
  if (tz && *tz) strncpy(wf_tz, tz, sizeof(wf_tz) - 1), wf_tz[sizeof(wf_tz) - 1] = 0, wf_prefs.putString("tz", wf_tz);
}

static void wifi_add(const char *ssid, const char *pass) {
  wifi_store(ssid, pass, nullptr);
  wifi_connect();
}

static void wifi_forget() {
  wf_prefs.remove("ssid"), wf_prefs.remove("pass");
  wf_have = false, wf_ssid[0] = wf_pass[0] = 0;
  wifi_off();
  LOG("wifi: forgotten\n");
}

bool wifi_time_ok() { return wf_time_synced; }

// ---------- The provisioning portal (a phone joins the hotspot, any site opens this) ----------
static const char WF_HEAD[] PROGMEM =
    "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<style>body{font-family:system-ui;background:#15161a;color:#f8f7f9;max-width:420px;margin:24px auto;"
    "padding:0 16px;font-size:17px}a{color:#8ab4f8}</style><body>";
static const char WF_PAGE[] PROGMEM =
    "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<style>body{font-family:system-ui;background:#15161a;color:#f8f7f9;max-width:420px;margin:24px auto;padding:0 16px}"
    "h1{font-size:20px}select,input{width:100%;padding:12px;margin:6px 0 14px;border-radius:12px;border:1px solid #333;"
    "background:#221f26;color:#f8f7f9;font-size:16px;box-sizing:border-box}button{width:100%;padding:14px;border:0;"
    "border-radius:24px;background:#8ab4f8;color:#15161a;font-size:16px}small{color:#9e9e9e}</style>"
    "<h1>HaloWatch &mdash; Wi-Fi</h1><form method=post action=/save>"
    "Network<select name=ssid><option value=''>pick a network&hellip;</option>{SCAN}</select>"
    "or type it<input name=manual placeholder='network name'>"
    "Password<input name=pass type=password placeholder='password'>"
    "Time zone<select name=tz><option value='CST-8'>Beijing / Shanghai (UTC+8)</option><option value='UTC0'>UTC</option>"
    "<option value='MSK-3'>Moscow (UTC+3)</option><option value='EST5EDT,M3.2.0,M11.1.0'>New York</option></select>"
    "<button>Save</button></form><small>Wrong password? Just submit again.</small>";

static void wifi_prov_begin() {
  if (wf_state == WF_PROV) return;
  wifi_off();  // a clean start (this also releases stay_awake; taken again below)
  snprintf(wf_ap_name + 10, sizeof(wf_ap_name) - 10, "%04X", (uint16_t)(ESP.getEfuseMac() >> 32));
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(wf_ap_name);  // an open hotspot: the page itself carries the password
  wf_dns = new DNSServer();
  wf_dns->start(53, "*", WiFi.softAPIP());  // any name opens the portal (captive)
  wf_srv = new WebServer(80);
  wf_srv->on("/", HTTP_GET, []() {
    String p = FPSTR(WF_PAGE);
    p.replace("{SCAN}", wf_scan_opts);
    wf_srv->send(200, "text/html", p);
    wf_prov_ms = millis();
  });
  wf_srv->on("/status", HTTP_GET, []() {
    const char *s = "<b>Time synced</b> — done, the watch has turned its Wi-Fi off.";
    if (wf_state == WF_CONNECTING) s = "Connecting…";
    else if (wf_state == WF_ON && !wf_time_synced) s = "Connected — waiting for time…";
    else if (wf_state == WF_FAIL) s = "Wrong password? <a href='/'>Try again</a>";
    wf_srv->send(200, "text/html", String(FPSTR(WF_HEAD)) + s + "<meta http-equiv=refresh content='2'></body>");
    wf_prov_ms = millis();
  });
  wf_srv->on("/save", HTTP_POST, []() {
    String ssid = wf_srv->arg("manual");
    if (!ssid.length()) ssid = wf_srv->arg("ssid");
    const String pass = wf_srv->arg("pass"), tz = wf_srv->arg("tz");
    if (!ssid.length()) return wf_srv->send(400, "text/html", "pick or type a network");
    wifi_store(ssid.c_str(), pass.c_str(), tz.c_str());
    WiFi.begin(wf_ssid, wf_pass);  // the AP stays up: a retry is one tap (Builder ruling 2)
    wf_started_ms = millis(), wf_state = WF_CONNECTING;
    wf_srv->send(200, "text/html",
                 String(FPSTR(WF_HEAD)) + "Saved — the watch is connecting…"
                                          "<meta http-equiv=refresh content='2;url=/status'></body>");
    wf_prov_ms = millis();
  });
  wf_srv->onNotFound([]() {  // the captive portal: any URL lands on the page
    wf_srv->sendHeader("Location", "http://192.168.4.1/", true);
    wf_srv->send(302);
  });
  wf_srv->begin();
  WiFi.scanNetworks(true);  // asynchronous; wifi_loop harvests it into wf_scan_opts
  wf_state = WF_PROV, wf_prov_ms = millis();
  wifi_stay(true);
  LOG("wifi: setup hotspot %s (5 min)\n", wf_ap_name);
}

// The clock the watch boots with: the last time NTP gave (NVS "syn"), or none — then the sketch keeps its
// random one. Also returns the time zone to use (NVS "tz", the portal sets it). Called from setup() only.
// The first portal version stored area names ("Asia/Shanghai"); configTzTime wants a POSIX string ("CST-8") —
// an area name silently falls back to UTC. wf_tz_fix migrates whatever is stored.
static void wf_tz_fix(char *tz) {
  struct {
    const char *name, *posix;
  } const M[] = {{"Asia/Shanghai", "CST-8"}, {"UTC", "UTC0"}, {"Europe/Moscow", "MSK-3"},
                 {"America/New_York", "EST5EDT,M3.2.0,M11.1.0"}};
  for (auto &m : M)
    if (!strcmp(tz, m.name)) {
      strcpy(tz, m.posix);
      return;
    }
  if (strchr(tz, '/')) strcpy(tz, "CST-8");  // an unknown area name: the sensible default here
}

bool wifi_boot_clock(time_t &out, char *tz, int tz_len) {
  Preferences p;
  p.begin("halowatch", true);
  const uint32_t syn = p.getUInt("syn", 0);
  String t = p.getString("tz", "CST-8");
  p.end();
  if (!syn) return false;
  out = syn, strncpy(tz, t.c_str(), tz_len - 1), tz[tz_len - 1] = 0, wf_tz_fix(tz);
  return true;
}

void wifi_begin() {
  wf_prefs.begin("halowatch", false);
  wf_ssid[0] = 0;
  String s = wf_prefs.getString("ssid", "");
  if (s.length()) {
    strncpy(wf_ssid, s.c_str(), sizeof(wf_ssid) - 1);
    String p = wf_prefs.getString("pass", "");
    strncpy(wf_pass, p.c_str(), sizeof(wf_pass) - 1);
    String z = wf_prefs.getString("tz", "CST-8");
    strncpy(wf_tz, z.c_str(), sizeof(wf_tz) - 1), wf_tz_fix(wf_tz);
    wf_have = true;
  }
  sntp_set_time_sync_notification_cb([](struct timeval *) { wf_sync_flag = true; });
  WiFi.onEvent([](WiFiEvent_t id) {
    if (id == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
      portENTER_CRITICAL(&wf_mux);
      wf_ev = 1;
      portEXIT_CRITICAL(&wf_mux);
    } else if (id == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
      portENTER_CRITICAL(&wf_mux);
      wf_ev = -1;
      portEXIT_CRITICAL(&wf_mux);
    }
  });
  halo_command("wifi", [](const char *a) {
    if (!strncmp(a, "add ", 4)) {
      char ssid[33] = "", pass[65] = "";
      sscanf(a + 4, "%32s %64s", ssid, pass);  // debugging: no spaces in SSID/password
      if (*ssid) wifi_add(ssid, pass);
    } else if (!strcmp(a, "del"))
      wifi_forget();
    else if (!strcmp(a, "connect"))
      wifi_connect();
    else if (!strcmp(a, "prov"))
      wifi_prov_begin();
    else if (!strcmp(a, "off"))
      wifi_off();
    else
      LOG("wifi: state %d, creds %d, ssid '%s'\n", (int)wf_state, (int)wf_have, wf_ssid);
  });
  if (wf_have) wifi_connect();  // saved network: connect quietly at boot
}

static void wf_connect_fail() {
  if (wf_srv) {  // the portal is up: it stays, a retry on the phone is one tap; the 5 min timeout cleans up
    WiFi.disconnect(false, false);  // stop the station only, keep the hotspot
    wf_state = WF_FAIL, wf_fail_why = WF_FAIL_PASS;
  } else {
    wifi_off(), wf_state = WF_FAIL, wf_fail_why = WF_FAIL_PASS;
  }
  LOG("wifi: failed (%s)\n", "wrong password?");
}

void wifi_tick(float) {
  int8_t ev;
  portENTER_CRITICAL(&wf_mux);
  ev = wf_ev, wf_ev = 0;
  portEXIT_CRITICAL(&wf_mux);
  if (ev == 1 && wf_state == WF_CONNECTING) {
    wf_state = WF_ON, wf_on_ms = millis();
    LOG("wifi: on, ip %s\n", WiFi.localIP().toString().c_str());
    if (!wf_time_synced) configTzTime(wf_tz, "pool.ntp.org");  // the clock becomes real
  } else if (ev == -1) {
    if (wf_state == WF_CONNECTING)
      wf_connect_fail();  // wrong password or unreachable
    else if (wf_state == WF_ON) {  // dropped mid-ON: stop, manual retry
      wifi_off(), wf_state = WF_FAIL, wf_fail_why = WF_FAIL_PASS;
      LOG("wifi: dropped\n");
    }
  } else if (wf_state == WF_CONNECTING && millis() - wf_started_ms > 15000) {
    wf_connect_fail();
  }
  if (wf_state == WF_PROV) pw_stay_lit();  // the user reads the hotspot name off the screen
  if (wf_sync_flag) {  // seen here; the flash write and the disconnect happen in wifi_loop (loop task only)
    wf_sync_flag = false;
    if (!wf_time_synced) wf_time_synced = true, wf_sync_at_ms = millis(), LOG("wifi: time synced\n");
  } else if (wf_state == WF_ON && !wf_time_synced && millis() - wf_on_ms > 60000) {
    // the network is up but gives no time (UDP 123 blocked, no internet): off, not mA all night
    wifi_off(), wf_state = WF_FAIL, wf_fail_why = WF_FAIL_NOTIME;
    LOG("wifi: no time from this network, off\n");
  }
}

void wifi_loop() {
  if (wf_state == WF_PROV) {  // the asynchronous scan has landed: the <option> list for the page
    const int16_t n = WiFi.scanComplete();
    if (n > 0) {
      wf_scan_opts = "";
      for (int i = 0; i < n && i < 20; i++) {
        String s = WiFi.SSID(i);
        if (!s.length()) continue;
        s.replace("&", "&amp;"), s.replace("<", "&lt;"), s.replace("\"", "&quot;");
        wf_scan_opts += "<option value=\"" + s + "\">" + s + " " + String(WiFi.RSSI(i)) + "</option>";
      }
      WiFi.scanDelete();
    }
  }
  if (wf_dns) wf_dns->processNextRequest();  // the captive redirect
  if (wf_srv) wf_srv->handleClient();
  if (wf_state == WF_PROV && millis() - wf_prov_ms > 300000) {
    LOG("wifi: setup gave up (5 min)\n");
    wifi_off();  // the portal too: AP off, stay_awake released
  }
  if (wf_sync_at_ms && millis() - wf_sync_at_ms > 1000) {
    // a second after the sync (the portal's "Time synced" page gets its chance): save, turn the modem off
    wf_sync_at_ms = 0;
    wf_prefs.putUInt("syn", (uint32_t)time(nullptr));
    wifi_off();
    LOG("wifi: time saved, wifi off\n");
  }
}

static HaloItem wf_title, wf_status;
static float wf_mid_head, wf_mid_status;

static void wifi_screen_enter() {}
static void wifi_screen_update(float) {}

static void wifi_screen_layout(const HaloView &v) {
  text_mid(wf_title, t_title, "Wi-Fi", wf_mid_head, CX, 96, 1, TEXT, 1, &halo_black);
  wf_title.on_black = true;
  halo_view_commit(wf_title, v);
  text_mid(wf_status, t20, "No networks yet", wf_mid_status, CX, CX, 1, DIM, 1, &halo_black);
  wf_status.on_black = true;
  halo_view_commit(wf_status, v);
}

static void wifi_screen_draw() {
  halo_item_draw(wf_title);
  halo_item_draw(wf_status);
}

static const HaloScreen WIFI_SCREEN = {wifi_screen_enter, wifi_screen_update, wifi_screen_layout,
                                       wifi_screen_draw, false, HALO_HOME_BOTH};
