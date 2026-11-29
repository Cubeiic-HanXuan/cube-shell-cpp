#pragma once

// HermesHighlighters.h — regex-based syntax highlighters for Hermes config
// editors (config.yaml / .env).
// 对应Python: core/hermes/config_highlighter.py（YamlHighlighter /
// DotenvHighlighter — Python 版由 Pygments 驱动，C++ 版用等价的手写正则规则）
//
// Header-only on purpose: shared by HermesConfigWidget and HermesAgentWidget
// without adding another translation unit. No Q_OBJECT — the classes add no
// signals/slots, so AUTOMOC is not required for this header.
//
// 颜色取自 util/DesignTokens 的 syn* 语法色（深浅主题各一套）。格式对象里存的是
// 构造时的色值快照，所以两个高亮器都监听主题切换：重建规则后整篇重刷。

#include "util/DesignTokens.h"

#include <QRegularExpression>
#include <QRegularExpressionMatchIterator>
#include <QSignalBlocker>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QTextDocument>
#include <QVector>

namespace cubeshell {

// YAML 高亮：注释斜体、键名粗体，字符串/数字/布尔各用一种语法色。
class YamlHighlighter : public QSyntaxHighlighter {
public:
    explicit YamlHighlighter(QTextDocument *document)
        : QSyntaxHighlighter(document)
    {
        buildRules();
        theme::onThemeChanged(this, [this]() { applyTheme(); });
    }

protected:
    void highlightBlock(const QString &text) override
    {
        for (const Rule &rule : m_rules) {
            QRegularExpressionMatchIterator it =
                rule.pattern.globalMatch(text);
            while (it.hasNext()) {
                const QRegularExpressionMatch match = it.next();
                setFormat(int(match.capturedStart()),
                          int(match.capturedLength()), rule.format);
            }
        }
    }

private:
    struct Rule {
        QRegularExpression pattern;
        QTextCharFormat format;
    };

    void buildRules()
    {
        const theme::Tokens t = theme::tokens();
        m_rules.clear();

        // 规则按声明顺序应用，后面的规则可覆盖前面的着色（注释最后压轴）。
        QTextCharFormat keyFormat;
        keyFormat.setForeground(t.synSymbol);
        keyFormat.setFontWeight(QFont::Bold);
        m_rules.append({QRegularExpression(
                            QStringLiteral(R"(^\s*-?\s*[\w.\-]+(?=\s*:))")),
                        keyFormat});

        QTextCharFormat numberFormat;
        numberFormat.setForeground(t.synNumber);
        m_rules.append({QRegularExpression(
                            QStringLiteral(R"(\b-?\d+(\.\d+)?\b)")),
                        numberFormat});

        QTextCharFormat boolFormat;
        boolFormat.setForeground(t.synKeyword);
        m_rules.append({QRegularExpression(
                            QStringLiteral(R"(\b(true|false|yes|no)\b)"),
                            QRegularExpression::CaseInsensitiveOption),
                        boolFormat});

        QTextCharFormat stringFormat;
        stringFormat.setForeground(t.synString);
        m_rules.append({QRegularExpression(
                            QStringLiteral(R"("[^"]*"|'[^']*')")),
                        stringFormat});

        QTextCharFormat commentFormat;
        commentFormat.setForeground(t.synComment);
        commentFormat.setFontItalic(true);
        m_rules.append({QRegularExpression(QStringLiteral("#[^\n]*")),
                        commentFormat});
    }

    void applyTheme()
    {
        buildRules();
        // rehighlight 只改显示格式，但文档照样会发 contentsChanged，编辑器的
        // textChanged 会把内容误判成"已修改"（如 DshSettingsPanel 的保存按钮），
        // 所以重刷期间屏蔽文档信号；重绘走布局对象自己的 update，不受影响。
        const QSignalBlocker blocker(document());
        rehighlight();
    }

    QVector<Rule> m_rules;
};

// .env 高亮：注释斜体、KEY 粗体、值保持默认色。
class DotenvHighlighter : public QSyntaxHighlighter {
public:
    explicit DotenvHighlighter(QTextDocument *document)
        : QSyntaxHighlighter(document)
    {
        buildRules();
        theme::onThemeChanged(this, [this]() { applyTheme(); });
    }

protected:
    void highlightBlock(const QString &text) override
    {
        for (const Rule &rule : m_rules) {
            QRegularExpressionMatchIterator it =
                rule.pattern.globalMatch(text);
            while (it.hasNext()) {
                const QRegularExpressionMatch match = it.next();
                setFormat(int(match.capturedStart()),
                          int(match.capturedLength()), rule.format);
            }
        }
    }

private:
    struct Rule {
        QRegularExpression pattern;
        QTextCharFormat format;
    };

    void buildRules()
    {
        const theme::Tokens t = theme::tokens();
        m_rules.clear();

        QTextCharFormat keyFormat;
        keyFormat.setFontWeight(QFont::Bold);
        m_rules.append({QRegularExpression(
                            QStringLiteral(R"(^\s*(export\s+)?[A-Za-z_][A-Za-z0-9_]*(?=\s*=))")),
                        keyFormat});

        QTextCharFormat commentFormat;
        commentFormat.setForeground(t.synComment);
        commentFormat.setFontItalic(true);
        m_rules.append({QRegularExpression(QStringLiteral("^\\s*#[^\n]*")),
                        commentFormat});
    }

    // 屏蔽文档信号的原因见 YamlHighlighter::applyTheme。
    void applyTheme()
    {
        buildRules();
        const QSignalBlocker blocker(document());
        rehighlight();
    }

    QVector<Rule> m_rules;
};

} // namespace cubeshell
