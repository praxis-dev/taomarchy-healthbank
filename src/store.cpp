#include "store.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>
#include <cmath>
#include <sqlcipher/sqlite3.h>

namespace {
// 'HBNK': marks the file as a Healthbank database.
const int ApplicationId = 0x48424e4b;

bool fail(QString *error, const QString &message) {
    if (error)
        *error = message;
    return false;
}

QString stamp(const QDateTime &time) {
    // With the offset from UTC, so a time means the same after a journey.
    return time.isValid() ? time.toOffsetFromUtc(time.offsetFromUtc()).toString(Qt::ISODateWithMs) : QString();
}

QDateTime fromStamp(const QJsonValue &value) {
    return QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
}

QStringList strings(const QJsonValue &value, int limit) {
    QStringList list;
    for (const auto &item : value.toArray()) {
        const QString text = Store::cleanLine(item.toString(), 60);
        if (!text.isEmpty() && !list.contains(text) && list.size() < limit)
            list.append(text);
    }
    return list;
}

double number(const QJsonValue &value) {
    return value.isDouble() && std::isfinite(value.toDouble()) ? value.toDouble() : qQNaN();
}

QByteArray compact(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

// A prepared statement that is finalized when it goes out of scope.
class Statement {
public:
    Statement(sqlite3 *db, const char *sql) : m_db(db) {
        m_ok = sqlite3_prepare_v2(db, sql, -1, &m_statement, nullptr) == SQLITE_OK;
    }
    ~Statement() { sqlite3_finalize(m_statement); }
    bool ok() const { return m_ok; }
    QString problem() const { return QString::fromUtf8(sqlite3_errmsg(m_db)); }

    Statement &text(int index, const QString &value) {
        const QByteArray bytes = value.toUtf8();
        sqlite3_bind_text(m_statement, index, bytes.constData(), bytes.size(), SQLITE_TRANSIENT);
        return *this;
    }
    Statement &bytes(int index, const QByteArray &value) {
        sqlite3_bind_blob(m_statement, index, value.constData(), value.size(), SQLITE_TRANSIENT);
        return *this;
    }
    Statement &whole(int index, qint64 value) {
        sqlite3_bind_int64(m_statement, index, value);
        return *this;
    }
    // True while there is a row.
    bool next() { return m_ok && sqlite3_step(m_statement) == SQLITE_ROW; }
    // For a statement that returns nothing.
    bool run() {
        if (!m_ok)
            return false;
        const int result = sqlite3_step(m_statement);
        return result == SQLITE_DONE || result == SQLITE_ROW;
    }
    QString textAt(int column) const {
        return QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(m_statement, column)),
                                 sqlite3_column_bytes(m_statement, column));
    }
    QByteArray bytesAt(int column) const {
        return QByteArray(static_cast<const char *>(sqlite3_column_blob(m_statement, column)),
                          sqlite3_column_bytes(m_statement, column));
    }
    qint64 wholeAt(int column) const { return sqlite3_column_int64(m_statement, column); }
    QJsonObject objectAt(int column) const { return QJsonDocument::fromJson(bytesAt(column)).object(); }

private:
    sqlite3 *m_db;
    sqlite3_stmt *m_statement = nullptr;
    bool m_ok = false;
};

const char *Schema =
    "CREATE TABLE IF NOT EXISTS metrics(id TEXT PRIMARY KEY, doc TEXT NOT NULL, updated INTEGER NOT NULL,"
    " rev INTEGER NOT NULL DEFAULT 1, deleted INTEGER NOT NULL DEFAULT 0, device TEXT);"
    "CREATE TABLE IF NOT EXISTS entries(id TEXT PRIMARY KEY, doc TEXT NOT NULL, updated INTEGER NOT NULL,"
    " rev INTEGER NOT NULL DEFAULT 1, deleted INTEGER NOT NULL DEFAULT 0, device TEXT,"
    " time INTEGER NOT NULL, image BLOB);"
    "CREATE TABLE IF NOT EXISTS readings(id TEXT PRIMARY KEY, doc TEXT NOT NULL, updated INTEGER NOT NULL,"
    " rev INTEGER NOT NULL DEFAULT 1, deleted INTEGER NOT NULL DEFAULT 0, device TEXT,"
    " time INTEGER NOT NULL, metric TEXT NOT NULL, entry TEXT);"
    "CREATE TABLE IF NOT EXISTS records(id TEXT PRIMARY KEY, doc TEXT NOT NULL, updated INTEGER NOT NULL,"
    " rev INTEGER NOT NULL DEFAULT 1, deleted INTEGER NOT NULL DEFAULT 0, device TEXT,"
    " time INTEGER NOT NULL, type TEXT NOT NULL, entry TEXT);"
    "CREATE TABLE IF NOT EXISTS profile(id TEXT PRIMARY KEY, doc TEXT NOT NULL, updated INTEGER NOT NULL,"
    " rev INTEGER NOT NULL DEFAULT 1, deleted INTEGER NOT NULL DEFAULT 0, device TEXT);"
    "CREATE TABLE IF NOT EXISTS settings(id TEXT PRIMARY KEY, doc TEXT NOT NULL, updated INTEGER NOT NULL,"
    " rev INTEGER NOT NULL DEFAULT 1, deleted INTEGER NOT NULL DEFAULT 0, device TEXT);"
    "CREATE TABLE IF NOT EXISTS examples(id TEXT PRIMARY KEY, doc TEXT NOT NULL, updated INTEGER NOT NULL,"
    " rev INTEGER NOT NULL DEFAULT 1, deleted INTEGER NOT NULL DEFAULT 0, device TEXT);"
    // What belongs to this copy alone and is never synced.
    "CREATE TABLE IF NOT EXISTS local(key TEXT PRIMARY KEY, value TEXT);"
    "CREATE TABLE IF NOT EXISTS undo(seq INTEGER PRIMARY KEY AUTOINCREMENT, doc TEXT NOT NULL);"
    "CREATE INDEX IF NOT EXISTS readings_time ON readings(time);"
    "CREATE INDEX IF NOT EXISTS readings_metric ON readings(metric, time);"
    "CREATE INDEX IF NOT EXISTS readings_entry ON readings(entry);"
    "CREATE INDEX IF NOT EXISTS entries_time ON entries(time);"
    "CREATE INDEX IF NOT EXISTS records_time ON records(time);"
    "CREATE INDEX IF NOT EXISTS records_entry ON records(entry);";

