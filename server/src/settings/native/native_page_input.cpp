#include "settings/native/native_page_voice_fields.h"
#include "settings/native/native_settings_pages.h"


#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Window.h"

#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <regex>

// partials/input.html + modules/input.ts (+ the input parts of config-sync.ts, shared.ts,
// credential-test.ts) and styles/modules/input.css.
namespace native_settings
{
namespace
{
using Microsoft::WRL::ComPtr;

constexpr float kUnbounded = 100000.0f;

bool HitSelf(msimeui::Window *window, const msimeui::Visual &visual, const POINT &point)
{
    return window && visual.HitTest(window->ClientPixelsToDips(point));
}

// ---------------------------------------------------------------------------------
// One-shot / repeating timers on the window thread (TIMERPROC, so the window's own
// WM_TIMER handling is not involved).
// ---------------------------------------------------------------------------------
class PageTimers
{
  public:
    static UINT_PTR Start(HWND hwnd, UINT ms, bool repeat, std::function<void()> callback)
    {
        const UINT_PTR id = next_++;
        entries_[id] = {hwnd, repeat, std::move(callback)};
        SetTimer(hwnd, id, ms, &PageTimers::Proc);
        return id;
    }

    static void Stop(UINT_PTR &id)
    {
        if (id == 0)
            return;
        auto it = entries_.find(id);
        if (it != entries_.end())
        {
            KillTimer(it->second.hwnd, id);
            entries_.erase(it);
        }
        id = 0;
    }

  private:
    struct Entry
    {
        HWND hwnd;
        bool repeat;
        std::function<void()> callback;
    };

    static void CALLBACK Proc(HWND hwnd, UINT, UINT_PTR id, DWORD)
    {
        auto it = entries_.find(id);
        if (it == entries_.end())
        {
            KillTimer(hwnd, id);
            return;
        }
        std::function<void()> callback = it->second.callback;
        if (!it->second.repeat)
        {
            KillTimer(hwnd, id);
            entries_.erase(it);
        }
        callback();
    }

    static inline UINT_PTR next_ = 0x7100;
    static inline std::map<UINT_PTR, Entry> entries_;
};

// ---------------------------------------------------------------------------------
// Inline text with differently styled runs: `<code>` in descriptions, the model name
// with its meta span and the 浏览器下载 link.
// ---------------------------------------------------------------------------------
struct Span
{
    std::wstring text;
    float size = kFontCaption;
    std::function<D2D1_COLOR_F()> color;
    std::wstring family;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    std::function<void()> onClick;
    float marginLeft = 0.0f;
};

class RichText : public msimeui::Visual
{
  public:
    RichText(float baseSize, float lineHeight, DWRITE_WORD_WRAPPING wrapping)
        : baseSize_(baseSize), lineHeight_(lineHeight), wrapping_(wrapping)
    {
    }

    void SetSpans(std::vector<Span> spans)
    {
        spans_ = std::move(spans);
        layout_.Reset();
        InvalidateMeasure();
        InvalidateVisual();
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        IDWriteTextLayout *layout = Layout(availableSize.width);
        if (!layout)
            return {};
        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        return {std::min(std::ceil(metrics.widthIncludingTrailingWhitespace), availableSize.width), metrics.height};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        ID2D1RenderTarget *target = dr.GetRenderTarget();
        IDWriteTextLayout *layout = Layout(bounds_.width);
        if (!target || !layout)
            return;
        UINT32 start = 0;
        for (size_t i = 0; i < spans_.size(); ++i)
        {
            const UINT32 length = static_cast<UINT32>(Text(i).size());
            const D2D1_COLOR_F color = spans_[i].color ? spans_[i].color() : CurrentPalette().text;
            if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(color))
                layout->SetDrawingEffect(brush, {start, length});
            layout->SetUnderline(static_cast<int>(i) == hovered_ && spans_[i].onClick, {start, length});
            start += length;
        }
        if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(CurrentPalette().text))
            target->DrawTextLayout(D2D1::Point2F(bounds_.x, bounds_.y), layout, brush,
                                   D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    }

    bool OnMouseMove(const POINT &point, WPARAM) override
    {
        const int span = SpanAt(point);
        if (span != hovered_)
        {
            hovered_ = span;
            InvalidateVisual();
        }
        return false;
    }

    void OnMouseLeave() override
    {
        if (hovered_ >= 0)
        {
            hovered_ = -1;
            InvalidateVisual();
        }
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = SpanAt(point);
        return pressed_ >= 0 && spans_[pressed_].onClick;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        const int span = SpanAt(point);
        const bool clicked = span >= 0 && span == pressed_ && spans_[span].onClick;
        pressed_ = -1;
        if (clicked)
            spans_[span].onClick();
        return clicked;
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, hovered_ >= 0 && spans_[hovered_].onClick ? IDC_HAND : IDC_ARROW);
    }

