// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_ACTIONS_H_
#define CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_ACTIONS_H_

#include <string>
#include <string_view>

#include "base/functional/callback_forward.h"
#include "base/values.h"

class BrowserWindowInterface;

namespace content {
class WebContents;
}

namespace extensions {
class Extension;
}

namespace chrome::phone_extensions {

using ActionReply = base::OnceCallback<void(std::string_view)>;

const extensions::Extension* EnabledUserExtension(
    BrowserWindowInterface* browser,
    const std::string& id);
content::WebContents* AddActionContext(BrowserWindowInterface* browser,
                                       base::DictValue& result);
bool CanRun(content::WebContents* page, const extensions::Extension& extension);
bool HasOptions(const extensions::Extension& extension);
void HandleAction(BrowserWindowInterface* browser,
                  const base::DictValue& command,
                  std::string_view operation,
                  ActionReply reply);

}  // namespace chrome::phone_extensions

#endif  // CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_ACTIONS_H_
