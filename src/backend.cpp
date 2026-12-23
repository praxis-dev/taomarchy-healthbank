#include "backend.h"

#include <QBuffer>
#include <QClipboard>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMap>
#include <QMimeData>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>

#include "catalog.h"
#include "reader.h"

namespace {
const double MinZoom = 0.7, MaxZoom = 2.5;
const int SparkDays = 14, HistoryDays = 90;

QDateTime startOf(const QDate &date) {
    return QDateTime(date, QTime(0, 0));
}
}

Backend::Backend(const QString &folder, Keyring *keyring, QObject *parent)
    : QObject(parent), m_store(folder, keyring), m_intake(&m_store) {
    // Settings of the window are not health data: they live in the config
    // folder. With a data folder of its own (a test), they stay beside it.
    m_settingsPath = folder.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/healthbank/settings.ini"
        : folder + "/settings.ini";
    const QSettings settings(m_settingsPath, QSettings::IniFormat);
    const double zoom = settings.value("zoom", 1.0).toDouble();
    m_zoom = std::isfinite(zoom) ? qBound(MinZoom, zoom, MaxZoom) : 1.0;
    m_measuresShown = settings.value("measuresShown", true).toBool();
    m_mic = QStandardPaths::findExecutable("superwhisper");

    connect(&m_intake, &Intake::done, this, &Backend::reload);
    connect(&m_intake, &Intake::runningChanged, this, &Backend::busyChanged);

    QString error;
    if (m_store.open(&error) && Catalog::seed(m_store, &error)) {
        m_passphrase = m_store.newPassphrase();
        m_intake.sweep();
    } else {
        m_problem = error;
    }

    // A command may change the database while the window is open.
    m_poll.setInterval(1500);
    connect(&m_poll, &QTimer::timeout, this, [this] {
        if (m_store.isOpen() && m_store.dataVersion() != m_version)
            reload();
    });
    m_poll.start();
    reload();
}

void Backend::setLanguage(const QString &language) {
    if (language == m_language)
        return;
    m_language = language;
    m_locale = QLocale(language);
    reload();
}

void Backend::setZoom(double zoom) {
    // In whole tenths, so ten steps up and ten down end where they began.
    zoom = qBound(MinZoom, std::round(zoom * 10.0) / 10.0, MaxZoom);
    if (qFuzzyCompare(zoom, m_zoom))
        return;
    m_zoom = zoom;
    QSettings(m_settingsPath, QSettings::IniFormat).setValue("zoom", m_zoom);
    emit zoomChanged();
}

void Backend::setMeasuresShown(bool shown) {
    if (shown == m_measuresShown)
        return;
    m_measuresShown = shown;
    QSettings(m_settingsPath, QSettings::IniFormat).setValue("measuresShown", shown);
    emit panesChanged();
}

void Backend::setMeasure(const QString &key) {
    if (key == m_measure)
        return;
    m_measure = key;
    reload();
}

bool Backend::canRestore() {
    return m_store.canRestore();
}

void Backend::finish(bool ok, const QString &error) {
    m_problem = ok ? QString() : error;
    reload();
}

