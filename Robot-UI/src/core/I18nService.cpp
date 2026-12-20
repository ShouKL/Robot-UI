// ============================================================================
// File   : Robot-UI/src/core/I18nService.cpp
// Module : Core / I18n
// Brief  : 实现全局翻译器指针管理及文本翻译查找接口
// Details:
//   - 匿名命名空间维护静态 s_Translator，并提供 SetTranslator 与 GetTranslator
//   - TR 对空指针或空串直接回退处理，有有效译文时返回译文否则返回原文本
// ============================================================================
#include "core/I18nService.h"

// ----------------------------------------------------------------------------
// 全局翻译器状态
// ----------------------------------------------------------------------------
namespace {
    TranslatorFn s_Translator = nullptr;
}

// ----------------------------------------------------------------------------
// 翻译器注册与文本查找
// ----------------------------------------------------------------------------
void SetTranslator(TranslatorFn fn)
{
    s_Translator = fn;
}

TranslatorFn GetTranslator()
{
    return s_Translator;
}

// 调用已注册翻译器转换源文本，无效时回退至原文本
const char* TR(const char* text)
{
    if (!text || !text[0])
        return text ? text : "";
    if (!s_Translator)
        return text;
    // 未设置翻译器或返回空指针与空串时均安全回退为原始文本
    const char* translated = s_Translator(text);
    return (translated && translated[0]) ? translated : text;
}
