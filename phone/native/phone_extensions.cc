// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/ohos/phone_extensions.h"

#include <memory>
#include <string_view>
#include <utility>

#include "base/base64.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/json/json_reader.h"
#include "base/location.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/extensions/extension_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/supervised_user/supervised_user_browser_utils.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/ohos/phone_extension_actions.h"
#include "chrome/browser/ui/ohos/phone_extension_install.h"
#include "chrome/browser/ui/ohos/phone_extension_policy.h"
#include "components/prefs/pref_service.h"
#include "extensions/browser/disable_reason.h"
#include "extensions/browser/extension_prefs.h"
#include "extensions/browser/extension_registrar.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_system.h"
#include "extensions/browser/image_loader.h"
#include "extensions/browser/management_policy.h"
#include "extensions/browser/uninstall_reason.h"
#include "extensions/common/constants.h"
#include "extensions/common/extension.h"
#include "extensions/common/extension_set.h"
#include "extensions/common/manifest.h"
#include "extensions/common/manifest_handlers/icons_handler.h"
#include "extensions/common/mojom/manifest.mojom-shared.h"
#include "extensions/common/permissions/permission_message.h"
#include "extensions/common/permissions/permissions_data.h"
#include "ui/gfx/image/image.h"

namespace chrome::phone_extensions {

using extensions::Extension;
using extensions::ExtensionPrefs;
using extensions::ExtensionRegistrar;
using extensions::ExtensionRegistry;
using extensions::ExtensionSystem;
using extensions::disable_reason::DISABLE_USER_ACTION;

bool Available(Profile* profile) {
  const auto* command = base::CommandLine::ForCurrentProcess();
  if (!command->HasSwitch("ohos-phone-ui") ||
      command->HasSwitch("ohos-phone-vault") || !profile ||
      profile->ShutdownStarted() || !profile->IsRegularProfile() ||
      profile->IsOffTheRecord() ||
      extensions::util::AreExtensionsDisabled(*command, profile)) {
    return false;
  }
  auto* system = ExtensionSystem::Get(profile);
  auto* registrar = ExtensionRegistrar::Get(profile);
  return system && system->is_ready() && system->extension_service() &&
         system->management_policy() && registrar && registrar->IsInitialized() &&
         registrar->extensions_enabled() && !registrar->block_extensions() &&
         ExtensionRegistry::Get(profile) && ExtensionPrefs::Get(profile);
}

base::ListValue Warnings(const extensions::PermissionMessages& messages) {
  base::ListValue warnings;
  for (const auto& message : messages) {
    warnings.Append(base::UTF16ToUTF8(message.message()));
    for (const auto& detail : message.submessages()) {
      warnings.Append(base::UTF16ToUTF8(u"    • " + detail));
    }
  }
  return warnings;
}

namespace {

bool IsUserExtension(const Extension& extension) {
  const auto location = extension.location();
  return IsManageable(extension.manifest_version(), extension.is_extension(),
                      extension.is_theme(),
                      extensions::Manifest::IsComponentLocation(location)) &&
         extensions::Manifest::IsValidLocation(location) &&
         !extensions::Manifest::IsPolicyLocation(location) &&
         location != extensions::mojom::ManifestLocation::kCommandLine &&
         !extension.was_installed_by_default() && !extension.was_installed_by_oem();
}

struct Controls {
  std::string_view state;
  bool can_toggle;
  bool can_remove;
};

bool SafeToRemove(Profile* profile, const Extension& extension) {
  const auto& path = extension.path();
  if (!IsCleanPath(path.value()) || !IsExtensionId(extension.id())) {
    return false;
  }
  auto* registrar = ExtensionRegistrar::Get(profile);
  if (extension.location() == extensions::mojom::ManifestLocation::kUnpacked) {
    const auto root = profile->GetPath().AppendASCII(
        extensions::kUnpackedInstallDirectoryName);
    if (path.DirName() != root) {
      return true;
    }
    const auto record = ExtensionPrefs::Get(profile)->GetInstalledExtensionInfo(
        extension.id());
    return root == registrar->unpacked_install_directory() &&
           IsDirectChild(root.value(), path.value()) && record &&
           record->extension_location == extension.location() &&
           record->extension_path == path;
  }
  // The registrar deletes the entire parent of a packed version.
  const auto& root = registrar->install_directory();
  return root ==
             profile->GetPath().AppendASCII(extensions::kInstallDirectoryName) &&
         path.DirName() == root.AppendASCII(extension.id());
}

Controls GetControls(Profile* profile, const Extension& extension) {
  auto* registry = ExtensionRegistry::Get(profile);
  auto* policy = ExtensionSystem::Get(profile)->management_policy();
  const auto& id = extension.id();
  std::string_view state = "blocked";
  if (!registry->blocked_extensions().Contains(id) &&
      !registry->blocklisted_extensions().Contains(id)) {
    if (registry->terminated_extensions().Contains(id)) {
      state = "terminated";
    } else if (registry->disabled_extensions().Contains(id)) {
      state = "disabled";
    } else if (registry->enabled_extensions().Contains(id)) {
      state = "enabled";
    }
  }
  const bool modify = policy->UserMayModifySettings(&extension, nullptr);
  const bool toggle =
      !supervised_user::AreExtensionsPermissionsEnabled(profile) &&
      CanToggle(state, modify, policy->MustRemainEnabled(&extension, nullptr),
                policy->MustRemainDisabled(&extension, nullptr),
                ExtensionPrefs::Get(profile)->HasOnlyDisableReason(
                    id, DISABLE_USER_ACTION));
  return {state, toggle,
          modify && !policy->MustRemainInstalled(&extension, nullptr) &&
              SafeToRemove(profile, extension)};
}

std::string_view Source(const Extension& extension) {
  if (extension.location() == extensions::mojom::ManifestLocation::kUnpacked) {
    return "已解压的扩展程序";
  }
  if (extension.from_webstore()) {
    return "Chrome 网上应用店";
  }
  return extensions::Manifest::IsExternalLocation(extension.location())
             ? "外部安装"
             : "浏览器安装";
}

class IconList {
 public:
  void Append(extensions::ImageLoader* loader,
              const Extension& extension,
              base::DictValue item) {
    const size_t index = items_.size();
    items_.Append(std::move(item));
    if (!loader) {
      return;
    }
    auto icon = extensions::IconsInfo::GetIconResource(
        &extension, 48, ExtensionIconSet::Match::kBigger);
    if (icon.empty()) {
      return;
    }
    ++pending_;
    loader->LoadImageAsync(
        &extension, icon, gfx::Size(96, 96),
        base::BindOnce(&IconList::Loaded, weak_factory_.GetWeakPtr(), index));
  }

