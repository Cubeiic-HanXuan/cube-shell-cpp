// 默认离屏、不联网。--loopback 另外验证真实传输，只连接显式指定的本机临时 SFTP 服务。
#include "sftp_browser_widget.h"
#include "sftp_transfer_panel.h"
#include "file_browser_common.h"
#include "ssh/SftpUploaderCore.h"
#include "ssh/SshClient.h"
#include "util/ThemeManager.h"

#include <QApplication>
#include <QDir>
#include <QDialog>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>
#include <QUuid>

using namespace cubeshell;
using P = SftpTransferPanel;
#define CHECK(x) do { if (!(x)) { qCritical() << "FAIL line" << __LINE__ << #x; return false; } } while (0)

template<class T> static T *button(QWidget &w, const QString &text)
{
    for (auto *b : w.findChildren<T *>()) if (b->text() == text) return b;
    return nullptr;
}

template<class F> static bool until(F ready)
{
    QElapsedTimer t;
    t.start();
    while (!ready() && t.elapsed() < 8000) {
        QCoreApplication::processEvents();
        QThread::msleep(3);
    }
    return ready();
}

static bool testFeedback()
{
    P p(nullptr);
    int first = p.add(P::Download, "/local/a", "/remote/a", 40);
    int next = p.add(P::Download, "/local/b", "/remote/b", 60);
    auto *details = button<QToolButton>(p, QStringLiteral("传输详情"));
    auto *all = button<QPushButton>(p, QStringLiteral("重试全部失败项"));
    auto *selected = button<QPushButton>(p, QStringLiteral("重试选中项"));
    auto *list = p.findChild<QTreeWidget *>();
    auto *bar = p.findChild<QProgressBar *>();
    auto *summary = p.findChild<QLabel *>();
    CHECK(details && all && selected && list && bar && summary);
    auto *drawer = p.findChild<QWidget *>(QStringLiteral("sftpTransferDrawer"));
    CHECK(drawer && !drawer->isWindow() && drawer->isHidden());
    CHECK(p.findChildren<QDialog *>().isEmpty());
    CHECK(details->isCheckable() && !details->isChecked());
    const auto refreshDetails = [details] {
        if (details->isChecked()) details->click();
        details->click();
    };
    details->click();
    CHECK(!drawer->isHidden() && details->arrowType() == Qt::DownArrow);
    CHECK(list->topLevelItemCount() == 2);
    details->click();
    CHECK(drawer->isHidden() && details->arrowType() == Qt::RightArrow);
    p.started(first, 20, 40); // 断点并非刚传输的字节
    refreshDetails();
    CHECK(bar->value() == 20 && summary->text().endsWith(QStringLiteral("—")));
    QThread::msleep(20);
    p.progress(first, 35, 40);
    p.progress(first, 32, 40); // 多流旧帧到达不能倒退
    refreshDetails();
    CHECK(bar->value() == 35 && !summary->text().endsWith(QStringLiteral("—")));
    p.finish(first, P::Succeeded);
    p.started(next, 0, 60);
    refreshDetails();
    CHECK(bar->value() == 40);
    p.progress(next, 10, 60);
    p.finish(next, P::Failed, QStringLiteral("disk full"));
    refreshDetails();
    CHECK(bar->value() == 50 && list->topLevelItem(1)->text(4) == QStringLiteral("disk full"));
    QList<int> requested;
    QObject::connect(&p, &P::retryRequested, &p, [&](const QList<int> &ids) { requested = ids; });
    all->click();
    CHECK(requested == QList<int>{next});
    CHECK(!p.requeue(first) && p.requeue(next) && !p.requeue(next));
    p.started(next, 10, 60);
    p.finish(next, P::Succeeded);
    refreshDetails();
    CHECK(bar->value() == 100 && list->topLevelItemCount() == 2 && !all->isEnabled());

    int upload = p.add(P::Upload, "/local/x", "/remote/x", 80);
    int down = p.add(P::Download, "/local/y", "/remote/y", 20);
    p.started(upload, 0, 80);
    p.progress(upload, 50, 80);
    p.finish(down, P::Cancelled);
    refreshDetails();
    CHECK(bar->value() == 50 && !all->isEnabled());
    list->topLevelItem(first)->setSelected(true);
    list->topLevelItem(down)->setSelected(true);
    selected->click();
    CHECK(requested == QList<int>{down});
    p.finish(upload, P::Succeeded);
    p.reset();
    CHECK(list->topLevelItemCount() == 0 && p.isHidden() && drawer->isHidden());
    CHECK(!details->isChecked());

    // Timed updates keep the summary live while collapsed. Reopening applies
    // the retained row updates even after the completion timer has stopped.
    const int last = p.add(P::Download, "/local/last", "/remote/last", 100);
    p.started(last, 0, 100);
    p.progress(last, 25, 100);
    CHECK(until([&] { return bar->value() == 25; }));
    CHECK(drawer->isHidden() && list->topLevelItemCount() == 0);
    p.finish(last, P::Failed, QStringLiteral("connection lost"));
    CHECK(until([&] { return summary->text().contains(QStringLiteral("失败 1")); }));
    details->click();
    CHECK(list->topLevelItem(0)->text(4) == QStringLiteral("connection lost"));
    CHECK(all->isEnabled());
    button<QPushButton>(p, QStringLiteral("清除记录"))->click();
    CHECK(p.isHidden() && drawer->isHidden() && !details->isChecked());
    return true;
}

