// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/ohos/phone_extension_install.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <memory>
#include <string>
#include <utility>

#include "base/callback_list.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/supports_user_data.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "chrome/browser/extensions/extension_management.h"
#include "chrome/browser/extensions/extension_service.h"
#include "chrome/browser/extensions/extension_util.h"
#include "chrome/browser/policy/profile_policy_connector.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/supervised_user/supervised_user_browser_utils.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/ohos/phone_extension_policy.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "extensions/browser/delayed_install_manager.h"
#include "extensions/browser/extension_file_task_runner.h"
#include "extensions/browser/extension_prefs.h"
#include "extensions/browser/extension_registrar.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_system.h"
#include "extensions/browser/management_policy.h"
#include "extensions/browser/uninstall_reason.h"
#include "extensions/browser/unpacked_installer.h"
#include "extensions/common/constants.h"
#include "extensions/common/extension.h"
#include "extensions/common/file_util.h"
#include "extensions/common/manifest.h"
#include "extensions/common/mojom/manifest.mojom-shared.h"
#include "extensions/common/permissions/permission_message_provider.h"
#include "extensions/common/permissions/permission_set.h"

namespace chrome::phone_extensions {
namespace {

using extensions::Extension;
using extensions::ExtensionPrefs;
using extensions::ExtensionRegistrar;
using extensions::ExtensionRegistry;
using extensions::ExtensionSystem;
using extensions::UnpackedInstaller;
using extensions::mojom::ManifestLocation;

constexpr auto kReviewLifetime = base::Minutes(10);
constexpr auto* kInstallKey = &UnpackedInstaller::kPendingInstallKey;
constexpr int kNoFollow = O_NOFOLLOW | O_CLOEXEC;

class Copier {
 public:
  explicit Copier(const std::atomic_bool& cancelled) : cancelled_(cancelled) {}

  std::string_view CopyDirectory(base::ScopedFD source,
                                 const base::FilePath& target,
                                 size_t depth = 0) {
    if (depth > 64 || ++directories_ > 10000) {
      return "tooLarge";
    }
    std::unique_ptr<DIR, decltype(&closedir)> directory(fdopendir(source.get()),
                                                        &closedir);
    if (!directory) {
      return "copyFailed";
    }
    const int parent = source.release();
    while (!cancelled_) {
      errno = 0;
      const auto* entry = readdir(directory.get());
      if (!entry) {
        return errno ? "copyFailed" : "ok";
      }
      const std::string_view name(entry->d_name);
      if (name == "." || name == "..") {
        continue;
      }
      struct stat info;
      if (!IsSafeComponent(name) ||
          fstatat(parent, entry->d_name, &info, AT_SYMLINK_NOFOLLOW) != 0 ||
          (!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode))) {
        return "unsafeFolder";
      }
      if (depth == 0 && name == extensions::kMetadataFolder) {
        continue;
      }
      const bool folder = S_ISDIR(info.st_mode);
      const int flags = folder ? O_DIRECTORY : O_NONBLOCK | O_NOCTTY;
      base::ScopedFD child(openat(parent, entry->d_name,
                                  O_RDONLY | kNoFollow | flags));
      struct stat opened;
      if (!child.is_valid() || fstat(child.get(), &opened) != 0 ||
          (folder ? !S_ISDIR(opened.st_mode) : !S_ISREG(opened.st_mode))) {
        return "unsafeFolder";
      }
      const auto destination = target.Append(name);
      if (folder && mkdir(destination.value().c_str(), 0700) != 0) {
        return "copyFailed";
      }
      const auto status =
          folder ? CopyDirectory(std::move(child), destination, depth + 1)
                 : CopyFile(base::File(child.release()), destination);
      if (status != "ok") {
        return status;
      }
    }
    return "unavailable";
  }