bool documentTable(const QString &table) {
    return table == "profile" || table == "settings" || table == "examples";
}
}

QJsonObject Metric::toJson() const {
    QJsonObject object = raw;
    object["key"] = key;
    object["name"] = name;
    object["names"] = names;
    object["kind"] = kind;
    object["unit"] = unit;
    object["shown"] = shown;
    object["units"] = units;
    object["parts"] = QJsonArray::fromStringList(parts);
    object["aliases"] = QJsonArray::fromStringList(aliases);
    if (std::isfinite(min)) object["min"] = min; else object.remove("min");
    if (std::isfinite(max)) object["max"] = max; else object.remove("max");
    object["daily"] = daily;
    object["origin"] = origin;
    object["uses"] = uses;
    if (!type.isEmpty()) object["type"] = type; else object.remove("type");
    return object;
}

Metric Metric::fromJson(const QJsonObject &object) {
    Metric metric;
    metric.raw = object;
    metric.key = object.value("key").toString();
    metric.name = Store::cleanLine(object.value("name").toString(), 60);
    metric.names = object.value("names").toObject();
    metric.kind = object.value("kind").toString("number");
    metric.unit = Store::cleanLine(object.value("unit").toString(), 20);
    metric.shown = Store::cleanLine(object.value("shown").toString(), 20);
    metric.units = object.value("units").toObject();
    metric.parts = strings(object.value("parts"), 6);
    metric.aliases = strings(object.value("aliases"), 60);
    metric.min = number(object.value("min"));
    metric.max = number(object.value("max"));
    metric.daily = object.value("daily").toString("last");
    metric.origin = object.value("origin").toString("learned");
    metric.uses = object.value("uses").toInt();
    metric.type = object.value("type").toString();
    return metric;
}

QString Metric::findUnit(const QString &typed) const {
    const QString wanted = typed.trimmed();
    if (wanted.isEmpty())
        return {};
    if (wanted.compare(unit, Qt::CaseInsensitive) == 0)
        return unit;
    for (auto it = units.begin(); it != units.end(); ++it)
        if (wanted.compare(it.key(), Qt::CaseInsensitive) == 0)
            return it.key();
    return {};
}

bool Metric::toStored(double value, const QString &fromUnit, double *stored) const {
    if (fromUnit.isEmpty() || fromUnit == unit) {
        *stored = value;
        return true;
    }
    const QJsonArray rule = units.value(fromUnit).toArray();
    if (rule.size() != 2 || rule[0].toDouble() == 0)
        return false;
    *stored = value * rule[0].toDouble() + rule[1].toDouble();
    return true;
}

double Metric::fromStored(double stored, const QString &toUnit) const {
    const QJsonArray rule = units.value(toUnit).toArray();
    if (toUnit.isEmpty() || toUnit == unit || rule.size() != 2 || rule[0].toDouble() == 0)
        return stored;
    return (stored - rule[1].toDouble()) / rule[0].toDouble();
}

bool Metric::plausible(double stored) const {
    return std::isfinite(stored) && !(std::isfinite(min) && stored < min) && !(std::isfinite(max) && stored > max);
}

QString Metric::nameIn(const QString &language) const {
    QString local = names.value(language).toString();
    if (local.isEmpty())
        local = names.value(language.section('-', 0, 0)).toString();
    return local.isEmpty() ? name : local;
}

