// HermesTaskModel.cpp — see HermesTaskModel.h for the port map.
// 对应Python: core/hermes/cron_widget.py 的 CronWorker

#include "hermes/HermesTaskModel.h"

#include <QCoreApplication>
#include <QDateTime>

#include "hermes/HermesBackend.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QtConcurrent>

namespace cubeshell {

namespace {
bool validComponent(const QString &part)
{
    return !part.isEmpty() && part != "." && part != ".." && !part.contains('/')
        && !part.contains('\\') && !part.contains(QChar::Null);
}

QString outputDirectory(HermesBackend *backend, const QString &profile, const QString &id)
{
    if (!validComponent(id) || (!profile.isEmpty() && !validComponent(profile)))
        return {};
    return HermesBackend::profileDirectory(backend->hermesHome(), profile) + "/cron/output/" + id;
}
} // namespace

// ---------------------------------------------------------------------------
// HermesCronJob
// ---------------------------------------------------------------------------

HermesCronJob HermesCronJob::fromJson(const QJsonObject &obj, const QString &profile)
{
    HermesCronJob job;
    job.raw = obj;
    job.id = obj.value(QStringLiteral("id")).toVariant().toString();
    if (job.id.isEmpty())
        job.id = obj.value("job_id").toVariant().toString();
    job.name = obj.value(QStringLiteral("name")).toString();

    // schedule 可能是对象 {"expr": "...", "display": "..."} 或字符串
    // 对应Python: CronJobDialog._populate_data 的 schedule 兼容处理
    const QJsonValue sched = obj.value(QStringLiteral("schedule"));
    if (sched.isObject()) {
        const QJsonObject so = sched.toObject();
        job.schedule = so.value(QStringLiteral("display")).toString();
        if (job.schedule.isEmpty())
            job.schedule = so.value(QStringLiteral("expr")).toString(so.value("expression").toString());
    } else {
        job.schedule = sched.toVariant().toString();
    }

    // 状态兼容 state/status/enabled 字段
    // 对应Python: _populate_table 的 status 计算
    job.state = obj.value(QStringLiteral("state"))
                    .toString(obj.value(QStringLiteral("status"))
                                  .toString(QStringLiteral("unknown")));
    job.enabled = obj.value(QStringLiteral("enabled")).toBool(true);
    if (!job.enabled)
        job.state = QStringLiteral("paused");

    // 上次运行兼容 last_run_at/last_run
    job.lastRun = obj.value(QStringLiteral("last_run_at"))
                      .toString(obj.value(QStringLiteral("last_run")).toString());
    // 投递目标兼容 deliver/deliver_to
    job.deliver = obj.value(QStringLiteral("deliver"))
                      .toString(obj.value(QStringLiteral("deliver_to"))
                                    .toString(QStringLiteral("none")));
    if (job.schedule.isEmpty())
        job.schedule = obj.value("schedule_display").toString();
    job.prompt = obj.value(QStringLiteral("prompt")).toString();

    // Copied jobs can still carry their original profile_source. The file owns the job.
    job.profileSource = profile.isEmpty() ? QStringLiteral("default") : profile;
    return job;
}

// ---------------------------------------------------------------------------
// HermesTaskModel
// ---------------------------------------------------------------------------

HermesTaskModel::HermesTaskModel(HermesBackend *backend, QObject *parent)
    : QObject(parent)
    , m_backend(backend)
{
}

HermesTaskModel::~HermesTaskModel()
{
    for (QFuture<void> &f : m_futures)
        f.waitForFinished();
}

void HermesTaskModel::schedule(std::function<void()> job)
{
    for (int i = m_futures.size() - 1; i >= 0; --i) {
        if (m_futures.at(i).isFinished())
            m_futures.removeAt(i);
    }
    m_futures.append(m_backend->run(std::move(job)));
}

QStringList HermesTaskModel::profileArgs(const QString &profile) const
{
    // 对应Python: args = ["-p", profile] + ... 的 profile 前缀
    if (profile.isEmpty())
        return {};
    return {QStringLiteral("-p"), profile};
}

// 对应Python: CronWorker._parse_jobs_file
QList<HermesCronJob> HermesTaskModel::parseJobsFile(const QString &content,
                                                    const QString &profileName)
{
    QList<HermesCronJob> jobs;
    if (content.trimmed().isEmpty())
        return jobs;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(content.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError)
        return jobs;

    QJsonArray arr;
    if (doc.isObject())
        arr = doc.object().value(QStringLiteral("jobs")).toArray();
    else if (doc.isArray())
        arr = doc.array();

    for (const QJsonValue &v : arr) {
        if (v.isObject())
            jobs.append(HermesCronJob::fromJson(v.toObject(), profileName));
    }
    return jobs;
}

// 对应Python: CronWorker._do_load_jobs
void HermesTaskModel::loadJobs()
{
    schedule([this]() {
        const QString home = m_backend->hermesHome();
        QList<HermesCronJob> allJobs;

        // 扫描所有 profile 目录下的 cron/jobs.json
        const QString profilesDir = home + QStringLiteral("/profiles");
        if (m_backend->fileExists(profilesDir)) {
            const QStringList profiles = m_backend->listDir(profilesDir);
            for (const QString &profileName : profiles) {
                if (!validComponent(profileName) || profileName.startsWith('.') || profileName == "default")
                    continue;
                const QString jobsPath = profilesDir + QLatin1Char('/')
                    + profileName + QStringLiteral("/cron/jobs.json");
                if (m_backend->fileExists(jobsPath))
                    allJobs += parseJobsFile(m_backend->readFile(jobsPath),
                                             profileName);
            }
        }
        // 也检查顶层 cron/jobs.json(default profile 可能存此处)
        const QString defaultJobsPath = home + QStringLiteral("/cron/jobs.json");
        if (m_backend->fileExists(defaultJobsPath))
            allJobs += parseJobsFile(m_backend->readFile(defaultJobsPath),
                                     QStringLiteral("default"));

        emit jobsLoaded(allJobs);
    });
}

void HermesTaskModel::runJobCommand(const QString &label, const QStringList &args)
{
    const auto result = m_backend->execCliDetailed(args);
    if (result.ok)
        emit commandDone(label, result.stdoutText);
    else
        emit errorOccurred(label + " · " + (result.stderrText.isEmpty() ? result.stdoutText : result.stderrText));
}

// 对应Python: CronWorker._do_create_job
void HermesTaskModel::createJob(const QString &scheduleExpr, const QString &prompt,
                                const QString &name, const QString &skills,
                                const QString &deliverTo)
{
    schedule([this, scheduleExpr, prompt, name, skills, deliverTo]() {
        QStringList args = m_backend->scoped({"cron", "create", normalizedSchedule(scheduleExpr), prompt});
        if (!name.isEmpty())
            args << QStringLiteral("--name") << name;
        for (const auto &skill : skills.split(',', Qt::SkipEmptyParts))
            if (!skill.trimmed().isEmpty())
                args << QStringLiteral("--skill") << skill.trimmed();
        if (!deliverTo.isEmpty() && deliverTo != QLatin1String("none"))
            args << QStringLiteral("--deliver") << deliverTo;
        runJobCommand(QCoreApplication::translate("HermesTaskModel", "创建任务"), args);
    });
}

// 对应Python: CronWorker._do_delete_job
void HermesTaskModel::removeJob(const QString &jobId, const QString &profile)
{
    schedule([this, jobId, profile]() {
        QStringList args = profileArgs(profile);
        args << QStringLiteral("cron") << QStringLiteral("remove") << jobId;
        runJobCommand(QCoreApplication::translate("HermesTaskModel", "删除任务"), args);
    });
}

// 对应Python: CronWorker._do_pause_resume("pause")
void HermesTaskModel::pauseJob(const QString &jobId, const QString &profile)
{
    schedule([this, jobId, profile]() {
        QStringList args = profileArgs(profile);
        args << QStringLiteral("cron") << QStringLiteral("pause") << jobId;
        runJobCommand(QCoreApplication::translate("HermesTaskModel", "暂停任务"), args);
    });
}

// 对应Python: CronWorker._do_pause_resume("resume")
void HermesTaskModel::resumeJob(const QString &jobId, const QString &profile)
{
    schedule([this, jobId, profile]() {
        QStringList args = profileArgs(profile);
        args << QStringLiteral("cron") << QStringLiteral("resume") << jobId;
        runJobCommand(QCoreApplication::translate("HermesTaskModel", "恢复任务"), args);
    });
}

// 对应Python: CronWorker._do_run_job
void HermesTaskModel::runJobNow(const QString &jobId, const QString &profile)
{
    schedule([this, jobId, profile]() {
        // 1. 标记任务为立即触发
        QStringList args = profileArgs(profile);
        args << QStringLiteral("cron") << QStringLiteral("run") << jobId;
        auto result = m_backend->execCliDetailed(args, 120000);
        // Older gateways only queue a run. Avoid a second tick after synchronous execution.
        if (result.ok && result.stdoutText.contains("next scheduler tick", Qt::CaseInsensitive)) {
            const auto tick = m_backend->execCliDetailed(profileArgs(profile)
                + QStringList{"cron", "tick"}, 120000);
            if (!tick.ok)
                result = tick;
            else
                result.stdoutText += '\n' + tick.stdoutText;
        }
        if (!result.ok)
            emit errorOccurred(result.stderrText.isEmpty() ? result.stdoutText : result.stderrText);
        else
            emit commandDone(QCoreApplication::translate("HermesTaskModel", "立即执行"), result.stdoutText);
    });
}

// 对应Python: CronWorker._do_load_output
void HermesTaskModel::loadOutput(const QString &jobId, const QString &profile)
{
    schedule([this, jobId, profile]() {
        const QString outputDir = outputDirectory(m_backend, profile, jobId);
        QStringList files = outputDir.isEmpty() ? QStringList{} : m_backend->listDir(outputDir);
        if (files.isEmpty()) {
            emit outputLoaded(QCoreApplication::translate("HermesTaskModel", "暂无执行日志"), jobId, profile);
            return;
        }
        // 按文件名倒序取最近的日志(假设文件名包含时间戳)
        std::sort(files.begin(), files.end(), std::greater<QString>());
        const QStringList recent = files.mid(0, 5);

        QString logContent;
        for (const QString &fname : recent) {
            const QString content =
                m_backend->readFile(outputDir + QLatin1Char('/') + fname);
            logContent += QStringLiteral("━━━ %1 ━━━\n%2\n\n").arg(fname, content);
        }
        emit outputLoaded(logContent.isEmpty()
                              ? QCoreApplication::translate("HermesTaskModel", "暂无执行日志") : logContent, jobId, profile);
    });
}

// 对应Python: CronWorker._do_clear_output
void HermesTaskModel::clearOutput(const QString &jobId, const QString &profile)
{
    schedule([this, jobId, profile]() {
        const QString outputDir = outputDirectory(m_backend, profile, jobId);
        if (outputDir.isEmpty() || !m_backend->fileExists(outputDir)) {
            emit commandDone(QCoreApplication::translate("HermesTaskModel", "清除日志"), QCoreApplication::translate("HermesTaskModel", "无日志可清除"));
            return;
        }
        const QStringList files = m_backend->listDir(outputDir);
        int count = 0;
        for (const QString &fname : files) {
            if (validComponent(fname) && m_backend->deleteFile(outputDir + QLatin1Char('/') + fname))
                ++count;
        }
        emit commandDone(QCoreApplication::translate("HermesTaskModel", "清除日志"),
                         QCoreApplication::translate("HermesTaskModel", "已清除 %1 条日志").arg(count));
    });
}

// ---------------------------------------------------------------------------
// cron expression validation
// ---------------------------------------------------------------------------

// 每个字段允许:* 或 数字/范围/列表,可带 /step。范围按字段位置校验。
static bool validateCronField(const QString &field, int minVal, int maxVal)
{
    static const QRegularExpression tokenRe(
        QStringLiteral("^(\\*|\\d+(-\\d+)?)(/\\d+)?$"));
    const QStringList tokens = field.split(QLatin1Char(','));
    if (tokens.isEmpty())
        return false;
    for (const QString &token : tokens) {
        const QRegularExpressionMatch m = tokenRe.match(token);
        if (!m.hasMatch())
            return false;
        if (token.contains('/') && token.section('/', 1).toInt() <= 0)
            return false;
        if (token.startsWith(QLatin1Char('*')))
            continue;
        const QString base = token.section(QLatin1Char('/'), 0, 0);
        const QStringList range = base.split(QLatin1Char('-'));
        for (const QString &numStr : range) {
            bool ok = false;
            const int num = numStr.toInt(&ok);
            if (!ok || num < minVal || num > maxVal)
                return false;
        }
        if (range.size() == 2 && range.at(0).toInt() > range.at(1).toInt())
            return false;
    }
    return true;
}

QString HermesTaskModel::normalizedSchedule(const QString &expr)
{
    // Older Hermes versions only accept numeric cron fields.
    static const QMap<QString, QString> aliases{
        {"@yearly", "0 0 1 1 *"}, {"@annually", "0 0 1 1 *"},
        {"@monthly", "0 0 1 * *"}, {"@weekly", "0 0 * * 0"},
        {"@daily", "0 0 * * *"}, {"@hourly", "0 * * * *"}
    };
    const auto value = expr.simplified();
    return aliases.value(value, value);
}

bool HermesTaskModel::validateCronExpression(const QString &expr, QString *errorOut)
{
    const QString trimmed = normalizedSchedule(expr);
    if (trimmed.isEmpty()) {
        if (errorOut)
            *errorOut = QCoreApplication::translate("HermesTaskModel", "计划表达式不能为空");
        return false;
    }
    static const QRegularExpression duration(QStringLiteral("^(?:every )?[1-9][0-9]*[mhd]$"));
    if (duration.match(trimmed).hasMatch()
        || (trimmed.contains('T') && QDateTime::fromString(trimmed, Qt::ISODate).isValid()))
        return true;

    const QStringList fields =
        trimmed.split(QRegularExpression(QStringLiteral("\\s+")),
                      Qt::SkipEmptyParts);
    if (fields.size() != 5) {
        if (errorOut)
            *errorOut = QCoreApplication::translate("HermesTaskModel", "cron 表达式应为 5 个字段(分 时 日 月 周)");
        return false;
    }
    struct { int minVal; int maxVal; QString label; } limits[5] = {
        {0, 59, tr("分钟")}, {0, 23, tr("小时")}, {1, 31, tr("日")},
        {1, 12, tr("月")}, {0, 7, tr("星期")},
    };
    for (int i = 0; i < 5; ++i) {
        if (!validateCronField(fields.at(i), limits[i].minVal, limits[i].maxVal)) {
            if (errorOut)
                *errorOut = QCoreApplication::translate("HermesTaskModel", "字段 %1(%2)非法: %3")
                                .arg(i + 1)
                                .arg(limits[i].label,
                                     fields.at(i));
            return false;
        }
    }
    return true;
}

} // namespace cubeshell
