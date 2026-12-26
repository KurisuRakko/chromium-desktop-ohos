// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_INSTALL_H_
#define CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_INSTALL_H_

#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/values.h"
#include "extensions/common/permissions/permission_message.h"

class BrowserWindowInterface;
class Profile;

namespace chrome::phone_extensions {

using Finish = base::OnceCallback<void(std::string_view, base::DictValue)>;

bool Available(Profile* profile);
bool DeveloperMode(Profile* profile);
bool CanChangeDeveloperMode(Profile* profile);
bool CanInstall(Profile* profile);
bool InstallBusy(Profile* profile);
base::ListValue Warnings(const extensions::PermissionMessages& messages);

void HandleInstall(BrowserWindowInterface* browser,
                   const base::DictValue& command,
                   std::string_view operation,
                   Finish finish);

}  // namespace chrome::phone_extensions

#endif  // CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_INSTALL_H_
