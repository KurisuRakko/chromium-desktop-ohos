// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/ohos/phone_extension_actions.h"

#include <memory>
#include <utility>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/supports_user_data.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/extensions/extension_action_runner.h"
#include "chrome/browser/extensions/extension_tab_util.h"
#include "chrome/browser/extensions/extension_view_host.h"
#include "chrome/browser/extensions/extension_view_host_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/ohos/phone_extension_policy.h"
#include "chrome/browser/ui/views/extensions/extension_popup.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "extensions/browser/extension_action.h"
#include "extensions/browser/extension_action_manager.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_registry_observer.h"
#include "extensions/common/constants.h"
#include "extensions/common/extension.h"
#include "extensions/common/manifest_handlers/options_page_info.h"
#include "ui/views/bubble/bubble_anchor.h"
#include "ui/views/bubble/bubble_border.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace chrome::phone_extensions {
namespace {

using extensions::Extension;
using extensions::ExtensionAction;
using extensions::ExtensionActionRunner;
using extensions::ExtensionRegistry;
using extensions::ExtensionRegistryObserver;
using extensions::ExtensionTabUtil;
using extensions::OptionsPageInfo;

constexpr char kPendingAction = 0;
constexpr auto kActivationTimeout = base::Seconds(3);

struct Page {
  base::WeakPtr<content::WebContents> contents;
  int tab = 0;
  int navigation = 0;
};

Page CurrentPage(BrowserWindowInterface* browser) {
  auto* tab = browser->GetActiveTabInterface();
  auto* page = tab ? tab->GetContents() : nullptr;
  if (!page || page->IsBeingDestroyed() || !tab->IsActivated() ||
      page->GetBrowserContext() != browser->GetProfile() ||
      page->HasUncommittedNavigationInPrimaryMainFrame()) {
    return {};
  }
  auto& controller = page->GetController();
  const auto* entry = controller.GetLastCommittedEntry();
  if (!entry || entry->IsInitialEntry() || controller.GetPendingEntry() ||
      entry->GetPageType() != content::PAGE_TYPE_NORMAL ||
      !entry->GetURL().SchemeIsHTTPOrHTTPS() ||
      entry->GetURL() != page->GetLastCommittedURL()) {
    return {};
  }
  return {page->GetWeakPtr(), static_cast<int>(tab->GetHandle().raw_value()),
          entry->GetUniqueID()};
}

bool OwnPage(const Extension& extension, const GURL& url) {
  return url.is_valid() && url.SchemeIs(extensions::kExtensionScheme) &&
         url.host() == extension.id() && !url.has_port() &&
         !url.has_username() && !url.has_password();
}

ExtensionAction* GetAction(content::WebContents* page,
                           const Extension& extension) {
  auto* manager =
      extensions::ExtensionActionManager::Get(page->GetBrowserContext());
  return manager ? manager->GetExtensionAction(extension) : nullptr;
}

ExtensionActionRunner* RunnerFor(content::WebContents* page,
                                 const Extension& extension) {
  auto* runner = ExtensionActionRunner::GetForWebContents(page);
  if (!runner) {
    return nullptr;
  }
  const int tab_id = ExtensionTabUtil::GetTabId(page);
  if (tab_id < 0) {
    return nullptr;
  }
  const auto* action = GetAction(page, extension);
  const bool visible = action && action->GetIsVisible(tab_id);
  return visible || runner->WantsToRun(&extension) ? runner : nullptr;
}

struct Target {
  base::WeakPtr<BrowserWindowInterface> window;
  Page page;
  scoped_refptr<const Extension> extension;

  bool IsCurrent() const {
    if (!window || !page.contents || window->IsDeleteScheduled()) {
      return false;
    }
    const auto current = CurrentPage(window.get());
    if (current.contents.get() != page.contents.get() ||
        current.tab != page.tab || current.navigation != page.navigation) {
      return false;
    }
    return EnabledUserExtension(window.get(), extension->id()) ==
           extension.get();
  }
};

bool WindowReady(BrowserWindowInterface* browser) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  auto* widget = view ? view->GetWidget() : nullptr;
  return widget && !widget->IsClosed() && widget->IsActive();
}