namespace cubeshell {
struct SftpTransferFeedbackTest {
    static bool drawerLayout(QApplication &app)
    {
        SftpBrowserWidget w;
        w.setCurrentPath(QStringLiteral("/home/deploy/projects/cube-shell/releases/current"));
        SftpFileInfoList entries;
        for (const QString &name : {QStringLiteral("assets"), QStringLiteral("config"),
                                   QStringLiteral(".env"), QStringLiteral("README.md"),
                                   QStringLiteral("release.tar.gz")}) {
            SftpFileInfo entry;
            entry.filename = name;
            entry.mode = name.contains(QLatin1Char('.')) ? 0100644 : 0040755;
            entry.size = 4096;
            entry.mtime = 1796688000;
            entries.append(entry);
        }
        w.populate(w.currentPath(), entries);
        auto *p = w.m_transfers;
        const int done = p->add(P::Upload, "/local/README.md", "/remote/README.md", 4096);
        p->finish(done, P::Succeeded);
        const int failed = p->add(P::Download, "/local/release.tar.gz", "/remote/release.tar.gz", 2048000);
        p->finish(failed, P::Failed, QStringLiteral("Permission denied"));
        auto *details = button<QToolButton>(*p, QStringLiteral("传输详情"));
        auto *drawer = p->findChild<QWidget *>(QStringLiteral("sftpTransferDrawer"));
        const QString preview = qEnvironmentVariable("CUBESHELL_BROWSER_PREVIEW_DIR");
        if (!preview.isEmpty()) CHECK(QDir().mkpath(preview));
        for (auto appearance : {ThemeManager::Appearance::Light, ThemeManager::Appearance::Dark}) {
            ThemeManager::applyTheme(&app, appearance);
            for (int pointSize : {12, 16}) {
                w.setStyleSheet(QStringLiteral("QWidget { font-size: %1pt; }").arg(pointSize));
                for (int width : {280, 360}) {
                    w.resize(width, 660);
                    w.show();
                    details->setChecked(true);
                    QCoreApplication::processEvents();
                    CHECK(w.width() == width && drawer->isVisible());
                    CHECK(!drawer->isWindow() && w.m_tree->height() >= 160);
                    CHECK(drawer->width() <= w.width());
                    auto *progress = p->findChild<QProgressBar *>();
                    CHECK(progress->fontMetrics().horizontalAdvance(progress->text()) <= progress->width());
                    for (auto *button : drawer->findChildren<QPushButton *>()) {
                        const QRect bounds(button->mapTo(drawer, QPoint()), button->size());
                        CHECK(drawer->rect().contains(bounds));
                    }
                    if (!preview.isEmpty()) {
                        const QString name = QStringLiteral("/sftp-%1-%2pt-%3.png")
                            .arg(ThemeManager::appearanceToString(appearance)).arg(pointSize).arg(width);
                        CHECK(w.grab().save(preview + name));
                    }
                    const int expandedTreeHeight = w.m_tree->height();
                    details->click();
                    CHECK(until([&] { return drawer->isHidden() && w.m_tree->height() > expandedTreeHeight; }));
                }
            }
        }
        return true;
    }

