#include "intake.h"

#include <QEventLoop>

#include "catalog.h"

namespace {
const int MaxExamples = 8;
const int MaxAnswer = 20000;
}

Intake::Intake(Store *store, QObject *parent) : QObject(parent), m_store(store) {}

QString Intake::add(const QString &text, const QString &kind, const QByteArray &image, const QDateTime &time,
                    QString *error) {
    Entry entry;
    entry.kind = image.isEmpty() ? (kind == "voice" ? "voice" : "text") : "image";
    entry.text = Store::cleanText(text);
    entry.time = time.isValid() ? time : QDateTime::currentDateTime();
    if (entry.text.isEmpty() && image.isEmpty()) {
        if (error)
            *error = "There is nothing to add";
        return {};
    }
    if (!image.isEmpty() && Reader::imageType(image).isEmpty()) {
        if (error)
            *error = "This is not a picture (PNG, JPEG, WebP, GIF or BMP)";
        return {};
    }
    QList<Metric> metrics;
    if (!m_store->metrics(&metrics, error))
        return {};

    Proposal proposal;
    if (image.isEmpty() && Catalog::readLocally(entry.text, metrics, &proposal)) {
        entry.state = "read";
        entry.reader = "local";
        if (!m_store->addEntry(&entry, {}, error))
            return {};
        finish(entry, proposal, metrics, false);
        return entry.id;
    }

    entry.state = "reading";
    if (!m_store->addEntry(&entry, image, error))
        return {};
    read(entry, image, metrics, false);
    return entry.id;
}

bool Intake::readAgain(const QString &entryId, QString *error) {
    Entry entry;
    QList<Metric> metrics;
    if (!m_store->entry(entryId, &entry, error) || !m_store->metrics(&metrics, error))
        return false;
    if (entry.state == "reading") {
        if (error)
            *error = "This entry is being read";
        return false;
    }
    const QByteArray image = entry.hasImage ? m_store->image(entryId, nullptr) : QByteArray();
    entry.state = "reading";
    entry.problem.clear();
    if (!m_store->attach(entry, {}, {}, error))
        return false;
    read(entry, image, metrics, true);
    return true;
}

void Intake::sweep() {
    QList<Entry> entries;
    const QDateTime now = QDateTime::currentDateTime();
    if (!m_store->entries(now.addDays(-30), now.addSecs(-600), &entries, nullptr))
        return;
    for (Entry &entry : entries) {
        if (entry.state != "reading")
            continue;
        entry.state = "unread";
        entry.problem = "Reading was cut short";
        m_store->attach(entry, {}, {}, nullptr);
    }
}

void Intake::leave(Entry entry, const QString &state, const QString &problem) {
    entry.state = state;
    entry.problem = problem;
    m_store->attach(entry, {}, {}, nullptr);
    emit done(entry.id);
}

void Intake::read(Entry entry, const QByteArray &image, QList<Metric> metrics, bool replace) {
    const ReaderChoice choice = Reader::choice(*m_store);

    // A picture is turned into text on this machine when there is no model
    // to look at it, or the model cannot look.
    QString seen;
    if (!image.isEmpty() && !choice.seesPictures()) {
        QString problem;
        if (!Reader::ocr(image, &seen, &problem))
            return leave(entry, "unread", problem);
        Proposal local;
        if (Catalog::readLocally(seen, metrics, &local)) {
            entry.reader = "local";
            return finish(entry, local, metrics, replace);
        }
    }
    if (choice.kind == "none")
        return leave(entry, "unread", "No reader is chosen");

    QList<QJsonObject> examples;
    m_store->documents("examples", &examples, nullptr);
    examples = examples.mid(qMax(0, examples.size() - MaxExamples));

    auto *job = new ReaderJob(this);
    const QString imageName = image.isEmpty() || !choice.seesPictures() ? QString() : "entry." + Reader::imageType(image);
    const QString prompt = Reader::prompt(metrics, examples, entry.time, entry.text, imageName, seen);
    entry.reader = choice.name();
    connect(job, &ReaderJob::finished, this,
            [this, job, entry, replace](bool ok, const QByteArray &answer, const QString &problem) mutable {
        job->deleteLater();
        Proposal proposal;
        QString error = problem;
        if (ok && Catalog::parseProposal(answer, &proposal, &error)) {
            entry.answer = QString::fromUtf8(answer.left(MaxAnswer));
            // The catalog is read again: another entry may have changed it
            // while the model was at work.
            QList<Metric> metrics;
            if (m_store->metrics(&metrics, &error))
                finish(entry, proposal, metrics, replace);
            else
                leave(entry, "failed", error);
        } else {
            leave(entry, "failed", error);
        }
        --m_running;
        emit runningChanged();
    });
    ++m_running;
    emit runningChanged();
    job->start(choice, prompt, image);
}