void Backend::reload() {
    if (!m_store.isOpen()) {
        emit changed();
        return;
    }
    QString error;
    const QDateTime now = QDateTime::currentDateTime();
    const QDate current = now.date();
    QList<Entry> entries;
    QList<Reading> ofDay, recent, latest;
    if (!m_store.metrics(&m_metrics, &error)
        || !m_store.entries(startOf(m_day), startOf(m_day.addDays(1)), &entries, &error)
        || !m_store.readings(startOf(current.addDays(-HistoryDays)), now.addDays(1), {}, &recent, &error)
        || !m_store.latest(&latest, &error)) {
        m_problem = error;
        emit changed();
        return;
    }
    m_version = m_store.dataVersion();

    // The day: entries, and the readings under them.
    m_entries.clear();
    m_readings.clear();
    m_structure.clear();
    QList<Reading> stored;
    QVariantList tree;
    const auto row = [](int indent, const QString &label, const QString &value, const QString &note, bool head) {
        return QVariantMap{{"indent", indent}, {"label", label}, {"value", value}, {"note", note}, {"head", head}};
    };
    for (const Entry &entry : entries) {
        QList<Reading> its;
        m_store.readingsOf(entry.id, &its, nullptr);
        stored.append(its);
        tree.append(row(1, "entry", entry.kind == "image" ? QString() : entry.text,
                        QString("time %1 · kind %2 · state %3 · reader %4")
                            .arg(entry.time.toLocalTime().toString("HH:mm"), entry.kind, entry.state,
                                 entry.reader.isEmpty() ? QString("-") : entry.reader), true));
        for (const Reading &reading : its) {
            const int index = Catalog::find(m_metrics, reading.metric);
            if (index < 0)
                continue;
            QString note = QString("source %1 · confidence %2").arg(reading.source, QString::number(reading.confidence, 'g', 2));
            if (reading.estimated)
                note += " · estimated";
            if (reading.held)
                note += " · held";
            note += " · id " + reading.id.left(8);
            tree.append(row(2, reading.metric, Catalog::format(m_metrics[index], reading, m_locale), note, false));
        }
        m_entries.append(QVariantMap{{"id", entry.id}, {"time", entry.time.toMSecsSinceEpoch()}, {"kind", entry.kind},
                                     {"text", entry.text}, {"state", entry.state}, {"problem", entry.problem},
                                     {"reader", entry.reader}, {"count", int(its.size())}});
        bool first = true;
        for (const Reading &reading : its) {
            const int index = Catalog::find(m_metrics, reading.metric);
            if (index < 0)
                continue;
            m_readings.append(QVariantMap{
                {"id", reading.id}, {"entry", entry.id}, {"name", m_metrics[index].nameIn(m_language)},
                {"value", (reading.estimated ? QString("≈ ") : QString()) + Catalog::format(m_metrics[index], reading, m_locale)},
                {"held", reading.held}, {"estimated", reading.estimated},
                {"note", reading.note}, {"time", reading.time.toMSecsSinceEpoch()}, {"first", first},
                {"key", reading.metric}});
            first = false;
        }
    }

    // The day as it is stored: what it adds up to, then what it holds.
    m_structure.append(row(0, "day", m_day.toString(Qt::ISODate),
                           QString("entries %1 · readings %2").arg(entries.size()).arg(stored.size()), true));
    if (!stored.isEmpty()) {
        m_structure.append(row(1, "totals", {}, {}, true));
        for (const Metric &metric : m_metrics) {
            if (metric.kind == "text")
                continue;
            const QList<Catalog::Day> perDay = Catalog::days(metric, stored);
            if (perDay.isEmpty())
                continue;
            m_structure.append(row(2, metric.key, Catalog::format(metric, perDay.last().reading, m_locale),
                                   QString("daily %1 · readings %2").arg(metric.daily).arg(perDay.last().count), false));
        }
    }
    m_structure.append(tree);

    // The days that hold anything, newest first.
    m_days.clear();
    QList<qint64> entryTimes, readingTimes;
    m_store.times("entries", &entryTimes, nullptr);
    m_store.times("readings", &readingTimes, nullptr);
    QMap<QDate, QPair<int, int>> counts;
    for (const qint64 time : entryTimes)
        counts[QDateTime::fromMSecsSinceEpoch(time).date()].first += 1;
    for (const qint64 time : readingTimes)
        counts[QDateTime::fromMSecsSinceEpoch(time).date()].second += 1;
    for (auto it = counts.constBegin(); it != counts.constEnd(); ++it)
        m_days.prepend(QVariantMap{{"noon", QDateTime(it.key(), QTime(12, 0)).toMSecsSinceEpoch()},
                                   {"entries", it.value().first}, {"readings", it.value().second},
                                   {"open", it.key() == m_day}});

    // The measures in use, most used first.
    QList<Metric> used;
    for (const Metric &metric : m_metrics)
        for (const Reading &reading : latest)
            if (reading.metric == metric.key)
                used.append(metric);
    std::stable_sort(used.begin(), used.end(), [](const Metric &a, const Metric &b) { return a.uses > b.uses; });
    const QStringList dueKeys = Catalog::due(m_metrics, recent, now);
    m_measures.clear();
    m_due.clear();
    for (const Metric &metric : used) {
        Reading last;
        for (const Reading &reading : latest)
            if (reading.metric == metric.key)
                last = reading;
        // The last two weeks as a small line: each day between the lowest
        // and the highest of them.
        QVariantList points;
        if (metric.kind != "text") {
            QList<double> values;
            double low = qInf(), high = -qInf();
            for (const Catalog::Day &day : Catalog::days(metric, recent)) {
                if (day.date.daysTo(current) >= SparkDays)
                    continue;
                const double value = Catalog::plotValue(metric, day.reading);
                values.append(value);
                low = qMin(low, value);
                high = qMax(high, value);
            }
            for (const double value : values)
                points.append(high > low ? (value - low) / (high - low) : 0.5);
        }
        const bool isDue = dueKeys.contains(metric.key);
        if (isDue)
            m_due.append(metric.nameIn(m_language));
        m_measures.append(QVariantMap{{"key", metric.key}, {"name", metric.nameIn(m_language)},
                                      {"last", Catalog::format(metric, last, m_locale)},
                                      {"when", last.time.toMSecsSinceEpoch()}, {"points", points}, {"due", isDue},
                                      {"isText", metric.kind == "text"}});
    }

    // The history of the open measure.
    m_history.clear();
    const int open = Catalog::find(m_metrics, m_measure);
    if (open < 0) {
        m_measure.clear();
    } else {
        const Metric &metric = m_metrics[open];
        const QList<Catalog::Day> days = Catalog::days(metric, recent);
        double low = qInf(), high = -qInf();
        for (const Catalog::Day &day : days) {
            const double value = Catalog::plotValue(metric, day.reading);
            if (std::isfinite(value)) {
                low = qMin(low, value);
                high = qMax(high, value);
            }
        }
        QVariantList points;
        for (const Catalog::Day &day : days) {
            const double value = Catalog::plotValue(metric, day.reading);
            points.append(QVariantMap{
                {"date", QDateTime(day.date, QTime(12, 0)).toMSecsSinceEpoch()}, {"ago", int(day.date.daysTo(current))},
                {"value", metric.kind == "text" || !std::isfinite(value) ? 0.5 : high > low ? (value - low) / (high - low) : 0.5},
                {"label", Catalog::format(metric, day.reading, m_locale)}});
        }
        m_history = QVariantMap{{"key", metric.key}, {"name", metric.nameIn(m_language)}, {"points", points},
                                {"isText", metric.kind == "text"}, {"days", HistoryDays}};
        Reading average;
        if (!days.isEmpty())
            m_history["last"] = Catalog::format(metric, days.last().reading, m_locale);
        if (Catalog::mean(metric, days, current.addDays(-6), current, &average))
            m_history["average7"] = Catalog::format(metric, average, m_locale);
        if (Catalog::mean(metric, days, current.addDays(-29), current, &average))
            m_history["average30"] = Catalog::format(metric, average, m_locale);
        if (metric.kind != "text" && std::isfinite(low)) {
            Reading edge;
            edge.hasValue = true;
            double stored = 0;
            // Parts of a compound are charted by the first one.
            metric.toStored(low, metric.displayUnit(), &stored);
            edge.value = stored;
            Metric plain = metric;
            plain.kind = "number";
            m_history["low"] = Catalog::format(plain, edge, m_locale);
            metric.toStored(high, metric.displayUnit(), &stored);
            edge.value = stored;
            m_history["high"] = Catalog::format(plain, edge, m_locale);
        }
    }

    const ReaderChoice choice = Reader::choice(m_store);
    m_readerName = choice.name();
    m_readerOffer.clear();
    if (choice.kind == "none") {
        QJsonObject offer;
        m_store.document("settings", "reader_offer", &offer, nullptr);
        const QString agent = Reader::suggested();
        if (!offer.value("declined").toBool() && !agent.isEmpty()) {
            ReaderChoice offered;
            offered.kind = "agent";
            offered.agent = agent;
            m_readerOffer = offered.name();
        }
    }
    emit changed();
}

