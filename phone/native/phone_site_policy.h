// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_PHONE_SITE_POLICY_H_
#define CHROME_BROWSER_PHONE_SITE_POLICY_H_

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/content_settings/host_content_settings_map_factory.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/ohos/phone_extension_policy.h"
#include "components/content_settings/core/browser/host_content_settings_map.h"
#include "components/embedder_support/user_agent_utils.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "ui/gfx/geometry/rect.h"

namespace phone_sites {

inline constexpr char kNarrowWindow[] = "desktop_site.window_setting";
// Desktop view per screen form: bit 0 is a single screen, 1 a double and 2 a
// triple one. Without kByScreen the default applies to every form.
inline constexpr char kDesktopScreens[] = "desktop_site.phone_screens";
inline constexpr char kScreenForm[] = "desktop_site.phone_screen_form";
inline constexpr int kByScreen = 8;
inline constexpr int kTripleScreen = 2;
inline constexpr auto kDesktop = ContentSettingsType::REQUEST_DESKTOP_SITE;

inline bool IsWebStore(const GURL& url) {
  return chrome::phone_extensions::IsWebStore(url.scheme(), url.host());
}

inline ContentSettingsPattern DesktopPattern(const ContentSettingsPattern& host,
                                             bool include_subdomains) {
  if (include_subdomains) {
    auto domain = ContentSettingsPattern::ToDomainWildcardPattern(host);
    if (domain.IsValid()) {
      return domain;
    }
  }
  return ContentSettingsPattern::ToHostOnlyPattern(host);
}

// Match Android DesktopSiteUtils. A toolbar choice applies to the registrable
// domain (or an exact IP/localhost), replacing any more specific host rule.
inline bool SetDesktop(Profile* profile, const GURL& url, bool desktop) {
  if (IsWebStore(url)) {
    return false;
  }
  auto* map = HostContentSettingsMapFactory::GetForProfile(profile);
  content_settings::SettingInfo info;
  map->GetContentSetting(url, url, kDesktop, &info);
  if (!url.SchemeIsHTTPOrHTTPS() ||
      info.source != content_settings::SettingSource::kUser) {
    return false;
  }
  const auto host = ContentSettingsPattern::FromString(url.host());
  if (!host.IsValid() || host.MatchesAllHosts()) {
    return false;
  }
  const auto domain = DesktopPattern(host, true);
  const auto any = ContentSettingsPattern::Wildcard();
  if (host != domain) {
    map->SetContentSettingCustomScope(host, any, kDesktop, CONTENT_SETTING_DEFAULT);
  }
  ContentSetting value = desktop ? CONTENT_SETTING_ALLOW : CONTENT_SETTING_BLOCK;
  if (map->GetDefaultContentSetting(kDesktop, nullptr) == value &&
      !profile->GetPrefs()->GetBoolean(kNarrowWindow) &&
      !(profile->GetPrefs()->GetInteger(kDesktopScreens) & kByScreen) &&
      !profile->IsOffTheRecord()) {
    value = CONTENT_SETTING_DEFAULT;
  }
  map->SetContentSettingCustomScope(domain, any, kDesktop, value);
  return true;
}

inline blink::UserAgentOverride DesktopAgent() {
  blink::UserAgentOverride agent;
  agent.ua_string_override =
      "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) " +
      embedder_support::GetProductAndVersion() + " Safari/537.36";
  auto hints = embedder_support::GetUserAgentMetadata();
  hints.platform = "Linux";
  hints.mobile = false;
  hints.model.clear();
  hints.architecture = "x86";
  hints.bitness = "64";
  hints.platform_version.clear();
  hints.form_factors = {"Desktop"};
  agent.ua_metadata_override = std::move(hints);
  return agent;
}

// Attach before the tab's first load, including restored/background tabs.
// In Android the Java tab and the native observer share these duties. OHOS
// must select the UA and client hints here for both navigation initiators.
class Navigation final : public base::SupportsUserData::Data,
                         public content::WebContentsObserver {
 public:
  explicit Navigation(content::WebContents* contents)
      : content::WebContentsObserver(contents) {}

  static void Attach(content::WebContents* contents) {
    static constexpr char key = 0;
    if (base::CommandLine::ForCurrentProcess()->HasSwitch("ohos-phone-ui")) {
      contents->SetUserData(&key, std::make_unique<Navigation>(contents));
    }
  }

  void DidStartNavigation(content::NavigationHandle* handle) override {
    if (!handle->IsInOutermostMainFrame() || handle->IsSameDocument() ||
        !handle->GetURL().SchemeIsHTTPOrHTTPS()) {
      return;
    }
    const bool desktop = UseDesktop(handle->GetURL());
    if (desktop) {
      web_contents()->SetUserAgentOverride(DesktopAgent(), false);
    }
    handle->SetIsOverridingUserAgent(desktop);
  }

  void DidFinishNavigation(content::NavigationHandle* handle) override {
    if (handle->HasCommitted() && handle->IsInPrimaryMainFrame() &&
        !handle->IsSameDocument()) {
      const auto* entry = web_contents()->GetController().GetLastCommittedEntry();
      const bool desktop = entry && entry->GetIsOverridingUserAgent();
      if (desktop != last_desktop_) {
        last_desktop_ = desktop;
        web_contents()->OnWebPreferencesChanged();
      }
      // The user agent is fixed once a navigation starts. Load the store again
      // when a redirect led to it.
      if (!desktop && !handle->IsErrorPage() && IsWebStore(handle->GetURL())) {
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
            FROM_HERE,
            base::BindOnce(
                [](base::WeakPtr<content::WebContents> contents) {
                  if (contents && IsWebStore(contents->GetLastCommittedURL())) {
                    contents->GetController().Reload(content::ReloadType::NORMAL,
                                                     false);
                  }
                },
                web_contents()->GetWeakPtr()));
      }
    }
  }

 private:
  bool UseDesktop(const GURL& url) const {
    if (IsWebStore(url)) {
      return true;
    }
    auto* profile = Profile::FromBrowserContext(web_contents()->GetBrowserContext());
    auto* map = HostContentSettingsMapFactory::GetForProfile(profile);
    content_settings::SettingInfo info;
    bool desktop = map->GetContentSetting(url, url, kDesktop, &info) ==
                   CONTENT_SETTING_ALLOW;
    if (!info.primary_pattern.MatchesAllHosts()) {
      return desktop;
    }
    auto* prefs = profile->GetPrefs();
    if (desktop && prefs->GetBoolean(kNarrowWindow)) {
      const int width = web_contents()->GetContainerBounds().width();
      desktop = width <= 0 || width >= 600;
    } else if (!desktop &&
               info.source == content_settings::SettingSource::kUser) {
      const int screens = prefs->GetInteger(kDesktopScreens);
      desktop = (screens & kByScreen) &&
                (screens & (1 << prefs->GetInteger(kScreenForm)));
    }
    return desktop;
  }

  bool last_desktop_ = false;
};

}  // namespace phone_sites

#endif  // CHROME_BROWSER_PHONE_SITE_POLICY_H_