QJsonObject Reading::toJson() const {
    QJsonObject object = raw;
    object["id"] = id;
    object["metric"] = metric;
    object["entry"] = entry;
    object["time"] = stamp(time);
    if (hasValue) object["value"] = value; else object.remove("value");
    if (!parts.isEmpty()) object["parts"] = parts; else object.remove("parts");
    if (!text.isEmpty()) object["text"] = text; else object.remove("text");
    object["unit"] = unit;
    if (!note.isEmpty()) object["note"] = note; else object.remove("note");
    object["source"] = source;
    object["confidence"] = confidence;
    object["held"] = held;
    if (estimated) object["estimated"] = true; else object.remove("estimated");
    if (!record.isEmpty()) object["record"] = record; else object.remove("record");
    if (span == "day") object["span"] = span; else object.remove("span");
    if (!meal.isEmpty()) object["meal"] = meal; else object.remove("meal");
    return object;
}

Reading Reading::fromJson(const QJsonObject &object) {
    Reading reading;
    reading.raw = object;
    reading.id = object.value("id").toString();
    reading.metric = object.value("metric").toString();
    reading.entry = object.value("entry").toString();
    reading.time = fromStamp(object.value("time"));
    reading.hasValue = std::isfinite(number(object.value("value")));
    reading.value = reading.hasValue ? object.value("value").toDouble() : 0;
    reading.parts = object.value("parts").toObject();
    reading.text = Store::cleanText(object.value("text").toString(), 1000);
    reading.unit = Store::cleanLine(object.value("unit").toString(), 20);
    reading.note = Store::cleanLine(object.value("note").toString());
    reading.source = object.value("source").toString("manual");
    reading.confidence = object.value("confidence").toDouble(1);
    reading.held = object.value("held").toBool();
    reading.estimated = object.value("estimated").toBool();
    reading.record = object.value("record").toString();
    reading.span = object.value("span").toString() == "day" ? "day" : "moment";
    reading.meal = Store::cleanLine(object.value("meal").toString(), 20);
    return reading;
}

QJsonObject Record::toJson() const {
    QJsonObject object = raw;
    object["id"] = id;
    object["type"] = type;
    object["day"] = day;
    object["time"] = stamp(time);
    object["span"] = span;
    if (!meal.isEmpty()) object["meal"] = meal; else object.remove("meal");
    object["source"] = source;
    object["entry"] = entry;
    if (!items.isEmpty()) object["items"] = items; else object.remove("items");
    return object;
}

Record Record::fromJson(const QJsonObject &object) {
    Record record;
    record.raw = object;
    record.id = object.value("id").toString();
    record.type = object.value("type").toString();
    record.day = object.value("day").toString();
    record.time = fromStamp(object.value("time"));
    record.span = object.value("span").toString() == "day" ? "day" : "moment";
    record.meal = Store::cleanLine(object.value("meal").toString(), 20);
    record.source = Store::cleanLine(object.value("source").toString("manual"), 40);
    record.entry = object.value("entry").toString();
    record.items = object.value("items").toArray();
    return record;
}

QJsonObject Entry::toJson() const {
    QJsonObject object = raw;
    object["id"] = id;
    object["time"] = stamp(time);
    object["kind"] = kind;
    object["text"] = text;
    object["state"] = state;
    object["reader"] = reader;
    object["answer"] = answer;
    object["problem"] = problem;
    object["has_image"] = hasImage;
    return object;
}

Entry Entry::fromJson(const QJsonObject &object) {
    Entry entry;
    entry.raw = object;
    entry.id = object.value("id").toString();
    entry.time = fromStamp(object.value("time"));
    entry.kind = object.value("kind").toString("text");
    entry.text = Store::cleanText(object.value("text").toString());
    entry.state = object.value("state").toString("read");
    entry.reader = Store::cleanLine(object.value("reader").toString(), 60);
    entry.answer = object.value("answer").toString();
    entry.problem = Store::cleanLine(object.value("problem").toString());
    entry.hasImage = object.value("has_image").toBool();
    return entry;
}

Store::Store(const QString &folder, Keyring *keyring) : m_vault(folder, keyring) {}

Store::~Store() {
    close();
}

void Store::close() {
    if (m_db)
        sqlite3_close(m_db);
    m_db = nullptr;
}

QString Store::newId() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString Store::cleanLine(const QString &text, int limit) {
    static const QRegularExpression space("[\\s\\p{C}]+");
    return QString(text).replace(space, " ").trimmed().left(limit);
}

QString Store::cleanText(const QString &text, int limit) {
    // Line ends of every kind become one; other control characters go.
    static const QRegularExpression ends("\\r\\n?|[\\x{2028}\\x{2029}]");
    static const QRegularExpression control("[^\\P{C}\\n\\t]");
    return QString(text).replace(ends, "\n").remove(control).trimmed().left(limit);
}

bool Store::exec(const char *sql, QString *error) {
    char *message = nullptr;
    if (sqlite3_exec(m_db, sql, nullptr, nullptr, &message) == SQLITE_OK)
        return true;
    const QString text = QString::fromUtf8(message ? message : "unknown error");
    sqlite3_free(message);
    return fail(error, text);
}