void Intake::finish(Entry entry, const Proposal &proposal, QList<Metric> metrics, bool replace) {
    QList<Reading> readings;
    QList<Metric> changed;
    QStringList dropped;
    Proposal whole = proposal;
    // What the reader set aside as a remark is kept as a note.
    if (!whole.note.isEmpty() && Catalog::find(metrics, "note") >= 0) {
        Proposal::Item note;
        note.metric = "note";
        note.text = whole.note;
        whole.items.append(note);
    }
    Catalog::apply(whole, &metrics, entry.time, &readings, &changed, &dropped);
    if (readings.isEmpty()) {
        return leave(entry, entry.reader == "local" ? "unread" : "failed", "Nothing in it could be read as a measure");
    }

    QString error;
    if (replace)
        m_store->dropReadingsOf(entry.id, nullptr);
    entry.state = "read";
    entry.problem = dropped.isEmpty() ? QString() : QString("Not taken: %1").arg(dropped.join(", "));
    for (Reading &reading : readings)
        if (!reading.time.isValid())
            reading.time = entry.time;
    const QList<Record> records = Catalog::file(&readings, metrics, whole.foods);
    if (!m_store->attach(entry, readings, changed, &error, records)) {
        entry.state = "failed";
        entry.problem = error;
        m_store->attach(entry, {}, {}, nullptr);
    }
    emit done(entry.id);
}

void Intake::wait() {
    while (m_running > 0) {
        QEventLoop loop;
        connect(this, &Intake::runningChanged, &loop, &QEventLoop::quit);
        loop.exec();
    }
}

bool Intake::correct(const QString &readingId, const QString &typed, QString *error) {
    Reading reading;
    QList<Metric> metrics;
    if (!m_store->reading(readingId, &reading, error) || !m_store->metrics(&metrics, error))
        return false;
    const int index = Catalog::find(metrics, reading.metric);
    if (index < 0) {
        if (error)
            *error = "The measure of this reading is not in the catalog";
        return false;
    }
    const QString was = Catalog::format(metrics[index], reading);
    if (!Catalog::retype(metrics[index], typed, &reading, error))
        return false;
    // A value the user typed is no longer the reader's estimate.
    reading.estimated = false;
    if (!m_store->saveReading(reading, error))
        return false;
    const QString now = Catalog::format(metrics[index], reading);
    Entry entry;
    if (was != now && m_store->entry(reading.entry, &entry, nullptr) && entry.reader != "local" && !entry.reader.isEmpty())
        m_store->putDocument("examples", Store::newId(),
                             QJsonObject{{"text", entry.text.left(300)}, {"metric", reading.metric}, {"was", was},
                                         {"now", now}}, nullptr);
    return true;
}

bool Intake::confirm(const QString &readingId, QString *error) {
    Reading reading;
    if (!m_store->reading(readingId, &reading, error))
        return false;
    reading.held = false;
    reading.confidence = 1;
    reading.estimated = false;
    return m_store->saveReading(reading, error);
}
