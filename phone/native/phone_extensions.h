// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_OHOS_PHONE_EXTENSIONS_H_
#define CHROME_BROWSER_UI_OHOS_PHONE_EXTENSIONS_H_

#include <string>

#include "base/functional/callback_forward.h"
#include "base/values.h"

class BrowserWindowInterface;

namespace chrome::phone_extensions {

// UI thread only. The caller owns routing to the originating ArkUI window.
using Reply = base::OnceCallback<void(base::DictValue)>;
void Handle(BrowserWindowInterface* browser,
            const std::string& command,
            Reply reply);

}  // namespace chrome::phone_extensions

#endif  // CHROME_BROWSER_UI_OHOS_PHONE_EXTENSIONS_H_