bool Backend::submit(const QString &text, bool voice) {
    QString error;
    // An entry belongs to the day that is open: now when that is today,
    // noon of the day when it is an earlier one.
    const QDateTime time = today() ? QDateTime::currentDateTime() : QDateTime(m_day, QTime(12, 0));
    const bool ok = !m_intake.add(text, voice ? "voice" : "text", {}, time, &error).isEmpty();
    finish(ok, error);
    return ok;
}

bool Backend::addImage(const QByteArray &image) {
    QString error;
    const QDateTime time = today() ? QDateTime::currentDateTime() : QDateTime(m_day, QTime(12, 0));
    const bool ok = !m_intake.add({}, "image", image, time, &error).isEmpty();
    finish(ok, error);
    return ok;
}

bool Backend::pasteImage() {
    const QClipboard *clipboard = QGuiApplication::clipboard();
    if (!clipboard || !clipboard->mimeData() || !clipboard->mimeData()->hasImage())
        return false;
    const QImage image = clipboard->image();
    if (image.isNull())
        return false;
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return addImage(bytes);
}

bool Backend::addImageFile(const QUrl &url) {
    QFile file(url.isLocalFile() ? url.toLocalFile() : url.toString());
    if (!file.open(QIODevice::ReadOnly)) {
        finish(false, QString("Cannot read %1").arg(QFileInfo(file).fileName()));
        return false;
    }
    return addImage(file.read(Store::MaxImage + 1));
}

