/* SPDX-License-Identifier: MIT */
/* Single-install shared app/game pool for multi-instance Android containers.
 * Stores APK(s), extracted arm64/arm32 native libraries, and optional OBB
 * once under <filesDir>/shared_apps_layer/ and mounts read-only via svbox
 * --lower so every container sees the app instantly with 0 disk duplication
 * and fully isolated per-container /data/user/0/<pkg> accounts & saves. */
#pragma once

#include <string>

namespace SharedAppPool {

std::string LayerRoot(const std::string& filesDir);
bool HasSharedApps(const std::string& filesDir);

// Install an .apk, .xapk, or .apks file into the shared app layer.
// Returns "OK:<pkg>:<label>" on success or "ERR:<reason>" on failure.
std::string AddFromPackageFile(const std::string& filesDir,
                               const std::string& srcPath,
                               const std::string& hintLabel = "");

// Zero-copy hardlink (fallback copy) an already-installed user app from an
// instance's dataSubdir (/data/app/.../<pkg>-... + optional OBB) into the
// shared app layer. Returns "OK:<pkg>" or "ERR:<reason>".
std::string ShareFromInstance(const std::string& filesDir,
                              const std::string& dataSubdir,
                              const std::string& pkg,
                              const std::string& hintLabel = "");

// Remove a package from the shared app layer. Returns "OK" or "ERR:<reason>".
std::string Remove(const std::string& filesDir, const std::string& pkg);

// Return JSON array of all packages in the shared app layer.
std::string ListJson(const std::string& filesDir);

// Return JSON array of user-installed packages found in an instance's /data/app
// (works whether the instance is running or stopped) so the user can 1-click
// promote any installed game into the shared app pool.
std::string ListInstanceUserAppsJson(const std::string& filesDir,
                                     const std::string& dataSubdir);

// Return host path to <filesDir>/shared_apps_layer/system/app/<pkg> if present.
std::string GetSharedPkgDir(const std::string& filesDir, const std::string& pkg);

} // namespace SharedAppPool
