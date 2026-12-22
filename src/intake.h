#pragma once

#include <QHash>
#include <QObject>

#include "catalog.h"
#include "reader.h"
#include "store.h"

// Takes what the user gives (a line, dictated words, a picture), keeps it as
// an entry and turns it into readings: with the catalog alone when the line
// is plain, or else through the reader the user chose. The window and the
// commands both use it.
class Intake : public QObject {
    Q_OBJECT

public:
    explicit Intake(Store *store, QObject *parent = nullptr);

    // Saves the entry and starts reading it; the id of the entry, or empty
    // on an error. A plain line is read before this returns. Anything else
    // is read by the model in the background: done() follows.
    QString add(const QString &text, const QString &kind, const QByteArray &image, const QDateTime &time,
                QString *error);
    // Reads an entry once more: one that is unread, failed, or read wrongly.
    // Its earlier readings are replaced when the new reading succeeds.
    bool readAgain(const QString &entryId, QString *error);
    // What the user typed over a reading. A change to what a model read is
    // kept as an example and shown to the model with later entries.
    bool correct(const QString &readingId, const QString &typed, QString *error);
    // The user says a held reading is right.
    bool confirm(const QString &readingId, QString *error);
    // Entries left in "reading" by a run that was closed become unread.
    void sweep();

    int running() const { return m_running; }
    // Returns when no model is at work any more. For commands.
    void wait();

signals:
    void done(const QString &entryId);
    void runningChanged();

private:
    void read(Entry entry, const QByteArray &image, QList<Metric> metrics, bool replace);
    void finish(Entry entry, const Proposal &proposal, QList<Metric> metrics, bool replace);
    void leave(Entry entry, const QString &state, const QString &problem);

    Store *m_store;
    int m_running = 0;
};