  static void Send(std::unique_ptr<IconList> list,
                   base::WeakPtr<Profile> profile,
                   base::WeakPtr<BrowserWindowInterface> window,
                   base::DictValue result,
                   Reply reply) {
    // A cache hit can call Loaded inline, before all rows have been added.
    list->finish_ = base::BindOnce(
        [](base::WeakPtr<Profile> profile,
           base::WeakPtr<BrowserWindowInterface> window, base::DictValue result,
           Reply reply, base::ListValue items) {
          if (profile && !profile->ShutdownStarted() && window &&
              !window->IsDeleteScheduled() && window->GetProfile() == profile.get()) {
            result.Set("items", std::move(items));
            std::move(reply).Run(std::move(result));
          }
        },
        profile, window, std::move(result), std::move(reply));
    if (!list->pending_) {
      list->Finish();
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&IconList::Finish, std::move(list)),
        base::Seconds(1));
  }

 private:
  void Loaded(size_t index, const gfx::Image& image) {
    if (!image.IsEmpty()) {
      if (auto png = image.As1xPNGBytes(); png && png->size()) {
        items_[index].GetDict().Set(
            "icon", "data:image/png;base64," + base::Base64Encode(base::span(*png)));
      }
    }
    if (!--pending_) {
      Finish();
    }
  }

  void Finish() {
    if (finish_) {
      weak_factory_.InvalidateWeakPtrs();
      std::move(finish_).Run(std::move(items_));
    }
  }

