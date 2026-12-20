// ============================================================================
// File   : Robot-UI/src/core/I18nService.h
// Module : Core / I18n
// Brief  : 声明翻译回调函数类型与全局国际化文本翻译接口
// Details:
//   - 定义 TranslatorFn 函数指针类型，约定源字符串到译文的映射签名
//   - 声明 SetTranslator、GetTranslator 与 TR 三个全局翻译管理及查询函数
// ============================================================================
#pragma once

// ----------------------------------------------------------------------------
// 国际化翻译服务接口
// ----------------------------------------------------------------------------
// 多语言翻译回调函数指针类型，输入源文本返回译文指针
using TranslatorFn = const char* (*)(const char* source);
void        SetTranslator(TranslatorFn fn);
TranslatorFn GetTranslator();
// 执行运行时文本本地化查找，未注册翻译器或无译文时返回原文
const char* TR(const char* text);
