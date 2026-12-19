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
#include <Preferences.h>

enum : uint8_t { WF_OFF, WF_PROV, WF_CONNECTING, WF_ON, WF_FAIL };
enum : uint8_t { WF_FAIL_PASS = 0, WF_FAIL_NOTIME = 1 };

// ---------- State ----------
static Preferences wf_prefs;
static uint8_t wf_state = WF_OFF, wf_fail_why = WF_FAIL_PASS;
static bool wf_have = false;             // credentials in NVS
static char wf_ssid[33] = "", wf_pass[65] = "";
static volatile int8_t wf_ev = 0;        // event from the Wi-Fi task: 1 = got IP, -1 = disconnected
static uint32_t wf_started_ms;           // for the 15 s connect timeout
static portMUX_TYPE wf_mux = portMUX_INITIALIZER_UNLOCKED;

static uint8_t wifi_state() { return wf_state; }
static bool wifi_have_creds() { return wf_have; }
static const char *wifi_ssid() { return wf_ssid; }
static uint8_t wifi_fail_why() { return wf_fail_why; }

static void wifi_stay(bool on) {
  static bool held = false;
  if (on != held) halo_stay_awake(on), held = on;  // strictly in pairs
}

static void wifi_off() {
  WiFi.disconnect(false, true);  // erase the cached connection, stop the modem
  WiFi.mode(WIFI_OFF);
  wifi_stay(false);
  wf_state = WF_OFF;
  LOG("wifi: off\n");
}

static void wifi_connect() {
  if (!wf_have) return;
  WiFi.mode(WIFI_STA);
  WiFi.begin(wf_ssid, wf_pass);
  wf_started_ms = halo_ms(), wf_state = WF_CONNECTING;
  wifi_stay(true);
  LOG("wifi: connecting to %s\n", wf_ssid);
}

static void wifi_add(const char *ssid, const char *pass) {
  strncpy(wf_ssid, ssid, sizeof(wf_ssid) - 1), wf_ssid[sizeof(wf_ssid) - 1] = 0;
  strncpy(wf_pass, pass, sizeof(wf_pass) - 1), wf_pass[sizeof(wf_pass) - 1] = 0;
  wf_prefs.putString("ssid", wf_ssid), wf_prefs.putString("pass", wf_pass), wf_have = true;
  wifi_connect();
}

static void wifi_forget() {
  wf_prefs.remove("ssid"), wf_prefs.remove("pass");
  wf_have = false, wf_ssid[0] = wf_pass[0] = 0;
  wifi_off();
  LOG("wifi: forgotten\n");
}

bool wifi_time_ok() { return false; }  // Task 3: the SNTP flag

void wifi_begin() {
  wf_prefs.begin("halowatch", false);
  wf_ssid[0] = 0;
  String s = wf_prefs.getString("ssid", "");
  if (s.length()) {
    strncpy(wf_ssid, s.c_str(), sizeof(wf_ssid) - 1);
    String p = wf_prefs.getString("pass", "");
    strncpy(wf_pass, p.c_str(), sizeof(wf_pass) - 1);
    wf_have = true;
  }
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
    else if (!strcmp(a, "off"))
      wifi_off();
    else
      LOG("wifi: state %d, creds %d, ssid '%s'\n", (int)wf_state, (int)wf_have, wf_ssid);
  });
  if (wf_have) wifi_connect();  // saved network: connect quietly at boot
}

void wifi_tick(float) {
  int8_t ev;
  portENTER_CRITICAL(&wf_mux);
  ev = wf_ev, wf_ev = 0;
  portEXIT_CRITICAL(&wf_mux);
  if (ev == 1 && wf_state == WF_CONNECTING) {
    wf_state = WF_ON;
    LOG("wifi: on, ip %s\n", WiFi.localIP().toString().c_str());
  } else if (ev == -1) {
    if (wf_state == WF_CONNECTING) {
      wifi_off(), wf_state = WF_FAIL, wf_fail_why = WF_FAIL_PASS;  // wrong password or unreachable
      LOG("wifi: failed (%s)\n", "wrong password?");
    } else if (wf_state == WF_ON) {  // dropped mid-ON: stop, manual retry
      wifi_off(), wf_state = WF_FAIL, wf_fail_why = WF_FAIL_PASS;
      LOG("wifi: dropped\n");
    }
  } else if (wf_state == WF_CONNECTING && halo_ms() - wf_started_ms > 15000) {
    wifi_off(), wf_state = WF_FAIL, wf_fail_why = WF_FAIL_PASS;
    LOG("wifi: connect timeout (wrong password?)\n");
  }
}

void wifi_loop() {}  // Task 4: the provisioning web server, DNS, the scan harvest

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
