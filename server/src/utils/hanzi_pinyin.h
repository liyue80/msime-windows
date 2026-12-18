#pragma once

namespace Pinyin
{
class Pinyin;
}

// 汉字 → 拼音的 cpp-pinyin 实例，供设置进程导入词条时注音。
namespace HanziPinyin
{
// 进程内唯一的 cpp-pinyin 实例，词典取可执行文件旁的 dict\。词典缺失或损坏时返回 nullptr，
// 调用方按「注音不可用」降级。首次调用要加载词典，按键路径之外可以先调一次预热。
Pinyin::Pinyin *Engine();
} // namespace HanziPinyin
