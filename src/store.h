#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <functional>

#include "vault.h"

struct sqlite3;

// One measure the system knows: a row of the catalog. The catalog is data,
// not code: it starts with the common measures and gets a row for every new
// one that is entered. `raw` keeps whatever else the row held, so a field
// written by a later version survives a save by this one.
struct Metric {
    QString key;            // weight, blood_pressure, ferritin
    QString name;           // in English
    QJsonObject names;      // in other languages, by language code
    QString kind = "number"; // number, compound, scale, text
    QString unit;           // the unit values are stored in
    QString shown;          // the unit the user types, used for display
    QJsonObject units;      // unit -> [factor, offset]: stored = typed * factor + offset
    QStringList parts;      // of a compound: systolic, diastolic
    QStringList aliases;    // what the user calls it, lower case
    double min = qQNaN();   // the plausible range, in the stored unit
    double max = qQNaN();
    QString daily = "last"; // how a day is summed up: last, average, total
    QString origin = "learned"; // built-in or learned
    QString type;           // the kind of record it belongs to (Catalog::types); empty means by its key
    int uses = 0;
    QJsonObject raw;

    QJsonObject toJson() const;
    static Metric fromJson(const QJsonObject &object);

    QString displayUnit() const { return shown.isEmpty() ? unit : shown; }
    // The unit as the catalog spells it, whatever the case typed; empty when
    // the measure does not have it.
    QString findUnit(const QString &typed) const;
    bool toStored(double value, const QString &fromUnit, double *stored) const;
    double fromStored(double stored, const QString &toUnit) const;
    bool plausible(double stored) const;
    QString nameIn(const QString &language) const;
};

// One value at one time.
struct Reading {
    QString id;
    QString metric;         // key in the catalog
    QString entry;          // the entry it was read from
    QDateTime time;
    bool hasValue = false;
    double value = 0;       // in the stored unit of the measure
    QJsonObject parts;      // of a compound: {"systolic": 120, "diastolic": 80}
    QString text;           // of a text measure
    QString unit;           // the stored unit, repeated so a row stands alone
    QString note;
    QString source = "manual"; // later: connector:<name>
    double confidence = 1;
    bool held = false;      // waits for the user to confirm it
    bool estimated = false; // worked out by the reader (the macros of a food), not stated in the entry
    QString record;         // the record it is a field of
    QString span = "moment"; // moment: measured or taken then; day: the total of that whole day
    QString meal;           // of food: breakfast, lunch, dinner, snack
    QJsonObject raw;

    QJsonObject toJson() const;
    static Reading fromJson(const QJsonObject &object);
};

// One thing that was measured, eaten or done, with its readings as fields:
// a weigh-in (weight, body fat), a blood pressure measurement (pressure,
// pulse), a meal (its foods and nutrients), the steps of a day. A day is
// its records, by kind.
struct Record {
    QString id;
    QString type;           // a kind of record: Catalog::types
    QString day;            // the local day it belongs to: 2026-03-01
    QDateTime time;
    QString span = "moment"; // moment, or day: the total of the whole day
    QString meal;           // of a meal: breakfast, lunch, dinner, snack
    QString source = "manual"; // the device or app it came from
    QString entry;          // the entry it was read from
    QJsonArray items;       // of a meal: {name, amount, calories, protein, carbs, fat}
    QJsonObject raw;

    QJsonObject toJson() const;
    static Record fromJson(const QJsonObject &object);
};

// What the user gave: a line of text, dictated words or a picture. Readings
// are derived from it, and can be derived again by a better reader later.
struct Entry {
    QString id;
    QDateTime time;
    QString kind = "text";  // text, voice, image
    QString text;
    QString state = "read"; // read, reading, unread, failed
    QString reader;         // who read it: local, or the name of the model
    QString answer;         // what the reader answered, as it came
    QString problem;        // why it is unread or failed
    bool hasImage = false;
    QJsonObject raw;

    QJsonObject toJson() const;
    static Entry fromJson(const QJsonObject &object);
};

// The health database: one encrypted SQLite file (SQLCipher) that the window
// and the commands share. The only code that writes it. Every row is a JSON
// document with a few columns beside it for searching and for a later sync:
// `updated`, `rev`, `deleted`, `device`. Rows are never removed, only marked
// deleted, so another copy of the database can learn of the delete.
class Store {
public:
    // An empty folder means $XDG_DATA_HOME/healthbank.
    explicit Store(const QString &folder = {}, Keyring *keyring = nullptr);
    ~Store();
    Store(const Store &) = delete;
    Store &operator=(const Store &) = delete;