bool Store::openWith(const QByteArray &key, QString *error) {
    close();
    if (sqlite3_open_v2(path().toUtf8().constData(), &m_db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr)
        != SQLITE_OK) {
        const QString problem = m_db ? QString::fromUtf8(sqlite3_errmsg(m_db)) : QString("out of memory");
        close();
        return fail(error, QString("Cannot open %1: %2").arg(path(), problem));
    }
    sqlite3_busy_timeout(m_db, 8000);
    const QByteArray pragma = "PRAGMA key = " + Vault::pragmaValue(key) + ";";
    QString problem;
    // SQLCipher writes to the terminal when a key does not fit; the error
    // below says it in our own words.
    exec("PRAGMA cipher_log_level = NONE;", nullptr);
    // Reading the list of tables is the first thing that needs the key.
    if (!exec(pragma.constData(), &problem) || !exec("PRAGMA cipher_memory_security = ON;", &problem)
        || !exec("SELECT count(*) FROM sqlite_master;", &problem)) {
        close();
        return fail(error, problem);
    }
    return true;
}

bool Store::open(QString *error) {
    if (m_db)
        return true;
    const bool existed = QFileInfo(path()).size() > 0;
    QByteArray key;
    if (!m_vault.key(&key, &m_passphrase, error))
        return false;

    QString problem;
    if (!openWith(key, &problem)) {
        // A change of key that was cut short: the database may already be
        // under the next one.
        const QByteArray next = existed ? m_vault.pendingNext(nullptr) : QByteArray();
        if (next.isEmpty() || !openWith(next, nullptr))
            return fail(error, QString("%1 is not a health database, or the key does not open it. "
                                       "Nothing was changed.").arg(path()));
        if (!m_vault.commitNext(error)) {
            close();
            return false;
        }
    } else if (existed && !m_vault.pendingNext(nullptr).isEmpty()) {
        m_vault.dropNext(nullptr);
    }
    QFile::setPermissions(path(), QFile::ReadOwner | QFile::WriteOwner);
    if (!prepare(error)) {
        close();
        return false;
    }
    return true;
}

bool Store::prepare(QString *error) {
    int id = 0, version = 0, tables = 0;
    {
        Statement a(m_db, "PRAGMA application_id;");
        if (a.next()) id = int(a.wholeAt(0));
        Statement v(m_db, "PRAGMA user_version;");
        if (v.next()) version = int(v.wholeAt(0));
        Statement t(m_db, "SELECT count(*) FROM sqlite_master;");
        if (t.next()) tables = int(t.wholeAt(0));
    }
    if (tables > 0 && id != ApplicationId)
        return fail(error, QString("%1 is a database of another program. Nothing was changed.").arg(path()));
    if (version > SchemaVersion)
        return fail(error, "The health database was written by a newer Healthbank. Update this one to open it.");

    exec("PRAGMA journal_mode = WAL;", nullptr);
    const QByteArray setup = QByteArray("BEGIN IMMEDIATE;") + Schema
        + "PRAGMA application_id = " + QByteArray::number(ApplicationId) + ";"
        + "PRAGMA user_version = " + QByteArray::number(SchemaVersion) + ";COMMIT;";
    if (version < SchemaVersion && !exec(setup.constData(), error)) {
        exec("ROLLBACK;", nullptr);
        return false;
    }
    for (const QString &file : {path(), path() + "-wal", path() + "-shm"})
        if (QFileInfo::exists(file))
            QFile::setPermissions(file, QFile::ReadOwner | QFile::WriteOwner);

    Statement device(m_db, "SELECT value FROM local WHERE key = 'device';");
    if (device.next())
        m_device = device.textAt(0);
    if (m_device.isEmpty()) {
        m_device = newId();
        Statement insert(m_db, "INSERT OR REPLACE INTO local(key, value) VALUES('device', ?1);");
        if (!insert.text(1, m_device).run())
            return fail(error, insert.problem());
    }
    return true;
}

bool Store::ready(QString *error) {
    return m_db || open(error);
}

bool Store::transaction(const std::function<bool(QString *)> &body, QString *error) {
    if (!ready(error) || !exec("BEGIN IMMEDIATE;", error))
        return false;
    if (body(error) && exec("COMMIT;", error))
        return true;
    exec("ROLLBACK;", nullptr);
    return false;
}

