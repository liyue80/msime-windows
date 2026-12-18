// 升级时以安装包出厂模板为骨架重建用户配置：模板合并、凭证兜底重放、损坏配置的留证与抢救，
// 以及旧 ACP 乱码目录的配置找回。
#include "config/ime_config_internal.h"
#include <fmt/xchar.h>
#include <Windows.h>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace ime_config_detail;

namespace
{
// 这些键改过出厂默认值，但新默认只给新装用户：老用户的值哪怕仍等于旧默认，也是他一直在用的行为
// （语音、横竖排……），升级时按「没动过就跟随新默认」翻掉，等于替他改了设置。
// 以后改模板里某个已有键的默认值、又不想推给老用户时，把键加进这里。
bool KeepsPreviousDefaultOnUpgrade(const std::string &assignment_id)
{
    static const std::set<std::string> kIds = {
        MakeTomlAssignmentId("input", "default_ime_mode"),
        MakeTomlAssignmentId("voice_input", "voice_input"),
    };
    return kIds.count(assignment_id) != 0;
}

// 以新模板为骨架（注释、分节顺序、新增项都来自新版），只把用户改过的值填回去。
std::string MergeTomlIntoTemplate(const std::string &template_text, std::map<std::string, std::string> user_values,
                                  const std::map<std::string, std::string> &baseline_values)
{
    // 顿号自定义加 / 时，老配置里没有这个键：升级用户保持原来只有 \ 出顿号，/ 默认开只给新装用户。
    const auto enumeration_comma_slash_id = MakeTomlAssignmentId("input", "enumeration_comma_slash");
    if (!user_values.empty() && user_values.find(enumeration_comma_slash_id) == user_values.end())
    {
        user_values[enumeration_comma_slash_id] = "false";
    }
    // DR Dict 释义从候选窗改为弹窗时，跟随原来的开关。
    const auto inherit = [&user_values](const std::string &section, const std::string &key,
                                        const std::string &from_section, const std::string &from_key) {
        const auto id = MakeTomlAssignmentId(section, key);
        const auto from = user_values.find(MakeTomlAssignmentId(from_section, from_key));
        if (from != user_values.end() && user_values.find(id) == user_values.end())
            user_values[id] = from->second;
    };
    inherit("dr_dict", "english_popup", "dr_dict", "english_brief");
    struct ValuePatch
    {
        size_t begin;
        size_t end;
        std::string value;
    };
    std::vector<ValuePatch> patches;

    ForEachTomlAssignment(template_text, [&](const std::string &section, const std::string &key, size_t value_begin,
                                             size_t value_end) {
        const std::string id = MakeTomlAssignmentId(section, key);
        const auto user = user_values.find(id);
        if (user == user_values.end())
        {
            return;
        }
        // 仍等于上一版默认值，说明用户没动过这一项，让新版默认值生效；只给新装用户的默认值除外。
        const auto baseline = baseline_values.find(id);
        if (baseline != baseline_values.end() && baseline->second == user->second && !KeepsPreviousDefaultOnUpgrade(id))
        {
            return;
        }
        patches.push_back({value_begin, value_end, user->second});
    });

    std::string merged = template_text;
    for (auto patch = patches.rbegin(); patch != patches.rend(); ++patch)
    {
        merged.replace(patch->begin, patch->end - patch->begin, patch->value);
    }
    return merged;
}

std::filesystem::path AcpDecodedUtf8Path(const std::filesystem::path &wide_path)
{
    try
    {
        return std::filesystem::path(wide_path.u8string());
    }
    catch (...)
    {
        return {};
    }
}

// 把一份解析不过的 config.toml 原样留证到 config.toml.corrupt-<时间戳>，方便事后排查到底是什么
// 字符破坏了 TOML，也给用户一个手工找回的机会。备份失败不影响后续流程。
void BackupCorruptConfig(const std::string &corrupt_text)
{
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const std::wstring name = fmt::format(L"config.toml.corrupt-{:04}{:02}{:02}-{:02}{:02}{:02}", now.wYear, now.wMonth,
                                          now.wDay, now.wHour, now.wMinute, now.wSecond);
    WriteFileBytes(g_config_path.parent_path() / name, corrupt_text);
}
} // namespace