  size_t pending_ = 0;
  base::ListValue items_;
  base::OnceCallback<void(base::ListValue)> finish_;
  base::WeakPtrFactory<IconList> weak_factory_{this};
};

void Respond(base::WeakPtr<Profile> profile,
             base::WeakPtr<BrowserWindowInterface> window,
             std::string request,
             Reply reply,
             std::string_view status,
             base::DictValue review) {
  if (!profile || !window || window->IsDeleteScheduled() ||
      window->GetProfile() != profile.get()) {
    return;
  }
  base::DictValue result;
  result.Set("request", std::move(request));
  const bool available = Available(profile.get());
  result.Set("developerMode", available && DeveloperMode(profile.get()));
  result.Set("canChangeDeveloperMode",
             available && CanChangeDeveloperMode(profile.get()));
  result.Set("canInstall", available && CanInstall(profile.get()) &&
                               !InstallBusy(profile.get()));
  if (!available) {
    result.Set("status", "unavailable");
  } else {
    result.Set("status", status);
    if (!review.empty()) {
      result.Set("review", std::move(review));
    }
    auto* page = AddActionContext(window.get(), result);
    auto items = std::make_unique<IconList>();
    auto* loader = extensions::ImageLoader::Get(profile.get());
    for (const auto& extension :
         ExtensionRegistry::Get(profile.get())->GenerateInstalledExtensionsSet()) {
      if (!IsUserExtension(*extension)) {
        continue;
      }
      const auto controls = GetControls(profile.get(), *extension);
      base::DictValue item;
      item.Set("id", extension->id());
      item.Set("name", extension->name());
      item.Set("version", extension->VersionString());
      item.Set("source", Source(*extension));
      item.Set("state", controls.state);
      item.Set("canToggle", controls.can_toggle);
      item.Set("canRemove", controls.can_remove);
      const bool enabled = controls.state == "enabled";
      item.Set("canRun", enabled && CanRun(page, *extension));
      item.Set("hasOptions", enabled && HasOptions(*extension));
      item.Set("warnings",
               Warnings(extension->permissions_data()->GetPermissionMessages()));
      items->Append(loader, *extension, std::move(item));
    }
    IconList::Send(std::move(items), profile, window, std::move(result),
                   std::move(reply));
    return;
  }
  std::move(reply).Run(std::move(result));
}

std::string_view Change(Profile* profile,
                        const base::DictValue& command,
                        std::string_view operation) {
  const auto enabled = command.FindBool("enabled");
  if (operation == "setDeveloperMode") {
    if (command.size() != 3 || !enabled) {
      return "invalid";
    }
    if (!CanChangeDeveloperMode(profile)) {
      return "forbidden";
    }
    extensions::util::SetDeveloperModeForProfile(profile, *enabled);
    return DeveloperMode(profile) == *enabled ? "ok" : "forbidden";
  }
  const auto* id = command.FindString("id");
  const bool remove = operation == "uninstall";
  if (command.size() != 4 || !id || !IsExtensionId(*id) ||
      (remove ? !command.FindBool("confirmed").value_or(false)
              : operation != "setEnabled" || !enabled)) {
    return "invalid";
  }
  auto* registry = ExtensionRegistry::Get(profile);
  const auto* extension = registry->GetInstalledExtension(*id);
  if (!extension || !IsUserExtension(*extension)) {
    return "notFound";
  }
  const auto controls = GetControls(profile, *extension);
  auto* registrar = ExtensionRegistrar::Get(profile);
  if (remove) {
    if (!controls.can_remove) {
      return "forbidden";
    }
    return registrar->UninstallExtension(
               *id, extensions::UNINSTALL_REASON_USER_INITIATED, nullptr)
               ? "ok"
               : "failed";
  }
  if (!controls.can_toggle) {
    return "forbidden";
  }
  if (*enabled && controls.state == "disabled") {
    registrar->EnableExtension(*id);
  } else if (!*enabled && controls.state == "enabled") {
    registrar->DisableExtension(*id, {DISABLE_USER_ACTION});
  }
  const auto& expected = *enabled ? registry->enabled_extensions()
                                  : registry->disabled_extensions();
  return expected.Contains(*id) ? "ok" : "failed";
}

}  // namespace

const extensions::Extension* EnabledUserExtension(
    BrowserWindowInterface* browser,
    const std::string& id) {
  auto* profile = browser->GetProfile();
  if (browser->IsDeleteScheduled() || !Available(profile)) {
    return nullptr;
  }
  const auto* extension = ExtensionRegistry::Get(profile)->GetExtensionById(
      id, ExtensionRegistry::ENABLED);
  if (!extension || !IsUserExtension(*extension) ||
      GetControls(profile, *extension).state != "enabled") {
    return nullptr;
  }
  return extension;
}

void Handle(BrowserWindowInterface* browser,
            const std::string& command,
            Reply reply) {
  if (!browser || browser->IsDeleteScheduled() || command.size() > 32768) {
    return;
  }
  auto* profile = browser->GetProfile();
  if (!profile) {
    return;
  }
  const auto data = base::JSONReader::ReadDict(command, base::JSON_PARSE_RFC);
  const auto* request = data ? data->FindString("request") : nullptr;
  if (!request || !base::Uuid::ParseCaseInsensitive(*request).is_valid()) {
    return;
  }
  auto finish = base::BindOnce(&Respond, profile->GetWeakPtr(),
                               browser->GetWeakPtr(), *request,
                               std::move(reply));
  const auto* operation = data->FindString("operation");
  if (operation && (*operation == "cancelReview" ||
                    *operation == "confirmInstall")) {
    HandleInstall(browser, *data, *operation, std::move(finish));
  } else if (!Available(profile)) {
    std::move(finish).Run("unavailable", {});
  } else if (!operation) {
    std::move(finish).Run("invalid", {});
  } else if (*operation == "list") {
    std::move(finish).Run(data->size() == 2 ? "ok" : "invalid", {});
  } else if (*operation == "runAction" || *operation == "openOptions") {
    HandleAction(browser, *data, *operation,
                 base::BindOnce(
                     [](Finish finish, std::string_view status) {
                       std::move(finish).Run(status, {});
                     },
                     std::move(finish)));
  } else if (InstallBusy(profile)) {
    std::move(finish).Run("busy", {});
  } else if (*operation == "reviewUnpacked") {
    HandleInstall(browser, *data, *operation, std::move(finish));
  } else {
    const auto status = Change(profile, *data, *operation);
    if (status == "ok") {
      profile->GetPrefs()->CommitPendingWrite();
    }
    std::move(finish).Run(status, {});
  }
}

}  // namespace chrome::phone_extensions
