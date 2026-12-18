#include "settings/native/native_page_help_widgets.h"

#include "msime_version.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Window.h"

#include <filesystem>
#include <string>

// 关于页：版本与文档链接。
namespace native_settings
{
namespace
{
constexpr char kWebsiteUrl[] = "https://msime.app/";
constexpr char kLicenseUrl[] = "https://github.com/metasequoiaime/MSIME-Windows/blob/main/LICENSE";
constexpr char kPrivacyUrl[] = "https://github.com/metasequoiaime/MSIME-Windows/blob/main/PRIVACY.md";
constexpr char kShownVersion[] = "v" MSIME_PRODUCT_VERSION;

// `.about-link-row`: min-height 66px with a hairline under every row but the last.
class AboutRow : public msimeui::Panel
{
    // 内容超出 66px 时上下各留的空白（DIP），和行内文字到分割线的视觉距离相当。
    static constexpr float kRowPaddingY = 12.0f;

  public:
    AboutRow(VisualPtr left, VisualPtr right, bool last) : left_(std::move(left)), right_(std::move(right)), last_(last)
    {
        AddChild(left_);
        if (right_)
            AddChild(right_);
    }

    void SetOnClick(std::function<void()> handler, std::shared_ptr<Label> title)
    {
        onClick_ = std::move(handler);
        title_ = std::move(title);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        rightSize_ = right_ ? right_->MeasureInLayout(availableSize) : SizeF{};
        leftSize_ = left_->MeasureInLayout(
            {std::max(availableSize.width - (right_ ? rightSize_.width + 20.0f : 0.0f), 0.0f), availableSize.height});
        const float border = last_ ? 0.0f : CssBorder();
        // 单行内容在 66px 里垂直居中；内容一多（状态文字、「立即安装」按钮）就按内容撑高，
        // 但上下各留 kRowPaddingY，不能贴着上一条分割线或压到下一条上。
        const float content = std::max(leftSize_.height, rightSize_.height) + kRowPaddingY * 2.0f;
        return {availableSize.width, std::max(66.0f, content + border)};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        const float border = last_ ? 0.0f : CssBorder();
        const float height = finalRect.height - border;
        left_->ArrangeInLayout(
            {finalRect.x, finalRect.y + (height - leftSize_.height) * 0.5f, leftSize_.width, leftSize_.height});
        if (right_)
            right_->ArrangeInLayout({finalRect.x + finalRect.width - rightSize_.width,
                                     finalRect.y + (height - rightSize_.height) * 0.5f, rightSize_.width,
                                     rightSize_.height});
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        if (title_)
        {
            // 颜色在这里取，换主题时也跟得上；但只在真的变了才设。Label::SetColor 每次都会
            // InvalidateVisual，在 Render 里无条件调用会让窗口刚画完又被标脏，陷入每秒上千帧
            // 的重绘循环——WM_PAINT 优先于 WM_TIMER，整个设置窗口的计时器都会因此饿死。
            const D2D1_COLOR_F color = hovered_ ? CurrentPalette().accentStrong : CurrentPalette().text;
            if (!titleColorSet_ || color.r != titleColor_.r || color.g != titleColor_.g || color.b != titleColor_.b ||
                color.a != titleColor_.a)
            {
                titleColor_ = color;
                titleColorSet_ = true;
                title_->SetColor(color);
            }
        }
        left_->Render(dr);
        if (right_)
            right_->Render(dr);
        if (!last_)
        {
            const float border = CssBorder();
            FillRect(dr, {bounds_.x, bounds_.y + bounds_.height - border, bounds_.width, border},
                     CurrentPalette().border);
        }
    }

