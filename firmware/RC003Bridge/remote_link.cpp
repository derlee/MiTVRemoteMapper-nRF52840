// remote_link.cpp -- see remote_link.h
//
// Threading: Bluefruit invokes the scan / connect / secured / pairing callbacks on its
// "callback" task and the HID notify callback directly on the SoftDevice event task. None
// of them print or touch USB; they only update state and push Events to a queue that the
// Arduino loop() drains.
#include "remote_link.h"

#include <Adafruit_LittleFS.h>
#include <InternalFileSystem.h>
#include <bluefruit.h>
#include <string.h>

#include "config.h"
#include "utility/bonding.h"  // bond_clear_cntr()

using namespace Adafruit_LittleFS_Namespace;

namespace remote {

// ---------------------------------------------------------------------------------------
// Persistent record of the one remote we are bonded with
// ---------------------------------------------------------------------------------------
static const char* const kBoundDir = "/rc003";
static const char* const kBoundFile = "/rc003/bound.bin";
static const uint32_t kBoundMagic = 0x33304352;  // "RC03"

struct BoundRecord {
  uint32_t magic;
  ble_gap_addr_t id_addr;  // identity address (public / static random)
  uint8_t has_irk;         // remote uses resolvable private addresses
  ble_gap_irk_t irk;
  char name[32];
};

static BoundRecord g_bound;
static volatile bool g_bound_valid = false;

// ---------------------------------------------------------------------------------------
// Runtime state
// ---------------------------------------------------------------------------------------
static QueueHandle_t g_queue = nullptr;
static volatile State g_state = ST_OFF;
static volatile uint32_t g_state_ms = 0;
static volatile uint16_t g_conn = BLE_CONN_HANDLE_INVALID;
static volatile uint32_t g_pair_until = 0;  // millis() deadline, 0 = closed
static volatile bool g_bond_lost = false;
static volatile bool g_candidate = false;   // current link is a not-yet-bonded remote
static volatile bool g_raw = false;
static volatile int g_battery = -1;
static volatile uint32_t g_last_report_ms = 0;
static char g_cand_name[32];

static ble_gap_addr_t g_reject_addr;        // a remote that just failed to pair
static volatile uint32_t g_reject_until = 0;

static const uint32_t kConnectTimeoutMs = 6000;
static const uint32_t kSecureTimeoutMs = 20000;
static const uint32_t kScanStallMs = 8000;

// ---------------------------------------------------------------------------------------
// GATT client objects (HID over GATT + Battery)
// ---------------------------------------------------------------------------------------
static BLEClientService hid_svc(UUID16_SVC_HUMAN_INTERFACE_DEVICE);
static BLEClientCharacteristic hid_proto(UUID16_CHR_PROTOCOL_MODE);
static BLEClientCharacteristic hid_ctrl(UUID16_CHR_HID_CONTROL_POINT);
static BLEClientCharacteristic hid_r0(UUID16_CHR_REPORT);
static BLEClientCharacteristic hid_r1(UUID16_CHR_REPORT);
static BLEClientCharacteristic hid_r2(UUID16_CHR_REPORT);
static BLEClientCharacteristic hid_r3(UUID16_CHR_REPORT);
static BLEClientCharacteristic hid_r4(UUID16_CHR_REPORT);
static BLEClientCharacteristic hid_r5(UUID16_CHR_REPORT);
static BLEClientCharacteristic hid_boot_kbd(UUID16_CHR_BOOT_KEYBOARD_INPUT_REPORT);
static BLEClientBas bas;

// Index in this array = decoder slot.
static BLEClientCharacteristic* const kInputChars[] = {&hid_r0, &hid_r1, &hid_r2, &hid_r3,
                                                       &hid_r4, &hid_r5, &hid_boot_kbd};
static const uint8_t kNumInputChars = sizeof(kInputChars) / sizeof(kInputChars[0]);

static rc::ReportDecoder g_decoder;

// ---------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------
static void set_state(State s) {
  g_state = s;
  g_state_ms = millis();
}

static void push(const Event& e) {
  if (g_queue) xQueueSend(g_queue, &e, 0);
}

static void push_simple(uint8_t type, uint8_t value) {
  Event e;
  memset(&e, 0, sizeof(e));
  e.type = type;
  e.value = value;
  push(e);
}

static void log_event(LogCode code) { push_simple(EV_LOG, (uint8_t)code); }

static bool same_addr(const ble_gap_addr_t& a, const ble_gap_addr_t& b) {
  return a.addr_type == b.addr_type && memcmp(a.addr, b.addr, BLE_GAP_ADDR_LEN) == 0;
}

static bool is_bound_addr(const ble_gap_addr_t& a) {
  if (!g_bound_valid) return false;
  if (same_addr(a, g_bound.id_addr)) return true;
  if (g_bound.has_irk && a.addr_type == BLE_GAP_ADDR_TYPE_RANDOM_PRIVATE_RESOLVABLE) {
    return Bluefruit.Security.resolveAddress(&a, &g_bound.irk);
  }
  return false;
}

static bool is_rejected(const ble_gap_addr_t& a) {
  return g_reject_until && (int32_t)(g_reject_until - millis()) > 0 && same_addr(a, g_reject_addr);
}

static void reject_for(const ble_gap_addr_t& a, uint32_t ms) {
  g_reject_addr = a;
  g_reject_until = millis() + ms;
  if (g_reject_until == 0) g_reject_until = 1;
}

static void copy_str(char* dst, size_t cap, const char* src) {
  size_t n = strlen(src);
  if (n > cap - 1) n = cap - 1;
  memcpy(dst, src, n);
  dst[n] = 0;
}

static bool starts_with_nocase(const char* s, const char* prefix) {
  for (; *prefix; s++, prefix++) {
    char a = *s, b = *prefix;
    if (a >= 'a' && a <= 'z') a = (char)(a - 32);
    if (b >= 'a' && b <= 'z') b = (char)(b - 32);
    if (a != b) return false;
  }
  return true;
}

static bool name_matches(ble_gap_evt_adv_report_t* r, char* name_out, size_t name_cap) {
  char name[32];
  memset(name, 0, sizeof(name));
  uint8_t n = Bluefruit.Scanner.parseReportByType(r, BLE_GAP_AD_TYPE_COMPLETE_LOCAL_NAME,
                                                  (uint8_t*)name, sizeof(name) - 1);
  if (n == 0) {
    n = Bluefruit.Scanner.parseReportByType(r, BLE_GAP_AD_TYPE_SHORT_LOCAL_NAME, (uint8_t*)name,
                                            sizeof(name) - 1);
  }
  if (n == 0) return false;
  name[n] = 0;

  static const char* const kPrefixes[] = RC_PAIR_NAME_PREFIXES;
  for (size_t i = 0; i < sizeof(kPrefixes) / sizeof(kPrefixes[0]); i++) {
    if (starts_with_nocase(name, kPrefixes[i])) {
      copy_str(name_out, name_cap, name);
      return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------------------------------
// Bound-record storage (InternalFS / LittleFS)
// ---------------------------------------------------------------------------------------
static void load_bound() {
  g_bound_valid = false;
  File f(InternalFS);
  if (!f.open(kBoundFile, FILE_O_READ)) return;
  BoundRecord r;
  if (f.read(&r, sizeof(r)) == (int)sizeof(r) && r.magic == kBoundMagic) {
    r.name[sizeof(r.name) - 1] = 0;
    g_bound = r;
    g_bound_valid = true;
  }
  f.close();
}

static void save_bound(const bond_keys_t& keys, const char* name) {
  BoundRecord r;
  memset(&r, 0, sizeof(r));
  r.magic = kBoundMagic;
  r.id_addr = keys.peer_id.id_addr_info;
  static const ble_gap_irk_t kZeroIrk = {{0}};
  r.has_irk = memcmp(&keys.peer_id.id_info, &kZeroIrk, sizeof(kZeroIrk)) != 0;
  r.irk = keys.peer_id.id_info;
  copy_str(r.name, sizeof(r.name), name);

  InternalFS.mkdir(kBoundDir);
  InternalFS.remove(kBoundFile);
  File f(InternalFS);
  if (f.open(kBoundFile, FILE_O_WRITE)) {
    f.write((const uint8_t*)&r, sizeof(r));
    f.close();
  }
  g_bound = r;
  g_bound_valid = true;
}

// ---------------------------------------------------------------------------------------
// GATT setup after the link is encrypted
// ---------------------------------------------------------------------------------------
static void report_notify_cb(BLEClientCharacteristic* chr, uint8_t* data, uint16_t len);
static void battery_notify_cb(BLEClientCharacteristic* chr, uint8_t* data, uint16_t len);

static bool setup_gatt(uint16_t conn_hdl) {
  if (!hid_svc.discover(conn_hdl)) {
    log_event(LOG_NO_HID);
    return false;
  }

  BLEClientCharacteristic* chars[] = {&hid_proto, &hid_ctrl, &hid_r0, &hid_r1,      &hid_r2,
                                      &hid_r3,    &hid_r4,   &hid_r5, &hid_boot_kbd};
  Bluefruit.Discovery.discoverCharacteristic(conn_hdl, chars, sizeof(chars) / sizeof(chars[0]));

  // Report protocol (not boot protocol) so every button arrives, then leave suspend.
  if (hid_proto.discovered()) hid_proto.write8(0x01);
  if (hid_ctrl.discovered()) hid_ctrl.write8(0x00);

  uint8_t subscribed = 0;
  for (uint8_t i = 0; i < 6; i++) {
    // Output / feature reports have no CCCD, so enableNotify() simply fails for them.
    if (kInputChars[i]->discovered() && kInputChars[i]->enableNotify()) subscribed++;
  }
  // Fall back to the boot keyboard report only if no report characteristic notifies,
  // otherwise every key would be counted twice.
  if (subscribed == 0 && hid_boot_kbd.discovered() && hid_boot_kbd.enableNotify()) subscribed++;
  if (subscribed == 0) {
    log_event(LOG_NO_HID);
    return false;
  }

  if (bas.discover(conn_hdl)) {
    g_battery = bas.read();
    bas.enableNotify();
    push_simple(EV_BATTERY, (uint8_t)g_battery);
  }
  return true;
}

// ---------------------------------------------------------------------------------------
// Bluefruit callbacks
// ---------------------------------------------------------------------------------------
static void scan_cb(ble_gap_evt_adv_report_t* r) {
  g_last_report_ms = millis();
  bool go = false;

  if (g_conn == BLE_CONN_HANDLE_INVALID && g_state == ST_SCANNING) {
    if (is_bound_addr(r->peer_addr)) {
      go = true;
      copy_str(g_cand_name, sizeof(g_cand_name), g_bound.name);
    } else if (pairing_open() && r->rssi >= RC_PAIR_MIN_RSSI && !is_rejected(r->peer_addr) &&
               name_matches(r, g_cand_name, sizeof(g_cand_name))) {
      go = true;
    }
  }

  if (go) {
    set_state(ST_CONNECTING);
    if (Bluefruit.Central.connect(r)) return;  // scanning stays paused while connecting
    set_state(ST_SCANNING);
  }
  Bluefruit.Scanner.resume();
}

static void connect_cb(uint16_t conn_hdl) {
  BLEConnection* conn = Bluefruit.Connection(conn_hdl);
  if (conn == nullptr) return;
  g_conn = conn_hdl;
  g_decoder.reset();

  if (conn->bonded()) {
    // Bluefruit has already started encryption with the stored key.
    g_candidate = false;
    set_state(ST_SECURING);
    log_event(LOG_SECURING);
    return;
  }

  const ble_gap_addr_t peer = conn->getPeerAddr();
  if (pairing_open()) {
    g_candidate = true;
    set_state(ST_PAIRING);
    log_event(LOG_PAIRING_START);
    conn->requestPairing();  // Just Works, bonding, LE Secure Connections
    return;
  }

  // Pairing is closed: only the bonded remote may talk to us.
  if (is_bound_addr(peer)) {
    g_bond_lost = true;  // it is our remote, but we no longer hold its key
    log_event(LOG_BOND_LOST);
  } else {
    log_event(LOG_REJECTED_UNKNOWN);
  }
  conn->disconnect();
}

static void secured_cb(uint16_t conn_hdl) {
  BLEConnection* conn = Bluefruit.Connection(conn_hdl);
  if (conn == nullptr || !conn->connected() || conn_hdl != g_conn) return;

  if (!conn->secured()) {
    log_event(LOG_ENCRYPT_FAILED);
    if (!g_candidate) g_bond_lost = true;  // the remote has forgotten us (e.g. re-paired to a TV)
    conn->disconnect();
    return;
  }

  set_state(ST_DISCOVERING);
  if (!setup_gatt(conn_hdl)) {
    conn->disconnect();
    return;
  }
  g_bond_lost = false;
  set_state(ST_READY);
  push_simple(EV_CONNECTED, 0);
}

static void pair_complete_cb(uint16_t conn_hdl, uint8_t auth_status) {
  BLEConnection* conn = Bluefruit.Connection(conn_hdl);
  if (conn == nullptr) return;

  if (auth_status != BLE_GAP_SEC_STATUS_SUCCESS) {
    push_simple(EV_LOG, LOG_PAIR_FAILED);
    reject_for(conn->getPeerAddr(), 15000);
    conn->disconnect();
    return;
  }

  // Keep exactly one bonded remote: wipe the others, then store this one again.
  // saveBondKey() queues the file write on Bluefruit's callback task and keeps only a
  // pointer to the keys, so they must outlive this function -- hence `static`.
  static bond_keys_t s_keys;
  if (conn->loadBondKey(&s_keys)) {
    bond_clear_cntr();  // synchronous: removes the central bond directory
    conn->saveBondKey(&s_keys);
    save_bound(s_keys, g_cand_name[0] ? g_cand_name : "Xiaomi remote");
  }
  g_candidate = false;
  g_pair_until = 0;  // a remote is paired: close the window
  log_event(LOG_PAIRED);
}

static void disconnect_cb(uint16_t conn_hdl, uint8_t reason) {
  if (conn_hdl != g_conn) return;
  const State was = g_state;
  g_conn = BLE_CONN_HANDLE_INVALID;
  g_candidate = false;
  g_battery = -1;
  set_state(ST_SCANNING);  // Bluefruit restarts the scanner (restartOnDisconnect)

  if (was == ST_SECURING && (reason == BLE_HCI_STATUS_CODE_PIN_OR_KEY_MISSING ||
                             reason == BLE_HCI_CONN_TERMINATED_DUE_TO_MIC_FAILURE)) {
    g_bond_lost = true;
    log_event(LOG_BOND_LOST);
  }
  push_simple(EV_DISCONNECTED, reason);
}

static void report_notify_cb(BLEClientCharacteristic* chr, uint8_t* data, uint16_t len) {
  uint8_t slot = 0xFF;
  for (uint8_t i = 0; i < kNumInputChars; i++) {
    if (kInputChars[i] == chr) slot = i;
  }
  if (slot == 0xFF || g_state != ST_READY) return;

  if (g_raw) {
    Event e;
    memset(&e, 0, sizeof(e));
    e.type = EV_RAW;
    e.value = slot;
    e.len = (uint8_t)(len > sizeof(e.data) ? sizeof(e.data) : len);
    memcpy(e.data, data, e.len);
    push(e);
  }

  rc::KeyEvent evs[12];
  const size_t n = g_decoder.feed(slot, data, len, evs, sizeof(evs) / sizeof(evs[0]));
  for (size_t i = 0; i < n; i++) {
    Event e;
    memset(&e, 0, sizeof(e));
    e.type = EV_BUTTON;
    e.button = evs[i].button;
    e.down = evs[i].down ? 1 : 0;
    push(e);
  }
}

static void battery_notify_cb(BLEClientCharacteristic* chr, uint8_t* data, uint16_t len) {
  (void)chr;
  if (len < 1) return;
  g_battery = data[0];
  push_simple(EV_BATTERY, data[0]);
}

// ---------------------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------------------
void begin() {
  g_queue = xQueueCreate(48, sizeof(Event));

  InternalFS.begin();
  load_bound();

  Bluefruit.autoConnLed(false);  // the LED pins are ours (see status_led.cpp)
  Bluefruit.configCentralBandwidth(BANDWIDTH_MAX);
  Bluefruit.begin(0, 1);  // 0 peripheral links, 1 central link
  Bluefruit.setName("RC003 Bridge");
  Bluefruit.setTxPower(4);

  // No remote on record: drop any central bonds left by earlier firmware, so that only a
  // remote paired by this firmware can ever skip the pairing window.
  if (!g_bound_valid) bond_clear_cntr();

  // Just Works pairing with bonding (the remote has no display or keypad).
  Bluefruit.Security.setIOCaps(false, false, false);
  Bluefruit.Security.setMITM(false);
  Bluefruit.Security.setSecuredCallback(secured_cb);
  Bluefruit.Security.setPairCompleteCallback(pair_complete_cb);

  Bluefruit.Central.setConnectCallback(connect_cb);
  Bluefruit.Central.setDisconnectCallback(disconnect_cb);

  hid_svc.begin();
  hid_proto.begin(&hid_svc);
  hid_ctrl.begin(&hid_svc);
  for (uint8_t i = 0; i < kNumInputChars; i++) {
    kInputChars[i]->setNotifyCallback(report_notify_cb, false);  // straight from the BLE task
    kInputChars[i]->begin(&hid_svc);
  }
  bas.begin();
  bas.setNotifyCallback(battery_notify_cb);

  open_pairing_window(RC_PAIR_WINDOW_MS);

  Bluefruit.Scanner.setRxCallback(scan_cb);
  Bluefruit.Scanner.restartOnDisconnect(true);
  Bluefruit.Scanner.setInterval(160, 80);  // 100 ms interval, 50 ms window (0.625 ms units)
  Bluefruit.Scanner.useActiveScan(true);   // names often sit in the scan response
  set_state(ST_SCANNING);
  g_last_report_ms = millis();
  Bluefruit.Scanner.start(0);
}

void task() {
  const uint32_t now = millis();
  const uint32_t in_state = now - g_state_ms;

  switch (g_state) {
    case ST_CONNECTING:
      // The initiator has no timeout of its own; give up and go back to scanning.
      if (in_state > kConnectTimeoutMs && g_conn == BLE_CONN_HANDLE_INVALID) {
        sd_ble_gap_connect_cancel();
        set_state(ST_SCANNING);
        g_last_report_ms = now;
        Bluefruit.Scanner.start(0);
      }
      break;

    case ST_SECURING:
    case ST_PAIRING:
    case ST_DISCOVERING:
      if (in_state > kSecureTimeoutMs && g_conn != BLE_CONN_HANDLE_INVALID) {
        BLEConnection* conn = Bluefruit.Connection(g_conn);
        if (conn) conn->disconnect();
        set_state(ST_SCANNING);  // disconnect_cb will follow
      }
      break;

    case ST_SCANNING:
      // Supervision: if no advertising report arrived for a while, the scanner may have
      // been left paused (for example after a failed resume) -- restart it.
      if (g_conn == BLE_CONN_HANDLE_INVALID && (uint32_t)(now - g_last_report_ms) > kScanStallMs) {
        g_last_report_ms = now;
        Bluefruit.Scanner.stop();
        Bluefruit.Scanner.start(0);
      }
      break;

    default:
      break;
  }

  if (g_pair_until && (int32_t)(g_pair_until - now) <= 0) g_pair_until = 0;
}

bool poll(Event* ev) { return g_queue && xQueueReceive(g_queue, ev, 0) == pdTRUE; }

void open_pairing_window(uint32_t ms) {
  uint32_t until = millis() + ms;
  if (until == 0) until = 1;
  g_pair_until = until;
}

bool pairing_open() {
  if (!g_bound_valid) return true;
  return g_pair_until && (int32_t)(g_pair_until - millis()) > 0;
}

uint32_t pairing_ms_left() {
  if (!g_bound_valid) return 0xFFFFFFFFu;
  if (!pairing_open()) return 0;
  return g_pair_until - millis();
}

bool has_bound_remote() { return g_bound_valid; }
bool bond_lost() { return g_bond_lost; }

void forget() {
  if (g_conn != BLE_CONN_HANDLE_INVALID) {
    BLEConnection* conn = Bluefruit.Connection(g_conn);
    if (conn) conn->disconnect();
  }
  bond_clear_cntr();
  InternalFS.remove(kBoundFile);
  g_bound_valid = false;
  g_bond_lost = false;
  memset(&g_bound, 0, sizeof(g_bound));
}

State state() { return g_state; }

const char* state_name(State s) {
  switch (s) {
    case ST_OFF: return "off";
    case ST_SCANNING: return "scanning";
    case ST_CONNECTING: return "connecting";
    case ST_SECURING: return "encrypting";
    case ST_PAIRING: return "pairing";
    case ST_DISCOVERING: return "reading services";
    case ST_READY: return "connected";
    default: return "?";
  }
}

int battery() { return g_battery; }
void set_raw_log(bool on) { g_raw = on; }
bool raw_log() { return g_raw; }

const char* log_text(uint8_t code) {
  switch (code) {
    case LOG_PAIRING_START: return "new remote found, pairing (Just Works)";
    case LOG_PAIRED: return "paired and bonded; pairing window closed";
    case LOG_PAIR_FAILED: return "pairing failed; hold Home+Menu on the remote and try again";
    case LOG_SECURING: return "bonded remote connected, encrypting";
    case LOG_ENCRYPT_FAILED: return "encryption failed";
    case LOG_REJECTED_UNKNOWN: return "rejected a device that is not the bonded remote";
    case LOG_NO_HID: return "device has no usable HID input reports";
    case LOG_BOND_LOST:
      return "the remote no longer accepts our key: tap RST (or send 'pair'), then hold Home+Menu";
    default: return "?";
  }
}

static void print_addr(Print& out, const ble_gap_addr_t& a) {
  for (int i = BLE_GAP_ADDR_LEN - 1; i >= 0; i--) {
    if (a.addr[i] < 0x10) out.print('0');
    out.print(a.addr[i], HEX);
    if (i) out.print(':');
  }
  out.print(a.addr_type == BLE_GAP_ADDR_TYPE_PUBLIC ? " (public)" : " (random)");
}

void print_status(Print& out) {
  out.print("BLE state     : ");
  out.println(state_name(g_state));
  out.print("Bonded remote : ");
  if (g_bound_valid) {
    out.print(g_bound.name);
    out.print("  ");
    print_addr(out, g_bound.id_addr);
    if (g_bound.has_irk) out.print("  [private addresses]");
    out.println();
  } else {
    out.println("none");
  }
  if (g_bond_lost) out.println("               ! remote rejected our key -- pair again");
  out.print("Pairing       : ");
  if (!g_bound_valid) {
    out.println("open (no remote paired yet)");
  } else if (pairing_open()) {
    out.print("open for ");
    out.print(pairing_ms_left() / 1000);
    out.println(" s");
  } else {
    out.println("closed");
  }
  out.print("Battery       : ");
  if (g_battery >= 0) {
    out.print(g_battery);
    out.println(" %");
  } else {
    out.println("unknown");
  }
}

}  // namespace remote