 private:
  std::string_view CopyFile(base::File source, const base::FilePath& target) {
    if (!FitsCopyLimits(++files_, bytes_, 0)) {
      return "tooLarge";
    }
    base::File output(target, base::File::FLAG_CREATE | base::File::FLAG_WRITE);
    if (!output.IsValid()) {
      return "copyFailed";
    }
    std::array<uint8_t, 64 * 1024> buffer;
    while (!cancelled_) {
      const auto count = source.ReadAtCurrentPos(buffer);
      if (!count) {
        return "copyFailed";
      }
      if (!*count) {
        return "ok";
      }
      if (!FitsCopyLimits(files_, bytes_, *count)) {
        return "tooLarge";
      }
      if (!output.WriteAtCurrentPosAndCheck(base::span(buffer).first(*count))) {
        return "copyFailed";
      }
      bytes_ += *count;
    }
    return "unavailable";
  }

  const std::atomic_bool& cancelled_;
  size_t directories_ = 0;
  size_t files_ = 0;
  uint64_t bytes_ = 0;
};

void DeleteCopy(base::FilePath root, base::FilePath path) {
  if (IsDirectChild(root.value(), path.value()) &&
      base::MakeAbsoluteFilePath(root) == root && !base::IsLink(path)) {
    base::DeletePathRecursively(path);
  }
}

class Snapshot : public base::RefCountedThreadSafe<Snapshot> {
 public:
  explicit Snapshot(base::FilePath root) : root_(std::move(root)) {}

  void Prepare(const base::FilePath& source) {
    // The picker already resolved the parents. Only the folder itself and what
    // it contains may not be links.
    base::ScopedFD directory(open(source.value().c_str(),
                                  O_RDONLY | O_DIRECTORY | kNoFollow));
    if (!directory.is_valid()) {
      status = "unsafeFolder";
      return;
    }
    if (cancelled || !base::CreateDirectory(root_) ||
        base::MakeAbsoluteFilePath(root_) != root_) {
      return;
    }
    const auto path = root_.AppendASCII(
        "phone-" + base::Uuid::GenerateRandomV4().AsLowercaseString());
    if (mkdir(path.value().c_str(), 0700) != 0) {
      return;
    }
    owned_path_ = path;
    status = Copier(cancelled).CopyDirectory(std::move(directory), path);
    if (status != "ok") {
      return;
    }
    status = "badManifest";
    std::string error;
    const auto manifest = extensions::file_util::LoadManifest(path, &error);
    if (!manifest) {
      return;
    }
    const auto version = manifest->FindInt("manifest_version");
    if (!version) {
      return;
    }
    if (*version != 3) {
      status = "unsupportedManifest";
      return;
    }
    std::u16string load_error;
    if (!extensions::file_util::CheckForIllegalFilenames(path, &load_error)) {
      return;
    }
    extension = extensions::file_util::LoadExtension(
        path, ManifestLocation::kUnpacked,
        Extension::REQUIRE_MODERN_MANIFEST_VERSION |
            Extension::FOLLOW_SYMLINKS_ANYWHERE,
        &load_error);
    if (extension) {
      status = IsManageable(extension->manifest_version(),
                            extension->is_extension(), extension->is_theme(),
                            false)
                   ? "ok"
                   : "unsupportedManifest";
    }
  }

  void Disown() { owned_path_.clear(); }

  void Discard() {
    if (!owned_path_.empty()) {
      extensions::GetExtensionFileTaskRunner()->PostTask(
          FROM_HERE, base::BindOnce(&DeleteCopy, root_, owned_path_));
      Disown();
    }
  }

  std::atomic_bool cancelled = false;
  std::string_view status = "copyFailed";
  scoped_refptr<const Extension> extension;

 private:
  friend class base::RefCountedThreadSafe<Snapshot>;

  ~Snapshot() { Discard(); }