    static bool hiddenRemoteEntries()
    {
        SftpBrowserWidget w;
        w.setCurrentPath(QStringLiteral("/srv/project"));
        SftpFileInfo visible, hidden, directory;
        visible.filename = QStringLiteral("visible.txt");
        hidden.filename = QStringLiteral(".secret");
        directory.filename = QStringLiteral(".config");
        directory.mode = 0040755;
        w.populate(w.currentPath(), {visible, hidden, directory});
        auto *toggle = w.findChild<QToolButton *>(QStringLiteral("fileBrowserHiddenFiles"));
        CHECK(toggle && toggle->isChecked() && toggle->isEnabled());
        auto *folder = w.findDirectoryItem(QStringLiteral("/srv/project/.config"));
        CHECK(folder);
        w.populateDirectory(folder, QStringLiteral("/srv/project/.config"), {visible});
        folder->setData(0, kChildrenStateRole, ChildrenLoaded);
        w.m_tree->setCurrentItem(folder->child(0));
        toggle->click();
        CHECK(folder->isHidden() && folder->child(0)->isHidden());
        CHECK(w.m_tree->selectedItems().isEmpty());
        w.m_filterEdit->setText(QStringLiteral("visible"));
        CHECK(w.m_status->toolTip().endsWith(QStringLiteral("匹配 1 项")));
        w.populate(w.currentPath(), {visible, hidden, directory}, true);
        CHECK(folder->isHidden() && folder->child(0)->isHidden());
        toggle->click();
        CHECK(!folder->isHidden() && !folder->child(0)->isHidden());
        CHECK(w.m_status->toolTip().endsWith(QStringLiteral("匹配 2 项")));
        return true;
    }

    static bool cancelDuringScan()
    {
        QTemporaryDir local;
        CHECK(local.isValid());
        SftpBrowserWidget w;
        w.setClient(std::make_shared<SshClient>()); // 不联网：回调留在 UI 事件队列中。
        w.enqueueDownload("/folder", local.filePath("folder"), 0, true);
        w.enqueueDownload("/queued", local.filePath("queued"), 100);
        w.dispatchNextDownload();
        auto *p = w.m_transfers;
        CHECK(p->task(0).state == P::Running && p->task(1).state == P::Queued);
        button<QToolButton>(*p, QStringLiteral("取消"))->click();
        CHECK(p->task(1).state == P::Cancelled && w.m_downloadQueue.isEmpty());
        CHECK(until([&]{return p->task(0).state == P::Cancelled && !p->cancelling();}));
        CHECK(w.m_currentDownload == -1);
        w.setClient(nullptr);
        CHECK(p->isHidden());
        return true;
    }

