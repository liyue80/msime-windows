#pragma once

#include "engine/quanpin/quanpin_query.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace SettingsDictionary::Validation
{
// 备份恢复在没有权重列时使用的默认权重；设置页的拼音类导入按 MapImportFrequencies 换算。
inline constexpr int kDefaultPinyinImportWeight = 10000;

// 设置页拼音类导入（全拼批量导入、纯汉字导入、字母词导入、导入其他词库）的权重区间。
// 出厂全拼二字词中位数 235、P90 1981，三字、四字词 P99 不到 3000：导入的词落在这个区间里，
// 能补上读音的空位，又不会大批压过同音的出厂常用词；常用的词靠选词调频自己升上去。
inline constexpr int kMinImportWeight = 10;
inline constexpr int kMaxImportWeight = 1000;

// 一份文件里各词条的词频换算成导入权重：不同的词频值从小到大排名次，最小的记
// kMinImportWeight、最大的记 kMaxImportWeight，中间按名次均分。只看名次不看数值，各家词频
// 的量纲（整数次数、libime 的负对数概率）就都能用。没有词频的词条、以及整份文件只有一种
// 词频值（分不出高低）时，记 kMinImportWeight。
std::vector<int> MapImportFrequencies(const std::vector<std::optional<double>> &frequencies);

bool NormalizeFullPinyin(const std::string &input, quanpin::Segments &segments, std::string &normalized,
                         std::size_t expected_syllables = 0);
bool ShouldSkipImportLine(const std::string &line, bool &in_yaml_header);
bool ParseCodedImportLine(const std::string &line, std::string &word, std::string &code, int &weight,
                          std::string &message, int default_weight = kDefaultPinyinImportWeight);

} // namespace SettingsDictionary::Validation
