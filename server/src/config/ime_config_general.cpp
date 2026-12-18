// 通用功能开关：诊断日志、输入统计、中英与表情混输、候选翻译、云候选、整句联想、各工具模式与剪贴板历史。
#include "config/ime_config_internal.h"
#include <atomic>
#include <string>
#include "statistics/stats_store.h"

using namespace ime_config_detail;

bool GetConfiguredDiagnosticLogEnabled()
{
    return g_diagnostic_log_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredDiagnosticLogEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "diagnostic_log", enabled ? "true" : "false"))
        return false;
    g_diagnostic_log_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredTsfDiagnosticLogEnabled()
{
    return g_tsf_diagnostic_log_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredTsfDiagnosticLogEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "tsf_diagnostic_log", enabled ? "true" : "false"))
        return false;
    g_tsf_diagnostic_log_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredStatisticsEnabled()
{
    return g_statistics_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredStatisticsEnabled(bool enabled)
{
    if (!WriteConfiguredValue("statistics", "enabled", enabled ? "true" : "false"))
        return false;
    g_statistics_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

const std::string &GetConfiguredStatisticsRetention()
{
    return g_statistics_retention;
}

bool SetConfiguredStatisticsRetention(const std::string &retention)
{
    // 先校验后落盘：非法枚举不写文件也不动内存值，设置页的请求会被静默拒绝。
    MsimeStats::Retention parsed = MsimeStats::Retention::Forever;
    if (!MsimeStats::ParseRetention(retention, parsed))
        return false;
    if (!WriteConfiguredValue("statistics", "retention", EscapeTomlBasicString(retention)))
        return false;
    g_statistics_retention = retention;
    return true;
}

namespace
{
bool WriteGeneralSwitch(const char *key, std::atomic_bool &target, bool value)
{
    if (!WriteConfiguredValue("general", key, value ? "true" : "false"))
        return false;
    target.store(value, std::memory_order_relaxed);
    return true;
}
} // namespace

bool GetConfiguredCloudCandidatesEnabled()
{
    return g_cloud_candidates_enabled;
}

bool SetConfiguredCloudCandidatesEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "cloud_candidates", enabled ? "true" : "false"))
    {
        return false;
    }
    g_cloud_candidates_enabled = enabled;
    return true;
}

// 整句候选来源与去重补位开关的 getter / setter。写入 [association] 段，值域为布尔。
bool GetConfiguredAssocSentenceWordLattice()
{
    return g_assoc_sentence_wordlattice;
}
bool SetConfiguredAssocSentenceWordLattice(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_wordlattice", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_wordlattice = enabled;
    return true;
}

bool GetConfiguredAssocSentenceGoogle()
{
    return g_assoc_sentence_google;
}
bool SetConfiguredAssocSentenceGoogle(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_google", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_google = enabled;
    return true;
}

bool GetConfiguredAssocSentenceNeuralDesktop()
{
    return g_assoc_sentence_neural_desktop;
}
bool SetConfiguredAssocSentenceNeuralDesktop(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_neural_desktop", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_neural_desktop = enabled;
    return true;
}

bool GetConfiguredAssocContextCandidateRerank()
{
    return g_assoc_context_candidate_rerank;
}
bool SetConfiguredAssocContextCandidateRerank(bool enabled)
{
    if (!WriteConfiguredValue("association", "context_candidate_rerank", enabled ? "true" : "false"))
        return false;
    g_assoc_context_candidate_rerank = enabled;
    return true;
}

bool GetConfiguredAssocPrefixCompletion()
{
    return g_assoc_prefix_completion;
}
bool SetConfiguredAssocPrefixCompletion(bool enabled)
{
    if (!WriteConfiguredValue("association", "prefix_completion", enabled ? "true" : "false"))
        return false;
    g_assoc_prefix_completion = enabled;
    return true;
}
metasequoia::PrefixCompletionOptions GetConfiguredPrefixCompletionOptions()
{
    metasequoia::PrefixCompletionOptions options;
    options.enabled = g_assoc_prefix_completion;
    options.minimum_chars = g_assoc_prefix_completion_min_chars;
    return options;
}

bool GetConfiguredAssocSentenceNeuralKeyboard()
{
    return g_assoc_sentence_neural_keyboard;
}
bool SetConfiguredAssocSentenceNeuralKeyboard(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_neural_keyboard", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_neural_keyboard = enabled;
    return true;
}