    static bool loopback()
    {
        const int port = qEnvironmentVariableIntValue("CUBESHELL_TEST_SFTP_PORT");
        CHECK(port > 0 && port <= 65535);
        QTemporaryDir local;
        CHECK(local.isValid());
        auto client = std::make_shared<SshClient>();
        client->setHost(QStringLiteral("127.0.0.1"), quint16(port));
        client->setUsername(QStringLiteral("fixture"));
        client->setPassword(qEnvironmentVariable("CUBESHELL_TEST_SFTP_PASSWORD"));
        client->setHostKeyVerification(HostKeyVerification::Off);
        SshError error;
        CHECK(client->connectToHost(nullptr, error));
        SftpBrowserWidget w;
        w.setClient(client);
        CHECK(until([&] { return !w.currentPath().isEmpty(); }));
        auto *p = w.m_transfers;
        auto *sftp = w.m_sftp;
        w.m_uploader->setMetadataDir(local.filePath("meta"));
        const QString base = w.currentPath() + "/feedback-" + QUuid::createUuid().toString(QUuid::Id128);
        CHECK(sftp->mkdir(base, 0700, &error));
        const QString a = base + "/a", b = base + "/b", u = base + "/upload";
        const QByteArray payload(512 * 1024, 'a');
        CHECK(sftp->writeFile(a, payload, error));
        const QString localA = local.filePath("a"), localB = local.filePath("b"), localU = local.filePath("upload");
        QStringList downloaded;
        QObject::connect(sftp, &SftpClient::transferFinished, &w,
                         [&](const QString &path, bool, const QString &) { downloaded << path; });
        w.enqueueDownload(a, localA, payload.size()); // 成功项不得因重试被再次分发
        w.enqueueDownload(b, localB, 5);              // 远端文件暂时不存在
        w.enqueueUpload(localU, u);                  // 本地文件暂时不存在
        w.dispatchNextDownload();
        CHECK(until([&]{return p->task(0).state == P::Succeeded && p->task(1).state == P::Failed && p->task(2).state == P::Failed;}));
        QFile got(localA);
        CHECK(got.open(QIODevice::ReadOnly) && got.readAll() == payload);
        CHECK(!p->task(1).error.isEmpty() && !p->task(2).error.isEmpty());
        CHECK(sftp->writeFile(b, "retry", error));
        QFile source(localU);
        CHECK(source.open(QIODevice::WriteOnly) && source.write("upload") == 6);
        source.close();
        button<QToolButton>(*p, QStringLiteral("传输详情"))->click();
        button<QPushButton>(*p, QStringLiteral("重试全部失败项"))->click();
        CHECK(until([&]{return p->task(1).state == P::Succeeded && p->task(2).state == P::Succeeded;}));
        got.close(); got.setFileName(localB);
        CHECK(got.open(QIODevice::ReadOnly) && got.readAll() == "retry");
        CHECK(sftp->readFile(u, error) == "upload");
        CHECK(downloaded == (QStringList{a,b,b}));

        // 空目录和散文件同批，扫描无子文件时也必须继续消费下载队列。
        CHECK(sftp->mkdir(base + "/empty", 0700, &error));
        const QString empty = local.filePath("empty");
        w.enqueueDownload(base + "/empty", empty, 0, true);
        w.enqueueDownload(a, local.filePath("again"), payload.size());
        w.dispatchNextDownload();
        CHECK(until([&]{return p->task(3).state == P::Succeeded && p->task(4).state == P::Succeeded;}));
        CHECK(QDir(empty).exists() && QFileInfo(local.filePath("again")).size() == payload.size());
        // Prepare real outbound URLs, including empty files, empty folders and a
        // legal sibling named "a.part". Copy the entire batch to another session.
        CHECK(sftp->writeFile(base + "/a.part", "not a sidecar", error));
        CHECK(sftp->writeFile(base + "/zero", {}, error));
        w.setCurrentPath(w.currentPath());
        w.refresh();
        CHECK(until([&] {return w.findDirectoryItem(base) != nullptr;}));
        w.m_tree->setCurrentItem(w.findDirectoryItem(base));
        w.prepareDrag({base});
        CHECK(until([&] {return w.m_dragBatch && w.m_dragBatch->pending.isEmpty();}));
        auto batch = w.m_dragBatch;
        const QString staged = batch->local.first();
        CHECK(QDir(staged + "/empty").exists() && QFileInfo::exists(staged + "/zero"));
        QFile sidecar(staged + "/a.part");
        CHECK(sidecar.open(QIODevice::ReadOnly) && sidecar.readAll() == "not a sidecar");
        sidecar.close();
        auto other = std::make_shared<SshClient>();
        other->setHost("127.0.0.1", quint16(port));
        other->setUsername("fixture");
        other->setPassword(qEnvironmentVariable("CUBESHELL_TEST_SFTP_PASSWORD"));
        other->setHostKeyVerification(HostKeyVerification::Off);
        CHECK(other->connectToHost(nullptr, error));
        SftpBrowserWidget receiver;
        receiver.setClient(other);
        CHECK(until([&] { return !receiver.currentPath().isEmpty(); }));
        receiver.m_uploader->setMetadataDir(local.filePath("receiver-meta"));
        const QString target = base + "-target";
        CHECK(sftp->mkdir(target, 0700, &error));
        const QString copy = target + '/' + QFileInfo(base).fileName();
        CHECK(receiver.receiveDrop(batch->local, target, batch->storage));
        batch.reset();
        w.m_dragBatch.reset(); // source no longer owns the temporary URLs
        CHECK(until([&] { return !QFileInfo::exists(staged); }));
        CHECK(receiver.m_sftp->readFile(copy + "/a", error) == payload);
        CHECK(receiver.m_sftp->readFile(copy + "/a.part", error) == "not a sidecar");
        SftpFileInfo info;
        CHECK(until([&] { return receiver.m_sftp->stat(copy + "/empty", info, error) && info.isDirectory(); }));
        CHECK(receiver.m_sftp->stat(copy + "/zero", info, error) && info.size == 0);
        CHECK(sftp->removeRecursive(target, &error));
        receiver.setClient(nullptr);
        CHECK(sftp->removeRecursive(base, &error));
        w.setClient(nullptr);
        return true;
    }
};
}

int main(int argc, char **argv)
{
    QTemporaryDir home;
    if (!home.isValid()) return 1;
    qputenv("HOME", home.path().toUtf8());
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    if (!testFeedback() || !SftpTransferFeedbackTest::hiddenRemoteEntries()
        || !SftpTransferFeedbackTest::cancelDuringScan()) return 1;
    if (!SftpTransferFeedbackTest::drawerLayout(app)) return 1;
    if (app.arguments().contains(QStringLiteral("--loopback")) && !SftpTransferFeedbackTest::loopback()) return 1;
    qInfo() << "SFTP transfer feedback checks passed";
    return 0;
}