    // Opens the database, making it on the first run. A file that is not a
    // health database, or that the key does not open, is left as it is.
    bool open(QString *error);
    bool isOpen() const { return m_db != nullptr; }
    void close();
    QString folder() const { return m_vault.folder(); }
    QString path() const { return m_vault.databasePath(); }
    // The recovery passphrase, when this open made the key. Shown once.
    QString newPassphrase() const { return m_passphrase; }
    Vault &vault() { return m_vault; }

    bool metrics(QList<Metric> *metrics, QString *error);
    bool putMetrics(const QList<Metric> &metrics, QString *error);
    // Takes a learned measure out of the catalog. Refused for a built-in
    // one and for one that still has readings.
    bool forgetMetric(const QString &key, QString *error);

    // By time, oldest first; deleted ones are left out.
    bool entries(const QDateTime &from, const QDateTime &to, QList<Entry> *entries, QString *error);
    bool entry(const QString &id, Entry *entry, QString *error);
    QByteArray image(const QString &entryId, QString *error);
    // An empty metric means all of them.
    bool readings(const QDateTime &from, const QDateTime &to, const QString &metric, QList<Reading> *readings,
                  QString *error);
    bool reading(const QString &id, Reading *reading, QString *error);
    // When every entry (or reading) was, in milliseconds, oldest first.
    bool times(const QString &table, QList<qint64> *times, QString *error);
    // The newest reading of every measure that has one.
    bool latest(QList<Reading> *readings, QString *error);
    bool readingsOf(const QString &entryId, QList<Reading> *readings, QString *error);
    // By time, oldest first; deleted ones are left out.
    bool records(const QDateTime &from, const QDateTime &to, QList<Record> *records, QString *error);
    // Readings that are in no record yet: those an older version wrote.
    // Only those from `since` on, when it is valid.
    bool unfiled(const QDateTime &since, QList<Reading> *readings, QString *error);
    // The records made from an entry.
    bool recordsOf(const QString &entryId, QList<Record> *records, QString *error);
    // The readings of an entry, filed anew: its earlier records go.
    bool refile(const QString &entryId, const QList<Record> &records, const QList<Reading> &readings, QString *error);
    // True once file() has run on this database.
    bool filed();
    // Puts them into their records.
    bool file(const QList<Record> &records, const QList<Reading> &readings, QString *error);

    // Gives the entry its id (and its time, when it has none).
    bool addEntry(Entry *entry, const QByteArray &image, QString *error);
    // The outcome of reading an entry, in one step: its readings, the
    // catalog rows that changed, and the new state of the entry.
    // A reading that is the total of a day takes the place of an earlier
    // total of that day for the same measure from the same source.
    bool attach(const Entry &entry, const QList<Reading> &readings, const QList<Metric> &changed, QString *error,
                const QList<Record> &records = {});
    bool saveReading(const Reading &reading, QString *error);
    bool removeReading(const QString &id, QString *error);
    // The readings of an entry that is read again: gone, with nothing to
    // take back.
    bool dropReadingsOf(const QString &entryId, QString *error);
    // The whole id for its first letters, in `entries` or `readings`; empty
    // when none or more than one starts so.
    QString whole(const QString &table, const QString &start);
    // The entry goes with its readings; restore() brings all of it back.
    bool removeEntry(const QString &id, QString *error);
    bool restore(QString *error);
    bool canRestore();

    // Small documents by id: the tables `profile`, `settings`, `examples`.
    bool document(const QString &table, const QString &id, QJsonObject *document, QString *error);
    bool documents(const QString &table, QList<QJsonObject> *documents, QString *error);
    bool putDocument(const QString &table, const QString &id, const QJsonObject &document, QString *error);
    bool removeDocument(const QString &table, const QString &id, QString *error);

    // Everything that is not deleted, as one JSON object.
    bool exportAll(bool withImages, QJsonObject *all, QString *error);
    // Changes whenever another program writes the database.
    qint64 dataVersion();
    // A new key and a new recovery passphrase; the old ones stop working.
    bool rekey(QString *passphrase, QString *error);

    static QString cleanLine(const QString &text, int limit = MaxLine);
    static QString cleanText(const QString &text, int limit = MaxText);
    static QString newId();

    static constexpr int MaxLine = 200;
    static constexpr int MaxText = 8000;
    static constexpr int MaxImage = 12 * 1024 * 1024;
    static constexpr int MaxUndo = 20;
    static constexpr int SchemaVersion = 2;

private:
    bool openWith(const QByteArray &key, QString *error);
    bool prepare(QString *error);
    bool exec(const char *sql, QString *error);
    bool transaction(const std::function<bool(QString *)> &body, QString *error);
    bool putRow(const QString &table, const QString &id, const QJsonObject &document, QString *error);
    bool mark(const QString &table, const QString &id, bool deleted, QString *error);
    bool remember(const QJsonObject &what, QString *error);
    bool ready(QString *error);

    Vault m_vault;
    sqlite3 *m_db = nullptr;
    QString m_passphrase, m_device;
};