  private:
    // A margin-left becomes leading spaces' worth of advance via a narrow no-break space run.
    std::wstring Text(size_t i) const
    {
        return spans_[i].text;
    }

    int SpanAt(const POINT &point)
    {
        if (!window_ || !layout_)
            return -1;
        const PointF dip = window_->ClientPixelsToDips(point);
        BOOL trailing = FALSE;
        BOOL inside = FALSE;
        DWRITE_HIT_TEST_METRICS metrics{};
        layout_->HitTestPoint(dip.x - bounds_.x, dip.y - bounds_.y, &trailing, &inside, &metrics);
        if (!inside)
            return -1;
        UINT32 start = 0;
        for (size_t i = 0; i < spans_.size(); ++i)
        {
            const UINT32 length = static_cast<UINT32>(Text(i).size());
            if (metrics.textPosition >= start && metrics.textPosition < start + length)
                return static_cast<int>(i);
            start += length;
        }
        return -1;
    }

    IDWriteTextLayout *Layout(float maxWidth)
    {
        const float width = wrapping_ == DWRITE_WORD_WRAPPING_NO_WRAP ? kUnbounded : std::max(maxWidth, 1.0f);
        if (layout_ && width_ == width)
            return layout_.Get();
        layout_.Reset();
        width_ = width;
        IDWriteFactory *factory = DWriteFactory();
        if (!factory)
            return nullptr;
        std::wstring text;
        for (size_t i = 0; i < spans_.size(); ++i)
            text += Text(i);
        ComPtr<IDWriteTextFormat> format;
        if (FAILED(factory->CreateTextFormat(UiFontFamily().c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, baseSize_, L"zh-cn",
                                             format.GetAddressOf())))
            return nullptr;
        msimeui::ApplyUiFontFallback(factory, format.Get());
        if (FAILED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), width,
                                             kUnbounded, layout_.GetAddressOf())))
            return nullptr;
        layout_->SetWordWrapping(wrapping_);
        UINT32 start = 0;
        for (size_t i = 0; i < spans_.size(); ++i)
        {
            const DWRITE_TEXT_RANGE range = {start, static_cast<UINT32>(Text(i).size())};
            layout_->SetFontSize(spans_[i].size, range);
            layout_->SetFontWeight(spans_[i].weight, range);
            if (!spans_[i].family.empty())
                layout_->SetFontFamilyName(spans_[i].family.c_str(), range);
            start += range.length;
        }
        if (lineHeight_ > 0.0f)
        {
            DWRITE_LINE_METRICS line{};
            UINT32 count = 0;
            layout_->GetLineMetrics(&line, 1, &count);
            if (count > 0)
            {
                const float spacing = baseSize_ * lineHeight_;
                layout_->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, spacing,
                                        line.baseline + (spacing - line.height) * 0.5f);
            }
        }
        return layout_.Get();
    }

    float baseSize_ = kFontCaption;
    float lineHeight_ = 0.0f;
    DWRITE_WORD_WRAPPING wrapping_ = DWRITE_WORD_WRAPPING_WRAP;
    std::vector<Span> spans_;
    float width_ = -1.0f;
    ComPtr<IDWriteTextLayout> layout_;
    int hovered_ = -1;
    int pressed_ = -1;
};

std::function<D2D1_COLOR_F()> Muted()
{
    return [] { return CurrentPalette().textMuted; };
}

// `<code>` inside a 12px description: the default monospace font for zh-CN pages
// (NSimSun) at the inherited 12px.
Span Code(std::wstring text)
{
    Span span{std::move(text), kFontCaption, Muted(), L"NSimSun"};
    return span;
}

Span Plain(std::wstring text)
{
    return Span{std::move(text), kFontCaption, Muted()};
}

// ---------------------------------------------------------------------------------
// Small layout helpers
// ---------------------------------------------------------------------------------

// `.section-item-row`: padding 12px 0 with a 1px divider on top.
class ItemRow : public msimeui::Container
{
  public:
    ItemRow(VisualPtr child, bool last) : msimeui::Container(std::move(child)), last_(last)
    {
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        padding_ = {0.0f, 12.0f + CssBorder(), 0.0f, last_ ? 0.0f : 12.0f};
        return msimeui::Container::Measure(availableSize);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, CurrentPalette().divider);
        msimeui::Container::Render(dr);
    }

  private:
    bool last_ = false;
};

