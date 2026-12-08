#pragma once

namespace factory {
struct Hooks {
  void (*begin)();
  bool (*display)();
  void (*event)(const char* event, const char* detail);
  void (*sleep)();  // must not return on target
  bool (*consume)(const char* marker);  // durable removal and absence check
  bool (*arm)(const char* pending, const char* armed); // atomic durable rename
};
// False when already activated, or after a real IO0 event consumes the armed marker.
// Power-on and EN alone never activate an armed shipment.
bool run(const char* root, const Hooks& hooks, bool activate = false);
bool consumeMarker(const char* marker);
bool armMarker(const char* pending, const char* armed);
// Puts the first-boot marker back after a first use that saved no settings,
// so the next run() shows the label page again and waits for IO0. Refused
// while any configuration file or marker exists. Written under another name
// and renamed, so a cut-off write never leaves a marker run() would reject.
bool rearm(const char* root);
}  // namespace factory