bool Store::putRow(const QString &table, const QString &id, const QJsonObject &document, QString *error) {
    if (id.isEmpty())
        return fail(error, "A row needs an id");
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QByteArray extra, values, update;
    if (table == "readings") {
        extra = ", time, metric, entry";
        values = ", ?5, ?6, ?7";
        update = ", time = excluded.time, metric = excluded.metric, entry = excluded.entry";
    } else if (table == "records") {
        extra = ", time, type, entry";
        values = ", ?5, ?6, ?7";
        update = ", time = excluded.time, type = excluded.type, entry = excluded.entry";
    } else if (table == "entries") {
        extra = ", time";
        values = ", ?5";
        update = ", time = excluded.time";
    }
    const QByteArray sql = "INSERT INTO " + table.toLatin1() + "(id, doc, updated, rev, deleted, device" + extra
        + ") VALUES(?1, ?2, ?3, 1, 0, ?4" + values + ") ON CONFLICT(id) DO UPDATE SET doc = excluded.doc,"
        " updated = excluded.updated, rev = rev + 1, deleted = 0, device = excluded.device" + update + ";";
    Statement statement(m_db, sql.constData());
    statement.text(1, id).bytes(2, compact(document)).whole(3, now).text(4, m_device);
    if (!extra.isEmpty())
        statement.whole(5, fromStamp(document.value("time")).toMSecsSinceEpoch());
    if (table == "readings")
        statement.text(6, document.value("metric").toString()).text(7, document.value("entry").toString());
    if (table == "records")
        statement.text(6, document.value("type").toString()).text(7, document.value("entry").toString());
    return statement.run() || fail(error, statement.problem());
}

bool Store::mark(const QString &table, const QString &id, bool deleted, QString *error) {
    const QByteArray sql = "UPDATE " + table.toLatin1()
        + " SET deleted = ?1, updated = ?2, rev = rev + 1, device = ?3 WHERE id = ?4;";
    Statement statement(m_db, sql.constData());
    statement.whole(1, deleted ? 1 : 0).whole(2, QDateTime::currentMSecsSinceEpoch()).text(3, m_device).text(4, id);
    return statement.run() || fail(error, statement.problem());
}

bool Store::metrics(QList<Metric> *metrics, QString *error) {
    if (!ready(error))
        return false;
    metrics->clear();
    Statement statement(m_db, "SELECT doc FROM metrics WHERE deleted = 0 ORDER BY id;");
    while (statement.next()) {
        const Metric metric = Metric::fromJson(statement.objectAt(0));
        if (!metric.key.isEmpty())
            metrics->append(metric);
    }
    return statement.ok() || fail(error, statement.problem());
}

bool Store::putMetrics(const QList<Metric> &metrics, QString *error) {
    if (metrics.isEmpty())
        return ready(error);
    return transaction([&](QString *problem) {
        for (const Metric &metric : metrics)
            if (!putRow("metrics", metric.key, metric.toJson(), problem))
                return false;
        return true;
    }, error);
}

bool Store::forgetMetric(const QString &key, QString *error) {
    if (!ready(error))
        return false;
    Metric metric;
    {
        Statement statement(m_db, "SELECT doc FROM metrics WHERE id = ?1 AND deleted = 0;");
        statement.text(1, key);
        if (!statement.next())
            return fail(error, "There is no such measure");
        metric = Metric::fromJson(statement.objectAt(0));
    }
    if (metric.origin != "learned")
        return fail(error, "A built-in measure cannot be forgotten");
    {
        Statement statement(m_db, "SELECT 1 FROM readings WHERE metric = ?1 AND deleted = 0 LIMIT 1;");
        statement.text(1, key);
        if (statement.next())
            return fail(error, "This measure still has readings: delete them first");
    }
    return mark("metrics", key, true, error);
}

bool Store::entries(const QDateTime &from, const QDateTime &to, QList<Entry> *entries, QString *error) {
    if (!ready(error))
        return false;
    entries->clear();
    Statement statement(m_db, "SELECT doc FROM entries WHERE deleted = 0 AND time >= ?1 AND time < ?2"
                              " ORDER BY time, rowid;");
    statement.whole(1, from.toMSecsSinceEpoch()).whole(2, to.toMSecsSinceEpoch());
    while (statement.next())
        entries->append(Entry::fromJson(statement.objectAt(0)));
    return statement.ok() || fail(error, statement.problem());
}

bool Store::entry(const QString &id, Entry *entry, QString *error) {
    if (!ready(error))
        return false;
    Statement statement(m_db, "SELECT doc FROM entries WHERE id = ?1 AND deleted = 0;");
    if (!statement.text(1, id).next())
        return fail(error, QString("No entry with the id %1").arg(id));
    *entry = Entry::fromJson(statement.objectAt(0));
    return true;
}

QByteArray Store::image(const QString &entryId, QString *error) {
    if (!ready(error))
        return {};
    Statement statement(m_db, "SELECT image FROM entries WHERE id = ?1 AND deleted = 0;");
    return statement.text(1, entryId).next() ? statement.bytesAt(0) : QByteArray();
}

bool Store::readings(const QDateTime &from, const QDateTime &to, const QString &metric, QList<Reading> *readings,
                     QString *error) {
    if (!ready(error))
        return false;
    readings->clear();
    Statement statement(m_db, "SELECT doc FROM readings WHERE deleted = 0 AND time >= ?1 AND time < ?2"
                              " AND (?3 = '' OR metric = ?3) ORDER BY time, rowid;");
    statement.whole(1, from.toMSecsSinceEpoch()).whole(2, to.toMSecsSinceEpoch()).text(3, metric);
    while (statement.next())
        readings->append(Reading::fromJson(statement.objectAt(0)));
    return statement.ok() || fail(error, statement.problem());
}