// border-top separated block (`.word-to-character-keys-row`: padding-top 16px).
class TopRuled : public msimeui::Container
{
  public:
    TopRuled(VisualPtr child, float paddingTop) : msimeui::Container(std::move(child)), paddingTop_(paddingTop)
    {
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        padding_ = {0.0f, paddingTop_ + CssBorder(), 0.0f, 0.0f};
        return msimeui::Container::Measure(availableSize);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, CurrentPalette().divider);
        msimeui::Container::Render(dr);
    }

  private:
    float paddingTop_ = 0.0f;
};

// Plain padded box.
VisualPtr Padded(VisualPtr child, Thickness padding)
{
    auto box = std::make_shared<msimeui::Container>(std::move(child));
    box->SetPadding(padding);
    return box;
}

// `opacity` without blocking input.
class OpacityBox : public msimeui::Container
{
  public:
    explicit OpacityBox(VisualPtr child) : msimeui::Container(std::move(child))
    {
    }

    void SetDimmed(bool dimmed)
    {
        if (dimmed_ == dimmed)
            return;
        dimmed_ = dimmed;
        InvalidateVisual();
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        if (!dimmed_)
        {
            msimeui::Container::Render(dr);
            return;
        }
        PushOpacity(dr, 0.45f);
        msimeui::Container::Render(dr);
        PopOpacity(dr);
    }

  private:
    bool dimmed_ = false;
};

// `.input-mode-options`: grid 1fr auto 1fr, gap 12px (the divider in the auto track is empty).
class TwoColumns : public msimeui::Panel
{
  public:
    TwoColumns(VisualPtr left, VisualPtr right)
    {
        AddChild(std::move(left));
        AddChild(std::move(right));
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        const float column = std::max((availableSize.width - 24.0f) * 0.5f, 0.0f);
        float height = 0.0f;
        for (const auto &child : children_)
            height = std::max(height, child->MeasureInLayout({column, availableSize.height}).height);
        height_ = height;
        return {availableSize.width, height};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        const float column = std::max((finalRect.width - 24.0f) * 0.5f, 0.0f);
        for (size_t i = 0; i < children_.size(); ++i)
        {
            const SizeF size = children_[i]->MeasureInLayout({column, finalRect.height});
            children_[i]->ArrangeInLayout({finalRect.x + static_cast<float>(i) * (column + 24.0f),
                                           finalRect.y + (finalRect.height - size.height) * 0.5f, size.width,
                                           size.height});
        }
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        for (const auto &child : children_)
            child->Render(dr);
    }

  private:
    float height_ = 0.0f;
};

// Title (+ description) where the title is a sub item (`.section-item-row .section-title`).
VisualPtr SubBlock(std::wstring title, std::wstring description, bool descriptionMargin = true)
{
    auto column = std::make_shared<Column>(0.0f);
    column->Add(MakeSubTitle(std::move(title), description));
    if (!description.empty())
    {
        auto desc = MakeDescription(std::move(description));
        if (!descriptionMargin)
            desc->SetMargin({0.0f, 0.0f, 0.0f, 0.0f});
        column->Add(desc);
    }
    return column;
}

std::shared_ptr<Label> Description(std::wstring text, float marginTop = 4.0f)
{
    auto label = MakeDescription(std::move(text));
    label->SetMargin({0.0f, marginTop, 0.0f, 0.0f});
    return label;
}

class GhostButton : public msimeui::Visual
{
  public:
    explicit GhostButton(std::wstring text) : text_(std::move(text))
    {
        SetMargin({0.0f, 2.0f, 0.0f, 0.0f});
    }

    void SetOnClick(std::function<void()> handler)
    {
        onClick_ = std::move(handler);
    }

    SizeF Measure(const SizeF &) override
    {
        return {MeasureTextWidth(text_, Style()) + 20.0f + CssBorder() * 2.0f, 30.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        if (hovered_)
            FillRounded(dr, bounds_, 6.0f, p.buttonSecondaryBg);
        StrokeRounded(dr, bounds_, 6.0f, p.border, 1.0f);
        DrawTextInRect(dr, text_, Style(), bounds_, hovered_ ? p.text : p.textMuted, true);
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = HitSelf(window_, *this, point);
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (HitSelf(window_, *this, point) && onClick_)
        {
            // A handler may tear down the visual that owns onClick_ while it runs.
            const auto handler = onClick_;
            handler();
        }
        return true;
    }

    void OnMouseEnter() override
    {
        hovered_ = true;
        InvalidateVisual();
    }

    void OnMouseLeave() override
    {
        hovered_ = false;
        pressed_ = false;
        InvalidateVisual();
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, IDC_HAND);
    }

  private:
    static TextStyle Style()
    {
        TextStyle style;
        style.size = kFontCaption;
        return style;
    }

    std::wstring text_;
    bool hovered_ = false;
    bool pressed_ = false;
    std::function<void()> onClick_;
};

