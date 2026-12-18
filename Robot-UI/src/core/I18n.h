#pragma once
// ==========================================================================
// I18n.h — 文案翻译（与 UI 风格无关，下沉到 core）
// --------------------------------------------------------------------------
// 原来放在 ui/Style.h，导致 model/io 为了 TR() 反向包含 ui。
// ==========================================================================
// 翻译回调：返回 nullptr 或空串表示不翻译
using TranslatorFn = const char* (*)(const char* source);
void        SetTranslator(TranslatorFn fn);
TranslatorFn GetTranslator();
// 取译文；text 为空返回空串，无译文返回原文
const char* TR(const char* text);