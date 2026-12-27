#ifndef FW_INSTALL_H
#define FW_INSTALL_H

#include <Arduino.h>

// Download a release of this board from the project's GitHub page, check it
// against its SHA-256 and activate it for the next restart. `tag` is the release
// tag ("v3.9.6"). Blocks the caller; the running firmware stays when it fails.
bool fwInstallRelease(const String& tag, const String& sha256,
                      void (*progress)(uint32_t done, uint32_t total), String& err);

#endif // FW_INSTALL_H
