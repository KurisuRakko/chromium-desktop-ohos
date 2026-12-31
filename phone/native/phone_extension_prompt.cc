// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/ohos/phone_extension_prompt.h"

#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/extensions/extension_install_prompt_show_params.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/ohos/phone_browser.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_registry_observer.h"
#include "extensions/browser/install_prompt_data.h"
#include "extensions/browser/uninstall_reason.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/strings/grit/ui_strings.h"

namespace chrome::phone_extensions {
namespace {

using Answer = base::OnceCallback<void(const std::string&)>;
using Client = extensions::ExtensionInstallPromptClient;
using extensions::ExtensionRegistry;
using extensions::ExtensionRegistryObserver;
using extensions::InstallPromptData;

void Dismiss(Answer answer) {
  base::ScopedClosureRunner cancel(
      base::BindOnce(std::move(answer), std::string("dismiss")));
  if (base::SingleThreadTaskRunner::HasCurrentDefault()) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce([](base::ScopedClosureRunner task) {
          task.RunAndReset();
        }, std::move(cancel)));
  }
}

bool CanAccept(content::WebContents* contents) {
  if (!contents || contents->IsBeingDestroyed() ||
      contents->GetVisibility() != content::Visibility::VISIBLE ||
      contents->GetBrowserContext()->ShutdownStarted() ||
      contents->HasUncommittedNavigationInPrimaryMainFrame()) {
    return false;
  }
  auto* tab = tabs::TabInterface::MaybeGetFromContents(contents);
  auto* window = tab && tab->IsActivated() ? tab->GetBrowserWindowInterface()
                                         : nullptr;
  return window && !window->IsDeleteScheduled();
}

class Dialog final : public content::WebContentsObserver,
                     public ExtensionRegistryObserver {
 public:
  Dialog(content::WebContents* contents, Answer answer, std::string extension_id)
      : content::WebContentsObserver(contents),
        answer_(std::move(answer)),
        extension_id_(std::move(extension_id)) {
    if (!extension_id_.empty()) {
      registry_.Observe(ExtensionRegistry::Get(contents->GetBrowserContext()));
    }
  }

  ~Dialog() override {
    // PhoneSiteDialogs can drop the answer on close or destruction.
    if (answer_) {
      Dismiss(std::move(answer_));
    }
  }

  static base::OnceClosure Show(std::unique_ptr<Dialog> dialog,
                                base::DictValue model) {
    auto weak = dialog->weak_factory_.GetWeakPtr();
    auto* contents = dialog->web_contents();
    int id = ShowPhoneSiteDialog(
        contents, std::move(model),
        base::BindOnce(&Dialog::OnAnswer, std::move(dialog)));
    if (!weak || !id) {
      return {};
    }
    weak->id_ = id;
    return base::BindOnce(&Dialog::Close, weak);
  }

 private:
  void OnAnswer(const std::string& decision) {
    const bool stale = decision == "allow" && !CanAccept(web_contents());
    registry_.Reset();
    Observe(nullptr);
    std::move(answer_).Run(stale ? "dismiss" : decision);
  }

  void Close() {
    if (id_ && web_contents() && !web_contents()->IsBeingDestroyed()) {
      ClosePhoneSiteDialog(web_contents(), id_);
    }
  }

  void DidStartNavigation(content::NavigationHandle* handle) override {
    if (handle->IsInPrimaryMainFrame() && !handle->IsSameDocument()) {
      Close();
    }
  }

  void OnExtensionUninstalled(content::BrowserContext*,
                              const extensions::Extension* extension,
                              extensions::UninstallReason) override {
    if (extension->id() == extension_id_) {
      Close();
    }
  }

  void OnShutdown(ExtensionRegistry*) override {
    registry_.Reset();
    Close();
  }

  Answer answer_;
  const std::string extension_id_;
  int id_ = 0;
  base::ScopedObservation<ExtensionRegistry, ExtensionRegistryObserver> registry_{
      this};
  base::WeakPtrFactory<Dialog> weak_factory_{this};
};

