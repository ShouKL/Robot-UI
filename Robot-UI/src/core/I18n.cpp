// ==========================================================================
// I18n.cpp — 文案翻译实现
// ==========================================================================
#include "I18n.h"

namespace {
    TranslatorFn s_Translator = nullptr;
} // namespace

void SetTranslator(TranslatorFn fn)
{
    s_Translator = fn;
}

TranslatorFn GetTranslator()
{
    return s_Translator;
}

const char* TR(const char* text)
{
    if (!text || !text[0])
        return text ? text : "";
    if (!s_Translator)
        return text;
    const char* translated = s_Translator(text);
    return (translated && translated[0]) ? translated : text;
}