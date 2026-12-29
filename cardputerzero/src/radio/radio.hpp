/* SPDX-License-Identifier: AGPL-3.0-only */
/* SPDX-FileCopyrightText: 2026 CYD32 contributors */
/* Scanner backends for the CardputerZero port.
   AWUS036AXM (mt7921u) is the capture radio. ESP32-C5 is a later coprocessor.
   The internal CYW43439 stays a normal NetworkManager client. */
#pragma once
#include <stdint.h>
#include <string>
#include <vector>
#include "detections.h"

namespace cz {

struct Cmd {
  std::vector<std::string> argv;
};

struct SavedLink {
  std::string ifname;
  std::string type;  // "managed" unless the iface was already something else
  bool nm_managed = true;
};

struct Iface {
  std::string name;
  std::string driver;
  std::string usb_id;  // "vvvv:pppp" or empty
  bool internal = false;
  bool in_kernel = false;
  bool out_of_tree = false;
};

struct DetectResult {
  std::vector<Iface> ifaces;
  std::string chosen;
  std::string note;
};

struct Exec {
  virtual ~Exec() = default;
  virtual int run(const std::vector<std::string> &argv, std::string &out, std::string &err) = 0;
};

struct RxFrame {
  bool ok = false;
  bool accepted = false;  // beacon, probe response or probe request only
  det::Kind kind = det::WIFI;
  uint8_t mac[6] = {};
  int8_t rssi = 0;
  uint8_t channel = 0;
  uint16_t mhz = 0;
  uint8_t traits = 0;
  uint8_t badges = 0;
  uint8_t maker = 0;
  bool fcs = false;
};

struct AdvReport {
  uint8_t mac[6] = {};
  int8_t rssi = 0;
  bool remote_id = false;
  uint8_t traits = 0;
  uint8_t badges = 0;
  uint8_t maker = 0;
  char name[32] = {};
  bool spp = false;  // 0x1101 already in this advertisement
  int trk_lv = 0;    // 1 high, 2 low
  int flock_lv = 0;
};

struct HciCmd {
  uint8_t bytes[16] = {};
  size_t len = 0;
};

struct Chan {
  int mhz;
  int band;  // 24, 50 or 60
  int number;
};

bool ifname_ok(const std::string &name);
DetectResult detect_ifaces(const std::string &sys_root);
const Iface *find_iface(const DetectResult &d, const std::string &name);

std::vector<Cmd> plan_arm(const SavedLink &s);
std::vector<Cmd> plan_restore(const SavedLink &s);
Cmd plan_hop(const std::string &ifname, int mhz);
bool arm_allowed(const DetectResult &d, const std::string &ifname, std::string &why);
// Passive managed scan of the built-in brcmfmac chip. Never sets monitor mode.
std::string find_builtin_wifi(const DetectResult &d);
bool builtin_scan_allowed(const DetectResult &d, const std::string &ifname, std::string &why);
Cmd plan_builtin_scan(const std::string &ifname);

struct Bss {
  uint8_t mac[6] = {};
  int8_t rssi = 0;
  uint16_t mhz = 0;
};
int parse_iw_scan(const std::string &text, std::vector<Bss> &out);

class Session {
 public:
  explicit Session(Exec &ex) : ex_(ex) {}
  bool arm(const DetectResult &d, const SavedLink &saved, std::string &err);
  bool restore(std::string &err);
  bool hop(int mhz, std::string &err);
  bool armed() const { return armed_; }
  const SavedLink &saved() const { return saved_; }
  bool band6_failed() const { return band6_failed_; }