  const base::FilePath root_;
  base::FilePath owned_path_;
};

base::ListValue InstallWarnings(Profile* profile, const Extension& extension) {
  const auto permissions =
      extensions::util::GetInstallPromptPermissionSetForExtension(&extension,
                                                                  profile);
  const auto* provider = extensions::PermissionMessageProvider::Get();
  return Warnings(provider->GetPermissionMessages(
      provider->GetAllPermissionIDs(*permissions, extension.GetType())));
}

bool Matches(const Extension& expected, const Extension& loaded) {
  return loaded.location() == ManifestLocation::kUnpacked &&
         expected.path() == loaded.path() && expected.id() == loaded.id() &&
         expected.GetType() == loaded.GetType() &&
         expected.VersionString() == loaded.VersionString() &&
         *expected.manifest()->value() == *loaded.manifest()->value();
}

std::string_view CheckExtension(Profile* profile,
                                const Extension& extension,
                                bool installed) {
  if (!CanInstall(profile)) {
    return "forbidden";
  }
  const auto& id = extension.id();
  auto* system = ExtensionSystem::Get(profile);
  auto* prefs = ExtensionPrefs::Get(profile);
  const auto* current =
      ExtensionRegistry::Get(profile)->GetInstalledExtension(id);
  const auto record = prefs->GetInstalledExtensionInfo(id, true);
  if (prefs->GetDelayedInstallExtensionInfo(id) ||
      system->extension_service()->GetPendingExtensionUpdate(id) ||
      (current && (!installed || current != &extension)) ||
      (record && (!installed || record->extension_path != extension.path() ||
                  record->extension_location != ManifestLocation::kUnpacked))) {
    return "duplicate";
  }
  if (installed && (!current || !record || prefs->AllowFileAccess(id) ||
                    prefs->IsIncognitoEnabled(id))) {
    return "loadFailed";
  }
  auto* policy = system->management_policy();
  if (!policy->UserMayLoad(&extension) ||
      policy->MustRemainDisabled(&extension, nullptr) ||
      !policy->UserMayModifySettings(&extension, nullptr) ||
      policy->MustRemainInstalled(&extension, nullptr) ||
      policy->ShouldForceUninstall(&extension, nullptr)) {
    return "forbidden";
  }
  return "ok";
}

class Install : public base::SupportsUserData::Data {
 public:
  static Install* Get(Profile* profile) {
    return static_cast<Install*>(profile->GetUserData(kInstallKey));
  }

  Install(BrowserWindowInterface* browser,
          const base::FilePath& root,
          Finish finish)
      : profile_(browser->GetProfile()->GetWeakPtr()),
        window_(browser->GetWeakPtr()),
        copy_(base::MakeRefCounted<Snapshot>(root)),
        finish_(std::move(finish)) {
    close_ = browser->RegisterBrowserDidClose(
        base::BindRepeating(&Install::Closed, weak_factory_.GetWeakPtr()));
  }

  ~Install() override { copy_->cancelled = true; }

  bool busy() const { return phase_ != Phase::kReview; }

  void Start(const base::FilePath& path) {
    if (!extensions::GetExtensionFileTaskRunner()->PostTaskAndReply(
            FROM_HERE, base::BindOnce(&Snapshot::Prepare, copy_, path),
            base::BindOnce(&Install::Prepared, weak_factory_.GetWeakPtr()))) {
      End("copyFailed");
    }
  }

  void Use(BrowserWindowInterface* browser,
           const std::string& token,
           bool confirm,
           Finish finish) {
    if (window_.get() != browser || token_ != token) {
      std::move(finish).Run("expired", {});
      return;
    }
    token_.clear();
    expiry_.Stop();
    finish_ = std::move(finish);
    if (base::TimeTicks::Now() >= deadline_) {
      End("expired");
    } else if (!confirm) {
      End("ok");
    } else {
      CheckPolicy(true);
    }
  }

 private:
  enum class Phase { kCopying, kChecking, kReview, kLoading, kCommitting };

  void Remove() {
    if (profile_) {
      profile_->RemoveUserData(kInstallKey);
    }
  }

  void End(std::string_view status) {
    auto finish = std::move(finish_);
    Remove();
    std::move(finish).Run(status, {});
  }

  void Closed(BrowserWindowInterface*) {
    window_.reset();
    copy_->cancelled = true;
    if (phase_ == Phase::kReview || phase_ == Phase::kChecking) {
      Remove();
    } else if (phase_ == Phase::kLoading) {
      copy_->Discard();
    }
  }

