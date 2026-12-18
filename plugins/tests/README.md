# ABI 冒烟测试

验证 `Robot-UI/src/plugin` 的加载契约（不依赖 ImGui / 主程序）：

- `smoke_plugin.cpp` — 最小的 `.ruiplug`，在 `initializePlugin` 里回调宿主日志。
- `smoke_host.cpp` — 直接使用宿主工程的 `Plugin` 类，分别用匹配/不匹配的版本号加载。

## 手动运行

```bat
:: 1. 编插件
cl /nologo /LD /EHsc /std:c++20 /utf-8 ^
   /I"plugins\sdk" /I"Robot-UI\src\plugin" ^
   "plugins\tests\smoke_plugin.cpp" ^
   /Fe"plugins\tests\bin\smoke_plugin.dll" /Fo"plugins\tests\bin\\"
move /y "plugins\tests\bin\smoke_plugin.dll" "plugins\tests\bin\smoke_plugin.ruiplug"

:: 2. 编宿主
cl /nologo /EHsc /std:c++20 /utf-8 ^
   /I"Robot-UI\src\plugin" ^
   "plugins\tests\smoke_host.cpp" "Robot-UI\src\plugin\Plugin.cpp" ^
   /Fe"plugins\tests\bin\smoke_host.exe" /Fo"plugins\tests\bin\\"

:: 3. 跑
"plugins\tests\bin\smoke_host.exe"
```

## 期望输出

```
== normal load (host 1.0.0) ==
  [log:1] smoke: initializePlugin received HostApi
  name=Smoke Test author=ci ver=1.0.0 init=1 err=
  [log:1] smoke: shutdownPlugin called
  shutdown done
== version mismatch (host 2.0.0, expect refusal) ==
  name=Smoke Test author=ci ver=1.0.0 init=0 err=Version mismatch: plugin requires 1.0.0, host is 2.0.0
  shutdown done
== done ==
```

若第二段没有被拒绝，说明版本闸门被改坏了。