void Execute(Target target, ActionReply reply) {
  auto* runner = RunnerFor(target.page.contents.get(), *target.extension);
  if (!runner) {
    std::move(reply).Run("forbidden");
    return;
  }
  const auto result = runner->RunAction(target.extension.get(), true);
  if (result != ExtensionAction::ShowAction::kShowPopup) {
    std::move(reply).Run(result == ExtensionAction::ShowAction::kToggleSidePanel
                             ? "noSidePanel"
                             : "ok");
    return;
  }

  if (!target.IsCurrent()) {
    std::move(reply).Run("staleAction");
    return;
  }
  auto* page = target.page.contents.get();
  auto* action = GetAction(page, *target.extension);
  const int tab_id = ExtensionTabUtil::GetTabId(page);
  if (!action || !action->HasPopup(tab_id)) {
    std::move(reply).Run("popupFailed");
    return;
  }
  const GURL url = action->GetPopupUrl(tab_id);
  if (!OwnPage(*target.extension, url)) {
    std::move(reply).Run("forbidden");
    return;
  }
  auto host = extensions::ExtensionViewHostFactory::CreatePopupHost(
      *target.extension, url, target.window.get());
  if (!target.IsCurrent()) {
    std::move(reply).Run("staleAction");
    return;
  }
  auto* view = BrowserView::GetBrowserViewForBrowser(target.window.get());
  auto* anchor = view ? view->GetActiveContentsWebView() : nullptr;
  if (!host || !anchor || !anchor->GetWidget() ||
      anchor->GetVisibleBounds().IsEmpty() ||
      !WindowReady(target.window.get())) {
    std::move(reply).Run("popupFailed");
    return;
  }
  ExtensionPopup::ShowPopup(
      target.window.get(), std::move(host), views::BubbleAnchor(anchor),
      views::BubbleBorder::FLOAT, PopupShowAction::kShow,
      base::BindOnce(
          [](ActionReply reply, extensions::ExtensionHost* shown) {
            std::move(reply).Run(shown ? "ok" : "popupFailed");
          },
          std::move(reply)));
}

class PendingAction final : public base::SupportsUserData::Data,
                            public content::WebContentsObserver,
                            public ExtensionRegistryObserver {
 public:
  PendingAction(Target target, ActionReply reply)
      : content::WebContentsObserver(target.page.contents.get()),
        target_(std::move(target)),
        reply_(std::move(reply)) {}

  void Start() {
    auto* browser = target_.window.get();
    auto weak = weak_factory_.GetWeakPtr();
    auto cancel = base::BindRepeating(&PendingAction::Cancel, weak);
    close_ = browser->RegisterBrowserDidClose(
        base::IgnoreArgs<BrowserWindowInterface*>(cancel));
    deactivate_ = browser->GetActiveTabInterface()->RegisterWillDeactivate(
        base::IgnoreArgs<tabs::TabInterface*>(cancel));
    registry_.Observe(ExtensionRegistry::Get(browser->GetProfile()));
    activate_ = browser->RegisterDidBecomeActive(
        base::BindRepeating(&PendingAction::OnActive, weak));
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&PendingAction::Timeout, weak),
        kActivationTimeout);
    TryRun();
  }

  void Cancel() {
    auto reply = std::move(reply_);
    web_contents()->RemoveUserData(&kPendingAction);
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(std::move(reply), "staleAction"));
  }

 private:
  void OnActive(BrowserWindowInterface*) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&PendingAction::TryRun,
                                  weak_factory_.GetWeakPtr()));
  }

  void Timeout() {
    const bool current = target_.IsCurrent();
    auto reply = std::move(reply_);
    web_contents()->RemoveUserData(&kPendingAction);
    std::move(reply).Run(current ? "popupFailed" : "staleAction");
  }

  void TryRun() {
    if (!target_.IsCurrent()) {
      Cancel();
      return;
    }
    if (base::TimeTicks::Now() >= deadline_) {
      Timeout();
      return;
    }
    if (!WindowReady(target_.window.get())) {
      return;
    }
    auto target = std::move(target_);
    auto reply = std::move(reply_);
    web_contents()->RemoveUserData(&kPendingAction);
    Execute(std::move(target), std::move(reply));
  }

  void DidStartNavigation(content::NavigationHandle* handle) override {
    if (handle->IsInPrimaryMainFrame()) {
      Cancel();
    }
  }

  void DidFinishNavigation(content::NavigationHandle* handle) override {
    if (handle->IsInPrimaryMainFrame() && handle->HasCommitted()) {
      Cancel();
    }
  }

  void WebContentsDestroyed() override { Cancel(); }

  void OnExtensionUnloaded(content::BrowserContext*,
                           const Extension* extension,
                           extensions::UnloadedExtensionReason) override {
    if (extension->id() == target_.extension->id()) {
      Cancel();
    }
  }

  void OnShutdown(ExtensionRegistry*) override { Cancel(); }

  Target target_;
  ActionReply reply_;
  const base::TimeTicks deadline_ = base::TimeTicks::Now() + kActivationTimeout;
  base::CallbackListSubscription close_;
  base::CallbackListSubscription deactivate_;
  base::CallbackListSubscription activate_;
  base::ScopedObservation<ExtensionRegistry, ExtensionRegistryObserver> registry_{
      this};
  base::WeakPtrFactory<PendingAction> weak_factory_{this};
};

}  // namespace

