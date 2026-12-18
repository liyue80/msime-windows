#include "settings/native/native_page_voice_fields.h"
#include "settings/native/native_settings_pages.h"

#include <algorithm>
#include <map>
#include <utility>
#include <vector>

namespace native_settings
{
using namespace voice_fields;

namespace
{

VisualPtr BasicRow(VisualPtr left, VisualPtr right, float minHeight = 44.0f, float paddingY = 5.0f)
{
    auto row = std::make_shared<Row>(0.0f);
    row->SetJustify(Row::Justify::SpaceBetween);
    row->Add(std::move(left));
    if (right)
        row->Add(std::move(right));
    return std::make_shared<MinHeight>(row, minHeight, Thickness{0.0f, paddingY, 0.0f, paddingY});
}

std::shared_ptr<Label> RowText(std::wstring text, std::wstring searchDescription = {})
{
    auto label = std::make_shared<Label>(text, BodyStyle());
    IndexSettingTitle(label, std::move(text), std::move(searchDescription));
    return label;
}

std::shared_ptr<Label> SectionDescription(std::wstring text)
{
    auto label = MakeDescription(std::move(text));
    label->SetMargin({0.0f, -6.0f, 0.0f, 16.0f});
    return label;
}

std::shared_ptr<Label> Heading(std::wstring text)
{
    auto title = MakeTitle(std::move(text));
    title->SetMargin({0.0f, 0.0f, 0.0f, 12.0f});
    return title;
}

Dropdown::Options GridDropdown()
{
    Dropdown::Options options;
    options.matchToggleWidth = true;
    options.minWidth = 0.0f;
    options.paddingRight = 12.0f;
    options.weight = DWRITE_FONT_WEIGHT_MEDIUM;
    return options;
}

std::shared_ptr<Dropdown> MakeGridDropdown(std::vector<DropdownOption> options)
{
    auto dropdown = std::make_shared<Dropdown>(std::move(options), GridDropdown());
    dropdown->SetHeight(40.0f);
    return dropdown;
}

struct VoicePage : std::enable_shared_from_this<VoicePage>
{
    explicit VoicePage(PageContext &context) : context(context)
    {
    }

    PageContext &context;
    int localWrites = 0;

    std::shared_ptr<ToggleSwitch> enabled;
    std::shared_ptr<ToggleSwitch> soundMaster;
    std::shared_ptr<ToggleSwitch> startSound;
    std::shared_ptr<ToggleSwitch> endSound;
    std::shared_ptr<Hideable> soundDetails;

    std::shared_ptr<Dropdown> localModelDropdown;
    std::shared_ptr<Label> localModelInfo;
    std::shared_ptr<Label> localStatus;
    std::shared_ptr<Button> localDownload;
    std::shared_ptr<Button> localImport;
    std::shared_ptr<Hideable> localImportBox;
    std::shared_ptr<Hideable> localDeleteBox;
    std::map<std::string, Json> localCatalog;
    std::vector<std::string> localOrder;
    std::string localModel;
    std::string localModelUrl;
    std::string localRuntimeUrl;
    std::string localVadUrl;
    std::shared_ptr<Hideable> localVadLinkBox;
    bool localPollPending = false;

    void Write(const std::string &path, Json value)
    {
        ++localWrites;
        context.model.Update(path, std::move(value));
        --localWrites;
    }

    static bool IsLocalBusy(const std::string &state)
    {
        return state == "downloading" || state == "extracting" || state == "importing";
    }

    const Json *LocalStatusOf(const std::string &id) const
    {
        const Json *statuses = context.model.Find("voice_input.local_asr_status");
        if (!statuses || !statuses->is_object() || !statuses->contains(id))
            return nullptr;
        return &(*statuses)[id];
    }

    static std::wstring LocalStatusText(const Json *status)
    {
        const std::string state = status && status->is_object() ? status->value("state", std::string()) : "";
        if (state == "ready")
            return L"模型已就绪，可以离线识别";
        if (state == "downloading")
            return L"下载中 " + std::to_wstring(status->value("progress", 0)) + L"%";
        if (state == "extracting")
            return L"校验并解压中…";
        if (state == "importing")
            return L"导入并校验中…";
        if (state == "error")
        {
            const std::string error = status->value("error", std::string());
            return L"失败：" + (error.empty() ? std::wstring(L"未知原因") : Widen(error));
        }
        const std::string detail = status && status->is_object() ? status->value("detail", std::string()) : "";
        return detail.empty() ? L"未下载" : L"未就绪：" + Widen(detail) + L"，点「下载」补齐";
    }

