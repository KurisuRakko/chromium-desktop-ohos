// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/ohos/phone_extensions.h"

#include <string_view>
#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/json/json_reader.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/extensions/extension_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/supervised_user/supervised_user_browser_utils.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/ohos/phone_extension_policy.h"
#include "components/prefs/pref_service.h"
#include "extensions/browser/disable_reason.h"
#include "extensions/browser/extension_prefs.h"
#include "extensions/browser/extension_registrar.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_system.h"
#include "extensions/browser/management_policy.h"
#include "extensions/browser/uninstall_reason.h"
#include "extensions/common/extension.h"
#include "extensions/common/extension_set.h"
#include "extensions/common/manifest.h"
#include "extensions/common/mojom/manifest.mojom-shared.h"
#include "extensions/common/permissions/permission_message.h"
#include "extensions/common/permissions/permissions_data.h"

namespace chrome::phone_extensions {
namespace {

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
          modify && !policy->MustRemainInstalled(&extension, nullptr)};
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

void Respond(base::WeakPtr<Profile> profile,
             base::WeakPtr<BrowserWindowInterface> window,
             std::string request,
             Reply reply,
             std::string_view status) {
  if (!profile || !window || window->IsDeleteScheduled()) {
    return;
  }
  base::DictValue result;
  result.Set("request", std::move(request));
  if (!Available(profile.get())) {
    result.Set("status", "unavailable");
  } else {
    result.Set("status", status);
    base::ListValue items;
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
      item.Set("warnings",
               Warnings(extension->permissions_data()->GetPermissionMessages()));
      items.Append(std::move(item));
    }
    result.Set("items", std::move(items));
  }
  std::move(reply).Run(std::move(result));
}

std::string_view Change(Profile* profile,
                        const base::DictValue& command,
                        std::string_view operation) {
  const auto enabled = command.FindBool("enabled");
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

void Handle(BrowserWindowInterface* browser,
            const std::string& command,
            Reply reply) {
  if (!browser || browser->IsDeleteScheduled() || command.size() > 32768) {
    return;
  }
  auto* profile = browser->GetProfile();
  const auto data = base::JSONReader::ReadDict(command, base::JSON_PARSE_RFC);
  const auto* request = data ? data->FindString("request") : nullptr;
  if (!request || !base::Uuid::ParseCaseInsensitive(*request).is_valid()) {
    return;
  }
  auto finish = base::BindOnce(&Respond, profile->GetWeakPtr(),
                               browser->GetWeakPtr(), *request,
                               std::move(reply));
  const auto* operation = data->FindString("operation");
  if (!Available(profile)) {
    std::move(finish).Run("unavailable");
  } else if (!operation) {
    std::move(finish).Run("invalid");
  } else if (*operation == "list") {
    std::move(finish).Run(data->size() == 2 ? "ok" : "invalid");
  } else {
    const auto status = Change(profile, *data, *operation);
    if (status == "ok") {
      profile->GetPrefs()->CommitPendingWrite();
    }
    std::move(finish).Run(status);
  }
}

}  // namespace chrome::phone_extensions
