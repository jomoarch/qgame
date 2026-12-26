7z 自解压模块说明（用于 build.cmd 第 5 步生成 dist\QGame.exe）

7zSD.sfx
  来源：LZMA SDK 26.06 的 bin/7zSD.sfx
  （https://github.com/ip7z/7zip/releases/tag/26.06 的 lzma2606.7z）。
  本目录的文件在原始版上做过两处改动：
  1. 把版本资源（RT_VERSION）改写成 asInvoker 清单（RT_MANIFEST，id 1）。
     原版没有清单，Windows 的「安装程序检测」会在启动自解压包时弹 UAC 提权要求
     （CreateProcess 报 740），加上 asInvoker 清单后不再提权。
  2. 版本信息里的 "7z Setup SFX" / "7zS.sfx" / "7-Zip" 等字样改成中性文字，
     避免触发同类安装程序检测。

sfx_config.txt
  7zSD 的配置（UTF-8）：解压到临时目录 %TEMP%\7zS* 后自动运行 qgame_ui.exe。
  build.cmd 用 copy /b 把 7zSD.sfx + sfx_config.txt + 压缩后的 dist\qgame_ui 拼成
  单个 dist\QGame.exe（约 14MB）。

运行说明
  自解压目录 %TEMP%\7zS* 在客户端退出后会被 7zSD 自动删除。
  因此 qgame_ui 检测到自己运行在临时目录时，会把设置写到
  %LOCALAPPDATA%\qgame\qgame_settings.ini；从 dist\qgame_ui 正常运行时
  仍使用 exe 同目录的 qgame_settings.ini。
