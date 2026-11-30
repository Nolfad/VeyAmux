// VeyAmux for Linux: the browser for Xbox Cloud - ungoogled-chromium's official portable Linux build
// (https://github.com/ungoogled-software/ungoogled-chromium-portablelinux, BSD-3-Clause and others, see its LICENSE),
// downloaded once from its GitHub release on request, checked against the SHA-256 below and unpacked into
// ~/.local/share/VeyAmux/xcloud/chromium-<version>. VeyAmux never ships it. VEYAMUX_XCLOUD_CHROME points at another
// Chromium (tests, an own build).
#pragma once
#include <QString>
#include <functional>

namespace browseraddon {

constexpr const char* kVersion = "154.0.8037.57-1";

// The browser's executable, or empty when it is not installed
QString chromePath();
struct InstallResult { bool ok = false; QString message; };
// Blocking (network, tar); run it on a worker thread. progress 0..100 while downloading.
InstallResult install(const std::function<void(int)>& progress);

} // namespace browseraddon
