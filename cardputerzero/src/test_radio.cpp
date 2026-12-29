// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Dry-run coverage for AWUS detect / arm / restore, the management filter and
// the passive BLE command bytes. No dongle and no transmit.
#include "gps.hpp"
#include "radio.hpp"
#include "ble_sock.hpp"
#include "tone.hpp"
#include "mbedtls/sha256.h"
#include "privacy.h"
#include "bearing.h"
#include "detections.h"
#include <errno.h>
#include <fstream>
#include <filesystem>
#include <iostream>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
namespace fs = std::filesystem;
namespace cz {
const char *scan_ssid(const uint8_t mac[6]);
const char *lookup_ssid(uint32_t id);
}

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << "  " << #c << "\n"; } } while (0)

namespace {
struct Rec : cz::Exec {
  std::vector<std::vector<std::string>> ran;
  int fail_at = -1;
  int run(const std::vector<std::string> &argv, std::string &out, std::string &err) override {
    out.clear();
    ran.push_back(argv);
    if ((int)ran.size() - 1 == fail_at) { err = "boom"; return 1; }
    err.clear();
    return 0;
  }
};

void wr(const fs::path &p, const std::string &s) {
  fs::create_directories(p.parent_path());
  std::ofstream(p) << s;
}
void link_to(const fs::path &link, const fs::path &target) {
  fs::create_directories(link.parent_path());
  std::error_code ec;
  fs::remove(link, ec);
  fs::create_symlink(target, link);
}

fs::path make_sys(const fs::path &root) {
  fs::remove_all(root);
  link_to(root / "class/net/wlan0/device", fs::path("../../../dev/sdio0"));
  wr(root / "dev/sdio0/driver-target", "");
  link_to(root / "dev/sdio0/driver", fs::path("../../bus/sdio/drivers/brcmfmac"));
  wr(root / "bus/sdio/drivers/brcmfmac/.keep", "");
  link_to(root / "class/net/wlan1/device", fs::path("../../../dev/usb/1-1/1-1:1.0"));
  wr(root / "dev/usb/1-1/idVendor", "0e8d\n");
  wr(root / "dev/usb/1-1/idProduct", "7961\n");
  link_to(root / "dev/usb/1-1/1-1:1.0/driver", fs::path("../../../../bus/usb/drivers/mt7921u"));
  wr(root / "bus/usb/drivers/mt7921u/.keep", "");
  wr(root / "module/mt7921u/taint", "");
  link_to(root / "class/bluetooth/hci0/device", fs::path("../../../dev/sdio0"));
  link_to(root / "class/bluetooth/hci1/device", fs::path("../../../dev/usb/1-1"));
  return root;
}

void put(std::vector<uint8_t> &b, uint8_t v) { b.push_back(v); }
void put16(std::vector<uint8_t> &b, uint16_t v) { b.push_back(v & 0xff); b.push_back(v >> 8); }
void put32(std::vector<uint8_t> &b, uint32_t v) {
  for (int i = 0; i < 4; i++) b.push_back((v >> (8 * i)) & 0xff);
}

std::vector<uint8_t> radiotap(uint32_t present, uint16_t freq, int8_t rssi, bool ext) {
  std::vector<uint8_t> b;
  put(b, 0); put(b, 0);
  put16(b, 0);  // length patched later
  uint32_t word = present;
  if (ext) word |= 0x80000000u;
  put32(b, word);
  if (ext) put32(b, 0);
  auto align = [&](size_t a) { while (b.size() & (a - 1)) b.push_back(0); };
  if (present & (1u << 3)) { align(2); put16(b, freq); put16(b, 0); }
  if (present & (1u << 5)) put(b, (uint8_t)rssi);
  b[2] = (uint8_t)(b.size() & 0xff);
  b[3] = (uint8_t)(b.size() >> 8);
  return b;
}

void mac(std::vector<uint8_t> &f, const uint8_t a[6]) { f.insert(f.end(), a, a + 6); }

std::vector<uint8_t> beacon(const uint8_t addr[6], const std::vector<uint8_t> &ies, uint16_t cap, bool fcs) {
  std::vector<uint8_t> f;
  put(f, 0x80); put(f, 0x00); put16(f, 0);
  const uint8_t bc[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  mac(f, bc); mac(f, addr); mac(f, addr);
  put16(f, 0);
  for (int i = 0; i < 8; i++) put(f, 0);
  put16(f, 100);
  put16(f, cap);
  f.insert(f.end(), ies.begin(), ies.end());
  if (fcs) { put(f, 0); put(f, 0); put(f, 0); put(f, 0); }
  return f;
}

std::vector<uint8_t> probe_req(const uint8_t addr[6]) {
  std::vector<uint8_t> f;
  put(f, 0x40); put(f, 0x00); put16(f, 0);
  const uint8_t bc[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  mac(f, bc); mac(f, addr); mac(f, bc);
  put16(f, 0);
  return f;
}
}  // namespace

static void test_sha() {
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  CHECK(mbedtls_sha256_starts_ret(&c, 0) == 0);
  const char *abc = "abc";
  CHECK(mbedtls_sha256_update_ret(&c, (const uint8_t *)abc, 3) == 0);
  uint8_t out[32];
  CHECK(mbedtls_sha256_finish_ret(&c, out) == 0);
  const uint8_t exp[32] = {0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
                           0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
  CHECK(memcmp(out, exp, 32) == 0);
  mbedtls_sha256_free(&c);
}

static void test_detect(const fs::path &sys) {
  const auto d = cz::detect_ifaces(sys.string());
  CHECK(d.chosen == "wlan1");
  bool saw_internal = false;
  for (const auto &iface : d.ifaces) {
    if (iface.name == "wlan0") { saw_internal = iface.internal && iface.driver == "brcmfmac"; }
    if (iface.name == "wlan1") {
      CHECK(iface.driver == "mt7921u");
      CHECK(iface.usb_id == "0e8d:7961");
      CHECK(iface.in_kernel);
      CHECK(!iface.out_of_tree);
    }
  }
  CHECK(saw_internal);
  std::string why;
  CHECK(!cz::arm_allowed(d, "wlan0", why));
  CHECK(cz::arm_allowed(d, "wlan1", why));
  CHECK(cz::find_internal_hci(sys.string()) == "hci0");
  CHECK(cz::find_usb_hci(sys.string()) == "hci1");
  CHECK(cz::find_builtin_wifi(d) == "wlan0");
  CHECK(cz::builtin_scan_allowed(d, "wlan0", why));
  CHECK(!cz::builtin_scan_allowed(d, "wlan1", why));
  const auto scan = cz::plan_builtin_scan("wlan0");
  CHECK(scan.argv.size() == 5);
  CHECK(scan.argv[0] == "/usr/sbin/iw" && scan.argv[4] == "passive");
  for (const auto &a : scan.argv) CHECK(a != "monitor" && a != "type");
  const std::string sample =
      "BSS aa:bb:cc:dd:ee:ff(on wlan0)\n\tsignal: -40.00 dBm\n\tfreq: 2437\n"
      "BSS 11:22:33:44:55:66(on wlan0)\n\tfreq: 5180\n";
  std::vector<cz::Bss> rows;
  CHECK(cz::parse_iw_scan(sample, rows) == 1);
  CHECK(rows[0].mac[0] == 0xaa && rows[0].mac[5] == 0xff);
  CHECK(rows[0].rssi == -40 && rows[0].mhz == 2437);
  const std::string named =
      "BSS aa:bb:cc:dd:ee:ff(on wlan0)\n\tSSID: Cafe Net\n\tsignal: -40.00 dBm\n\tfreq: 2437\n";
  CHECK(cz::parse_iw_scan(named, rows) == 1);
  const uint8_t cafe[6] = {0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
  CHECK(std::string(cz::scan_ssid(cafe)) == "Cafe Net");
  const GpsView gps = gps_view();
  CHECK(gps.code != nullptr && gps.code[0] != 0);
  const char *cards = " 0 [vc4hdmi        ]: vc4-hdmi\n 1 [es8389          ]: simple-card - es8389\n";
  CHECK(tone_pick_card(cards) == 1);
  CHECK(tone_pick_card(" 0 [Headphones     ]: bcm2835\n") == 0);
  CHECK(tone_pick_card("") == -1);
}

static bool only_tools(const std::vector<std::string> &argv) {
  if (argv.empty()) return false;
  if (argv[0] != "/usr/bin/nmcli" && argv[0] != "/usr/sbin/ip" && argv[0] != "/usr/sbin/iw") return false;
  for (const auto &a : argv)
    if (a.find("kill") != std::string::npos) return false;
  return true;
}

static void test_arm() {
  const uint8_t mac[6] = {0};
  (void)mac;
  cz::SavedLink s{"wlan1", "managed", true};
  const auto arm = cz::plan_arm(s);
  CHECK(arm.size() == 4);
  CHECK(arm[0].argv[0] == "/usr/bin/nmcli" && arm[0].argv[5] == "no");
  CHECK(arm[2].argv[0] == "/usr/sbin/iw" && arm[2].argv[5] == "monitor");
  const auto back = cz::plan_restore(s);
  CHECK(back.size() == 4);
  CHECK(back[1].argv[5] == "managed");
  CHECK(back[3].argv[0] == "/usr/bin/nmcli" && back[3].argv[5] == "yes");
  for (const auto &c : arm) CHECK(only_tools(c.argv));
  for (const auto &c : back) CHECK(only_tools(c.argv));

  fs::path sys = fs::temp_directory_path() / "cyd32-awus-sys";
  make_sys(sys);
  const auto d = cz::detect_ifaces(sys.string());
  Rec ok;
  cz::Session session(ok);
  std::string err;
  CHECK(session.arm(d, s, err));
  CHECK(session.armed());
  CHECK(ok.ran.size() == 4);
  CHECK(session.hop(2412, err));
  CHECK(ok.ran.back()[0] == "/usr/sbin/iw");
  CHECK(ok.ran.back()[5] == "2412");
  CHECK(session.restore(err));
  CHECK(!session.armed());

  Rec bad;
  bad.fail_at = 2;  // iw set type monitor fails
  cz::Session boom(bad);
  CHECK(!boom.arm(d, s, err));
  CHECK(!boom.armed());
  // arm commands 0,1 then the failed 2, then the full restore plan.
  CHECK(bad.ran.size() == 3 + 4);
  CHECK(bad.ran[2][5] == "monitor");
  CHECK(bad.ran[4][5] == "managed");  // restore sets the original type
  bool nm_yes = false;
  for (const auto &c : bad.ran)
    if (!c.empty() && c[0] == "/usr/bin/nmcli" && c.back() == "yes") nm_yes = true;
  CHECK(nm_yes);
}

static void test_frames() {
  const uint8_t addr[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
  const uint8_t flock[6] = {0xB4, 0x1E, 0x52, 0x00, 0x00, 0x10};
  std::vector<uint8_t> ies = {0, 4, 't', 'e', 's', 't'};
  auto rt = radiotap((1u << 3) | (1u << 5), 2412, (int8_t)-40, false);
  auto fr = beacon(addr, ies, 0x0001, false);
  rt.insert(rt.end(), fr.begin(), fr.end());
  cz::RxFrame rx;
  CHECK(cz::parse_monitor_frame(rt.data(), rt.size(), rx));
  CHECK(rx.accepted);
  CHECK(rx.kind == det::WIFI);
  CHECK(rx.rssi == -40);
  CHECK(rx.mhz == 2412);
  CHECK(rx.channel == 1);
  CHECK(rx.traits & det::traitBit(det::G24));
  CHECK(rx.traits & det::traitBit(det::AP));
  CHECK(rx.traits & det::traitBit(det::OPEN));
  CHECK(rx.badges & sig::RANDOM_ADDR);

  // Extended present word still yields the same RSSI and frequency.
  auto rt2 = radiotap((1u << 3) | (1u << 5), 2412, (int8_t)-40, true);
  rt2.insert(rt2.end(), fr.begin(), fr.end());
  cz::RxFrame rx2;
  CHECK(cz::parse_monitor_frame(rt2.data(), rt2.size(), rx2) && rx2.accepted && rx2.rssi == -40 && rx2.mhz == 2412);

  // Data frame is not accepted.
  auto data = rt;
  data[rt.size() - fr.size()] = 0x08;
  cz::RxFrame dropped;
  CHECK(cz::parse_monitor_frame(data.data(), data.size(), dropped));
  CHECK(!dropped.accepted);

  // Remote ID vendor IE -> drone. 6 GHz does not set the 2.4 trait.
  std::vector<uint8_t> rid = ies;
  const uint8_t vie[] = {221, 4, 0xFA, 0x0B, 0xBC, 0x0D};
  rid.insert(rid.end(), vie, vie + sizeof vie);
  auto rt6 = radiotap((1u << 3) | (1u << 5), 5955, (int8_t)-55, false);
  auto fr6 = beacon(flock, rid, 0x0011, true);
  // FCS flag in radiotap so the trailing 4 bytes are stripped.
  // Rebuild with FLAGS (bit 1) set and the FCS bit 0x10.
  std::vector<uint8_t> hdr;
  put(hdr, 0); put(hdr, 0); put16(hdr, 0);
  put32(hdr, (1u << 1) | (1u << 3) | (1u << 5));
  put(hdr, 0x10);  // FLAGS, FCS present
  put(hdr, 0);     // channel field is aligned to 2
  put16(hdr, 5955); put16(hdr, 0);
  put(hdr, (uint8_t)-55);
  hdr[2] = (uint8_t)hdr.size();
  hdr.insert(hdr.end(), fr6.begin(), fr6.end());
  cz::RxFrame drone;
  CHECK(cz::parse_monitor_frame(hdr.data(), hdr.size(), drone));
  CHECK(drone.accepted && drone.kind == det::DRONE);
  CHECK(drone.mhz == 5955);
  CHECK(!(drone.traits & det::traitBit(det::G24)));
  CHECK(drone.badges & sig::FLOCK);

  // Remote ID over Wi-Fi NAN: action frame (subtype 13) carrying a NAN SDF
  // with the OpenDroneID Service ID -> drone, transmitter = addr2.
  auto action = [&](const std::vector<uint8_t> &body) {
    std::vector<uint8_t> f;
    put(f, 0xD0); put(f, 0x00); put16(f, 0);
    for (int i = 0; i < 6; i++) put(f, 0xFF);          // addr1
    for (int i = 0; i < 6; i++) put(f, addr[i]);       // addr2
    for (int i = 0; i < 6; i++) put(f, 0x50);          // addr3
    put16(f, 0);
    f.insert(f.end(), body.begin(), body.end());
    auto out = radiotap((1u << 3) | (1u << 5), 2437, (int8_t)-48, false);
    out.insert(out.end(), f.begin(), f.end());
    return out;
  };
  const std::vector<uint8_t> nan_rid = {0x04, 0x09, 0x50, 0x6F, 0x9A, 0x13,
                                        0x00, 0x03, 0x00, 0x11, 0x22, 0x03,        // Master Indication
                                        0x03, 0x09, 0x00,                          // Service Descriptor
                                        0x88, 0x69, 0x19, 0x9D, 0x92, 0x09, 0x01, 0x00, 0x10};
  auto nan = action(nan_rid);
  cz::RxFrame nanrx;
  CHECK(cz::parse_monitor_frame(nan.data(), nan.size(), nanrx));
  CHECK(nanrx.accepted && nanrx.kind == det::DRONE);
  CHECK(memcmp(nanrx.mac, addr, 6) == 0);
  CHECK(nanrx.rssi == -48 && nanrx.channel == 6);
  CHECK(nanrx.traits == det::traitBit(det::G24));
  CHECK(nanrx.badges & sig::RANDOM_ADDR);

  // Same NAN SDF with another Service ID, and a truncated NAN frame: ignored.
  std::vector<uint8_t> nan_other = nan_rid;
  nan_other[15] ^= 0x01;
  auto other = action(nan_other);
  cz::RxFrame otherrx;
  CHECK(cz::parse_monitor_frame(other.data(), other.size(), otherrx));
  CHECK(!otherrx.accepted);
  std::vector<uint8_t> nan_short(nan_rid.begin(), nan_rid.end() - 6);
  auto shrt = action(nan_short);
  cz::RxFrame shrtrx;
  CHECK(cz::parse_monitor_frame(shrt.data(), shrt.size(), shrtrx));
  CHECK(!shrtrx.accepted);
  // Non-NAN action frame (plain public action) is ignored.
  auto plain = action({0x04, 0x09});
  cz::RxFrame plainrx;
  CHECK(cz::parse_monitor_frame(plain.data(), plain.size(), plainrx));
  CHECK(!plainrx.accepted);

  privacy::begin();
  det::begin();
  cz::ingest_frame(rx);
  const auto counts = det::counts();
  CHECK(counts.wifi >= 1);
  CHECK(cz::lookup_mhz(privacy::macId(addr)) == 2412);
  CHECK(std::string(cz::lookup_ssid(privacy::macId(addr))) == "test");
}

static void test_ble() {
  const auto p = cz::le_set_scan_params_passive();
  const uint8_t exp[] = {0x01, 0x0b, 0x20, 0x07, 0x00, 0x60, 0x00, 0x60, 0x00, 0x00, 0x00};
  CHECK(p.len == sizeof exp);
  CHECK(memcmp(p.bytes, exp, sizeof exp) == 0);
  const auto en = cz::le_set_scan_enable(true);
  CHECK(en.bytes[4] == 0x01);
  const auto rst = cz::hci_reset();
  CHECK(rst.len == 4);
  CHECK(rst.bytes[0] == 0x01 && rst.bytes[1] == 0x03 && rst.bytes[2] == 0x0c && rst.bytes[3] == 0x00);
  CHECK(std::string(cz::hci_arm_token(ENETDOWN, false)) == "down");
  CHECK(std::string(cz::hci_arm_token(EBUSY, false)) == "busy");
  CHECK(std::string(cz::hci_arm_token(EPERM, false)) == "perm");
  CHECK(std::string(cz::hci_arm_token(EIO, true)) == "failed");
  CHECK(std::string(cz::hci_arm_token(EIO, false)).find("write") == std::string::npos);
  // Already-up built-in hci0 is not owned, so close must not HCIDEVDOWN it.
  CHECK(cz::hci_down_owned(true, true, false));
  CHECK(!cz::hci_down_owned(false, true, false));
  CHECK(!cz::hci_down_owned(true, true, true));
  CHECK(!cz::hci_down_owned(true, false, false));
  CHECK(cz::hci_note_ok("hci2 down"));
  CHECK(!cz::hci_note_ok("hci write"));
  // Not a connection command (opcode 0x200D would be 0x0d 0x20).
  CHECK(!(p.bytes[1] == 0x0d && p.bytes[2] == 0x20));
  CHECK(!(en.bytes[1] == 0x0d && en.bytes[2] == 0x20));

  // Apple Find My manufacturer payload -> TRK. Address on air is little-endian.
  std::vector<uint8_t> evt = {0x04, 0x3E, 0, 0x02, 0x01, 0x00, 0x01};
  const uint8_t le[6] = {0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
  evt.insert(evt.end(), le, le + 6);
  const uint8_t ad[] = {0x02, 0x01, 0x06, 0x07, 0xFF, 0x4C, 0x00, 0x12, 0x02, 0x10, 0x05};
  evt.push_back(sizeof ad);
  evt.insert(evt.end(), ad, ad + sizeof ad);
  evt.push_back((uint8_t)-60);
  evt[2] = (uint8_t)(evt.size() - 3);
  std::vector<cz::AdvReport> adv;
  CHECK(cz::parse_le_adv_report(evt.data(), evt.size(), adv));
  CHECK(adv.size() == 1);
  CHECK(adv[0].mac[0] == 0x11 && adv[0].mac[5] == 0x66);
  CHECK(adv[0].rssi == -60);
  CHECK(adv[0].badges & sig::TRK);
  CHECK(adv[0].traits & det::traitBit(det::TRK));
  cz::ingest_adv(adv[0]);
  CHECK(det::counts().ble >= 1);

  // iPhone (status & 0x30 == 0x00) and AirPods (0x30) must NOT be TRK.
  // Separated frame (12 19) with type 0x00: ambiguous (Apple device or an
  // OpenHaystack-style clone) -> TRK | LOW_CONF.
  {
    std::vector<uint8_t> e3 = {0x04, 0x3E, 0, 0x02, 0x01, 0x00, 0x01, 0x66, 0x55, 0x44, 0x33, 0x22, 0x12};
    std::vector<uint8_t> ad3 = {0x1E, 0xFF, 0x4C, 0x00, 0x12, 0x19, 0x00};
    ad3.resize(2 + 29, 0x00);
    e3.push_back((uint8_t)ad3.size());
    e3.insert(e3.end(), ad3.begin(), ad3.end());
    e3.push_back((uint8_t)-62);
    e3[2] = (uint8_t)(e3.size() - 3);
    CHECK(cz::parse_le_adv_report(e3.data(), e3.size(), adv));
    CHECK(adv.size() == 1 && (adv[0].badges & ~sig::RANDOM_ADDR) == (sig::TRK | sig::LOW_CONF) && adv[0].trk_lv == 2);
  }
  // Short near-owner frames (12 02): iPhone (0x00) and AirPods (0x30) are not TRK.
  for (uint8_t st : {uint8_t(0x00), uint8_t(0x30)}) {
    std::vector<uint8_t> e2 = {0x04, 0x3E, 0, 0x02, 0x01, 0x00, 0x01, 0x66, 0x55, 0x44, 0x33, 0x22, 0x12};
    const uint8_t ad2[] = {0x07, 0xFF, 0x4C, 0x00, 0x12, 0x02, st, 0x01};
    e2.push_back(sizeof ad2);
    e2.insert(e2.end(), ad2, ad2 + sizeof ad2);
    e2.push_back((uint8_t)-62);
    e2[2] = (uint8_t)(e2.size() - 3);
    CHECK(cz::parse_le_adv_report(e2.data(), e2.size(), adv));
    CHECK(adv.size() == 1 && (adv[0].badges & sig::TRK) == 0 && adv[0].trk_lv == 0);
  }

  // Banner integration: 100x same device = 1 banner; low->high = 1 banner; PLAUD = 0; Teal != DRONE.
  det::begin();
  det::BannerEvt bev[det::kBannerRing];
  const uint8_t vMac[6] = {0xE0, 0xA7, 0x00, 1, 2, 3};
  for (int i = 0; i < 100; i++) det::report(det::WIFI, vMac, -55, 6, 0, sig::WATCH, sig::MAKER_VERKADA);
  CHECK(det::pollBanners(bev, det::kBannerRing) == 1 && bev[0].maker == sig::MAKER_VERKADA);
  // Low-conf first (logged, no banner), then upgraded to high-conf (1 banner).
  const uint8_t fMac[6] = {0xB4, 0x1E, 0x52, 9, 8, 7};
  det::report(det::WIFI, fMac, -60, 1, 0, sig::FLOCK | sig::LOW_CONF, sig::MAKER_FLOCK);
  CHECK(det::pollBanners(bev, det::kBannerRing) == 0);
  det::report(det::WIFI, fMac, -58, 1, 0, sig::FLOCK, sig::MAKER_FLOCK);
  CHECK(det::pollBanners(bev, det::kBannerRing) == 1 && (bev[0].badges & sig::LOW_CONF) == 0);
  det::report(det::WIFI, fMac, -57, 1, 0, sig::FLOCK, sig::MAKER_FLOCK);
  CHECK(det::pollBanners(bev, det::kBannerRing) == 0);
  // PLAUD never triggers a banner.
  const uint8_t pMac[6] = {0x9C, 0x06, 0xCF, 4, 5, 6};
  det::report(det::BLE, pMac, -50, 0, 0, sig::WATCH | sig::LOW_CONF, sig::MAKER_PLAUD);
  CHECK(det::pollBanners(bev, det::kBannerRing) == 0);
  // Teal OUI stays WIFI (never Remote ID / DRONE) and fires 1 banner.
  const uint8_t tMac[6] = {0xB0, 0x30, 0xC8, 7, 8, 9};
  det::report(det::WIFI, tMac, -52, 11, 0, sig::WATCH, sig::MAKER_TEAL);
  CHECK(det::counts().drone == 0);
  CHECK(det::pollBanners(bev, det::kBannerRing) == 1 && bev[0].maker == sig::MAKER_TEAL && bev[0].kind == det::WIFI);
}

static void test_ux() {
  CHECK(!cz::skim_name("HC-03"));
  CHECK(cz::skim_name("linvor"));
  CHECK(cz::skim_name("LINVOR"));
  CHECK(!cz::skim_name("AXON"));
  CHECK(!cz::skim_name("RN420"));
  CHECK(!cz::skim_name("BT04-E01"));
  CHECK(cz::skim_name("HC-05"));
  CHECK(!cz::skim_name("hc-06"));
  CHECK(cz::skim_name("BT04-A"));
  CHECK(cz::skim_name("RN42"));
  CHECK(cz::skim_name("RN42-1a2b"));
  CHECK(cz::skim_uuid16(0x1101));
  CHECK(!cz::skim_uuid16(0xFEAA));
  CHECK(strcmp(cz::skim_caveat(), "worth a look, not proof") == 0);

  cz::observe_reset();
  char label[64];
  cz::format_radio(label, sizeof label, true, false);
  CHECK(strcmp(label, "dongle absent") == 0);
  cz::note_band(1, 2412);
  cz::note_band(2, 5180);
  cz::note_band(1, 2437);
  cz::note_band(3, 5955);
  cz::format_radio(label, sizeof label, false, false);
  CHECK(strcmp(label, "2.4 1  5 1  6 1") == 0);
  cz::format_radio(label, sizeof label, false, true);
  CHECK(strcmp(label, "2.4 1  5 1  6 no") == 0);

  cz::FilterGesture g;
  cz::filter_press(g, 1, 1000);
  CHECK(g.ext == 0 && g.mode == det::CAT_WIFI);
  cz::filter_press(g, 1, 1200);
  CHECK(g.ext == 1 && g.mode == det::CAT_TRK);
  cz::filter_press(g, 1, 1400);
  CHECK(g.ext == 2 && g.mode == det::CAT_META);
  cz::filter_press(g, 1, 1600);
  CHECK(g.ext == 3 && g.mode == det::CAT_META);
  cz::filter_press(g, 1, 4000);
  CHECK(g.ext == 0 && g.mode == det::CAT_ALL);

  char line[64];
  CHECK(!cz::attention_line(line, sizeof line, nullptr, 0));
  CHECK(strcmp(line, "nothing notable") == 0);
  det::Entry rid{};
  rid.kind = det::DRONE;
  rid.rssiQ4 = (int16_t)(-60 * 16);
  CHECK(cz::attention_line(line, sizeof line, &rid, 1));
  CHECK(strcmp(line, "RID  RID frame") == 0);

  cz::observe_reset();
  det::begin();
  const uint8_t p1[6] = {0x02, 0x10, 0x20, 0x30, 0x40, 0x01};
  const uint8_t p2[6] = {0x02, 0x10, 0x20, 0x30, 0x40, 0x02};
  const uint8_t glob[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
  const uint8_t apm[6] = {0x02, 0xAA, 0x00, 0x00, 0x00, 0x10};
  auto ingest_probe = [](const uint8_t mac[6]) {
    auto rt = radiotap((1u << 3) | (1u << 5), 2412, (int8_t)-50, false);
    auto fr = probe_req(mac);
    rt.insert(rt.end(), fr.begin(), fr.end());
    cz::RxFrame rx;
    CHECK(cz::parse_monitor_frame(rt.data(), rt.size(), rx));
    CHECK(rx.accepted && rx.kind == det::WIFI);
    CHECK(!(rx.traits & det::traitBit(det::AP)));
    cz::ingest_frame(rx);
  };
  ingest_probe(p1);
  ingest_probe(p2);
  ingest_probe(glob);
  std::vector<uint8_t> ies = {0, 4, 's', 'h', 'o', 'p'};
  auto rt = radiotap((1u << 3) | (1u << 5), 2412, (int8_t)-40, false);
  auto fr = beacon(apm, ies, 0x0011, false);
  rt.insert(rt.end(), fr.begin(), fr.end());
  cz::RxFrame ap;
  CHECK(cz::parse_monitor_frame(rt.data(), rt.size(), ap) && ap.accepted);
  CHECK(ap.traits & det::traitBit(det::AP));
  cz::ingest_frame(ap);

  const uint32_t id1 = privacy::macId(p1);
  const uint32_t idg = privacy::macId(glob);
  const uint32_t ida = privacy::macId(apm);
  CHECK(cz::is_probe(id1));
  CHECK(cz::is_probe(idg));
  CHECK(!cz::is_probe(ida));
  CHECK(id1 != idg);
  // Shared detection table, not the canon-MAC id. p1 and p2 are locally
  // administered, so they are one client slot: the id and the angle come
  // from that slot, not from either MAC. The globally unique probe stays
  // its own device. WIFI lists the access point only; both probes stay in ALL.
  const uint8_t rnd = sig::RANDOM_ADDR;
  const uint32_t grp = det::rotatingGroupId(det::WIFI, false, rnd);
  const uint16_t gbr = det::rotatingGroupBearing(det::WIFI, false, rnd);
  const uint32_t apg = det::rotatingGroupId(det::WIFI, true, rnd);
  CHECK(grp != apg);
  CHECK(gbr != bearing::fromMac(p1));
  CHECK(gbr != bearing::fromMac(p2));

  det::Entry all[8];
  const int nAll = det::snapshot(all, 8, det::CAT_ALL);
  int probes = 0, aps = 0;
  bool sawGrp = false, sawGlob = false;
  uint16_t brg = 999;
  for (int i = 0; i < nAll; i++) {
    if (all[i].kind != det::WIFI) continue;
    if (det::isAccessPoint(all[i])) aps++;
    else probes++;
    if (all[i].id == grp) { sawGrp = true; brg = all[i].bearing; }
    if (all[i].id == idg) sawGlob = true;
    CHECK(all[i].id != id1);
  }
  CHECK(nAll == 3);
  CHECK(probes == 2);
  CHECK(aps == 1);
  CHECK(sawGrp && sawGlob);
  CHECK(brg == gbr);
  CHECK(det::recentCount() == 3);

  det::Entry wifi[4];
  const int nWifi = det::snapshot(wifi, 4, det::CAT_WIFI);
  CHECK(nWifi == 1 && det::isAccessPoint(wifi[0]) && wifi[0].id == apg);

  auto adv_named = [](const uint8_t mac[6], const uint8_t *ad, size_t adn) {
    std::vector<uint8_t> evt = {0x04, 0x3E, 0, 0x02, 0x01, 0x00, 0x00};
    for (int i = 5; i >= 0; i--) evt.push_back(mac[i]);
    evt.push_back((uint8_t)adn);
    evt.insert(evt.end(), ad, ad + adn);
    evt.push_back((uint8_t)-55);
    evt[2] = (uint8_t)(evt.size() - 3);
    std::vector<cz::AdvReport> out;
    CHECK(cz::parse_le_adv_report(evt.data(), evt.size(), out) && out.size() == 1);
    cz::ingest_adv(out[0]);
    return out[0];
  };
  const uint8_t bm[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
  const uint8_t name[] = {0x06, 0x09, 'H', 'C', '-', '0', '5'};
  adv_named(bm, name, sizeof name);
  cz::SkimRow rows[4];
  CHECK(cz::skim_snapshot(rows, 4) == 1);
  CHECK(cz::is_skim(privacy::macId(bm)));
  const uint8_t nope[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x61};
  const uint8_t hc03[] = {0x06, 0x09, 'H', 'C', '-', '0', '3'};
  adv_named(nope, hc03, sizeof hc03);
  CHECK(cz::skim_snapshot(rows, 4) == 1);

  const uint8_t sm[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x62};
  const uint8_t spp[] = {0x03, 0x03, 0x01, 0x11};
  adv_named(sm, spp, sizeof spp);
  CHECK(cz::is_skim(privacy::macId(sm)));

  const uint8_t lowm[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x70};
  const uint8_t fdae[] = {0x03, 0x03, 0xAE, 0xFD};
  adv_named(lowm, fdae, sizeof fdae);
  const uint32_t low_id = privacy::macId(lowm);
  CHECK(cz::trk_level(low_id) == 2);
  CHECK(cz::low_conf(low_id, sig::TRK));
  const uint8_t highm[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x71};
  const uint8_t fd5a[] = {0x03, 0x03, 0x5A, 0xFD};
  adv_named(highm, fd5a, sizeof fd5a);
  const uint32_t high_id = privacy::macId(highm);
  CHECK(cz::trk_level(high_id) == 1);
  CHECK(!cz::low_conf(high_id, sig::TRK));
  CHECK(strcmp(cz::conf_word(high_id, sig::TRK), "high") == 0);
  CHECK(strcmp(cz::conf_word(low_id, sig::TRK), "low") == 0);
}

static void test_hops() {
  bool a = false, b = false, c = false;
  for (const auto &ch : cz::hop_table()) {
    if (ch.mhz == 2412 && ch.band == 24) a = true;
    if (ch.mhz == 5180 && ch.band == 50) b = true;
    if (ch.mhz == 5955 && ch.band == 60) c = true;
  }
  CHECK(a && b && c);
  CHECK(cz::C5Backend::present() == false);
  CHECK(cz::C5Backend::name() != nullptr);
}

static int spawn(const std::string &bin, const std::vector<std::string> &args, std::string &out) {
  int p[2];
  if (pipe(p) != 0) return 127;
  const pid_t pid = fork();
  if (pid == 0) {
    dup2(p[1], 1);
    dup2(p[1], 2);
    close(p[0]); close(p[1]);
    std::vector<char *> av;
    av.push_back(const_cast<char *>(bin.c_str()));
    for (const auto &s : args) av.push_back(const_cast<char *>(s.c_str()));
    av.push_back(nullptr);
    execv(bin.c_str(), av.data());
    _exit(127);
  }
  close(p[1]);
  char buf[256];
  out.clear();
  while (true) {
    const ssize_t n = read(p[0], buf, sizeof buf);
    if (n <= 0) break;
    out.append(buf, buf + n);
  }
  close(p[0]);
  int st = 0;
  waitpid(pid, &st, 0);
  return WIFEXITED(st) ? WEXITSTATUS(st) : 127;
}

static void test_helper(const std::string &bin) {
  std::string out;
  CHECK(spawn(bin, {"dry-arm", "--if", "wlan1", "--type", "managed", "--nm", "yes"}, out) == 0);
  CHECK(out.find("/usr/bin/nmcli dev set wlan1 managed no") != std::string::npos);
  CHECK(out.find("/usr/sbin/iw dev wlan1 set type monitor") != std::string::npos);
  CHECK(out.find("/usr/sbin/iw dev wlan1 set type managed") != std::string::npos);
  CHECK(out.find("/usr/bin/nmcli dev set wlan1 managed yes") != std::string::npos);
  CHECK(out.find("kill") == std::string::npos);
}

static void test_sys_refused(const std::string &bin) {
  const fs::path fake = fs::temp_directory_path() / "cyd32-sys-must-not-be-read";
  make_sys(fake);
  const std::string path = fake.string();
  std::string out;
  const char *cmds[][2] = {
      {"detect", nullptr},
      {"arm", "wlan1"},
      {"restore", "wlan1"},
      {"hop", "wlan1"},
      {"serve", nullptr},
  };
  for (const auto &c : cmds) {
    std::vector<std::string> args = {c[0], "--sys", path};
    if (c[1]) {
      args = {c[0], "--if", c[1], "--sys", path};
      if (std::string(c[0]) == "hop") {
        args = {c[0], "--if", c[1], "--mhz", "2412", "--sys", path};
      }
    }
    const int rc = spawn(bin, args, out);
    CHECK(rc != 0);
    CHECK(out.find("--sys is not accepted in privileged mode") != std::string::npos);
    CHECK(out.find("chosen wlan1") == std::string::npos);
  }
}

static int spawn_serve(const std::string &bin, const std::string &input, std::string &out) {
  int in[2], outp[2];
  if (pipe(in) != 0 || pipe(outp) != 0) return 127;
  const pid_t pid = fork();
  if (pid == 0) {
    dup2(in[0], 0);
    dup2(outp[1], 1);
    dup2(outp[1], 2);
    close(in[0]); close(in[1]); close(outp[0]); close(outp[1]);
    execl(bin.c_str(), bin.c_str(), "serve", (char *)nullptr);
    _exit(127);
  }
  close(in[0]);
  close(outp[1]);
  if (!input.empty()) (void)write(in[1], input.data(), input.size());
  close(in[1]);
  char buf[256];
  out.clear();
  while (true) {
    const ssize_t n = read(outp[0], buf, sizeof buf);
    if (n <= 0) break;
    out.append(buf, buf + n);
  }
  close(outp[0]);
  int st = 0;
  waitpid(pid, &st, 0);
  return WIFEXITED(st) ? WEXITSTATUS(st) : 127;
}

// N1: privileged restore --type accepts only "managed", before any exec.
static void test_restore_type(const std::string &bin) {
  std::string out;
  CHECK(spawn(bin, {"restore", "--if", "wlan1", "--type", "monitor"}, out) == 2);
  CHECK(out.find("--type accepts only managed") != std::string::npos);
  CHECK(spawn(bin, {"restore", "--if", "wlan1", "--type", "ap"}, out) == 2);
  CHECK(out.find("--type accepts only managed") != std::string::npos);
  // "managed" is accepted; without a dongle, allow_iface fails after the check (not exit 2).
  const int rc = spawn(bin, {"restore", "--if", "wlan1", "--type", "managed"}, out);
  CHECK(rc != 2);
  CHECK(out.find("--type accepts only managed") == std::string::npos);
}

// N2: hop --mhz and serve HOP refuse frequencies outside the three bands.
static void test_hop_freq(const std::string &bin) {
  std::string out;
  const int bad[] = {0, 2411, 2485, 4999, 5925, 5954, 7116, 10000};
  for (int mhz : bad) {
    CHECK(spawn(bin, {"hop", "--if", "wlan1", "--mhz", std::to_string(mhz)}, out) == 2);
    CHECK(out.find("--mhz is not an allowed frequency") != std::string::npos);
  }
  const int ok[] = {2412, 2484, 5000, 5924, 5955, 7115};
  for (int mhz : ok) {
    const int rc = spawn(bin, {"hop", "--if", "wlan1", "--mhz", std::to_string(mhz)}, out);
    CHECK(rc != 2);
    CHECK(out.find("--mhz is not an allowed frequency") == std::string::npos);
  }
  CHECK(spawn_serve(bin, "HOP 2411\nHOP 5925\nHOP 7116\nHOP 2412\nQUIT\n", out) == 0);
  CHECK(out.find("ERR bad freq") != std::string::npos);
  // 2412 is in-band; without ARM, serve must not call it a bad frequency.
  CHECK(out.find("ERR not armed") != std::string::npos);
}

static void test_nodes() {
  cz::NodeList l;
  CHECK(cz::parse_node_list("# my nodes\nde:ad:be:ef:00:01\nDE:AD:BE:EF:00:02, ", l) && l.n == 2);
  CHECK(cz::node_list_cmd(l) == "NODES de:ad:be:ef:00:01,de:ad:be:ef:00:02");
  cz::NodeList bad;
  CHECK(!cz::parse_node_list("de:ad:be:ef:00", bad));
  CHECK(!cz::parse_node_list("a:b:c:d:e:f:0", bad));
  CHECK(!cz::parse_node_list("02:00:00:00:00:01 02:00:00:00:00:02 02:00:00:00:00:03 02:00:00:00:00:04 02:00:00:00:00:05", bad));
  auto action = [](const uint8_t src[6]) {
    std::vector<uint8_t> f(24, 0);
    f[0] = 0xD0;  // management, action
    f[1] = 0x40;  // protected (ESP-NOW CCMP)
    for (int i = 0; i < 6; i++) { f[4 + i] = 0x11; f[10 + i] = src[i]; f[16 + i] = 0xFF; }
    for (int i = 0; i < 24; i++) f.push_back((uint8_t)i);
    return f;
  };
  const uint8_t ours[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x02};
  const uint8_t other[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x09};
  auto rt = radiotap((1u << 3) | (1u << 5), 2437, (int8_t)-52, false);
  auto fr = action(ours);
  rt.insert(rt.end(), fr.begin(), fr.end());
  int8_t r = 0;
  uint16_t mhz = 0;
  CHECK(cz::match_node_frame(rt.data(), rt.size(), l, r, mhz) == 1 && r == -52 && mhz == 2437);
  auto rt2 = radiotap((1u << 3) | (1u << 5), 2437, (int8_t)-40, false);
  auto fr2 = action(other);
  rt2.insert(rt2.end(), fr2.begin(), fr2.end());
  r = 0;
  CHECK(cz::match_node_frame(rt2.data(), rt2.size(), l, r, mhz) == -1 && r == 0);  // not ours: dropped, nothing read
  auto rt3 = radiotap((1u << 3) | (1u << 5), 2437, (int8_t)-40, false);
  std::vector<uint8_t> ies = {0, 0};
  auto b = beacon(ours, ies, 0x0001, false);
  rt3.insert(rt3.end(), b.begin(), b.end());
  CHECK(cz::match_node_frame(rt3.data(), rt3.size(), l, r, mhz) == -1);  // only action frames
  cz::NodeList empty;
  CHECK(cz::match_node_frame(rt.data(), rt.size(), empty, r, mhz) == -1);
  cz::node_rssi_reset();
  char line[64];
  CHECK(!cz::node_rssi_line(line, sizeof line, 1000));
  cz::node_rssi_note(1, -52, 1000);
  CHECK(cz::node_rssi_line(line, sizeof line, 1500) && std::string(line) == "N1 -- N2 -52");
  CHECK(cz::node_rssi_line(line, sizeof line, 9000) && std::string(line) == "N1 -- N2 --");
  cz::node_rssi_reset();
}

int main(int argc, char **argv) {
  const fs::path sys = fs::temp_directory_path() / "cyd32-awus-sys";
  make_sys(sys);
  test_sha();
  test_detect(sys);
  test_arm();
  test_frames();
  test_ble();
  test_ux();
  test_hops();
  test_nodes();
  std::string helper, sys_refused, restore_type, hop_freq;
  for (int i = 1; i + 1 < argc; i++) {
    if (std::string(argv[i]) == "--helper") helper = argv[i + 1];
    if (std::string(argv[i]) == "--sys-refused") sys_refused = argv[i + 1];
    if (std::string(argv[i]) == "--restore-type") restore_type = argv[i + 1];
    if (std::string(argv[i]) == "--hop-freq") hop_freq = argv[i + 1];
  }
  if (!helper.empty()) test_helper(helper);
  if (!sys_refused.empty()) test_sys_refused(sys_refused);
  if (!restore_type.empty()) test_restore_type(restore_type);
  if (!hop_freq.empty()) test_hop_freq(hop_freq);
  std::cout << (fails ? "FAIL" : "OK") << " " << checks << " checks, " << fails << " failed\n";
  return fails ? 1 : 0;
}
