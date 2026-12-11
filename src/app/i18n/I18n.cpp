#include "I18n.h"

#include <windows.h>
#undef GetCurrentTime   // clashes with Storyboard::GetCurrentTime (see pch.h)

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>

#include <atomic>
#include <string_view>
#include <unordered_map>

namespace hyprv::i18n
{
    namespace
    {
        std::atomic<int> g_pref{ 0 };

        struct Entry { const wchar_t* en; const wchar_t* fr; };
        // Generated from the translation list (see i18n/fr.inc header).
        const Entry kFrench[] = {
#include "fr.inc"
        };

        const std::unordered_map<std::wstring_view, const wchar_t*>& Table()
        {
            static const auto table = [] {
                std::unordered_map<std::wstring_view, const wchar_t*> m;
                m.reserve(sizeof(kFrench) / sizeof(kFrench[0]));
                for (auto const& e : kFrench) m.emplace(e.en, e.fr);
                return m;
            }();
            return table;
        }

        bool WindowsIsFrench()
        {
            return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_FRENCH;
        }
    }

    void SetPreference(int pref) { g_pref = (pref >= 0 && pref <= 2) ? pref : 0; }

    bool IsFrench()
    {
        const int p = g_pref.load();
        if (p == 1) return false;
        if (p == 2) return true;
        return WindowsIsFrench();
    }

    const wchar_t* Tr(const wchar_t* en)
    {
        if (!en || !*en || !IsFrench()) return en;
        auto const& t = Table();
        auto it = t.find(std::wstring_view{ en });
        return it == t.end() ? en : it->second;
    }

    // ---- XAML tree translation ---------------------------------------------
    namespace
    {
        using namespace winrt;
        using namespace winrt::Microsoft::UI::Xaml;
        using namespace winrt::Microsoft::UI::Xaml::Controls;
        using winrt::Windows::Foundation::IInspectable;

        // Boxed string -> translated boxed string (nullptr if not a string or
        // no translation).
        IInspectable TrBoxed(IInspectable const& v)
        {
            if (!v) return nullptr;
            auto pv = v.try_as<winrt::Windows::Foundation::IPropertyValue>();
            if (!pv || pv.Type() != winrt::Windows::Foundation::PropertyType::String) return nullptr;
            hstring s = pv.GetString();
            const wchar_t* t = Tr(s.c_str());
            if (t == s.c_str()) return nullptr;
            return box_value(hstring{ t });
        }

        hstring TrStr(hstring const& s)
        {
            const wchar_t* t = Tr(s.c_str());
            return t == s.c_str() ? s : hstring{ t };
        }

        void Walk(IInspectable const& o, int depth);

        void WalkFlyout(winrt::Microsoft::UI::Xaml::Controls::Primitives::FlyoutBase const& fb, int depth)
        {
            if (!fb) return;
            if (auto mf = fb.try_as<MenuFlyout>())
            {
                for (auto const& item : mf.Items()) Walk(item, depth + 1);
            }
            else if (auto f = fb.try_as<Flyout>())
            {
                Walk(f.Content(), depth + 1);
            }
        }