// `.credential-test-button`: 12px system font, line-height 1.4, padding 4px 10px, 5px radius.
class TestButton : public msimeui::Visual
{
  public:
    explicit TestButton(std::wstring text) : idle_(text), text_(std::move(text))
    {
    }

    void SetOnClick(std::function<void()> handler)
    {
        onClick_ = std::move(handler);
    }

    void SetBusy(bool busy)
    {
        busy_ = busy;
        text_ = busy ? L"测试中…" : idle_;
        InvalidateMeasure();
        InvalidateVisual();
    }

    SizeF Measure(const SizeF &) override
    {
        const float width = std::max(64.0f, MeasureTextWidth(text_, Style()) + 20.0f + CssBorder() * 2.0f);
        return {width, kFontCaption * 1.4f + 8.0f + CssBorder() * 2.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        if (busy_)
            PushOpacity(dr, 0.65f);
        FillRounded(dr, bounds_, 5.0f, hovered_ && !busy_ ? p.buttonSecondaryHover : p.buttonSecondaryBg);
        StrokeRounded(dr, bounds_, 5.0f, p.controlBorder, 1.0f);
        DrawTextInRect(dr, text_, Style(), bounds_, p.buttonSecondaryText, true);
        if (busy_)
            PopOpacity(dr);
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = !busy_ && HitSelf(window_, *this, point);
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (HitSelf(window_, *this, point) && onClick_)
        {
            // A handler may tear down the visual that owns onClick_ while it runs.
            const auto handler = onClick_;
            handler();
        }
        return true;
    }

    void OnMouseEnter() override
    {
        hovered_ = true;
        InvalidateVisual();
    }

    void OnMouseLeave() override
    {
        hovered_ = false;
        pressed_ = false;
        InvalidateVisual();
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, busy_ ? IDC_WAIT : IDC_HAND);
    }

  private:
    static TextStyle Style()
    {
        TextStyle style = ControlStyle();
        style.size = kFontCaption;
        style.lineHeight = 1.4f;
        return style;
    }

    std::wstring idle_;
    std::wstring text_;
    bool busy_ = false;
    bool hovered_ = false;
    bool pressed_ = false;
    std::function<void()> onClick_;
};

// A label-less `<input type="radio">` in the model rows. Unlike `.radio-option` the page
// does not restyle it, so it is Chrome's own 13px radio (margin 3px 3px 0 5px) in the
// page's color scheme.
class BareRadio : public msimeui::Visual
{
  public:
    void SetOnSelected(std::function<void()> handler)
    {
        onSelected_ = std::move(handler);
    }

    void SetState(bool checked, bool disabled)
    {
        if (checked_ == checked && disabled_ == disabled)
            return;
        checked_ = checked;
        disabled_ = disabled;
        InvalidateVisual();
    }

    SizeF Measure(const SizeF &) override
    {
        return {5.0f + 13.0f + 3.0f, 3.0f + 13.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const bool light = CurrentPalette().light;
        // Chrome's form-control palette: accent #0075ff (light) / #99c8ff (dark).
        const D2D1_COLOR_F accent = light ? Hex(0x0075FF) : Hex(0x99C8FF);
        const D2D1_COLOR_F ring = light ? Hex(0x767676) : Hex(0x858585);
        const D2D1_COLOR_F fill = light ? Hex(0xFFFFFF) : Hex(0x3B3B3B);
        if (disabled_)
            PushOpacity(dr, 0.5f);
        const RectF box = {bounds_.x + 5.0f, bounds_.y + (bounds_.height - 16.0f) * 0.5f + 3.0f, 13.0f, 13.0f};
        FillRounded(dr, box, 6.5f, checked_ ? Over(WithAlpha(fill, 1.0f), CurrentPalette().chromeBg) : fill);
        StrokeRounded(dr, box, 6.5f, checked_ ? accent : ring, checked_ ? 1.5f : 1.0f);
        if (checked_)
            FillRounded(dr, {box.x + 3.5f, box.y + 3.5f, 6.0f, 6.0f}, 3.0f, accent);
        if (disabled_)
            PopOpacity(dr);
    }
    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = !disabled_ && HitSelf(window_, *this, point);
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (HitSelf(window_, *this, point) && !checked_ && onSelected_)
        {
            const auto handler = onSelected_;
            handler();
        }
        return true;
    }

  private:
    bool checked_ = false;
    bool disabled_ = false;
    bool pressed_ = false;
    std::function<void()> onSelected_;
};

// ---------------------------------------------------------------------------------
bool IsBusy(const std::string &state)
{
    return state == "downloading" || state == "importing";
}

bool UpdatePending(const Json *status)
{
    return status && status->is_object() && status->value("updatePending", false);
}