bool Store::times(const QString &table, QList<qint64> *times, QString *error) {
    if (!ready(error))
        return false;
    times->clear();
    if (table != "entries" && table != "readings")
        return fail(error, "No such table");
    const QByteArray sql = "SELECT time FROM " + table.toLatin1() + " WHERE deleted = 0 ORDER BY time;";
    Statement statement(m_db, sql.constData());
    while (statement.next())
        times->append(statement.wholeAt(0));
    return statement.ok() || fail(error, statement.problem());
}

bool Store::reading(const QString &id, Reading *reading, QString *error) {
    if (!ready(error))
        return false;
    Statement statement(m_db, "SELECT doc FROM readings WHERE id = ?1 AND deleted = 0;");
    if (!statement.text(1, id).next())
        return fail(error, QString("No reading with the id %1").arg(id));
    *reading = Reading::fromJson(statement.objectAt(0));
    return true;
}

bool Store::latest(QList<Reading> *readings, QString *error) {
    if (!ready(error))
        return false;
    readings->clear();
    // With max() alone in the list, SQLite takes the other columns from the
    // row that holds the maximum.
    Statement statement(m_db, "SELECT doc, max(time) FROM readings WHERE deleted = 0 GROUP BY metric;");
    while (statement.next())
        readings->append(Reading::fromJson(statement.objectAt(0)));
    return statement.ok() || fail(error, statement.problem());
}

bool Store::readingsOf(const QString &entryId, QList<Reading> *readings, QString *error) {
    if (!ready(error))
        return false;
    readings->clear();
    Statement statement(m_db, "SELECT doc FROM readings WHERE deleted = 0 AND entry = ?1 ORDER BY rowid;");
    statement.text(1, entryId);
    while (statement.next())
        readings->append(Reading::fromJson(statement.objectAt(0)));
    return statement.ok() || fail(error, statement.problem());
}

bool Store::records(const QDateTime &from, const QDateTime &to, QList<Record> *records, QString *error) {
    if (!ready(error))
        return false;
    records->clear();
    Statement statement(m_db, "SELECT doc FROM records WHERE deleted = 0 AND time >= ?1 AND time < ?2"
                              " ORDER BY time, rowid;");
    statement.whole(1, from.toMSecsSinceEpoch()).whole(2, to.toMSecsSinceEpoch());
    while (statement.next())
        records->append(Record::fromJson(statement.objectAt(0)));
    return statement.ok() || fail(error, statement.problem());
}

bool Store::recordsOf(const QString &entryId, QList<Record> *records, QString *error) {
    if (!ready(error))
        return false;
    records->clear();
    Statement statement(m_db, "SELECT doc FROM records WHERE deleted = 0 AND entry = ?1 ORDER BY time, rowid;");
    statement.text(1, entryId);
    while (statement.next())
        records->append(Record::fromJson(statement.objectAt(0)));
    return statement.ok() || fail(error, statement.problem());
}

bool Store::refile(const QString &entryId, const QList<Record> &records, const QList<Reading> &readings,
                   QString *error) {
    return transaction([&](QString *problem) {
        Statement statement(m_db, "UPDATE records SET deleted = 1, updated = ?1, rev = rev + 1, device = ?2"
                                  " WHERE entry = ?3 AND deleted = 0;");
        statement.whole(1, QDateTime::currentMSecsSinceEpoch()).text(2, m_device).text(3, entryId);
        if (!statement.run())
            return fail(problem, statement.problem());
        for (Record record : records) {
            record.entry = entryId;
            if (!putRow("records", record.id, record.toJson(), problem))
                return false;
        }
        for (const Reading &reading : readings)
            if (!putRow("readings", reading.id, reading.toJson(), problem))
                return false;
        return true;
    }, error);
}

bool Store::filed() {
    if (!ready(nullptr))
        return false;
    Statement done(m_db, "SELECT value FROM local WHERE key = 'filed';");
    return done.next();
}

bool Store::unfiled(const QDateTime &since, QList<Reading> *readings, QString *error) {
    if (!ready(error))
        return false;
    readings->clear();
    Statement statement(m_db, "SELECT doc FROM readings WHERE deleted = 0 AND time >= ?1 ORDER BY time, rowid;");
    statement.whole(1, since.isValid() ? since.toMSecsSinceEpoch() : 0);
    while (statement.next()) {
        const Reading reading = Reading::fromJson(statement.objectAt(0));
        if (reading.record.isEmpty())
            readings->append(reading);
    }
    return statement.ok() || fail(error, statement.problem());
}

bool Store::file(const QList<Record> &records, const QList<Reading> &readings, QString *error) {
    return transaction([&](QString *problem) {
        for (const Record &record : records)
            if (!putRow("records", record.id, record.toJson(), problem))
                return false;
        for (const Reading &reading : readings)
            if (!putRow("readings", reading.id, reading.toJson(), problem))
                return false;
        // Asked once: every later reading is filed as it is made.
        return exec("INSERT OR REPLACE INTO local(key, value) VALUES('filed', '1');", problem);
    }, error);
}