namespace ime_config_detail
{
void RecoverLegacyAcpMangledConfig()
{
    const std::filesystem::path data_dir = g_config_path.parent_path();
    const std::filesystem::path mangled_dir = AcpDecodedUtf8Path(data_dir);
    if (mangled_dir.empty() || mangled_dir == data_dir)
    {
        return;
    }

    const std::filesystem::path mangled_config = mangled_dir / L"config.toml";
    std::error_code error;
    if (!std::filesystem::is_regular_file(mangled_config, error))
    {
        return;
    }

    const std::string mangled_text = ReadFileText(mangled_config);
    if (!TomlTextIsParseable(mangled_text))
    {
        return;
    }

    ConfigFileLock lock;
    if (!lock)
    {
        return;
    }

    const std::string real_text = ReadFileText(g_config_path);
    const std::string template_text = ReadFileText(data_dir / kConfigTemplateFileName);
    const bool real_unusable = !TomlTextIsParseable(real_text);
    const bool real_is_stock = !template_text.empty() && real_text == template_text;
    const bool real_never_saved = !std::filesystem::is_regular_file(data_dir / kConfigBaselineFileName, error);
    if (!real_unusable && !real_is_stock && !real_never_saved)
    {
        return;
    }

    if (!WriteFileTextAtomically(g_config_path, mangled_text))
    {
        return;
    }

    const std::filesystem::path mangled_baseline = mangled_dir / kConfigBaselineFileName;
    if (std::filesystem::is_regular_file(mangled_baseline, error))
    {
        const std::string baseline_text = ReadFileText(mangled_baseline);
        if (!baseline_text.empty())
        {
            WriteFileTextAtomically(data_dir / kConfigBaselineFileName, baseline_text);
        }
    }
}

void SyncConfigWithInstalledTemplate()
{
    const std::filesystem::path data_dir = g_config_path.parent_path();
    const std::filesystem::path template_path = data_dir / kConfigTemplateFileName;
    const std::string template_text = ReadFileText(template_path);
    if (template_text.empty())
    {
        return;
    }

    ConfigFileLock lock;
    if (!lock)
    {
        return;
    }

    const std::filesystem::path baseline_path = data_dir / kConfigBaselineFileName;
    std::error_code exists_error;
    const bool config_exists = std::filesystem::is_regular_file(g_config_path, exists_error);
    const auto config_size =
        config_exists ? std::filesystem::file_size(g_config_path, exists_error) : std::uintmax_t{0};
    const std::string user_text = ReadFileText(g_config_path);
    if (!TomlTextIsParseable(user_text))
    {
        if (config_exists && config_size > 0 && user_text.empty())
        {
            // 文件在、非空，却读出空串：多半是读取失败而非真的空，绝不能拿模板覆盖。
            return;
        }
        // 走到这里：config.toml 存在、非空，但解析不过（上次写入被打断留下半截文件，或某个值里混入了
        // 破坏 TOML 的字符）。旧逻辑直接拿模板覆盖，等于把用户全部配置——尤其是 API token——清零，
        // 这正是「更新后 token 又要重填」的根因。改为：先备份坏文件留证，再逐行抢救出可识别的赋值重放
        // 到新模板上；即便整体抢救结果仍解析不过，也只回退到「模板 + 重放凭证」，保住最难重填的 token。
        if (config_exists && config_size > 0)
        {
            BackupCorruptConfig(user_text);
            const std::map<std::string, std::string> salvaged_values = ParseTomlAssignments(user_text);
            const std::string salvaged = MergeTomlIntoTemplate(template_text, salvaged_values, {});
            if (TomlTextIsParseable(salvaged))
            {
                if (WriteFileTextAtomically(g_config_path, salvaged))
                {
                    WriteFileTextAtomically(baseline_path, template_text);
                }
                return;
            }
        }
        if (WriteFileTextAtomically(g_config_path, template_text))
        {
            WriteFileTextAtomically(baseline_path, template_text);
        }
        return;
    }

    const std::string baseline_text = ReadFileText(baseline_path);
    if (baseline_text == template_text)
    {
        return;
    }

    const std::string merged =
        MergeTomlIntoTemplate(template_text, ParseTomlAssignments(user_text), ParseTomlAssignments(baseline_text));
    if (!TomlTextIsParseable(merged))
    {
        return;
    }

    if (WriteFileTextAtomically(g_config_path, merged))
    {
        WriteFileTextAtomically(baseline_path, template_text);
    }
}
} // namespace ime_config_detail

std::string MergeConfigIntoTemplate(const std::string &template_text, const std::string &user_text,
                                    const std::string &baseline_text)
{
    return MergeTomlIntoTemplate(template_text, ParseTomlAssignments(user_text), ParseTomlAssignments(baseline_text));
}