void FinishInstall(std::unique_ptr<InstallPromptData> prompt,
                   Client::DoneCallback done,
                   const std::string& decision) {
  auto result = Client::Result::USER_CANCELED;
  if (decision == "allow" && !prompt->GetAcceptButtonLabel().empty()) {
    prompt->OnDialogAccepted();
    result = prompt->ShouldWithheldPermissionsOnDialogAccept()
                 ? Client::Result::ACCEPTED_WITH_WITHHELD_PERMISSIONS
                 : Client::Result::ACCEPTED;
  } else {
    prompt->OnDialogCanceled();
  }
  std::move(done).Run(Client::DoneCallbackPayload(result));
}

}  // namespace

bool UsePhoneDialogs() {
  return base::CommandLine::ForCurrentProcess()->HasSwitch("ohos-phone-ui");
}

content::WebContents* ActiveContents(Profile* profile, gfx::NativeWindow window) {
  if (!window) {
    return nullptr;
  }
  auto* browser = GlobalBrowserCollection::GetInstance()->FindBrowserWithWindow(
      window);
  if (!browser || browser->IsDeleteScheduled() ||
      browser->GetProfile() != profile) {
    return nullptr;
  }
  auto* tab = browser->GetActiveTabInterface();
  return tab ? tab->GetContents() : nullptr;
}

base::OnceClosure ShowDialog(content::WebContents* contents,
                             base::DictValue model,
                             Answer answer,
                             std::string extension_id) {
  if (!contents || contents->IsBeingDestroyed() ||
      contents->GetBrowserContext()->IsOffTheRecord() ||
      contents->GetBrowserContext()->ShutdownStarted() ||
      contents->HasUncommittedNavigationInPrimaryMainFrame()) {
    Dismiss(std::move(answer));
    return {};
  }
  return Dialog::Show(std::make_unique<Dialog>(contents, std::move(answer),
                                               std::move(extension_id)),
                      std::move(model));
}

void ShowInstallPrompt(std::unique_ptr<ExtensionInstallPromptShowParams> params,
                       Client::DoneCallback done,
                       std::unique_ptr<InstallPromptData> prompt) {
  auto* contents = params->GetParentWebContents();
  if (!contents) {
    contents = ActiveContents(params->profile(), params->GetParentWindow());
  }
  const auto* extension = prompt->extension();
  if (!contents || !extension || extension->manifest_version() != 3 ||
      !extension->is_extension()) {
    Dismiss(base::BindOnce(&FinishInstall, std::move(prompt), std::move(done)));
    return;
  }
  std::u16string body;
  const auto messages = prompt->GetPermissions();
  if (!messages.permissions.empty()) {
    body = prompt->GetPermissionsHeading();
    for (size_t index = 0; index < messages.permissions.size(); ++index) {
      body += u"\n\n" + messages.permissions[index];
      if (!messages.details[index].empty()) {
        body += u"\n" + messages.details[index];
      }
    }
  }
  const auto positive = prompt->GetAcceptButtonLabel();
  const auto negative = prompt->GetAbortButtonLabel();
  const auto cancel = l10n_util::GetStringUTF16(IDS_APP_CANCEL);
  base::DictValue model;
  model.Set("kind", "confirmation");
  model.Set("title", prompt->GetDialogTitle());
  model.Set("body", body);
  model.Set("positive", positive.empty() ? cancel : positive);
  model.Set("negative", negative.empty() ? cancel : negative);
  model.Set("allowDisabled", positive.empty());
  model.Set("denyPrimary",
            prompt->type() != InstallPromptData::EXTENSION_REQUEST_PROMPT &&
                !prompt->requires_parent_permission());
  ShowDialog(contents, std::move(model),
             base::BindOnce(&FinishInstall, std::move(prompt), std::move(done)),
             extension->id());
}

}  // namespace chrome::phone_extensions