void Backend::confirm(const QString &readingId) {
    QString error;
    finish(m_intake.confirm(readingId, &error), error);
}

QString Backend::typed(const QString &readingId) {
    Reading reading;
    if (!m_store.reading(readingId, &reading, nullptr))
        return {};
    const int index = Catalog::find(m_metrics, reading.metric);
    return index < 0 ? QString() : Catalog::format(m_metrics[index], reading, m_locale);
}

bool Backend::correct(const QString &readingId, const QString &text) {
    QString error;
    const bool ok = m_intake.correct(readingId, text, &error);
    finish(ok, error);
    return ok;
}

void Backend::removeReading(const QString &readingId) {
    QString error;
    finish(m_store.removeReading(readingId, &error), error);
}

void Backend::removeEntry(const QString &entryId) {
    QString error;
    finish(m_store.removeEntry(entryId, &error), error);
}

void Backend::restore() {
    QString error;
    finish(m_store.restore(&error), error);
}

void Backend::readAgain(const QString &entryId) {
    QString error;
    finish(m_intake.readAgain(entryId, &error), error);
}

void Backend::shiftDay(int by) {
    const QDate day = m_day.addDays(by);
    if (day > QDate::currentDate())
        return;
    m_day = day;
    reload();
}

void Backend::goToDay(qint64 milliseconds) {
    const QDate day = QDateTime::fromMSecsSinceEpoch(milliseconds).date();
    if (!day.isValid() || day > QDate::currentDate())
        return;
    m_day = day;
    reload();
}

void Backend::goToday() {
    m_day = QDate::currentDate();
    reload();
}

void Backend::acceptReader() {
    const QString agent = Reader::suggested();
    if (agent.isEmpty())
        return;
    ReaderChoice choice;
    choice.kind = "agent";
    choice.agent = agent;
    QString error;
    const bool ok = Reader::setChoice(m_store, choice, &error);
    // What waited for a reader is read now.
    if (ok) {
        QList<Entry> waiting;
        const QDateTime now = QDateTime::currentDateTime();
        m_store.entries(now.addDays(-30), now.addDays(1), &waiting, nullptr);
        for (const Entry &entry : waiting)
            if (entry.state == "unread")
                m_intake.readAgain(entry.id, nullptr);
    }
    finish(ok, error);
}

void Backend::declineReader() {
    QString error;
    finish(m_store.putDocument("settings", "reader_offer", QJsonObject{{"declined", true}}, &error), error);
}

void Backend::putAwayPassphrase() {
    m_passphrase.clear();
    emit passphraseChanged();
}

void Backend::toggleMic() {
    if (m_mic.isEmpty())
        return;
    QProcess::startDetached(m_mic, {m_recording ? "stop" : "record"});
    m_recording = !m_recording;
    emit recordingChanged();
}
