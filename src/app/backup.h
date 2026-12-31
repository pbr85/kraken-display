// Settings to the card: /kraken-backup.conf, in the syntax of kraken.conf,
// so that a person can read and edit it. Written to a temporary file, read
// back through the parser, and only then renamed; the backup before it stays
// as /kraken-backup.old. Mounts the card and releases it again.

#pragma once

namespace backup {

constexpr const char *PATH = "/sd/kraken-backup.conf";

// Blocks for about a second. WiFi password and Kraken key go into the file
// only with `secrets`, in plain text.
bool run(bool secrets);
const char *lastError();

}  // namespace backup