content::WebContents* AddActionContext(BrowserWindowInterface* browser,
                                       base::DictValue& result) {
  const auto page = CurrentPage(browser);
  if (page.contents) {
    result.Set("tab", page.tab);
    result.Set("navigation", page.navigation);
  }
  return page.contents.get();
}

bool CanRun(content::WebContents* page, const Extension& extension) {
  return page && RunnerFor(page, extension);
}

bool HasOptions(const Extension& extension) {
  return OptionsPageInfo::HasOptionsPage(&extension) &&
         OwnPage(extension, OptionsPageInfo::GetOptionsPage(&extension));
}

void HandleAction(BrowserWindowInterface* browser,
                  const base::DictValue& command,
                  std::string_view operation,
                  ActionReply reply) {
  const bool run = operation == "runAction";
  const auto* id = command.FindString("id");
  const auto tab = command.FindInt("tab");
  const auto navigation = command.FindInt("navigation");
  if (!id || !IsExtensionId(*id) || command.size() != (run ? 5u : 3u) ||
      (run && (!tab || !navigation))) {
    std::move(reply).Run("invalid");
    return;
  }
  if (run) {
    auto* active = browser->GetActiveTabInterface();
    auto* contents = active ? active->GetContents() : nullptr;
    if (contents) {
      if (auto* old = static_cast<PendingAction*>(
              contents->GetUserData(&kPendingAction))) {
        old->Cancel();
      }
    }
  }
  const auto* extension = EnabledUserExtension(browser, *id);
  if (!extension) {
    std::move(reply).Run("forbidden");
    return;
  }
  if (!run) {
    if (!HasOptions(*extension)) {
      std::move(reply).Run("forbidden");
      return;
    }
    const GURL url = OptionsPageInfo::GetOptionsPage(extension);
    auto* opened = AddAndReturnTabAt(browser, url, -1, true);
    std::move(reply).Run(opened ? "ok" : "failed");
    return;
  }
  auto page = CurrentPage(browser);
  if (!page.contents || page.tab != *tab || page.navigation != *navigation) {
    std::move(reply).Run("staleAction");
    return;
  }
  Target target{browser->GetWeakPtr(), page, extension};
  if (WindowReady(browser)) {
    Execute(std::move(target), std::move(reply));
    return;
  }
  auto pending =
      std::make_unique<PendingAction>(std::move(target), std::move(reply));
  auto* action = pending.get();
  page.contents->SetUserData(&kPendingAction, std::move(pending));
  action->Start();
}

}  // namespace chrome::phone_extensions
