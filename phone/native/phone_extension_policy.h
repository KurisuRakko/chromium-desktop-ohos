// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_POLICY_H_
#define CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_POLICY_H_

#include <string_view>

namespace chrome::phone_extensions {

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
