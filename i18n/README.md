# 界面翻译

`app_<locale>.ts` 是应用词库，含语言设置提供的全部地区语言。词条按 Qt 的 **context + source + comment** 匹配，不能只按中文原文搜索。`resources/translations/app/app_<locale>.qm` 是实际发布的文件；`app_translations.qrc` 将它们内嵌，以便没有外部资源目录的安装包也能切换语言。维护词库需要 Qt 6 的 `lupdate`、`lconvert`、`lrelease`，普通应用构建不需要这些工具。

## 新增或修改界面文案

1. 使用所属 `QObject` 类的 `tr()`。无元对象的辅助类使用 `Q_DECLARE_TR_FUNCTIONS` 或明确的 `QCoreApplication::translate()`。静态注册表用 `QT_TRANSLATE_NOOP` 标记，并在**展示时**查词。不要翻译配置键、匹配表达式、执行命令、用户数据或远端返回的原文。
2. 在仓库根目录运行 `python3 scripts/check_translations.py --update`，给每个语言补入缺失键。新键会标成 `unfinished`，不会复制源文本充当译文，也不会删除已有译文。
3. 在 Qt Linguist 或文本编辑器中填写每种语言，保留 `%1`、`%n`、富文本标记、文件筛选器和代码字面量。复数条目按目标语言填写所有形式。弹窗与 Qt 标准按钮的译文也只维护在 `app_<locale>.ts`。对 Qt 内部创建、没有显式 `tr()` 调用的按钮，在 `src/ui/QtDialogTranslationKeys.h` 登记原文，让 `--update` 和 `--check` 都能覆盖。
4. 运行 `python3 scripts/check_translations.py --release`。全部词库校验通过后才更新发布目录的 `.qm`。`python3 scripts/check_translations.py --check` 用于只读核对源码、各语言 TS 和发布 QM 是否一致。
5. 构建并运行 `dialog_language_test`，它在没有外部应用词库的环境中切换所有语言，检查弹窗、导航、复数和文字方向。在「设置 → 外观」选择语言后点「确定」即应用，无需重启；取消不改变当前语言。手写的常驻控件需响应 `QEvent::LanguageChange`（可用 `widgets/LiveUiText.h`），只更新展示文字，不重建会话、重载文件或改写用户输入。

新增地区语言时同步更新 `LanguageManager::supportedLanguages()` 和 `app_translations.qrc`。不要只替换开发机上的 `.qm`，否则打包和本机可能显示不同的译文。
