#pragma once

#include <QDate>
#include <QLocale>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include "intake.h"
#include "store.h"

// The health data as the window sees it: one day of entries, the measures in
// use, and the history of one measure. Read from the database, and read
// again whenever a command changes it.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList measures READ measures NOTIFY changed)
    Q_PROPERTY(QVariantList entries READ entries NOTIFY changed)
    Q_PROPERTY(QVariantList readings READ readings NOTIFY changed)
    Q_PROPERTY(QVariantList due READ due NOTIFY changed)
    Q_PROPERTY(QVariantList days READ days NOTIFY changed)
    Q_PROPERTY(QVariantList structure READ structure NOTIFY changed)
    Q_PROPERTY(QDate day READ day NOTIFY changed)
    Q_PROPERTY(bool today READ today NOTIFY changed)
    Q_PROPERTY(int daysAgo READ daysAgo NOTIFY changed)
    Q_PROPERTY(qint64 dayNoon READ dayNoon NOTIFY changed)
    Q_PROPERTY(QString measure READ measure WRITE setMeasure NOTIFY changed)
    Q_PROPERTY(QVariantMap history READ history NOTIFY changed)
    Q_PROPERTY(QString readerName READ readerName NOTIFY changed)
    Q_PROPERTY(QString readerOffer READ readerOffer NOTIFY changed)
    Q_PROPERTY(bool canRestore READ canRestore NOTIFY changed)
    Q_PROPERTY(QString problem READ problem NOTIFY changed)
    Q_PROPERTY(int busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString passphrase READ passphrase NOTIFY passphraseChanged)
    Q_PROPERTY(bool micAvailable READ micAvailable CONSTANT)
    Q_PROPERTY(bool recording READ recording NOTIFY recordingChanged)
    Q_PROPERTY(double zoom READ zoom WRITE setZoom NOTIFY zoomChanged)
    Q_PROPERTY(bool measuresShown READ measuresShown WRITE setMeasuresShown NOTIFY panesChanged)

public:
    // An empty folder means the user's own data; a test gives a scratch
    // folder and a keyring of its own.
    explicit Backend(const QString &folder = {}, Keyring *keyring = nullptr, QObject *parent = nullptr);

    // The measures that have readings, most used first. Each a map of key,
    // name, last (its newest value as text), when (milliseconds), points
    // (the days of the last two weeks, 0 to 1) and due.
    QVariantList measures() const { return m_measures; }
    // The entries of the open day, oldest first. Each a map of id, time,
    // kind, text, state, problem, reader and count (of its readings).
    QVariantList entries() const { return m_entries; }
    // The readings of the open day in the order of their entries. Each a
    // map of id, entry, name, value, held, note, time and first (the first
    // reading of its entry).
    QVariantList readings() const { return m_readings; }
    // Names of the measures usually logged by now that today lacks.
    QVariantList due() const { return m_due; }
    // The days that hold anything, newest first. Each a map of noon (of the
    // day, in milliseconds), entries and readings (how many), and open.
    QVariantList days() const { return m_days; }
    // The open day as it is stored, as the rows of a tree: the totals of
    // the day, then every entry with its readings. Each a map of indent,
    // label, value, note and head. Labels and notes are the names of the
    // stored fields, so they are the same in every language.
    QVariantList structure() const { return m_structure; }
    QDate day() const { return m_day; }
    bool today() const { return m_day == QDate::currentDate(); }
    int daysAgo() const { return int(m_day.daysTo(QDate::currentDate())); }
    // Noon of the open day in milliseconds: a date that is the same day in
    // every time zone the window may format it in.
    qint64 dayNoon() const { return QDateTime(m_day, QTime(12, 0)).toMSecsSinceEpoch(); }
    // The measure whose history is open; empty when none is.
    QString measure() const { return m_measure; }
    void setMeasure(const QString &key);
    // Of the open measure: name, unit, last, average7, average30, and
    // points, each a map of time, value (0 to 1 on the chart), label, date.
    QVariantMap history() const { return m_history; }
    QString readerName() const { return m_readerName; }
    // The agent to offer while no reader is chosen; empty once it was
    // chosen or turned down.
    QString readerOffer() const { return m_readerOffer; }
    bool canRestore();
    QString problem() const { return m_problem; }
    int busy() const { return m_intake.running(); }
    // The recovery passphrase of a database made in this run, until it is
    // put away.
    QString passphrase() const { return m_passphrase; }
    bool micAvailable() const { return !m_mic.isEmpty(); }
    bool recording() const { return m_recording; }
    double zoom() const { return m_zoom; }
    void setZoom(double zoom);
    bool measuresShown() const { return m_measuresShown; }
    void setMeasuresShown(bool shown);

    void setLanguage(const QString &language);

    // Adds what was typed or dictated; false with `problem` set on an error.
    Q_INVOKABLE bool submit(const QString &text, bool voice);
    // Adds the picture on the clipboard; false when there is none.
    Q_INVOKABLE bool pasteImage();
    Q_INVOKABLE bool addImageFile(const QUrl &url);
    Q_INVOKABLE void confirm(const QString &readingId);
    // The value of a reading as text to type over.
    Q_INVOKABLE QString typed(const QString &readingId);
    Q_INVOKABLE bool correct(const QString &readingId, const QString &text);
    Q_INVOKABLE void removeReading(const QString &readingId);
    Q_INVOKABLE void removeEntry(const QString &entryId);
    Q_INVOKABLE void restore();
    Q_INVOKABLE void readAgain(const QString &entryId);
    Q_INVOKABLE void shiftDay(int by);
    Q_INVOKABLE void goToday();
    // To the day that holds this moment; never a day after today.
    Q_INVOKABLE void goToDay(qint64 milliseconds);
    // The user's word on the offered reader.
    Q_INVOKABLE void acceptReader();
    Q_INVOKABLE void declineReader();
    Q_INVOKABLE void putAwayPassphrase();
    // Starts or stops dictation (Superwhisper), which types into the field.
    Q_INVOKABLE void toggleMic();
    Q_INVOKABLE void reload();

signals:
    void changed();
    void busyChanged();
    void passphraseChanged();
    void recordingChanged();
    void zoomChanged();
    void panesChanged();

private:
    void finish(bool ok, const QString &error);
    bool addImage(const QByteArray &image);

    Store m_store;
    Intake m_intake;
    QList<Metric> m_metrics;
    QVariantList m_measures, m_entries, m_readings, m_due, m_days, m_structure;
    QVariantMap m_history;
    QDate m_day = QDate::currentDate();
    QString m_measure, m_problem, m_readerName, m_readerOffer, m_passphrase, m_language = "en";
    QString m_settingsPath, m_mic;
    QLocale m_locale;
    double m_zoom = 1.0;
    bool m_measuresShown = true, m_recording = false;
    qint64 m_version = -1;
    QTimer m_poll;
};
