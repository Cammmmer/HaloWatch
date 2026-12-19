// wifi.h — the "Wi-Fi" screen (Settings → Wi-Fi): joining a network and setting the clock from it (NTP).
// Design: DESIGN-wifi.md in the repo root.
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

enum : uint8_t { WF_OFF, WF_PROV, WF_CONNECTING, WF_ON, WF_FAIL };

// ---------- Skeleton (the tasks that follow fill this in) ----------
bool wifi_time_ok() { return false; }
void wifi_begin() {}
void wifi_tick(float) {}
void wifi_loop() {}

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