    void UpdateLocalRow()
    {
        const auto found = localCatalog.find(localModel);
        if (found == localCatalog.end())
        {
            localModelInfo->SetText(L"");
            localStatus->SetText(L"请选择一个模型");
            localDownload->SetDisabled(true);
            localImport->SetDisabled(true);
            localDeleteBox->SetVisible(false);
            return;
        }
        const Json &entry = found->second;
        std::wstring info = Widen(entry.value("description", std::string()));
        static constexpr std::pair<const char *, const wchar_t *> kMeta[] = {
            {"sizeHint", L"下载 "}, {"memoryHint", L"运行时内存 "}, {"license", L"许可 "}};
        for (const auto &[key, label] : kMeta)
        {
            const std::string part = entry.value(key, std::string());
            if (!part.empty())
                info += L"；" + std::wstring(label) + Widen(part);
        }
        localModelInfo->SetText(info);
        localModelUrl = entry.value("url", std::string());
        localVadLinkBox->SetVisible(entry.value("needsVad", false));

        bool anyBusy = false;
        if (const Json *statuses = context.model.Find("voice_input.local_asr_status");
            statuses && statuses->is_object())
        {
            for (const auto &item : statuses->items())
                anyBusy = anyBusy || IsLocalBusy(item.value().value("state", std::string()));
        }
        const Json *status = LocalStatusOf(localModel);
        const std::string state = status && status->is_object() ? status->value("state", std::string()) : "";
        const bool installed = status && status->is_object() && status->value("modelInstalled", false);
        localStatus->SetText(LocalStatusText(status));
        localDownload->SetDisabled(state == "ready" || anyBusy);
        localImport->SetDisabled(anyBusy);
        localImportBox->SetVisible(state != "ready");
        localDeleteBox->SetVisible(installed && !IsLocalBusy(state));
        if (anyBusy && !localPollPending)
        {
            localPollPending = true;
            std::weak_ptr<VoicePage> weak = weak_from_this();
            SetTimeout(2000, [weak]() {
                if (auto page = weak.lock())
                {
                    page->localPollPending = false;
                    page->context.model.Post("localAsrModelStatusRequest");
                    page->UpdateLocalRow();
                }
            });
        }
    }

    void SyncLocal()
    {
        const SettingsModel &model = context.model;
        if (localOrder.empty())
        {
            if (const Json *catalog = model.Find("voice_input.local_asr_catalog"); catalog && catalog->is_array())
            {
                std::vector<DropdownOption> options;
                for (const Json &entry : *catalog)
                {
                    if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string())
                        continue;
                    const std::string id = entry["id"].get<std::string>();
                    localCatalog[id] = entry;
                    localOrder.push_back(id);
                    options.push_back({Widen(entry.value("title", id)), id, false, {}});
                }
                if (!options.empty())
                    localModelDropdown->SetOptions(std::move(options));
            }
        }
        localRuntimeUrl = model.GetString("voice_input.local_asr_runtime_url");
        localVadUrl = model.GetString("voice_input.local_asr_vad_url");
        localModel = model.GetString("voice_input.local_asr_model");
        if (localCatalog.count(localModel))
            localModelDropdown->SetValue(localModel);
        else if (!localOrder.empty())
            localModelDropdown->SetValue(localOrder.front());
        if (!localCatalog.count(localModel) && !localOrder.empty())
            localModel = localOrder.front();
        UpdateLocalRow();
    }

    void PersistLocalModel()
    {
        if (context.model.GetString("voice_input.local_asr_model") != localModel)
            Write("voice_input.local_asr_model", localModel);
    }