bool UpdateAvailable(const Json *status)
{
    return status && status->is_object() && status->value("updateAvailable", false);
}

std::wstring StatusText(const Json *status)
{
    if (UpdatePending(status))
        return L"新版本已下载，点「重启输入法」生效";
    const std::string state = status && status->is_object() ? status->value("state", std::string("absent")) : "absent";
    if (state == "ready")
        return UpdateAvailable(status) ? L"有新版本可用" : L"模型已就绪";
    if (state == "downloading")
    {
        const int progress =
            status->contains("progress") && (*status)["progress"].is_number() ? (*status)["progress"].get<int>() : 0;
        return L"下载中 " + std::to_wstring(progress) + L"%";
    }
    if (state == "importing")
        return L"导入并校验中…";
    if (state == "error")
    {
        std::string error = status->value("error", std::string());
        return L"下载失败：" + (error.empty() ? std::wstring(L"未知原因") : Widen(error));
    }
    return L"未下载";
}

std::string StateOf(const Json *status)
{
    return status && status->is_object() ? status->value("state", std::string("absent")) : "absent";
}

struct InputPage
{
    PageContext *context = nullptr;

    std::vector<std::shared_ptr<Hideable>> quanpinSections;

    // Word to character
    std::shared_ptr<RadioGroup> wordKeys = std::make_shared<RadioGroup>();
    std::shared_ptr<RadioOption> wordKeysBrackets;
    std::shared_ptr<RadioOption> wordKeysMinusEqual;
    std::shared_ptr<RadioGroup> punctuationLock = std::make_shared<RadioGroup>();

    // Fuzzy / smart punctuation
    std::vector<std::shared_ptr<Dimmable>> fuzzyRules;
    std::shared_ptr<Hideable> fuzzyHint;
    std::vector<std::shared_ptr<ToggleSwitch>> smartOptions;
    std::shared_ptr<Hideable> smartHint;
};


// Section card that can be hidden (`hidden` attribute) without leaving its margin behind.
std::shared_ptr<Hideable> AddHideableSection(PageBuilder &page, VisualPtr content, bool visible = true)
{
    auto section = std::make_shared<Section>(std::move(content));
    section->SetMargin({0.0f, 0.0f, 0.0f, 18.0f});
    auto box = std::make_shared<Hideable>(section, visible);
    page.AddRaw(box, 0.0f);
    return box;
}

// `.content-page-option`: column, margin-top 8px, items separated by .input-option-divider.
std::shared_ptr<Column> OptionList(const std::vector<VisualPtr> &items, float marginTop = 8.0f)
{
    auto column = std::make_shared<Column>(0.0f);
    column->SetMargin({0.0f, marginTop, 0.0f, 0.0f});
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (i > 0)
            column->Add(std::make_shared<Divider>(Divider::Kind::Option));
        column->Add(items[i]);
    }
    return column;
}

std::shared_ptr<RadioOption> PaddedRadio(std::shared_ptr<RadioOption> radio)
{
    radio->SetInnerPadding({4.0f, 8.0f, 4.0f, 8.0f});
    return radio;
}

std::shared_ptr<Label> DisabledHint()
{
    TextStyle style;
    style.size = kFontCaption;
    auto label = std::make_shared<Label>(L"开启总开关后生效", style, TextRole::Muted);
    label->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
    return label;
}

// `.toggle-section-details .section-header { padding: 2px 0 }`
VisualPtr DetailsRow(std::wstring title, std::wstring description, VisualPtr control)
{
    return Padded(
        std::make_shared<SettingRow>(SubBlock(std::move(title), std::move(description), false), std::move(control)),
        {0.0f, 2.0f, 0.0f, 2.0f});
}

// `.frequency-option-row { padding: 10px 0 }`
VisualPtr FrequencyRow(VisualPtr left, VisualPtr control)
{
    return Padded(std::make_shared<SettingRow>(std::move(left), std::move(control)), {0.0f, 10.0f, 0.0f, 10.0f});
}

// The expandable header (`.toggle-section-header`) with its master switch, and the details.
struct ToggleSection
{
    std::shared_ptr<Expander> expander;
    std::shared_ptr<Hideable> details;
};

ToggleSection MakeToggleSection(std::wstring title, VisualPtr detailsContent)
{
    ToggleSection section;
    section.expander = MakeExpander(std::move(title));
    detailsContent->SetMargin({18.0f, 4.0f, 0.0f, 0.0f});
    section.details = std::make_shared<Hideable>(detailsContent, false);
    BindExpander(section.expander, section.details);
    return section;
}
} // namespace