bool Store::addEntry(Entry *entry, const QByteArray &image, QString *error) {
    if (image.size() > MaxImage)
        return fail(error, "The picture is too large");
    entry->id = newId();
    if (!entry->time.isValid())
        entry->time = QDateTime::currentDateTime();
    entry->text = cleanText(entry->text);
    entry->hasImage = !image.isEmpty();
    return transaction([&](QString *problem) {
        if (!putRow("entries", entry->id, entry->toJson(), problem))
            return false;
        if (image.isEmpty())
            return true;
        Statement statement(m_db, "UPDATE entries SET image = ?1 WHERE id = ?2;");
        return statement.bytes(1, image).text(2, entry->id).run() || fail(problem, statement.problem());
    }, error);
}

bool Store::attach(const Entry &entry, const QList<Reading> &readings, const QList<Metric> &changed, QString *error,
                   const QList<Record> &records) {
    return transaction([&](QString *problem) {
        for (const Metric &metric : changed)
            if (!putRow("metrics", metric.key, metric.toJson(), problem))
                return false;
        for (Record record : records) {
            record.entry = entry.id;
            if (!putRow("records", record.id, record.toJson(), problem))
                return false;
        }
        for (Reading reading : readings) {
            if (reading.id.isEmpty())
                reading.id = newId();
            reading.entry = entry.id;
            if (!reading.time.isValid())
                reading.time = entry.time;
            if (reading.span == "day") {
                // The total of a day, given again: the earlier one goes.
                const QDate day = reading.time.toLocalTime().date();
                QStringList earlier;
                {
                    Statement statement(m_db, "SELECT doc FROM readings WHERE deleted = 0 AND metric = ?1"
                                              " AND time >= ?2 AND time < ?3 AND entry != ?4;");
                    statement.text(1, reading.metric).whole(2, QDateTime(day, QTime(0, 0)).toMSecsSinceEpoch())
                        .whole(3, QDateTime(day.addDays(1), QTime(0, 0)).toMSecsSinceEpoch()).text(4, entry.id);
                    while (statement.next()) {
                        const Reading other = Reading::fromJson(statement.objectAt(0));
                        if (other.span == "day" && other.source == reading.source)
                            earlier.append(other.id);
                    }
                }
                for (const QString &id : earlier)
                    if (!mark("readings", id, true, problem))
                        return false;
            }
            if (!putRow("readings", reading.id, reading.toJson(), problem))
                return false;
        }
        return putRow("entries", entry.id, entry.toJson(), problem);
    }, error);
}

bool Store::saveReading(const Reading &reading, QString *error) {
    return transaction([&](QString *problem) {
        return putRow("readings", reading.id, reading.toJson(), problem);
    }, error);
}

bool Store::remember(const QJsonObject &what, QString *error) {
    Statement insert(m_db, "INSERT INTO undo(doc) VALUES(?1);");
    if (!insert.bytes(1, compact(what)).run())
        return fail(error, insert.problem());
    const QByteArray trim = "DELETE FROM undo WHERE seq <= (SELECT max(seq) FROM undo) - "
        + QByteArray::number(MaxUndo) + ";";
    return exec(trim.constData(), error);
}

bool Store::removeReading(const QString &id, QString *error) {
    Reading found;
    if (!reading(id, &found, error))
        return false;
    return transaction([&](QString *problem) {
        return mark("readings", id, true, problem)
            && remember(QJsonObject{{"readings", QJsonArray{id}}}, problem);
    }, error);
}

bool Store::dropReadingsOf(const QString &entryId, QString *error) {
    return transaction([&](QString *problem) {
        for (const char *table : {"readings", "records"}) {
            const QByteArray sql = QByteArray("UPDATE ") + table + " SET deleted = 1, updated = ?1, rev = rev + 1,"
                " device = ?2 WHERE entry = ?3 AND deleted = 0;";
            Statement statement(m_db, sql.constData());
            statement.whole(1, QDateTime::currentMSecsSinceEpoch()).text(2, m_device).text(3, entryId);
            if (!statement.run())
                return fail(problem, statement.problem());
        }
        return true;
    }, error);
}

QString Store::whole(const QString &table, const QString &start) {
    static const QRegularExpression shape("^[0-9a-f-]{4,36}$");
    if ((table != "entries" && table != "readings") || !shape.match(start).hasMatch() || !ready(nullptr))
        return {};
    const QByteArray sql = "SELECT id FROM " + table.toLatin1() + " WHERE deleted = 0 AND id LIKE ?1 LIMIT 2;";
    Statement statement(m_db, sql.constData());
    statement.text(1, start + "%");
    QStringList found;
    while (statement.next())
        found.append(statement.textAt(0));
    return found.size() == 1 ? found.first() : QString();
}

