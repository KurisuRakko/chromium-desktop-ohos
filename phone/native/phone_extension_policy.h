// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_POLICY_H_
#define CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_POLICY_H_

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace chrome::phone_extensions {

constexpr bool IsWebStore(std::string_view scheme, std::string_view host) {
  return scheme == "https" && host == "chromewebstore.google.com";
}

constexpr bool IsSafeComponent(std::string_view name) {
  if (name.empty() || name == "." || name == "..") {
    return false;
  }
  for (unsigned char byte : name) {
    if (byte < 0x20 || byte == 0x7f || byte == '/' || byte == '\\') {
      return false;
    }
  }
  return true;
}

constexpr bool IsCleanPath(std::string_view path) {
  if (!path.starts_with('/')) {
    return false;
  }
  while (true) {
    path.remove_prefix(1);
    const auto slash = path.find('/');
    if (!IsSafeComponent(path.substr(0, slash))) {
      return false;
    }
    if (slash == path.npos) {
      return true;
    }
    path.remove_prefix(slash);
  }
}

constexpr bool IsDocumentDirectory(std::string_view path) {
  constexpr std::string_view prefix = "/storage/Users/";
  if (path.size() >= 4096 || !path.starts_with(prefix) || !IsCleanPath(path)) {
    return false;
  }
  path.remove_prefix(prefix.size());
  const auto slash = path.find('/');
  const auto user = path.substr(0, slash);
  const bool numeric = user.find_first_not_of("0123456789") == user.npos;
  return slash != path.npos && (user == "currentUser" || numeric);
}

constexpr bool IsDirectChild(std::string_view parent, std::string_view path) {
  return IsCleanPath(parent) && path.starts_with(parent) &&
         path.size() > parent.size() && path[parent.size()] == '/' &&
         IsSafeComponent(path.substr(parent.size() + 1));
}

constexpr bool FitsCopyLimits(size_t files, uint64_t bytes, uint64_t next) {
  constexpr uint64_t limit = 256 * 1024 * 1024;
  return files <= 10000 && bytes <= limit && next <= limit - bytes;
}

constexpr bool IsManageable(int manifest_version,
                            bool is_extension,
                            bool is_theme,
                            bool is_component) {
  return manifest_version == 3 && is_extension && !is_theme && !is_component;
}

constexpr bool IsExtensionId(std::string_view id) {
  return id.size() == 32 && id.find_first_not_of("abcdefghijklmnop") == id.npos;
}

constexpr bool CanToggle(std::string_view state,
                         bool user_may_modify,
                         bool must_remain_enabled,
                         bool must_remain_disabled,
                         bool disabled_only_by_user) {
  return user_may_modify &&
         ((state == "enabled" && !must_remain_enabled) ||
          (state == "disabled" && !must_remain_disabled && disabled_only_by_user));
}

}  // namespace chrome::phone_extensions

#endif  // CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_POLICY_H_