  std::string_view Check(const Extension& extension, bool installed = false) {
    if (!window_ || window_->IsDeleteScheduled() || !Available(profile_.get()) ||
        window_->GetProfile() != profile_.get()) {
      return "unavailable";
    }
    const auto& root =
        ExtensionRegistrar::Get(profile_.get())->unpacked_install_directory();
    if (!IsDirectChild(root.value(), extension.path().value())) {
      return "unsafeFolder";
    }
    return CheckExtension(profile_.get(), extension, installed);
  }

  void Prepared() {
    if (copy_->status != "ok") {
      End(copy_->status);
      return;
    }
    CheckPolicy(false);
  }

  void CheckPolicy(bool confirm) {
    phase_ = Phase::kChecking;
    const auto status = Check(*copy_->extension);
    if (status != "ok") {
      End(status);
      return;
    }
    ExtensionSystem::Get(profile_.get())->management_policy()->UserMayInstall(
        copy_->extension, base::BindOnce(&Install::Checked,
                                         weak_factory_.GetWeakPtr(), confirm));
  }

  void Checked(bool confirm, extensions::ManagementPolicy::Decision decision) {
    const auto& extension = *copy_->extension;
    const auto status = Check(extension);
    if (!decision.allowed || status != "ok") {
      End(decision.allowed ? status : "forbidden");
      return;
    }
    if (confirm) {
      Load();
      return;
    }
    warnings_ = InstallWarnings(profile_.get(), extension);
    token_ = base::Uuid::GenerateRandomV4().AsLowercaseString();
    base::DictValue review;
    review.Set("token", token_);
    review.Set("name", extension.name());
    review.Set("version", extension.VersionString());
    review.Set("id", extension.id());
    review.Set("warnings", warnings_.Clone());
    phase_ = Phase::kReview;
    deadline_ = base::TimeTicks::Now() + kReviewLifetime;
    expiry_.Start(FROM_HERE, kReviewLifetime,
                  base::BindOnce(&Install::Remove, weak_factory_.GetWeakPtr()));
    std::move(finish_).Run("ok", std::move(review));
  }

  void Load() {
    phase_ = Phase::kLoading;
    auto installer = UnpackedInstaller::Create(profile_.get());
    installer->set_be_noisy_on_failure(false);
    installer->set_allow_file_access(false);
    installer->set_allow_incognito_access(false);
    installer->set_pre_install_check(base::BindOnce(
        [](base::WeakPtr<Install> install, const Extension& extension) {
          return install && install->BeforeCommit(extension);
        },
        weak_factory_.GetWeakPtr()));
    installer->set_completion_callback(
        base::BindOnce(&Install::Loaded, weak_factory_.GetWeakPtr()));
    installer->Load(copy_->extension->path());
  }

  bool BeforeCommit(const Extension& extension) {
    if (!Matches(*copy_->extension, extension)) {
      return false;
    }
    rejection_ = Check(extension);
    if (rejection_ != "ok") {
      return false;
    }
    if (InstallWarnings(profile_.get(), extension) != warnings_) {
      rejection_ = "loadFailed";
      return false;
    }
    phase_ = Phase::kCommitting;
    return true;
  }

  void Loaded(const Extension* extension,
              const base::FilePath& path,
              const std::u16string& error) {
    const auto& expected = *copy_->extension;
    if (!extension) {
      const auto status = Check(expected);
      End(status == "ok" ? rejection_ : status);
      return;
    }
    const auto status = Check(*extension, true);
    if (status == "ok" && error.empty() && path == expected.path() &&
        Matches(expected, *extension)) {
      copy_->Disown();
      End("ok");
      return;
    }
    if (profile_ && !profile_->ShutdownStarted() &&
        extension->path() == expected.path() &&
        extension->id() == expected.id()) {
      RollBack(*extension);
    }
    End(status == "ok" ? "loadFailed" : status);
  }