bool Store::removeEntry(const QString &id, QString *error) {
    Entry found;
    QList<Reading> its;
    if (!entry(id, &found, error) || !readingsOf(id, &its, error))
        return false;
    return transaction([&](QString *problem) {
        QJsonArray ids;
        for (const Reading &reading : its) {
            if (!mark("readings", reading.id, true, problem))
                return false;
            ids.append(reading.id);
        }
        return mark("entries", id, true, problem)
            && remember(QJsonObject{{"entries", QJsonArray{id}}, {"readings", ids}}, problem);
    }, error);
}

bool Store::canRestore() {
    if (!m_db)
        return false;
    Statement statement(m_db, "SELECT count(*) FROM undo;");
    return statement.next() && statement.wholeAt(0) > 0;
}

bool Store::restore(QString *error) {
    return transaction([&](QString *problem) {
        Statement last(m_db, "SELECT seq, doc FROM undo ORDER BY seq DESC LIMIT 1;");
        if (!last.next())
            return fail(problem, "Nothing to put back");
        const qint64 seq = last.wholeAt(0);
        const QJsonObject what = last.objectAt(1);
        for (const auto &id : what.value("entries").toArray())
            if (!mark("entries", id.toString(), false, problem))
                return false;
        for (const auto &id : what.value("readings").toArray())
            if (!mark("readings", id.toString(), false, problem))
                return false;
        Statement drop(m_db, "DELETE FROM undo WHERE seq = ?1;");
        return drop.whole(1, seq).run() || fail(problem, drop.problem());
    }, error);
}

bool Store::document(const QString &table, const QString &id, QJsonObject *document, QString *error) {
    if (!documentTable(table))
        return fail(error, "No such table");
    if (!ready(error))
        return false;
    *document = QJsonObject();
    const QByteArray sql = "SELECT doc FROM " + table.toLatin1() + " WHERE id = ?1 AND deleted = 0;";
    Statement statement(m_db, sql.constData());
    if (statement.text(1, id).next())
        *document = statement.objectAt(0);
    return statement.ok() || fail(error, statement.problem());
}

bool Store::documents(const QString &table, QList<QJsonObject> *documents, QString *error) {
    if (!documentTable(table))
        return fail(error, "No such table");
    if (!ready(error))
        return false;
    documents->clear();
    const QByteArray sql = "SELECT id, doc FROM " + table.toLatin1() + " WHERE deleted = 0 ORDER BY updated, rowid;";
    Statement statement(m_db, sql.constData());
    while (statement.next()) {
        QJsonObject object = statement.objectAt(1);
        object["id"] = statement.textAt(0);
        documents->append(object);
    }
    return statement.ok() || fail(error, statement.problem());
}

bool Store::putDocument(const QString &table, const QString &id, const QJsonObject &document, QString *error) {
    if (!documentTable(table))
        return fail(error, "No such table");
    return transaction([&](QString *problem) { return putRow(table, id, document, problem); }, error);
}

bool Store::removeDocument(const QString &table, const QString &id, QString *error) {
    if (!documentTable(table))
        return fail(error, "No such table");
    return transaction([&](QString *problem) { return mark(table, id, true, problem); }, error);
}

bool Store::exportAll(bool withImages, QJsonObject *all, QString *error) {
    if (!ready(error))
        return false;
    QJsonObject result{{"format", "healthbank-export"}, {"version", SchemaVersion},
                       {"exported", stamp(QDateTime::currentDateTime())}};
    for (const char *table : {"metrics", "entries", "records", "readings", "profile", "settings", "examples"}) {
        const bool images = withImages && QByteArray(table) == "entries";
        const QByteArray sql = QByteArray("SELECT id, doc, updated, rev") + (images ? ", image" : "") + " FROM "
            + table + " WHERE deleted = 0 ORDER BY " + (QByteArray(table) == "metrics" ? "id" : "updated, rowid")
            + ";";
        Statement statement(m_db, sql.constData());
        QJsonArray rows;
        while (statement.next()) {
            QJsonObject object = statement.objectAt(1);
            object["id"] = statement.textAt(0);
            object["_updated"] = stamp(QDateTime::fromMSecsSinceEpoch(statement.wholeAt(2)).toUTC());
            object["_rev"] = statement.wholeAt(3);
            if (images && !statement.bytesAt(4).isEmpty())
                object["image"] = QString::fromLatin1(statement.bytesAt(4).toBase64());
            rows.append(object);
        }
        if (!statement.ok())
            return fail(error, statement.problem());
        result[table] = rows;
    }
    *all = result;
    return true;
}

qint64 Store::dataVersion() {
    if (!m_db)
        return -1;
    Statement statement(m_db, "PRAGMA data_version;");
    return statement.next() ? statement.wholeAt(0) : -1;
}

bool Store::rekey(QString *passphrase, QString *error) {
    if (!ready(error))
        return false;
    QByteArray next;
    if (!m_vault.prepareNext(&next, passphrase, error))
        return false;
    const QByteArray pragma = "PRAGMA rekey = " + Vault::pragmaValue(next) + ";";
    if (!exec(pragma.constData(), error)) {
        m_vault.dropNext(nullptr);
        return false;
    }
    return m_vault.commitNext(error);
}