namespace
{
std::shared_ptr<Column> Col(std::initializer_list<VisualPtr> items, float gap = 0.0f)
{
    auto column = std::make_shared<Column>(gap);
    for (const auto &item : items)
        column->Add(item);
    return column;
}

std::shared_ptr<ToggleSwitch> Toggle(PageContext &context, const char *path)
{
    return BindToggle(context, path);
}

VisualPtr WithMarginTop(VisualPtr visual, float top)
{
    visual->SetMargin({0.0f, top, 0.0f, 0.0f});
    return visual;
}


VisualPtr ItemSetting(std::wstring title, std::wstring description, VisualPtr control, bool first, bool last)
{
    auto row = std::make_shared<ItemRow>(
        std::make_shared<SettingRow>(SubBlock(std::move(title), std::move(description)), std::move(control)), last);
    if (first)
        row->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
    return row;
}
} // namespace

VisualPtr BuildInputPage(PageContext &context)
{
    auto state = std::make_shared<InputPage>();
    state->context = &context;
    InputPage *s = state.get();
    SettingsModel *model = &context.model;
    HostServices *host = &context.host;
    PageBuilder page(L"输入");

    // ---- 候选词调频 ----
    // 调频方式与触发频次
    // 与线性调频步长三个方案共用，同一个配置项在三块里各有一个控件，改一处另外两处跟着变。
    // 触发频次只在调频开着时有用，线性调频步长只在线性调频下有用：两行随这一块自己的调频方式显隐，
    // 连同各自上面的分隔线一起收起。
    const auto frequencySection = [&context](std::wstring title, std::wstring description, const char *modePath) {
        Dropdown::Options frequency;
        frequency.minWidth = 110.0f;
        frequency.menuMinWidth = 110.0f;
        auto trigger = std::make_shared<Hideable>(
            Col({std::make_shared<Divider>(Divider::Kind::Option),
                 FrequencyRow(MakeSubTitle(L"触发频次(第几次上屏触发)"),
                              BindDropdown(context, "frequency_adjustment.trigger_count", NumberOptions(1, 6),
                                           frequency, ValueKind::Integer))}),
            false);
        auto step = std::make_shared<Hideable>(
            Col({std::make_shared<Divider>(Divider::Kind::Option),
                 FrequencyRow(MakeSubTitle(L"线性调频步长"),
                              BindDropdown(context, "frequency_adjustment.linear_step", NumberOptions(1, 6), frequency,
                                           ValueKind::Integer))}),
            false);
        const auto sync = [weakTrigger = std::weak_ptr<Hideable>(trigger),
                           weakStep = std::weak_ptr<Hideable>(step)](const std::string &mode) {
            if (auto box = weakTrigger.lock())
                box->SetVisible(!mode.empty() && mode != "disabled");
            if (auto box = weakStep.lock())
                box->SetVisible(mode == "linear");
        };
        auto mode = BindDropdown(context, modePath,
                                 Options({{"disabled", L"关闭"},
                                          {"pin", L"一次置顶"},
                                          {"halve", L"折半调频"},
                                          {"linear", L"线性调频"},
                                          {"promote", L"一次置前"}}),
                                 frequency, ValueKind::String, sync);
        context.OnConfig(
            [sync, model = &context.model, path = std::string(modePath)]() { sync(model->GetString(path)); });
        auto content = Col({FrequencyRow(MakeSubTitle(L"调频方式"), mode), trigger, step});
        content->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        return Col({MakeTitleBlock(std::move(title), std::move(description)), content});
    };
    const std::wstring pinyinFrequencyNote =
        L"选中非首选的候选后怎样调整它的位置；触发频次与线性调频步长共用同一组设置";

    // ---- 输入纠错 ----
    // 与模糊音同一种折叠标题，默认收起；它没有总开关，五个开关都在展开的内容里。
    {
        auto details = Col(
            {Description(
                 L"全拼输错时按误键类型给出纠正候选，默认关闭；开启后预编辑始终显示原始输入，纠正结果仅出现在候选中",
                 0.0f),
             ItemSetting(L"乱序纠错", L"相邻字母顺序打错时纠正，如 sahng → shang（上）；默认关闭",
                         Toggle(context, "quanpin.autocorrect_transposition"), true, false),
             ItemSetting(L"邻键纠错", L"误触相邻按键时纠正，如 shabg → shang（上）；默认关闭",
                         Toggle(context, "quanpin.autocorrect_neighbor"), false, false),
             ItemSetting(L"漏字纠错", L"漏敲一个字母时纠正，如 shng → shang（上）；默认关闭",
                         Toggle(context, "quanpin.autocorrect_deletion"), false, false),
             ItemSetting(L"多字纠错", L"多敲一个相邻按键时纠正，如 sjhang → shang（上）；默认关闭",
                         Toggle(context, "quanpin.autocorrect_insertion"), false, false),
             ItemSetting(L"显示纠错标记", L"纠错得到的候选末尾显示 * 号，便于和正常候选区分；不影响上屏文字",
                         Toggle(context, "quanpin.autocorrect_marker"), false, true)});
        auto section = MakeToggleSection(L"输入纠错", details);
        s->quanpinSections.push_back(AddHideableSection(page, Col({section.expander, section.details})));
    }

    // ---- 模糊音 ----
    {
        auto master = BindToggle(context, "input.fuzzy_pinyin");
        const std::vector<std::pair<const wchar_t *, const char *>> initialRules = {
            {L"z ⇄ zh", "fuzzy_z_zh"}, {L"c ⇄ ch", "fuzzy_c_ch"}, {L"s ⇄ sh", "fuzzy_s_sh"},
            {L"n ⇄ l", "fuzzy_n_l"},   {L"f ⇄ h", "fuzzy_f_h"},   {L"r ⇄ l", "fuzzy_r_l"}};
        const std::vector<std::pair<const wchar_t *, const char *>> finalRules = {{L"an ⇄ ang", "fuzzy_an_ang"},
                                                                                  {L"en ⇄ eng", "fuzzy_en_eng"},
                                                                                  {L"in ⇄ ing", "fuzzy_in_ing"},
                                                                                  {L"ian ⇄ iang", "fuzzy_ian_iang"},
                                                                                  {L"uan ⇄ uang", "fuzzy_uan_uang"}};
        std::vector<VisualPtr> initials;
        for (const auto &[label, key] : initialRules)
            initials.push_back(BindCheck(context, label, std::string("input.") + key));
        std::vector<VisualPtr> finals;
        for (const auto &[label, key] : finalRules)
            finals.push_back(BindCheck(context, label, std::string("input.") + key));
        auto initialList = OptionList(initials);
        auto finalList = OptionList(finals);
        s->fuzzyRules = {std::make_shared<Dimmable>(initialList), std::make_shared<Dimmable>(finalList)};
        s->fuzzyHint = std::make_shared<Hideable>(DisabledHint(), false);
        auto details = Col({Description(L"开启后两个读音互相匹配，如输入 zhang 也可命中 zang "
                                        L"开头的词。每页首个模糊音候选只在读音不同的字后显示正确拼写",
                                        0.0f),
                            Padded(MakeSubTitle(L"声母"), {0.0f, 2.0f, 0.0f, 2.0f}), s->fuzzyRules[0],
                            Padded(MakeSubTitle(L"韵母"), {0.0f, 2.0f, 0.0f, 2.0f}), s->fuzzyRules[1], s->fuzzyHint});
        auto section = MakeToggleSection(L"模糊音", details);
        s->quanpinSections.push_back(
            AddHideableSection(page, Col({std::make_shared<SettingRow>(section.expander, master), section.details})));
    }

    // ---- 全拼候选词调频 ----
    s->quanpinSections.push_back(AddHideableSection(
        page, frequencySection(L"全拼候选词调频", pinyinFrequencyNote, "frequency_adjustment.mode")));

    // ---- 以词定字 ----
    {
        s->wordKeysBrackets = PaddedRadio(s->wordKeys->Add(L"[ / ]", "brackets"));
        s->wordKeysMinusEqual = PaddedRadio(s->wordKeys->Add(L"- / =", "minus_equal"));
        s->wordKeys->SetValue("brackets");
        s->wordKeysMinusEqual->SetDisabled(true);
        s->wordKeys->SetOnChanged(
            [model](const std::string &value) { model->Update("input.word_to_character_keys", value); });
        auto keys = std::make_shared<TopRuled>(
            Col({MakeSubTitle(L"以词定字快捷键"), OptionList({s->wordKeysBrackets, s->wordKeysMinusEqual})}), 16.0f);
        keys->SetMargin({0.0f, 18.0f, 0.0f, 0.0f});
        page.AddSection(Col({MakeRow(L"以词定字", L"开启后，按所选键组的左键上屏高亮候选的首个汉字，右键上屏末个汉字",
                                     Toggle(context, "input.word_to_character")),
                             keys}));
    }

    page.AddSection(MakeRow(L"Esc 保留已选词",
                            L"造词时按 Esc 只清除还没选的拼音、保留已选的词，再按一次 Esc 整体取消（小狼毫风格）",
                            Toggle(context, "input.escape_keeps_selected_word")));

    // ---- 固定标点 ----
    {
        auto follow = PaddedRadio(s->punctuationLock->Add(L"跟随中英文状态", "follow"));
        auto chinese = PaddedRadio(s->punctuationLock->Add(L"始终使用中文标点", "chinese"));
        auto english = PaddedRadio(s->punctuationLock->Add(L"始终使用英文标点", "english"));
        s->punctuationLock->SetValue("follow");
        s->punctuationLock->SetOnChanged(
            [model](const std::string &value) { model->Update("input.punctuation_lock", value); });
        page.AddSection(Col({MakeTitle(L"固定标点"), Description(L"切换中英文时的标点形态，三者互斥"),
                             OptionList({follow, chinese, english})}));
    }

    // ---- 顿号自定义 ----
    {
        std::vector<VisualPtr> keys;
        for (auto &check : AtLeastOneChecks(context, {{L"\\ 反斜杠", "input.enumeration_comma_backslash"},
                                                      {L"/ 斜杠", "input.enumeration_comma_slash"}}))
            keys.push_back(check);
        page.AddSection(Col({MakeTitle(L"顿号自定义"),
                             Description(L"中文标点状态下用哪些键输出顿号「、」，至少保留一个；未勾选的键按原样输出"),
                             OptionList(keys)}));
    }

    // ---- 智能标点 ----
    {
        auto master = BindToggle(context, "input.smart_punctuation");
        auto option = [s, &context](const char *path) {
            auto toggle = BindToggle(context, path);
            s->smartOptions.push_back(toggle);
            return toggle;
        };
        s->smartHint = std::make_shared<Hideable>(DisabledHint(), false);
        auto details = Col({Description(L"中文标点模式下的标点自动转换", 0.0f),
                            DetailsRow(L"中文标点后按空格转换",
                                       L"。，！？；：、 以及单独出现的 “ ” 【 】 《 》 （ ） 转为对应英文标点",
                                       option("input.smart_punctuation_space_convert")),
                            DetailsRow(L"同键转回中文", L"转换或直出的英文标点，2 秒内再按同一标点键转回中文",
                                       option("input.smart_punctuation_repeat_to_chinese")),
                            DetailsRow(L"数字后直出", L"数字后输入 , . : 直接输出英文标点（如 3.14）",
                                       option("input.smart_punctuation_direct_digit")),
                            DetailsRow(L"字母后直出", L"字母后输入 , . : 直接输出英文标点",
                                       option("input.smart_punctuation_direct_letter")),
                            s->smartHint});
        auto section = MakeToggleSection(L"智能标点", details);
        page.AddSection(Col({std::make_shared<SettingRow>(section.expander, master), section.details}));
    }

    page.AddSection(MakeRow(L"成对标点自动补全", L"输入左侧符号时自动补全右侧符号，并将光标置于中间",
                            Toggle(context, "input.paired_punctuation")));
    page.AddSection(MakeRow(
        L"默认中英文", L"",
        BindDropdown(context, "input.default_ime_mode", Options({{"chinese", L"中文"}, {"english", L"英文"}}))));
    page.AddSection(MakeRow(
        L"中英文状态", L"",
        BindDropdown(context, "input.ime_mode_scope", Options({{"app", L"按应用记忆"}, {"global", L"全局统一"}}))));
    page.AddSection(MakeRow(
        L"简繁输入", L"",
        BindDropdown(context, "input.character_set", Options({{"simplified", L"简体"}, {"traditional", L"繁体"}}))));

    // ---- Snapshot -> page (config-sync.ts) ----
    context.OnConfig([s, state, model, host]() {
        (void)state;
        // 以词定字: a key pair that pages candidates cannot also pick characters.
        if (const Json *paging = model->Find("general.paging_brackets"); paging && paging->is_boolean())
            s->wordKeysBrackets->SetDisabled(paging->get<bool>());
        if (const Json *paging = model->Find("general.paging_minus_equal"); paging && paging->is_boolean())
            s->wordKeysMinusEqual->SetDisabled(paging->get<bool>());
        if (const Json *keys = model->Find("input.word_to_character_keys"); keys && keys->is_string())
            s->wordKeys->SetValue(keys->get<std::string>());
        const std::string lock = model->GetString("input.punctuation_lock");
        if (lock == "follow" || lock == "chinese" || lock == "english")
            s->punctuationLock->SetValue(lock);

        if (const Json *smart = model->Find("input.smart_punctuation"); smart && smart->is_boolean())
        {
            for (auto &toggle : s->smartOptions)
                toggle->SetDisabled(!smart->get<bool>());
            s->smartHint->SetVisible(!smart->get<bool>());
        }
        if (const Json *fuzzy = model->Find("input.fuzzy_pinyin"); fuzzy && fuzzy->is_boolean())
        {
            for (auto &rules : s->fuzzyRules)
                rules->SetDisabled(!fuzzy->get<bool>());
            s->fuzzyHint->SetVisible(!fuzzy->get<bool>());
        }
    });

    return page.Build();
}

} // namespace native_settings
