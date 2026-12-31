// Run with c++ -std=c++20 -fsyntax-only phone/tests/extension_policy.cc
#include "../native/phone_extension_policy.h"

namespace {
using chrome::phone_extensions::CanToggle;
using chrome::phone_extensions::FitsCopyLimits;
using chrome::phone_extensions::IsDirectChild;
using chrome::phone_extensions::IsDocumentDirectory;
using chrome::phone_extensions::IsExtensionId;
using chrome::phone_extensions::IsManageable;
using chrome::phone_extensions::IsWebStore;

static_assert(IsWebStore("https", "chromewebstore.google.com"));
static_assert(!IsWebStore("http", "chromewebstore.google.com"));
static_assert(!IsWebStore("https", "sub.chromewebstore.google.com"));
static_assert(!IsWebStore("https", "evil-chromewebstore.google.com"));
static_assert(!IsWebStore("https", "chromewebstore.google.com."));
static_assert(!IsWebStore("https", "chrome.google.com"));
constexpr std::string_view authority = "chromewebstore.google.com:8443";
static_assert(!IsWebStore("https", authority));
static_assert(IsWebStore("https", authority.substr(0, authority.find(':'))));

static_assert(IsDocumentDirectory("/storage/Users/currentUser/我的扩展"));
static_assert(IsDocumentDirectory("/storage/Users/100/Download/test"));
static_assert(!IsDocumentDirectory("/storage/Users/100"));
static_assert(!IsDocumentDirectory("/storage/Users/100/"));
static_assert(!IsDocumentDirectory("/storage/Users/other/dir"));
static_assert(!IsDocumentDirectory("/storage/Users//dir"));
static_assert(!IsDocumentDirectory("/storage/Users/100/../dir"));
static_assert(!IsDocumentDirectory("/storage/Users/100/dir/."));
static_assert(!IsDocumentDirectory("/storage/Users/100/a//b"));
static_assert(!IsDocumentDirectory("/storage/Users/100/a\\b"));
static_assert(!IsDocumentDirectory("/storage/Users/100/a\nb"));
static_assert(!IsDocumentDirectory(
    std::string_view("/storage/Users/100/a\0b", 22)));
static_assert(!IsDocumentDirectory("/data/storage/Users/100/dir"));
static_assert(IsDirectChild("/root/unpacked", "/root/unpacked/phone-123"));
static_assert(!IsDirectChild("", "/root"));
static_assert(!IsDirectChild("/root", "/root"));
static_assert(!IsDirectChild("/root", "/root/"));
static_assert(!IsDirectChild("/root", "/root2/dir"));
static_assert(!IsDirectChild("/root", "/root/.."));
static_assert(!IsDirectChild("/root", "/root/dir/nested"));
static_assert(!IsDirectChild("/root/..", "/root/../dir"));
constexpr uint64_t limit = 256 * 1024 * 1024;
static_assert(FitsCopyLimits(10000, limit - 1, 1));
static_assert(FitsCopyLimits(10000, limit, 0));
static_assert(!FitsCopyLimits(10001, 0, 0));
static_assert(!FitsCopyLimits(1, limit, 1));
static_assert(!FitsCopyLimits(1, limit + 1, 0));
static_assert(!FitsCopyLimits(1, 1, UINT64_MAX));
static_assert(IsManageable(3, true, false, false));
static_assert(!IsManageable(2, true, false, false));
static_assert(!IsManageable(3, false, false, false));
static_assert(!IsManageable(3, true, true, false));
static_assert(!IsManageable(3, true, false, true));
static_assert(IsExtensionId("abcdefghijklmnopabcdefghijklmnop"));
static_assert(!IsExtensionId("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaz"));
static_assert(CanToggle("enabled", true, false, false, false));
static_assert(!CanToggle("enabled", true, true, false, false));
static_assert(CanToggle("disabled", true, false, false, true));
static_assert(!CanToggle("disabled", true, false, false, false));
static_assert(!CanToggle("terminated", true, false, false, false));
static_assert(!CanToggle("terminated", true, false, true, false));
}  // namespace
