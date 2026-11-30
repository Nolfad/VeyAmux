// VeyAmux for Linux: the GeForce NOW add-on (download, check, install).
//
// OpenNOW's account/session core and its native streamer (MIT, https://github.com/OpenCloudGaming/OpenNOW) are not
// part of VeyAmux: scripts/build-opennow-addon.sh builds them from OpenNOW's sources at a fixed release, and the
// "opennow-addon" workflow publishes the archive as a pre-release of this repository. When GeForce NOW is opened the
// first time, VeyAmux downloads it, checks it against the SHA-256 below (a new add-on means a new VeyAmux with the new
// pair), accepts only entries under opennow/, checks every file against the add-on's manifest and puts it in
// ~/.local/share/VeyAmux/opennow/<version>. VEYAMUX_OPENNOW_DIR points at another folder (tests, own builds).
#pragma once
#include <QString>
#include <functional>

namespace gfnaddon {

constexpr const char* kVersion = "1";

// The installed add-on's folder, or empty when it is not there (or does not match its manifest)
QString installedDir();
// Is there a published add-on to download (this VeyAmux knows its checksum)?
bool available();

struct InstallResult { bool ok = false; QString message; };
// Blocking (network, tar); run it on a worker thread. progress 0..100 while downloading (from that thread).
InstallResult install(const std::function<void(int)>& progress);

} // namespace gfnaddon
