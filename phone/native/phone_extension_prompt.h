// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_PROMPT_H_
#define CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_PROMPT_H_

#include <memory>
#include <string>

#include "base/functional/callback.h"
#include "base/values.h"
#include "extensions/browser/extension_install_prompt_client.h"
#include "ui/gfx/native_ui_types.h"

class ExtensionInstallPromptShowParams;
class Profile;
namespace content {
class WebContents;
}
namespace extensions {
class InstallPromptData;
}

namespace chrome::phone_extensions {

bool UsePhoneDialogs();
content::WebContents* ActiveContents(Profile* profile, gfx::NativeWindow window);

base::OnceClosure ShowDialog(
    content::WebContents* contents,
    base::DictValue model,
    base::OnceCallback<void(const std::string&)> answer,
    std::string extension_id = {});

void ShowInstallPrompt(
    std::unique_ptr<ExtensionInstallPromptShowParams> params,
    extensions::ExtensionInstallPromptClient::DoneCallback done,
    std::unique_ptr<extensions::InstallPromptData> prompt);

}  // namespace chrome::phone_extensions

#endif  // CHROME_BROWSER_UI_OHOS_PHONE_EXTENSION_PROMPT_H_
