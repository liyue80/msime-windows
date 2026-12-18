#include "settings/native/native_page_help_widgets.h"

// partials/help-settings.html + modules/help-settings.ts. The default-IME, input method icon,
// game-compat and proxy blocks that used to follow the document now live on the advanced page
// (native_page_advanced.cpp).
namespace native_settings
{
namespace
{
TextStyle HelpParagraphStyle()
{
    // .help-simple-document p: 13px, line-height 1.8, --text-secondary
    return DocStyle(13.0f, DWRITE_FONT_WEIGHT_NORMAL, 1.8f, true);
}

} // namespace

VisualPtr BuildHelpPage(PageContext &context)
{
    PageBuilder page(L"帮助");
    page.SetTitleRole(TextRole::Secondary);
    SettingsModel *model = &context.model;
    const auto openUrl = [model](const std::string &url) { model->Post("openExternalUrl", Json(url)); };
    const auto secondary = []() { return CurrentPalette().textSecondary; };

    // .help-document.help-simple-document: padding 24px 28px 26px.
    {
        auto doc = std::make_shared<Column>(0.0f);
        const auto paragraph = [&](std::vector<RichParagraph::Run> runs, float marginTop) {
            auto p = std::make_shared<RichParagraph>(std::move(runs), HelpParagraphStyle(), secondary, openUrl);
            p->SetMaxWidth(780.0f);
            p->SetHorizontalAlignment(msimeui::HorizontalAlignment::Leading);
            p->SetMargin({0.0f, marginTop, 0.0f, 0.0f});
            doc->Add(p);
        };
        paragraph({{L"水杉输入法是一款 Windows 平台的中文输入法。目前支持 Windows11/Windows10 平台。", {}}}, 0.0f);
        paragraph({{L"完整的使用说明见 ", {}},
                   {L"Wiki", "https://github.com/metasequoiaime/msime-windows/wiki"},
                   {L"，遇到问题可以先查看 ", {}},
                   {L"常见问题（FAQ）", "https://github.com/metasequoiaime/msime-windows/wiki/FAQ"},
                   {L"。", {}}},
                  0.0f);
        const auto section = [&](const wchar_t *title, std::vector<const wchar_t *> texts) {
            auto heading = MakeTitle(title);
            heading->SetMargin({0.0f, 28.0f, 0.0f, 0.0f});
            doc->Add(heading);
            for (const wchar_t *text : texts)
                paragraph({{text, {}}}, 8.0f);
        };
        section(L"快速上手", {L"安装输入法后，可以使用 Win + Space 快捷键切换到水杉输入法。默认是全拼输入法。"});
        section(
            L"基本功能",
            {L"支持全拼输入，提供自动纠错、模糊拼音、字母词、繁体输出、标点与状态切换等功能。",
             L"语音识别在本机离线完成。模型、运行库和断句模型不随安装包分发，可在「语音输入」页下载，或在浏览器下载后导入；应用内下载较慢时可在「高级」页设置网络代理。",
             L"界面固定使用内置 Fluent 外观，明暗跟随 Windows 应用主题。更多功能欢迎自由探索~"});
        auto card = std::make_shared<PaddedSection>(doc, Thickness{28.0f, 24.0f, 28.0f, 26.0f});
        // .default-ime-section { margin-top: 24px } collapses with the 18px below.
        page.AddRaw(card, 24.0f);
    }

    return page.Build();
}
} // namespace native_settings