    msimeui::Visual *FindVisualAt(const PointF &point) override
    {
        if (onClick_)
            return HitTest(point) ? this : nullptr;
        return msimeui::Panel::FindVisualAt(point);
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = onClick_ && window_ && HitTest(window_->ClientPixelsToDips(point));
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (window_ && HitTest(window_->ClientPixelsToDips(point)) && onClick_)
        {
            // A handler that closes the dialog destroys this row and onClick_ mid-call.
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
        return LoadCursor(nullptr, onClick_ ? IDC_HAND : IDC_ARROW);
    }

  private:
    VisualPtr left_;
    VisualPtr right_;
    bool last_ = false;
    SizeF leftSize_ = {};
    SizeF rightSize_ = {};
    std::function<void()> onClick_;
    std::shared_ptr<Label> title_;
    // 上一次给标题设的颜色，见 Render。
    D2D1_COLOR_F titleColor_ = {};
    bool titleColorSet_ = false;
    bool hovered_ = false;
    bool pressed_ = false;
};

// `.about-mark`: 52px tile with the 32px logo.
class AboutMark : public msimeui::Visual
{
  public:
    SizeF Measure(const SizeF &) override
    {
        return {52.0f, 52.0f};
    }
    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }
    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, 11.0f, p.surfaceSunken);
        StrokeRounded(dr, bounds_, 11.0f, p.border, 1.0f);
        logo_.Arrange({bounds_.x + 10.0f, bounds_.y + 10.0f, 32.0f, 32.0f});
        logo_.Render(dr);
    }

  private:
    BitmapImage logo_{AssetPath(L"msime.png"), 32.0f, 32.0f};
};

} // namespace

VisualPtr BuildAboutPage(PageContext &context)
{
    PageBuilder page(L"关于");
    page.SetTitleRole(TextRole::Secondary);
    SettingsModel *model = &context.model;
    const auto openUrl = [model](const std::string &url) { model->Post("openExternalUrl", Json(url)); };

    auto heroRow = std::make_shared<Row>(20.0f);
    heroRow->Add(std::make_shared<AboutMark>());
    heroRow->Add(MakeDocumentHero(L"METASEQUOIA IME", L"水杉 IME", L"为现代 Windows 桌面体验打造的开放中文输入法。"),
                 1.0f);
    page.AddRaw(std::make_shared<PaddedSection>(heroRow, Thickness{28.0f, 26.0f, 28.0f, 26.0f}));

    auto links = std::make_shared<Column>(0.0f);
    {
        auto left = std::make_shared<Column>(0.0f);
        left->Add(MakeLabel(L"当前版本", DocStyle(13.0f, DWRITE_FONT_WEIGHT_MEDIUM), TextRole::Primary));
        auto version = MakeLabel(Widen(kShownVersion), DocStyle(12.0f), TextRole::Muted);
        version->SetMargin({0.0f, 5.0f, 0.0f, 0.0f});
        left->Add(version);
        links->Add(std::make_shared<AboutRow>(left, nullptr, false));
    }
    struct Link
    {
        const wchar_t *title;
        const wchar_t *detail;
        const char *url;
    };
    const Link documents[] = {
        {L"官网 ", L"msime.app", kWebsiteUrl},
        {L"开源许可协议", nullptr, kLicenseUrl},
        {L"隐私政策", nullptr, kPrivacyUrl},
    };
    for (size_t i = 0; i < std::size(documents); ++i)
    {
        auto title = MakeLabel(documents[i].title, DocStyle(13.0f, DWRITE_FONT_WEIGHT_MEDIUM), TextRole::Primary);
        auto titleRow = std::make_shared<Row>(8.0f);
        titleRow->SetAlign(Row::Align::End);
        titleRow->Add(title);
        if (documents[i].detail)
            titleRow->Add(MakeLabel(documents[i].detail, DocStyle(12.0f), TextRole::Muted));
        auto arrow = MakeLabel(L"↗", DocStyle(16.0f), TextRole::Muted);
        auto row = std::make_shared<AboutRow>(titleRow, arrow, i + 1 == std::size(documents));
        const std::string url = documents[i].url;
        row->SetOnClick([openUrl, url]() { openUrl(url); }, title);
        links->Add(row);
    }
    page.AddRaw(std::make_shared<PaddedSection>(links, Thickness{24.0f, 0.0f, 24.0f, 0.0f}));
    return page.Build();
}
} // namespace native_settings
