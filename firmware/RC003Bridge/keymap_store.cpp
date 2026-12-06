// keymap_store.cpp -- see keymap_store.h
#include "keymap_store.h"

#include <Adafruit_LittleFS.h>
#include <Arduino.h>
#include <InternalFileSystem.h>
#include <string.h>

#include "config.h"

using namespace Adafruit_LittleFS_Namespace;

namespace kmstore {

static const char* const kDir = "/rc003";
static const char* const kFile = "/rc003/keymap.bin";
static const char* const kTmpFile = "/rc003/keymap.tmp";

static rc::ButtonConfig g_map[rc::BTN_COUNT];
static Source g_source = SRC_DEFAULTS;
static void (*g_before_change)() = nullptr;

#if RC_ALLOW_USB_REMAP
static void set_live(const rc::ButtonConfig* m) {
  if (g_before_change) g_before_change();
  memcpy(g_map, m, sizeof(g_map));
}

static bool same_as(const rc::ButtonConfig* m) {
  uint8_t a[rc::kMapRecordSize], b[rc::kMapRecordSize];
  rc::encode_map(g_map, a);
  rc::encode_map(m, b);
  return memcmp(a, b, sizeof(a)) == 0;
}

// The saved map, if the file exists and is valid.
static bool load_saved(rc::ButtonConfig* out) {
  File f(InternalFS);
  if (!f.open(kFile, FILE_O_READ)) return false;
  uint8_t rec[rc::kMapRecordSize];
  const int n = f.read(rec, sizeof(rec));
  const bool extra = f.available() > 0;
  f.close();
  rc::Button bad;
  return n == (int)sizeof(rec) && !extra && rc::decode_map(rec, sizeof(rec), out, &bad) == nullptr;
}
#endif

void begin(void (*before_change)()) {
  g_before_change = before_change;
  memcpy(g_map, rc::cfg::kKeyMap, sizeof(g_map));
  g_source = SRC_DEFAULTS;
#if RC_ALLOW_USB_REMAP
  InternalFS.begin();  // already mounted by remote::begin(); harmless if not
  rc::ButtonConfig saved[rc::BTN_COUNT];
  if (load_saved(saved)) {
    memcpy(g_map, saved, sizeof(g_map));
    g_source = SRC_SAVED;
  }
#endif
}

const rc::ButtonConfig* table() { return g_map; }

Source source() { return g_source; }

const char* source_name(Source s) {
  switch (s) {
    case SRC_DEFAULTS: return "defaults";
    case SRC_SAVED: return "saved";
    default: return "unsaved";
  }
}

#if RC_ALLOW_USB_REMAP

const char* try_hex(const char* hex, rc::Button* bad_button) {
  *bad_button = rc::BTN_NONE;
  uint8_t rec[rc::kMapRecordSize];
  if (rc::hex_decode(hex, rec, sizeof(rec)) != sizeof(rec)) return "expected 284 hex digits";
  rc::ButtonConfig m[rc::BTN_COUNT];
  const char* why = rc::decode_map(rec, sizeof(rec), m, bad_button);
  if (why) return why;
  if (!same_as(m)) set_live(m);

  rc::ButtonConfig saved[rc::BTN_COUNT];
  if (load_saved(saved)) {
    g_source = same_as(saved) ? SRC_SAVED : SRC_UNSAVED;
  } else {
    g_source = same_as(rc::cfg::kKeyMap) ? SRC_DEFAULTS : SRC_UNSAVED;
  }
  return nullptr;
}

const char* save() {
  uint8_t rec[rc::kMapRecordSize];
  rc::encode_map(g_map, rec);

  // Write a temporary file, then rename it over the old one: a power cut leaves either the
  // old map or the new one, never half a file (and a bad file is ignored at boot anyway).
  InternalFS.mkdir(kDir);
  InternalFS.remove(kTmpFile);
  File f(InternalFS);
  if (!f.open(kTmpFile, FILE_O_WRITE)) return "cannot create file";
  const size_t n = f.write(rec, sizeof(rec));
  f.close();
  if (n != sizeof(rec)) {
    InternalFS.remove(kTmpFile);
    return "write failed";
  }
  if (!InternalFS.rename(kTmpFile, kFile)) {
    InternalFS.remove(kTmpFile);
    return "rename failed";
  }

  rc::ButtonConfig check[rc::BTN_COUNT];
  if (!load_saved(check) || !same_as(check)) return "read-back mismatch";
  g_source = SRC_SAVED;
  return nullptr;
}

const char* reset() {
  InternalFS.remove(kTmpFile);
  if (InternalFS.exists(kFile) && !InternalFS.remove(kFile)) return "cannot delete file";
  if (!same_as(rc::cfg::kKeyMap)) set_live(rc::cfg::kKeyMap);
  g_source = SRC_DEFAULTS;
  return nullptr;
}

#else  // remapping over USB disabled at build time

const char* try_hex(const char*, rc::Button* bad_button) {
  *bad_button = rc::BTN_NONE;
  return "remapping disabled in this build";
}
const char* save() { return "remapping disabled in this build"; }
const char* reset() { return "remapping disabled in this build"; }

#endif

}  // namespace kmstore