// octagram 语法模型总开关。开启时解码期叠加字级搭配分，并在 n-best 上重排出整句来源行
// （标签由模型包自带：万象〔万象〕、八股文〔八股〕、白霜〔墨奇〕）。引擎侧加成没有独立
// 开关——它由 collocation_model 非空隐含开启，所以单个键就够。
bool GetConfiguredAssocSentenceCollocationEnabled()
{
    return g_assoc_sentence_collocation_enabled;
}
bool SetConfiguredAssocSentenceCollocationEnabled(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_collocation_enabled", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_collocation_enabled = enabled;
    return true;
}

std::string GetConfiguredAssocSentenceCollocationModel()
{
    return g_assoc_sentence_collocation_model;
}

// 激活某个 octagram 模型包（单选）。空串 = 未选择任何模型（整句加成关闭），设置页单选
// 其他包时写入该包 id。写入经配置三重传导到 Server，下一次击键 ApplyConfiguration 即
// 生效，无需重启。
bool SetConfiguredAssocSentenceCollocationModel(const std::string &model_id)
{
    if (!WriteConfiguredValue("association", "sentence_collocation_model", EscapeTomlBasicString(model_id)))
    {
        return false;
    }
    g_assoc_sentence_collocation_model = model_id;
    return true;
}

double GetConfiguredAssocSentenceCollocationWeight()
{
    return g_assoc_sentence_collocation_weight;
}

int GetConfiguredAssocSentenceCollocationMaxLength()
{
    return g_assoc_sentence_collocation_max_length;
}

int GetConfiguredAssocSentenceCollocationMinLength()
{
    return g_assoc_sentence_collocation_min_length;
}

double GetConfiguredAssocSentenceCollocationPenalty()
{
    return g_assoc_sentence_collocation_penalty;
}

double GetConfiguredAssocSentenceCollocationNonPenalty()
{
    return g_assoc_sentence_collocation_non_penalty;
}

double GetConfiguredAssocSentenceCollocationWeakPenalty()
{
    return g_assoc_sentence_collocation_weak_penalty;
}

double GetConfiguredAssocSentenceCollocationRearPenalty()
{
    return g_assoc_sentence_collocation_rear_penalty;
}

bool GetConfiguredAssocSentenceShowNextOnDuplicate()
{
    return g_assoc_sentence_show_next_on_duplicate;
}
bool SetConfiguredAssocSentenceShowNextOnDuplicate(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_show_next_on_duplicate", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_show_next_on_duplicate = enabled;
    return true;
}

// 只影响候选窗展示，组页时读取，不需要重建引擎会话。
bool GetConfiguredAssocSentenceSourceBadge()
{
    return g_assoc_sentence_source_badge;
}
bool SetConfiguredAssocSentenceSourceBadge(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_source_badge", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_source_badge = enabled;
    return true;
}


bool GetConfiguredDrDictEnabled()
{
    return g_dr_dict_enabled.load(std::memory_order_relaxed);
}

bool GetConfiguredDrDictEnglishPopupSwitch()
{
    return g_dr_dict_english_popup.load(std::memory_order_relaxed);
}

bool SetConfiguredDrDictEnglishPopup(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "english_popup", enabled ? "true" : "false"))
        return false;
    g_dr_dict_english_popup.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictEnglishPopup()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredDrDictEnglishPopupSwitch();
}

bool SetConfiguredDrDictEnabled(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "enabled", enabled ? "true" : "false"))
    {
        return false;
    }
    g_dr_dict_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictLookupCandidateHotkeySwitch()
{
    return g_dr_dict_lookup_candidate_hotkey.load(std::memory_order_relaxed);
}

bool SetConfiguredDrDictLookupCandidateHotkey(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "lookup_candidate_ctrl_shift_enter", enabled ? "true" : "false"))
    {
        return false;
    }
    g_dr_dict_lookup_candidate_hotkey.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictLookupPreeditHotkeySwitch()
{
    return g_dr_dict_lookup_preedit_hotkey.load(std::memory_order_relaxed);
}

bool SetConfiguredDrDictLookupPreeditHotkey(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "lookup_preedit_ctrl_alt_enter", enabled ? "true" : "false"))
    {
        return false;
    }
    g_dr_dict_lookup_preedit_hotkey.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictLookupCandidateHotkey()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredDrDictLookupCandidateHotkeySwitch();
}

bool GetConfiguredDrDictLookupPreeditHotkey()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredDrDictLookupPreeditHotkeySwitch();
}