 private:
  Exec &ex_;
  SavedLink saved_;
  bool armed_ = false;
  bool band6_failed_ = false;
};

const std::vector<Chan> &hop_table();

bool parse_monitor_frame(const uint8_t *p, size_t n, RxFrame &out);
void ingest_frame(const RxFrame &f);  // hashes the address, then det::report
void ingest_bss(const uint8_t mac[6], int8_t rssi, uint16_t mhz);
uint16_t lookup_mhz(uint32_t id);

bool parse_le_adv_report(const uint8_t *evt, size_t n, std::vector<AdvReport> &out);
HciCmd le_set_scan_params_passive();
HciCmd le_set_scan_enable(bool on);
HciCmd hci_reset();
void ingest_adv(const AdvReport &a);

std::string find_internal_hci(const std::string &sys_root);
std::string find_usb_hci(const std::string &sys_root);
bool hci_name_ok(const std::string &name);

// Later coprocessor. No firmware in this tree.
struct C5Backend {
  static const char *name() { return "esp32-c5"; }
  static bool present() { return false; }
  static const char *reason() {
    return "ESP32-C5 firmware is not in this build. A later image can speak USB-CDC or the "
           "HY2.0-4P UART and send salted ids only (no raw MAC). 802.15.4 is out of scope.";
  }
};

std::string join_cmd(const Cmd &c);

// Optional node link: RSSI of the user's own CYD32 ESP-NOW nodes, read from
// the monitor radio. Own devices only, no third-party capture: the address
// list is written by the user (at most kMaxNodeMacs), and a frame from any
// other sender is dropped as soon as its address is read. RAM only; no frame
// and no RSSI value is stored or forwarded.
constexpr int kMaxNodeMacs = 4;
struct NodeList {
  uint8_t mac[kMaxNodeMacs][6] = {};
  int n = 0;
};
// "aa:bb:cc:dd:ee:ff" tokens separated by spaces, commas or new lines; '#'
// starts a comment. False on any malformed token or more than kMaxNodeMacs.
bool parse_node_list(const std::string &text, NodeList &out);
std::string node_list_cmd(const NodeList &l);  // "NODES aa:bb:..,.." for the helper
// Whitelist index of an 802.11 action frame (ESP-NOW) sent by one of our
// nodes, with its radiotap RSSI and frequency; -1 for anything else.
int match_node_frame(const uint8_t *p, size_t n, const NodeList &l, int8_t &rssi, uint16_t &mhz);
void node_rssi_reset();
void node_rssi_note(int idx, int8_t rssi, uint32_t now_ms);
// "N1 -52 N2 --" for nodes heard in the last 3 s; false when no list is set.
bool node_rssi_line(char *out, size_t n, uint32_t now_ms);

// CardputerZero-only view of the shared detection table. Rotating addresses
// reuse the first MAC of their group so the creature count and the indicative
// angle stay put. Probe requests are marked so WIFI mode can keep access
// points only. Nothing here transmits or switches wlan0 to monitor.
void observe_reset();
void canon_mac(const char *key, const uint8_t mac[6], uint8_t out[6]);
void mark_probe(uint32_t id);
void mark_ap(uint32_t id);
bool is_probe(uint32_t id);
void note_band(uint32_t id, uint16_t mhz);
void format_radio(char *out, size_t n, bool dongle_absent, bool six_fail);

// 1 = high, 2 = low, 0 = not recorded. Wi-Fi FLOCK (OUI / SSID) is high.
// BLE FLOCK (company / name) is low. TRK is low only for UUID 0xFDAE alone.
void note_trk(uint32_t id, bool high);
void note_flock(uint32_t id, bool high);
int trk_level(uint32_t id);
int flock_level(uint32_t id);
bool low_conf(uint32_t id, uint8_t badges);
const char *conf_word(uint32_t id, uint8_t badge_bit);
void ble_confidence(const uint8_t *mfg, size_t mfg_len, const uint16_t *uuids, int n_uuids,
                    const char *name, int &trk, int &flock);

// SKIM queue. Names and UUID 0x1101 only. Low confidence, never a beep.
bool skim_name(const char *name);
bool skim_uuid16(uint16_t uuid);
void note_skim(uint32_t id, int8_t rssi, const char *why);
bool is_skim(uint32_t id);
struct SkimRow {
  uint32_t id = 0;
  int8_t rssi = 0;
  char why[16] = {};
};
int skim_snapshot(SkimRow *out, int max);
const char *skim_caveat();

// Strongest TRK, FLOCK or RID, or "nothing notable". True when a contact is shown.
bool attention_line(char *out, size_t n, const det::Entry *e, int count);

// Key 8. A lone press keeps the short filter. A second press within 450 ms
// opens TRK, then META, then the SKIM queue (ext == 3). SKIM is not a sonar mode.
constexpr det::Cat kShortCat[5] = {det::CAT_ALL, det::CAT_WIFI, det::CAT_BLE, det::CAT_FLOCK, det::CAT_RID};
constexpr int kShortN = 5;
constexpr uint32_t kSecondPressMs = 450;
struct FilterGesture {
  det::Cat mode = det::CAT_ALL;
  int ext = 0;
  uint32_t last_ms = 0;
  bool seen = false;
};
void filter_press(FilterGesture &g, int dir, uint32_t now);

}  // namespace cz