    VisualPtr BuildLocalBlock()
    {
        auto column = std::make_shared<Column>(0.0f);
        column->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
        column->Add(MakeDescription(
            L"在本机离线识别：录音不离开这台电脑，不需要令牌（Token），也不产生费用。模型与语音识别运行库"
            L"（约 7 MB）都不随安装包分发，点「下载」时缺什么补什么；需要断句的模型还会下载约 0.6 MB 的"
            L" silero_vad.onnx 断句模型。应用内下载较慢时，可以用下面的链接在浏览器里下好，再点「导入」逐个选中；"
            L"也可以在「高级」页设置网络代理。模型首次使用要载入几秒，闲置几分钟后自动释放内存。"));

        auto grid = std::make_shared<FormGrid>();
        localModelDropdown = MakeGridDropdown({});
        localModelDropdown->SetOnChanged([this](size_t, const DropdownOption &option) {
            localModel = option.value;
            Write("voice_input.local_asr_model", option.value);
            UpdateLocalRow();
        });
        grid->Add(std::make_shared<Field>(L"本机模型", localModelDropdown));
        grid->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        column->Add(grid);

        localModelInfo = MakeDescription(L"");
        localModelInfo->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        column->Add(localModelInfo);

        SettingsModel *model = &context.model;
        localStatus = std::make_shared<Label>(L"未下载", BodyStyle());
        localDownload = std::make_shared<Button>(L"下载", ButtonKind::Secondary);
        localDownload->SetOnClick([this, model]() {
            PersistLocalModel();
            model->Post("localAsrModelDownload", Json{{"modelId", localModel}});
        });
        localImport = std::make_shared<Button>(L"导入", ButtonKind::Secondary);
        localImport->SetOnClick([this, model]() {
            PersistLocalModel();
            model->Post("localAsrModelImport", Json{{"modelId", localModel}});
        });
        localImportBox = std::make_shared<Hideable>(localImport, true);
        auto remove = std::make_shared<Button>(L"删除", ButtonKind::Secondary);
        remove->SetOnClick([this, model]() {
            const std::string id = localModel;
            const auto found = localCatalog.find(id);
            const std::wstring title =
                found != localCatalog.end() ? Widen(found->second.value("title", id)) : Widen(id);
            context.host.Confirm(L"删除本地语音模型“" + title + L"”？之后需要重新下载。", [model, id](bool confirmed) {
                if (confirmed)
                    model->Post("localAsrModelDelete", Json{{"modelId", id}});
            });
        });
        localDeleteBox = std::make_shared<Hideable>(remove, false);
        auto actions = std::make_shared<Row>(8.0f);
        actions->Add(localDownload);
        actions->Add(localImportBox);
        actions->Add(localDeleteBox);
        auto statusRow = std::make_shared<Row>(12.0f);
        statusRow->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        statusRow->Add(localStatus, 1.0f);
        statusRow->Add(actions);
        column->Add(statusRow);

        auto link = [model](const wchar_t *text, std::string *url) {
            auto label = std::make_shared<Label>(text, CaptionStyle(), TextRole::Accent);
            label->SetOnClick([model, url]() {
                if (!url->empty())
                    model->Post("openExternalUrl", *url);
            });
            return label;
        };
        auto links = std::make_shared<Row>(14.0f);
        links->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        links->Add(std::make_shared<Label>(L"浏览器下载：", CaptionStyle(), TextRole::Muted));
        links->Add(link(L"模型压缩包", &localModelUrl));
        links->Add(link(L"运行库压缩包", &localRuntimeUrl));
        localVadLinkBox = std::make_shared<Hideable>(link(L"silero_vad.onnx", &localVadUrl), true);
        links->Add(localVadLinkBox);
        column->Add(links);
        return column;
    }

    void Sync()
    {
        if (localWrites > 0)
            return;
        const SettingsModel &model = context.model;
        enabled->SetChecked(model.GetBool("voice_input.enabled"));
        const Json *start = model.Find("voice_input.start_sound");
        const Json *end = model.Find("voice_input.end_sound");
        const Json *legacy = model.Find("voice_input.notification_sound");
        auto boolOf = [legacy](const Json *value, std::shared_ptr<ToggleSwitch> &toggle) {
            if (value && value->is_boolean())
                toggle->SetChecked(value->get<bool>());
            else if (legacy && legacy->is_boolean())
                toggle->SetChecked(legacy->get<bool>());
        };
        boolOf(start, startSound);
        boolOf(end, endSound);
        soundMaster->SetChecked(startSound->IsChecked() || endSound->IsChecked());
        SyncLocal();
    }