        void Walk(IInspectable const& o, int depth)
        {
            if (!o || depth > 80) return;

            // Menu items (not UIElements of the visual tree).
            if (auto sub = o.try_as<MenuFlyoutSubItem>())
            {
                sub.Text(TrStr(sub.Text()));
                for (auto const& i : sub.Items()) Walk(i, depth + 1);
                return;
            }
            if (auto mi = o.try_as<MenuFlyoutItem>())   // includes ToggleMenuFlyoutItem
            {
                mi.Text(TrStr(mi.Text()));
                return;
            }

            auto dobj = o.try_as<DependencyObject>();
            if (!dobj) return;

            if (auto tip = ToolTipService::GetToolTip(dobj))
            {
                if (auto t = TrBoxed(tip)) ToolTipService::SetToolTip(dobj, t);
                else if (auto tt = tip.try_as<ToolTip>())
                {
                    if (auto c = TrBoxed(tt.Content())) tt.Content(c);
                }
            }
            if (auto ue = o.try_as<UIElement>())
                WalkFlyout(ue.ContextFlyout(), depth);

            if (auto tb = o.try_as<TextBlock>()) { tb.Text(TrStr(tb.Text())); return; }
            if (auto tbx = o.try_as<TextBox>())
            {
                if (auto h = TrBoxed(tbx.Header())) tbx.Header(h);
                tbx.PlaceholderText(TrStr(tbx.PlaceholderText()));
                return;
            }
            if (auto nb = o.try_as<NumberBox>())
            {
                if (auto h = TrBoxed(nb.Header())) nb.Header(h);
                nb.PlaceholderText(TrStr(nb.PlaceholderText()));
                return;
            }
            if (auto pb = o.try_as<PasswordBox>())
            {
                if (auto h = TrBoxed(pb.Header())) pb.Header(h);
                pb.PlaceholderText(TrStr(pb.PlaceholderText()));
                return;
            }
            if (auto ts = o.try_as<ToggleSwitch>())
            {
                if (auto h = TrBoxed(ts.Header())) ts.Header(h);
                if (auto h = TrBoxed(ts.OnContent())) ts.OnContent(h);
                if (auto h = TrBoxed(ts.OffContent())) ts.OffContent(h);
                return;
            }
            if (auto sl = o.try_as<Slider>())
            {
                if (auto h = TrBoxed(sl.Header())) sl.Header(h);
                return;
            }
            if (auto cb = o.try_as<ComboBox>())
            {
                if (auto h = TrBoxed(cb.Header())) cb.Header(h);
                cb.PlaceholderText(TrStr(cb.PlaceholderText()));
                // Only ComboBoxItem elements: plain string items can be read
                // back by code as data (e.g. switch names), so they're left alone.
                for (auto const& i : cb.Items())
                    if (i.try_as<ComboBoxItem>()) Walk(i, depth + 1);
                return;
            }
            if (auto rb = o.try_as<RadioButtons>())
            {
                if (auto h = TrBoxed(rb.Header())) rb.Header(h);
                for (auto const& i : rb.Items())
                    if (i.try_as<DependencyObject>()) Walk(i, depth + 1);
                return;
            }
            if (auto ib = o.try_as<InfoBar>())
            {
                ib.Title(TrStr(ib.Title()));
                ib.Message(TrStr(ib.Message()));
                Walk(ib.ActionButton(), depth + 1);
                Walk(ib.Content(), depth + 1);
                return;
            }
            if (auto tv = o.try_as<TabView>())
            {
                Walk(tv.TabStripHeader(), depth + 1);
                Walk(tv.TabStripFooter(), depth + 1);
                for (auto const& i : tv.TabItems()) Walk(i, depth + 1);
                return;
            }
            if (auto ti = o.try_as<TabViewItem>())
            {
                if (auto h = TrBoxed(ti.Header())) ti.Header(h);
                Walk(ti.Content(), depth + 1);
                return;
            }
            if (auto ex = o.try_as<Expander>())
            {
                if (auto h = TrBoxed(ex.Header())) ex.Header(h); else Walk(ex.Header(), depth + 1);
                Walk(ex.Content(), depth + 1);
                return;
            }
            if (auto dlg = o.try_as<ContentDialog>())
            {
                if (auto t = TrBoxed(dlg.Title())) dlg.Title(t); else Walk(dlg.Title(), depth + 1);
                dlg.PrimaryButtonText(TrStr(dlg.PrimaryButtonText()));
                dlg.SecondaryButtonText(TrStr(dlg.SecondaryButtonText()));
                dlg.CloseButtonText(TrStr(dlg.CloseButtonText()));
                // falls through to ContentControl for the content
            }
            if (auto btn = o.try_as<Button>())
                WalkFlyout(btn.Flyout(), depth);
            if (auto cc = o.try_as<ContentControl>())   // Button, CheckBox, ScrollViewer, ListViewItem...
            {
                if (auto c = TrBoxed(cc.Content())) cc.Content(c);
                else Walk(cc.Content(), depth + 1);
                return;
            }
            if (auto uc = o.try_as<UserControl>()) { Walk(uc.Content(), depth + 1); return; }
            if (auto bd = o.try_as<Border>()) { Walk(bd.Child(), depth + 1); return; }
            if (auto ic = o.try_as<ItemsControl>())     // ListView, ItemsControl...
            {
                for (auto const& i : ic.Items())
                    if (i.try_as<DependencyObject>()) Walk(i, depth + 1);
                return;
            }
            if (auto pn = o.try_as<Panel>())            // Grid, StackPanel, ...
            {
                for (auto const& c : pn.Children()) Walk(c, depth + 1);
                return;
            }
        }
    }

    void TranslateTree(winrt::Windows::Foundation::IInspectable const& root)
    {
        if (!IsFrench()) return;
        try { Walk(root, 0); }
        catch (...) { /* translation is cosmetic: never break the UI for it */ }
    }
}
