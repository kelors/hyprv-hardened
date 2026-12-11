#pragma once
// HyprV Hardnd: user-interface translation (English source strings, French
// table). English text stays the source of truth in the code; TR() returns
// the French text when the app runs in French and a translation exists,
// otherwise the English text unchanged.

#include <string>
#include <initializer_list>
#include <winrt/Windows.Foundation.h>

namespace hyprv::i18n
{
    // 0 = follow the Windows display language, 1 = English, 2 = French.
    // Call once at startup (before any UI is built); a change in Settings
    // takes effect after a restart.
    void SetPreference(int pref);
    bool IsFrench();

    // Translate an English UI string (returns the input when untranslated).
    const wchar_t* Tr(const wchar_t* en);

    // Translate every static text of a XAML tree (TextBlock text, button
    // content, headers, tooltips, placeholders, menu items, dialog titles
    // and buttons...). Safe to call more than once.
    void TranslateTree(winrt::Windows::Foundation::IInspectable const& root);
}

// Short global alias used at UI call sites.
inline const wchar_t* TR(const wchar_t* en) { return hyprv::i18n::Tr(en); }