  void RollBack(const Extension& extension) {
    auto* profile = profile_.get();
    auto* prefs = ExtensionPrefs::Get(profile);
    auto* registry = ExtensionRegistry::Get(profile);
    const auto& id = extension.id();
    const auto* current = registry->GetInstalledExtension(id);
    const auto record = prefs->GetInstalledExtensionInfo(id, true);
    const auto delayed = prefs->GetDelayedInstallExtensionInfo(id);
    if (current && current->path() == extension.path()) {
      // A registered directory belongs to the registrar, even on policy denial.
      copy_->Disown();
    }
    if ((current && current != &extension) ||
        (record && record->extension_path != extension.path()) ||
        (delayed && delayed->extension_path != extension.path())) {
      return;
    }
    if (current) {
      ExtensionRegistrar::Get(profile)->UninstallExtension(
          id, extensions::UNINSTALL_REASON_INSTALL_CANCELED, nullptr);
    } else if (record || delayed) {
      if (delayed) {
        extensions::DelayedInstallManager::Get(profile)->Remove(id);
      }
      prefs->OnExtensionUninstalled(id, extension.location(), false);
    }
    profile->GetPrefs()->CommitPendingWrite();
  }

  base::WeakPtr<Profile> profile_;
  base::WeakPtr<BrowserWindowInterface> window_;
  scoped_refptr<Snapshot> copy_;
  Finish finish_;
  Phase phase_ = Phase::kCopying;
  std::string_view rejection_ = "loadFailed";
  base::ListValue warnings_;
  std::string token_;
  base::TimeTicks deadline_;
  base::OneShotTimer expiry_;
  base::CallbackListSubscription close_;
  base::WeakPtrFactory<Install> weak_factory_{this};
};

}  // namespace

bool DeveloperMode(Profile* profile) {
  return profile->GetPrefs()->GetBoolean(prefs::kExtensionsUIDeveloperMode);
}

bool CanChangeDeveloperMode(Profile* profile) {
  auto* connector = profile->GetProfilePolicyConnector();
  return connector && !connector->IsManaged() && !profile->IsChild() &&
         !profile->GetPrefs()->ReadOnly() &&
         !supervised_user::AreExtensionsPermissionsEnabled(profile) &&
         !profile->GetPrefs()->IsManagedPreference(
             prefs::kExtensionsUIDeveloperMode);
}

bool CanInstall(Profile* profile) {
  auto* management =
      extensions::ExtensionManagementFactory::GetForBrowserContext(profile);
  return DeveloperMode(profile) && CanChangeDeveloperMode(profile) &&
         management && !management->BlocklistedByDefault();
}

bool InstallBusy(Profile* profile) {
  const auto* install = Install::Get(profile);
  return install && install->busy();
}

void HandleInstall(BrowserWindowInterface* browser,
                   const base::DictValue& command,
                   std::string_view operation,
                   Finish finish) {
  auto* profile = browser->GetProfile();
  auto* install = Install::Get(profile);
  if (install && install->busy()) {
    std::move(finish).Run("busy", {});
    return;
  }
  const bool confirmed = command.FindBool("confirmed").value_or(false);
  if (operation != "reviewUnpacked") {
    const auto* token = command.FindString("token");
    const bool confirm = operation == "confirmInstall";
    if (!token || token->empty() || command.size() != (confirm ? 4u : 3u) ||
        (confirm && !confirmed)) {
      std::move(finish).Run("invalid", {});
    } else if (!install) {
      std::move(finish).Run("expired", {});
    } else {
      install->Use(browser, *token, confirm, std::move(finish));
    }
    return;
  }
  const auto* path = command.FindString("path");
  if (command.size() != 4 || !confirmed || !path || !IsDocumentDirectory(*path)) {
    std::move(finish).Run("invalid", {});
    return;
  }
  if (!CanInstall(profile)) {
    std::move(finish).Run("forbidden", {});
    return;
  }
  const auto& root =
      ExtensionRegistrar::Get(profile)->unpacked_install_directory();
  if (root != profile->GetPath().AppendASCII(
                  extensions::kUnpackedInstallDirectoryName) ||
      !IsCleanPath(root.value())) {
    std::move(finish).Run("unavailable", {});
    return;
  }
  // Replaces a review whose page went away, which also deletes its copy.
  profile->SetUserData(
      kInstallKey, std::make_unique<Install>(browser, root, std::move(finish)));
  Install::Get(profile)->Start(base::FilePath(*path));
}

}  // namespace chrome::phone_extensions
