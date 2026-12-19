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
#include <esp_sntp.h>

enum : uint8_t { WF_OFF, WF_PROV, WF_CONNECTING, WF_ON, WF_FAIL };
enum : uint8_t { WF_FAIL_PASS = 0, WF_FAIL_NOTIME = 1 };

// ---------- State ----------
static Preferences wf_prefs;
static uint8_t wf_state = WF_OFF, wf_fail_why = WF_FAIL_PASS;
static bool wf_have = false;             // credentials in NVS
static char wf_ssid[33] = "", wf_pass[65] = "", wf_tz[48] = "Asia/Shanghai";
static volatile int8_t wf_ev = 0;        // event from the Wi-Fi task: 1 = got IP, -1 = disconnected
static uint32_t wf_started_ms;           // for the 15 s connect timeout
static uint32_t wf_on_ms;                // when WF_ON began: the 60 s time-sync timeout
static volatile bool wf_sync_flag = false;  // the SNTP callback only sets this
static bool wf_time_synced = false;      // the clock is real since then
static uint32_t wf_sync_at_ms = 0;       // set when the sync is seen: the auto-off waits ~1 s (the portal answer)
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

bool wifi_time_ok() { return wf_time_synced; }

// The clock the watch boots with: the last time NTP gave (NVS "syn"), or none — then the sketch keeps its
// random one. Also returns the time zone to use (NVS "tz", the portal sets it). Called from setup() only.
bool wifi_boot_clock(time_t &out, char *tz, int tz_len) {
  Preferences p;
  p.begin("halowatch", true);
  const uint32_t syn = p.getUInt("syn", 0);
  String t = p.getString("tz", "Asia/Shanghai");
  p.end();
  if (!syn) return false;
  out = syn, strncpy(tz, t.c_str(), tz_len - 1), tz[tz_len - 1] = 0;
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
    String z = wf_prefs.getString("tz", "Asia/Shanghai");
    strncpy(wf_tz, z.c_str(), sizeof(wf_tz) - 1);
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
    wf_state = WF_ON, wf_on_ms = halo_ms();
    LOG("wifi: on, ip %s\n", WiFi.localIP().toString().c_str());
    if (!wf_time_synced) configTzTime(wf_tz, "pool.ntp.org");  // the clock becomes real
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
  if (wf_sync_flag) {  // seen here; the flash write and the disconnect happen in wifi_loop (loop task only)
    wf_sync_flag = false;
    if (!wf_time_synced) wf_time_synced = true, wf_sync_at_ms = halo_ms(), LOG("wifi: time synced\n");
  } else if (wf_state == WF_ON && !wf_time_synced && halo_ms() - wf_on_ms > 60000) {
    // the network is up but gives no time (UDP 123 blocked, no internet): off, not mA all night
    wifi_off(), wf_state = WF_FAIL, wf_fail_why = WF_FAIL_NOTIME;
    LOG("wifi: no time from this network, off\n");
  }
}

void wifi_loop() {
  if (wf_sync_at_ms && wf_state == WF_ON && halo_ms() - wf_sync_at_ms > 1000) {
    // a second after the sync (the portal's answer page, Task 4): save the time, turn the modem off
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