    VisualPtr Build()
    {
        PageBuilder page(L"语音输入");
        auto self = shared_from_this();
        std::weak_ptr<VoicePage> weak = self;

        enabled = std::make_shared<ToggleSwitch>(false);
        enabled->SetOnChanged([this](bool on) { Write("voice_input.voice_input", on); });
        page.AddSection(MakeRows({MakeRow(L"启用语音输入", L"在右键菜单中点击“语音输入”开始或停止录音", enabled)}));

        {
            auto expander = std::make_shared<PlainExpander>(L"录音提示音", BodyStyle());
            IndexSettingTitle(expander, L"录音提示音");
            soundMaster = std::make_shared<ToggleSwitch>(true);
            startSound = std::make_shared<ToggleSwitch>(true);
            endSound = std::make_shared<ToggleSwitch>(true);
            soundMaster->SetOnChanged([this](bool on) {
                startSound->SetChecked(on);
                endSound->SetChecked(on);
                Write("voice_input.start_sound", on);
                Write("voice_input.end_sound", on);
            });
            startSound->SetOnChanged([this](bool on) {
                Write("voice_input.start_sound", on);
                soundMaster->SetChecked(startSound->IsChecked() || endSound->IsChecked());
            });
            endSound->SetOnChanged([this](bool on) {
                Write("voice_input.end_sound", on);
                soundMaster->SetChecked(startSound->IsChecked() || endSound->IsChecked());
            });
            auto details = std::make_shared<Column>(0.0f);
            details->Add(BasicRow(RowText(L"开始录音时播放"), startSound, 38.0f, 2.0f));
            details->Add(BasicRow(RowText(L"结束录音时播放"), endSound, 38.0f, 2.0f));
            details->SetMargin({18.0f, 4.0f, 0.0f, 0.0f});
            soundDetails = std::make_shared<Hideable>(details, false);
            expander->SetOnToggled([this](bool expanded) { soundDetails->SetVisible(expanded); });
            auto column = std::make_shared<Column>(0.0f);
            column->Add(BasicRow(expander, soundMaster));
            column->Add(soundDetails);
            page.AddSection(column);
        }

        page.AddSection(
            MakeRows({MakeRow(L"录音时静音其他声音", L"录音期间暂时关闭系统中其他应用的播放声音，结束后自动恢复",
                              BindToggle(context, "voice_input.mute_system_audio"))}));

        {
            auto column = std::make_shared<Column>(0.0f);
            column->SetMargin({-24.0f, -20.0f, -24.0f, -20.0f});
            auto heading = std::make_shared<Column>(0.0f);
            heading->SetPadding({22.0f, 18.0f, 22.0f, 18.0f});
            heading->Add(MakeTitle(L"语音输入快捷键"));
            heading->Add(MakeDescription(L"勾选启用对应快捷键；长按快捷键松开后停止录音，录音时按 Space 可锁定"));
            column->Add(heading);
            auto options = std::make_shared<Column>(0.0f);
            options->SetPadding({24.0f, 0.0f, 24.0f, 4.0f});
            options->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
            const std::pair<const wchar_t *, const char *> hotkeys[] = {
                {L"RAlt（长按录音）", "voice_input.hotkey_ralt"},
                {L"Ctrl + Win（长按录音）", "voice_input.hotkey_ctrl_win"},
                {L"RCtrl + RAlt（长按录音）", "voice_input.hotkey_rctrl_ralt"},
                {L"长按快捷键 + Space（锁定录音）", "voice_input.hotkey_hold_space_lock"},
                {L"Ctrl + F9（开始 / 停止录音）", "voice_input.hotkey_ctrl_f9"},
            };
            for (size_t i = 0; i < std::size(hotkeys); ++i)
            {
                if (i > 0)
                    options->Add(std::make_shared<Divider>(Divider::Kind::Option));
                options->Add(BindCheck(context, hotkeys[i].first, hotkeys[i].second));
            }
            column->Add(options);
            page.AddSection(column);
        }

        {
            auto column = std::make_shared<Column>(0.0f);
            column->Add(Heading(L"本机语音识别"));
            column->Add(SectionDescription(L"语音识别在本机离线完成，不上传录音或识别文本。"));
            column->Add(BuildLocalBlock());
            page.AddSection(column);
        }

        {
            auto column = std::make_shared<Column>(0.0f);
            column->Add(Heading(L"基础设置"));
            Dropdown::Options narrow;
            narrow.minWidth = 132.0f;
            narrow.matchToggleWidth = true;
            column->Add(BasicRow(RowText(L"识别语言"),
                                 BindDropdown(context, "voice_input.language",
                                              Options({{"zh-cn", L"简体中文"}, {"en", L"English"}, {"auto", L"自动"}}),
                                              narrow)));
            column->Add(BasicRow(
                RowText(L"识别结果上屏方式"),
                BindDropdown(context, "voice_input.commit_mode",
                             Options({{"tsf", L"文本服务框架上屏"}, {"sendinput", L"SendInput"}, {"ctrl_v", L"Ctrl+V 上屏"}}),
                             narrow)));
            column->Add(
                BasicRow(RowText(L"流式行内预编辑"), BindToggle(context, "voice_input.stream_inline_preedit")));
            column->Add(SectionDescription(
                L"本机模型识别时，已识别文字直接显示在输入框中，松开录音键后上屏。仅文本服务框架上屏方式生效。"));
            page.AddSection(column);
        }

        context.OnConfig([weak]() {
            if (auto page = weak.lock())
                page->Sync();
        });
        return page.Build();
    }
};

std::vector<std::shared_ptr<VoicePage>> &KeepAlive()
{
    static std::vector<std::shared_ptr<VoicePage>> pages;
    return pages;
}
} // namespace

VisualPtr BuildVoicePage(PageContext &context)
{
    auto page = std::make_shared<VoicePage>(context);
    KeepAlive().push_back(page);
    return page->Build();
}
} // namespace native_settings
