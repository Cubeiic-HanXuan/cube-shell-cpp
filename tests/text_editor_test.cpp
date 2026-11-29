// 文本编辑器回归测试：不依赖显示服务器，也不读写真实用户文件。
// 重点钉住现代编辑体验背后的关键语义，而不只是检查控件是否存在：
//  1) 回车自动缩进、选中行批量缩进与反缩进；
//  2) 全文匹配统计、全词查找、正则捕获组替换与整组撤销；
//  3) 保存完成前保持 dirty，保存期间的新修改不能被旧回调清除；
//  4) 查找/替换面板、状态栏和自动换行的真实交互。

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDebug>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

#include "editors/CodeEditor.h"
#include "editors/TextEditor.h"

using namespace cubeshell;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { qWarning() << "FAIL:" << #cond << "line" << __LINE__; ++failures; } } while (0)

static void pressKey(QWidget *widget, int key,
                     Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QKeyEvent press(QEvent::KeyPress, key, modifiers);
    QApplication::sendEvent(widget, &press);
    QKeyEvent release(QEvent::KeyRelease, key, modifiers);
    QApplication::sendEvent(widget, &release);
}

static void setCursor(CodeEditor &editor, int position)
{
    QTextCursor cursor = editor.textCursor();
    cursor.setPosition(position);
    editor.setTextCursor(cursor);
}

static void testSmartIndentation()
{
    CodeEditor editor;
    editor.setPlainText(QStringLiteral("root:\nchild"));
    QTextCursor cursor(editor.document()->findBlockByNumber(0));
    cursor.movePosition(QTextCursor::EndOfLine);
    editor.setTextCursor(cursor);
    pressKey(&editor, Qt::Key_Return);
    CHECK(editor.toPlainText() == QStringLiteral("root:\n    \nchild"));
    CHECK(editor.textCursor().blockNumber() == 1);
    CHECK(editor.textCursor().positionInBlock() == 4);

    // 在成对括号之间回车：展开为两行，光标位于内部缩进位置。
    editor.setPlainText(QStringLiteral("{}"));
    setCursor(editor, 1);
    pressKey(&editor, Qt::Key_Return);
    CHECK(editor.toPlainText() == QStringLiteral("{\n    \n}"));
    CHECK(editor.textCursor().blockNumber() == 1);
    CHECK(editor.textCursor().positionInBlock() == 4);

    // 选区末尾恰好在第三行行首，因此只缩进前两行。
    editor.setPlainText(QStringLiteral("one\ntwo\nthree"));
    QTextCursor selection(editor.document());
    selection.setPosition(0);
    selection.setPosition(7, QTextCursor::KeepAnchor);
    editor.setTextCursor(selection);
    pressKey(&editor, Qt::Key_Tab);
    CHECK(editor.toPlainText() == QStringLiteral("    one\n    two\nthree"));
    pressKey(&editor, Qt::Key_Backtab, Qt::ShiftModifier);
    CHECK(editor.toPlainText() == QStringLiteral("one\ntwo\nthree"));

    // 无选区 Tab 插入四个空格，而不是移动键盘焦点。
    setCursor(editor, 0);
    pressKey(&editor, Qt::Key_Tab);
    CHECK(editor.toPlainText().startsWith(QStringLiteral("    one")));

    editor.setPlainText(QStringLiteral("read only"));
    editor.setReadOnly(true);
    setCursor(editor, 0);
    pressKey(&editor, Qt::Key_Return);
    pressKey(&editor, Qt::Key_Tab);
    CHECK(editor.toPlainText() == QStringLiteral("read only"));
}

static void testSearchAndReplace()
{
    CodeEditor editor;
    editor.setPlainText(QStringLiteral("one two one\nONE"));
    CHECK(editor.highlightMatches(QStringLiteral("one")) == 3);
    CHECK(editor.findText(QStringLiteral("one")));
    CHECK(editor.currentSearchMatchIndex() == 1);
    CHECK(editor.findText(QStringLiteral("one")));
    CHECK(editor.currentSearchMatchIndex() == 2);
    CHECK(editor.highlightMatches(QStringLiteral("["), true) == -1);
    editor.clearSearchHighlights();
    CHECK(editor.searchMatchCount() == 0);

    editor.setPlainText(QStringLiteral("Cat catalog cat"));
    CHECK(editor.highlightMatches(QStringLiteral("cat"), false, true, true) == 1);

    // 即使选中文本恰好等于查询词，词中片段也不满足“全词替换”。
    QTextCursor partial = editor.textCursor();
    partial.setPosition(4); // catalog 的起始位置
    partial.setPosition(7, QTextCursor::KeepAnchor);
    editor.setTextCursor(partial);
    editor.replaceText(QStringLiteral("cat"), QStringLiteral("dog"),
                       false, false, true); // 不替换词中片段，而是定位真正的全词匹配。
    CHECK(editor.toPlainText() == QStringLiteral("Cat catalog cat"));

    // 正则替换展开捕获组，且整次“全部替换”只需一次撤销即可恢复。
    editor.setPlainText(QStringLiteral("a=12\nb=34"));
    CHECK(editor.replaceAll(QStringLiteral("([a-z])=(\\d+)"),
                            QStringLiteral("\\2:\\1"), true) == 2);
    CHECK(editor.toPlainText() == QStringLiteral("12:a\n34:b"));
    editor.undo();
    CHECK(editor.toPlainText() == QStringLiteral("a=12\nb=34"));

    // 单击替换：第一次定位，第二次替换当前项并自动选中下一项。
    editor.setPlainText(QStringLiteral("one one"));
    setCursor(editor, 0);
    CHECK(editor.replaceText(QStringLiteral("one"), QStringLiteral("two")));
    CHECK(editor.textCursor().selectedText() == QStringLiteral("one"));
    CHECK(editor.replaceText(QStringLiteral("one"), QStringLiteral("two")));
    CHECK(editor.toPlainText() == QStringLiteral("two one"));
    CHECK(editor.textCursor().selectedText() == QStringLiteral("one"));
}

static void testNavigationAndWrap()
{
    CodeEditor editor;
    editor.setPlainText(QStringLiteral("first\nsecond\nthird"));
    CHECK(editor.goToLine(2));
    CHECK(editor.textCursor().blockNumber() == 1);
    CHECK(!editor.goToLine(0));
    CHECK(!editor.goToLine(4));
    CHECK(!editor.wordWrapEnabled());
}

static void testSaveLifecycle()
{
    TextEditor editor;
    editor.setFileLabel(QStringLiteral("/tmp/example.txt"));
    editor.setPlainText(QStringLiteral("draft"));
    auto *save = editor.findChild<QAction *>(QStringLiteral("saveAction"));
    CHECK(save);
    if (!save)
        return;
    CHECK(!save->isEnabled());

    QString requestedContent;
    QObject::connect(&editor, &TextEditor::saveRequested,
                     &editor, [&requestedContent](const QString &content) {
                         requestedContent = content;
                     });

    QTextCursor editCursor = editor.editor()->textCursor();
    editCursor.movePosition(QTextCursor::End);
    editor.editor()->setTextCursor(editCursor);
    editor.editor()->insertPlainText(QStringLiteral("!"));
    CHECK(editor.isModified());
    CHECK(editor.windowTitle().startsWith(QLatin1Char('*')));
    CHECK(save->isEnabled());
    save->trigger();
    CHECK(requestedContent == QStringLiteral("draft!"));
    CHECK(editor.isSaving());
    CHECK(editor.isModified()); // 发出保存请求不等于已经保存成功。
    CHECK(!save->isEnabled());

    // 模拟远程保存尚未结束时用户继续输入：旧内容写回成功也不能清除新 dirty。
    editor.editor()->insertPlainText(QStringLiteral(" later"));
    editor.notifySaveSucceeded(requestedContent);
    CHECK(!editor.isSaving());
    CHECK(editor.isModified());
    CHECK(save->isEnabled());

    save->trigger();
    editor.notifySaveSucceeded(requestedContent);
    CHECK(!editor.isSaving());
    CHECK(!editor.isModified());
    CHECK(!editor.windowTitle().startsWith(QLatin1Char('*')));

    editor.editor()->insertPlainText(QStringLiteral(" failure"));
    save->trigger();
    editor.notifySaveFailed(QStringLiteral("I/O error"));
    CHECK(!editor.isSaving());
    CHECK(editor.isModified());
    CHECK(save->isEnabled());
    auto *message = editor.findChild<QLabel *>(QStringLiteral("editorMessage"));
    CHECK(message && message->text().contains(QStringLiteral("I/O error")));
}

static void testEditorPanels()
{
    TextEditor editor;
    editor.show(); // isVisible() 需要顶层窗口显示；offscreen 平台不会创建可见窗口。
    editor.setPlainText(QStringLiteral("Alpha alpha\nalphabet"));
    auto *findAction = editor.findChild<QAction *>(QStringLiteral("findAction"));
    auto *replaceAction = editor.findChild<QAction *>(QStringLiteral("replaceAction"));
    auto *wrapAction = editor.findChild<QAction *>(QStringLiteral("wordWrapAction"));
    auto *searchBar = editor.findChild<QWidget *>(QStringLiteral("searchBar"));
    auto *replaceRow = editor.findChild<QWidget *>(QStringLiteral("replaceRow"));
    auto *findEdit = editor.findChild<QLineEdit *>(QStringLiteral("findEdit"));
    auto *replaceEdit = editor.findChild<QLineEdit *>(QStringLiteral("replaceEdit"));
    auto *caseSensitive = editor.findChild<QCheckBox *>(QStringLiteral("caseSensitiveCheck"));
    auto *wholeWord = editor.findChild<QCheckBox *>(QStringLiteral("wholeWordCheck"));
    auto *regex = editor.findChild<QCheckBox *>(QStringLiteral("regexCheck"));
    CHECK(findAction && replaceAction && wrapAction && searchBar && replaceRow);
    CHECK(findEdit && replaceEdit && caseSensitive && wholeWord && regex);
    if (!findAction || !replaceAction || !wrapAction || !searchBar || !replaceRow
        || !findEdit || !replaceEdit || !caseSensitive || !wholeWord || !regex)
        return;

    findAction->trigger();
    CHECK(searchBar->isVisible());
    CHECK(!replaceRow->isVisible());
    editor.resize(editor.minimumWidth(), editor.height());
    QApplication::processEvents();
    CHECK(wholeWord->geometry().left() - caseSensitive->geometry().right() - 1 >= 20);
    CHECK(regex->geometry().left() - wholeWord->geometry().right() - 1 >= 20);
    wholeWord->setChecked(true);
    findEdit->setText(QStringLiteral("alpha"));
    CHECK(editor.editor()->searchMatchCount() == 2);
    auto *matchStatus = editor.findChild<QLabel *>(QStringLiteral("matchStatus"));
    CHECK(matchStatus && matchStatus->text().contains(QLatin1Char('2')));

    replaceAction->trigger();
    CHECK(replaceRow->isVisible());
    replaceEdit->setText(QStringLiteral("beta"));
    auto *replaceAll = editor.findChild<QPushButton *>(QStringLiteral("replaceAllButton"));
    CHECK(replaceAll);
    if (replaceAll)
        replaceAll->click();
    CHECK(editor.toPlainText() == QStringLiteral("beta beta\nalphabet"));

    regex->setChecked(true);
    findEdit->setText(QStringLiteral("["));
    CHECK(matchStatus && matchStatus->text() == QStringLiteral("正则无效"));
    auto *closeSearch = editor.findChild<QPushButton *>(QStringLiteral("closeSearchButton"));
    if (closeSearch)
        closeSearch->click();
    CHECK(!searchBar->isVisible());
    CHECK(editor.editor()->searchMatchCount() == 0);

    wrapAction->trigger();
    CHECK(editor.editor()->wordWrapEnabled());

    editor.setPlainText(QStringLiteral("first\nsecond\nthird"));
    editor.editor()->goToLine(2);
    auto *cursorStatus = editor.findChild<QLabel *>(QStringLiteral("cursorStatus"));
    auto *documentStatus = editor.findChild<QLabel *>(QStringLiteral("documentStatus"));
    CHECK(cursorStatus && cursorStatus->text().contains(QStringLiteral("行 2")));
    CHECK(documentStatus && documentStatus->text().contains(QStringLiteral("3 行")));
}

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    testSmartIndentation();
    testSearchAndReplace();
    testNavigationAndWrap();
    testSaveLifecycle();
    testEditorPanels();
    if (failures) {
        qWarning() << failures << "check(s) failed";
        return 1;
    }
    qInfo() << "text_editor_test: all checks passed";
    return 0;
}
