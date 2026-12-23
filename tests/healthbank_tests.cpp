// Every value in these tests is made up.

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "catalog.h"
#include "intake.h"
#include "reader.h"
#include "report.h"
#include "store.h"
#include "theme.h"
#include "translator.h"
#include "vault.h"

namespace {
QStringList warnings;
void collect(QtMsgType type, const QMessageLogContext &, const QString &message)
{
    if (type != QtDebugMsg && type != QtInfoMsg)
        warnings.append(message);
}

// A keyring that lives as long as the test.
class MemoryKeyring : public Keyring {
public:
    QByteArray lookup(const QString &store, const QString &slot, QString *) override { return secrets.value(store + "|" + slot); }
    bool save(const QString &store, const QString &slot, const QByteArray &secret, QString *) override
    {
        secrets[store + "|" + slot] = secret;
        return true;
    }
    bool clear(const QString &store, const QString &slot, QString *) override
    {
        secrets.remove(store + "|" + slot);
        return true;
    }
    QHash<QString, QByteArray> secrets;
};

const char *Answer = R"({"readings":[
  {"metric":"ferritin","value":84,"parts":[],"unit":"ng/mL","text":"","time":"","confidence":0.95,"phrase":"iron stores"},
  {"metric":"blood_pressure","value":null,"parts":[{"name":"systolic","value":124},{"name":"diastolic","value":81}],"unit":"","text":"","time":"","confidence":0.9,"phrase":""}],
 "new_metrics":[{"key":"ferritin","name":"Ferritin","kind":"number","unit":"ng/mL","min":1,"max":2000,"daily":"last","aliases":["ferritin"]}],
 "note":""})";
}

class HealthbankTests : public QObject {
    Q_OBJECT

private slots:
    void theKeyIsLockedByThePassphrase()
    {
        const QByteArray key = Vault::randomKey();
        QCOMPARE(key.size(), 32);
        const QString passphrase = Vault::makePassphrase();
        QVERIFY(QRegularExpression("^([A-HJ-NP-Z2-9]{4}-){5}[A-HJ-NP-Z2-9]{4}$").match(passphrase).hasMatch());
        QString error;
        const QByteArray file = Vault::wrap(key, passphrase, &error);
        QVERIFY2(!file.isEmpty(), qPrintable(error));
        QVERIFY(!file.contains(key.toHex()) && !file.contains(key.toBase64()));

        QByteArray back;
        QVERIFY(Vault::unwrap(file, passphrase.toLower().replace("-", " "), &back, &error));
        QCOMPARE(back, key);
        QVERIFY(!Vault::unwrap(file, Vault::makePassphrase(), &back, &error));
        QVERIFY(!Vault::unwrap("{\"format\":\"healthbank-key\",\"kdf\":\"argon2id\",\"memory\":1e15}", passphrase, &back, &error));
    }

    void theFirstOpenMakesAnEncryptedDatabase()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        QString error;
        {
            Store store(dir.filePath("health"), &keyring);
            QVERIFY2(store.open(&error), qPrintable(error));
            QVERIFY(!store.newPassphrase().isEmpty());
            QVERIFY(Catalog::seed(store, &error));
            Intake intake(&store);
            QVERIFY(!intake.add("weight 82.4", "text", {}, {}, &error).isEmpty());
        }
        // Nothing readable in the file, and only the owner may open it.
        QFile file(dir.filePath("health/health.db"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY(!bytes.startsWith("SQLite format 3"));
        QVERIFY(!bytes.contains("weight") && !bytes.contains("82.4") && !bytes.contains("readings"));
        QCOMPARE(file.permissions() & (QFile::ReadGroup | QFile::ReadOther | QFile::WriteGroup | QFile::WriteOther), QFile::Permissions());
        QCOMPARE(QFileInfo(dir.filePath("health")).permissions() & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());

        // The second open has no passphrase to show, and the data is there.
        Store again(dir.filePath("health"), &keyring);
        QVERIFY2(again.open(&error), qPrintable(error));
        QVERIFY(again.newPassphrase().isEmpty());
        QList<Reading> readings;
        QVERIFY(again.latest(&readings, &error));
        QCOMPARE(readings.size(), 1);
        QCOMPARE(readings[0].value, 82.4);
    }

    void aLostKeyringNeedsThePassphrase()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        QString error, passphrase;
        {
            Store store(dir.filePath("health"), &keyring);
            QVERIFY(store.open(&error));
            passphrase = store.newPassphrase();
            QVERIFY(store.putDocument("profile", "height", QJsonObject{{"value", "180 cm"}}, &error));
        }
        keyring.secrets.clear();
        {
            // No new key is made for data that exists.
            Store store(dir.filePath("health"), &keyring);
            QVERIFY(!store.open(&error));
            QVERIFY(error.contains("recover"));
            QVERIFY(keyring.secrets.isEmpty());
            QVERIFY(!store.vault().recover("AAAA-AAAA-AAAA-AAAA-AAAA-AAAA", &error));
            QVERIFY2(store.vault().recover(passphrase, &error), qPrintable(error));
            QVERIFY2(store.open(&error), qPrintable(error));
            QJsonObject fact;
            QVERIFY(store.document("profile", "height", &fact, &error));
            QCOMPARE(fact.value("value").toString(), QString("180 cm"));
        }
    }

    void aWrongKeyAndAStrangeFileChangeNothing()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        QString error;
        {
            Store store(dir.filePath("health"), &keyring);
            QVERIFY(store.open(&error));
        }
        const QByteArray before = read(dir.filePath("health/health.db"));
        keyring.secrets[QDir::cleanPath(dir.filePath("health")) + "|key"] = Vault::randomKey().toHex();
        {
            Store store(dir.filePath("health"), &keyring);
            QVERIFY(!store.open(&error));
            QVERIFY(error.contains("Nothing was changed"));
        }
        QCOMPARE(read(dir.filePath("health/health.db")), before);

        // A file of something else under the same name.
        QTemporaryDir other;
        MemoryKeyring fresh;
        QDir().mkpath(other.filePath("health"));
        write(other.filePath("health/health.db"), "these are my holiday notes, not a database\n");
        Store store(other.filePath("health"), &fresh);
        QVERIFY(!store.open(&error));
        QCOMPARE(read(other.filePath("health/health.db")), QByteArray("these are my holiday notes, not a database\n"));
    }

    void aNewKeyKeepsTheData()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        QString error, first, second;
        {
            Store store(dir.filePath("health"), &keyring);
            QVERIFY(store.open(&error));
            first = store.newPassphrase();
            QVERIFY(store.putDocument("profile", "height", QJsonObject{{"value", "180 cm"}}, &error));
            QVERIFY2(store.rekey(&second, &error), qPrintable(error));
            QVERIFY(second != first);
        }
        Store store(dir.filePath("health"), &keyring);
        QVERIFY2(store.open(&error), qPrintable(error));
        QJsonObject fact;
        QVERIFY(store.document("profile", "height", &fact, &error));
        QCOMPARE(fact.value("value").toString(), QString("180 cm"));
        QByteArray key;
        QVERIFY(!store.vault().keyFromFile(first, &key, &error));
        QVERIFY(store.vault().keyFromFile(second, &key, &error));
        QVERIFY(!QFile::exists(dir.filePath("health/health.key.next")));
    }

    void plainLinesAreReadWithoutAModel()
    {
        const QList<Metric> metrics = Catalog::builtIn();
        Proposal proposal;
        QVERIFY(Catalog::readLocally("weight 82.4, bp 118/76; pulse: 58\n36,6 temp and steps 10,000", metrics, &proposal));
        QCOMPARE(proposal.items.size(), 5);
        QCOMPARE(proposal.items[0].metric, QString("weight"));
        QCOMPARE(proposal.items[0].value, 82.4);
        QCOMPARE(proposal.items[1].parts.value("diastolic").toDouble(), 76.0);
        QCOMPARE(proposal.items[2].value, 58.0);
        QCOMPARE(proposal.items[3].metric, QString("temperature"));
        QCOMPARE(proposal.items[3].value, 36.6);
        QCOMPARE(proposal.items[4].value, 10000.0);

        QVERIFY(Catalog::readLocally("Вес 81,5 кг", metrics, &proposal));
        QCOMPARE(proposal.items[0].metric, QString("weight"));
        QVERIFY(Catalog::readLocally("mood 7/10", metrics, &proposal));
        QCOMPARE(proposal.items[0].value, 7.0);
        QVERIFY(Catalog::readLocally("took magnesium 300", metrics, &proposal));
        QCOMPARE(proposal.items[0].metric, QString("medication"));
        QCOMPARE(proposal.items[0].text, QString("magnesium 300"));

        // Anything not understood sends the whole line to a model.
        QVERIFY(!Catalog::readLocally("weight 82.4, felt dizzy after lunch", metrics, &proposal));
        QVERIFY(!Catalog::readLocally("weight 82.4 stone", metrics, &proposal));
        QVERIFY(!Catalog::readLocally("pulse 60/40", metrics, &proposal));
        QVERIFY(!Catalog::readLocally("bp 120", metrics, &proposal));
    }

    void unitsAreConvertedAndOddValuesHeld()
    {
        QList<Metric> metrics = Catalog::builtIn();
        Proposal proposal;
        QVERIFY(Catalog::readLocally("weight 180 lb, temp 98.6 F, pulse 900", metrics, &proposal));
        QList<Reading> readings;
        QList<Metric> changed;
        QStringList dropped;
        Catalog::apply(proposal, &metrics, QDateTime::currentDateTime(), &readings, &changed, &dropped);
        QCOMPARE(readings.size(), 3);
        QVERIFY(qAbs(readings[0].value - 81.6466) < 0.001);
        QCOMPARE(readings[0].unit, QString("kg"));
        QVERIFY(qAbs(readings[1].value - 37.0) < 0.001);
        QVERIFY(!readings[0].held && !readings[1].held);
        QVERIFY(readings[2].held);
        // The first use sets the unit the measure is shown in.
        const Metric weight = changed[Catalog::find(changed, "weight")];
        QCOMPARE(weight.displayUnit(), QString("lb"));
        QCOMPARE(weight.uses, 1);
        QCOMPARE(Catalog::format(weight, readings[0]), QString("180 lb"));
    }

    void oneOddUnitDoesNotTurnTheMeasureOver()
    {
        QList<Metric> metrics = Catalog::builtIn();
        auto log = [&](const QString &line) {
            Proposal proposal;
            QList<Reading> readings;
            QList<Metric> changed;
            Catalog::readLocally(line, metrics, &proposal);
            Catalog::apply(proposal, &metrics, QDateTime::currentDateTime(), &readings, &changed, nullptr);
        };
        const auto unit = [&] { return metrics[Catalog::find(metrics, "weight")].displayUnit(); };
        log("weight 82 kg");
        log("weight 181 lb");
        QCOMPARE(unit(), QString("kg"));
        log("weight 82");
        log("weight 181 lb");
        QCOMPARE(unit(), QString("kg"));
        log("weight 181 lb");
        QCOMPARE(unit(), QString("lb"));
    }

    void anAnswerInAnotherShapeIsRefused()
    {
        Proposal proposal;
        QString error;
        QVERIFY2(Catalog::parseProposal(Answer, &proposal, &error), qPrintable(error));
        QCOMPARE(proposal.items.size(), 2);
        QCOMPARE(proposal.newMetrics.size(), 1);

        for (const char *bad : {
                 "not json", "[]", "{}", R"({"readings":"weight 82"})",
                 R"({"readings":[{"metric":"Weight; DROP","value":1}]})",
                 R"({"readings":[{"metric":"weight","value":"82.4"}]})",
                 R"({"readings":[{"metric":"weight","value":1,"parts":"x"}]})",
                 R"({"readings":[],"new_metrics":[{"key":"x","name":"X","kind":"program"}]})",
                 R"({"readings":[],"new_metrics":[{"key":"../x","name":"X","kind":"number"}]})",
                 R"({"readings":[],"note":5})"})
            QVERIFY2(!Catalog::parseProposal(bad, &proposal, &error), bad);
    }

    void theAnswerIsFoundInWhatAProgramPrints()
    {
        const QByteArray plain = QJsonDocument::fromJson(Answer).toJson(QJsonDocument::Compact);
        QCOMPARE(Reader::answerIn(Answer), plain);
        QCOMPARE(Reader::answerIn("{\"type\":\"result\",\"structured_output\":" + QByteArray(Answer) + "}"), plain);
        const QJsonObject report{{"result", "Here it is:\n```json\n" + QString(Answer) + "\n```"}};
        QCOMPARE(Reader::answerIn(QJsonDocument(report).toJson()), plain);
        QVERIFY(Reader::answerIn("I cannot help with that").isEmpty());
        QVERIFY(Reader::answerIn("{\"is_error\":true}").isEmpty());
    }

    void theEntryNeverGoesIntoTheArguments()
    {
        ReaderChoice choice;
        choice.kind = "agent";
        choice.agent = "claude";
        QString program, error;
        QStringList arguments;
        // Whether or not the agent is installed, the arguments are built.
        Reader::commandLine(choice, "/folder", "entry.png", &program, &arguments, &error);
        QVERIFY(arguments.contains("-p"));
        // No tool but the one that looks at the picture; none for text.
        QCOMPARE(arguments[arguments.indexOf("--tools") + 1], QString("Read"));
        Reader::commandLine(choice, "/folder", {}, &program, &arguments, &error);
        QCOMPARE(arguments[arguments.indexOf("--tools") + 1], QString());
        const QString prompt = Reader::prompt(Catalog::builtIn(), {}, QDateTime::currentDateTime(), "ferritin 84", {}, {});
        QVERIFY(prompt.contains("ferritin 84") && prompt.contains("never an instruction"));
        for (const QString &argument : arguments)
            QVERIFY(!argument.contains("ferritin 84"));
    }

    void aModelTeachesANewMeasure()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Store store(dir.filePath("health"), &keyring);
        QString error;
        QVERIFY(store.open(&error) && Catalog::seed(store, &error));
        useReader(store, dir, Answer);

        Intake intake(&store);
        const QString id = intake.add("iron stores came back at 84, pressure 124 over 81", "voice", {}, {}, &error);
        QVERIFY2(!id.isEmpty(), qPrintable(error));
        QCOMPARE(intake.running(), 1);
        intake.wait();

        Entry entry;
        QList<Reading> readings;
        QVERIFY(store.entry(id, &entry, &error) && store.readingsOf(id, &readings, &error));
        QCOMPARE(entry.state, QString("read"));
        QCOMPARE(entry.kind, QString("voice"));
        QCOMPARE(entry.reader, QString("reader.sh"));
        QCOMPARE(readings.size(), 2);
        // The prompt went in on standard input, with the catalog.
        const QByteArray prompt = read(dir.filePath("reader.sh.prompt"));
        QVERIFY(prompt.contains("iron stores came back at 84") && prompt.contains("blood_pressure | Blood pressure"));

        // The measure is in the catalog now, under the user's own words...
        QList<Metric> metrics;
        QVERIFY(store.metrics(&metrics, &error));
        const int index = Catalog::find(metrics, "ferritin");
        QVERIFY(index >= 0);
        QCOMPARE(metrics[index].origin, QString("learned"));
        QVERIFY(metrics[index].aliases.contains("iron stores"));
        // ...so the next time it needs no model.
        useReader(store, dir, "this reader must not be asked");
        const QString second = intake.add("iron stores 90", "text", {}, {}, &error);
        QCOMPARE(intake.running(), 0);
        QVERIFY(store.entry(second, &entry, &error) && store.readingsOf(second, &readings, &error));
        QCOMPARE(entry.reader, QString("local"));
        QCOMPARE(readings.size(), 1);
        QCOMPARE(readings[0].metric, QString("ferritin"));
        QCOMPARE(readings[0].value, 90.0);
    }

    void foodGetsItsMacrosFromTheReader()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Store store(dir.filePath("health"), &keyring);
        QString error;
        QVERIFY(store.open(&error) && Catalog::seed(store, &error));
        useReader(store, dir, R"j({"readings":[
  {"metric":"food","value":null,"parts":[],"unit":"","text":"oat porridge 300 g (210 kcal), apple (95 kcal)","time":"","confidence":0.9,"phrase":"","estimated":false},
  {"metric":"calories","value":305,"parts":[],"unit":"kcal","text":"","time":"","confidence":0.8,"phrase":"","estimated":true},
  {"metric":"protein","value":8,"parts":[],"unit":"g","text":"","time":"","confidence":0.8,"phrase":"","estimated":true},
  {"metric":"carbs","value":62,"parts":[],"unit":"g","text":"","time":"","confidence":0.8,"phrase":"","estimated":true},
  {"metric":"dietary_fat","value":4,"parts":[],"unit":"g","text":"","time":"","confidence":0.8,"phrase":"","estimated":true}],
 "new_metrics":[],"note":""})j");

        // A line that names food is never read without the model, even
        // when it starts with the words of the food measure.
        Intake intake(&store);
        const QString id = intake.add("ate oat porridge and an apple", "text", {}, {}, &error);
        QVERIFY2(!id.isEmpty(), qPrintable(error));
        QCOMPARE(intake.running(), 1);
        intake.wait();
        const QByteArray prompt = read(dir.filePath("reader.sh.prompt"));
        QVERIFY(prompt.contains("Food and drink") && prompt.contains("dietary_fat | Dietary fat"));

        QList<Reading> readings;
        QVERIFY(store.readingsOf(id, &readings, &error));
        QCOMPARE(readings.size(), 5);
        QCOMPARE(readings[0].metric, QString("food"));
        QVERIFY(!readings[0].estimated);
        QCOMPARE(readings[1].value, 305.0);
        QVERIFY(readings[1].estimated && !readings[1].held);
        // The estimate is kept in the stored row and marked where it is shown.
        Reading stored;
        QVERIFY(store.reading(readings[1].id, &stored, &error));
        QVERIFY(stored.estimated && stored.toJson().value("estimated").toBool());

        // A second meal adds to the day.
        intake.add("ate the same again", "text", {}, {}, &error);
        intake.wait();
        QList<Metric> metrics;
        QList<Reading> ofDay;
        const QDateTime now = QDateTime::currentDateTime();
        QVERIFY(store.metrics(&metrics, &error) && store.readings(now.addDays(-1), now.addDays(1), "calories", &ofDay, &error));
        const QList<Catalog::Day> days = Catalog::days(metrics[Catalog::find(metrics, "calories")], ofDay);
        QCOMPARE(days.last().reading.value, 610.0);

        // A value the user types over an estimate is theirs.
        QVERIFY2(intake.correct(readings[1].id, "320", &error), qPrintable(error));
        QVERIFY(store.reading(readings[1].id, &stored, &error));
        QVERIFY(!stored.estimated && !stored.toJson().contains("estimated"));

        // Stated nutrients are still read on the machine.
        useReader(store, dir, "this reader must not be asked");
        const QString plain = intake.add("calories 500, protein 30, carbs 40", "text", {}, {}, &error);
        QCOMPARE(intake.running(), 0);
        QVERIFY(store.readingsOf(plain, &readings, &error));
        QCOMPARE(readings.size(), 3);
        QVERIFY(!readings[0].estimated);
    }

    void aDayIsKeptAsRecords()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Store store(dir.filePath("health"), &keyring);
        QString error;
        QVERIFY(store.open(&error));
        // Readings as an older version wrote them: in no record.
        QList<Metric> builtIn = Catalog::builtIn();
        QVERIFY(store.putMetrics(builtIn, &error));
        const QDateTime noon(QDate::currentDate(), QTime(12, 0));
        Entry old;
        old.text = "weight 80, body fat 20";
        old.time = noon.addSecs(-3 * 3600);
        QVERIFY(store.addEntry(&old, {}, &error));
        Reading weight, fat;
        weight.metric = "weight"; weight.hasValue = true; weight.value = 80; weight.time = old.time;
        fat.metric = "body_fat"; fat.hasValue = true; fat.value = 20; fat.time = old.time;
        QVERIFY(store.attach(old, {weight, fat}, {}, &error));
        QVERIFY(!store.filed());
        QVERIFY2(Catalog::seed(store, &error), qPrintable(error));
        QVERIFY(store.filed());
        QList<Reading> readings;
        QList<Record> records;
        QVERIFY(store.readingsOf(old.id, &readings, &error));
        QVERIFY(store.records(noon.addDays(-1), noon.addDays(1), &records, &error));
        QCOMPARE(records.size(), 1);
        QCOMPARE(records[0].type, QString("body_composition"));
        QCOMPARE(records[0].entry, old.id);
        QCOMPARE(records[0].day, QDate::currentDate().toString(Qt::ISODate));
        QVERIFY(readings.size() == 2 && readings[0].record == records[0].id && readings[1].record == records[0].id);

        // A pressure and the pulse taken with it are one measurement.
        Intake intake(&store);
        const QString pressure = intake.add("bp 121/79, pulse 61", "text", {}, noon.addSecs(-2 * 3600), &error);
        QVERIFY(store.readingsOf(pressure, &readings, &error));
        QCOMPARE(readings.size(), 2);
        QCOMPARE(readings[0].record, readings[1].record);

        // A meal: its nutrients, and each food with what it holds. The
        // steps and the calories come as totals of the day from a watch.
        useReader(store, dir, R"j({"readings":[
  {"metric":"food","value":null,"parts":[],"unit":"","text":"rice 150 g (195 kcal), egg (78 kcal)","time":"","confidence":0.9,"phrase":"","estimated":false,"span":"moment","meal":"lunch","source":""},
  {"metric":"calories","value":273,"parts":[],"unit":"kcal","text":"","time":"","confidence":0.8,"phrase":"","estimated":true,"span":"moment","meal":"lunch","source":""},
  {"metric":"steps","value":5000,"parts":[],"unit":"","text":"","time":"","confidence":0.9,"phrase":"","estimated":false,"span":"day","meal":"","source":"Watch"}],
 "foods":[{"name":"rice","amount":"150 g","meal":"lunch","calories":195,"protein":4,"carbs":42,"fat":0.4},
          {"name":"egg","amount":"1","meal":"lunch","calories":78,"protein":6,"carbs":0.6,"fat":5}],
 "new_metrics":[{"key":"visceral_fat","name":"Visceral fat","kind":"number","unit":"","min":1,"max":60,"daily":"last","aliases":[],"type":"body_composition"}],
 "note":""})j");
        const QString lunch = intake.add("lunch: rice and an egg; watch says 5000 steps", "text", {}, noon, &error);
        intake.wait();
        QVERIFY(store.readingsOf(lunch, &readings, &error));
        QCOMPARE(readings.size(), 3);
        QCOMPARE(readings[0].record, readings[1].record);
        QVERIFY(readings[2].record != readings[0].record);
        QCOMPARE(readings[2].span, QString("day"));
        QCOMPARE(readings[2].source, QString("watch"));
        QVERIFY(store.records(noon.addDays(-1), noon.addDays(1), &records, &error));
        QCOMPARE(records.size(), 4);
        int meals = 0;
        for (const Record &record : records) {
            if (record.type != "nutrition")
                continue;
            ++meals;
            QCOMPARE(record.meal, QString("lunch"));
            QCOMPARE(record.items.size(), 2);
            QCOMPARE(record.items[0].toObject().value("calories").toDouble(), 195.0);
        }
        QCOMPARE(meals, 1);
        // A new measure says which kind of record it is a field of.
        Proposal taught;
        Entry meal;
        QVERIFY(store.entry(lunch, &meal, &error));
        QVERIFY2(Catalog::parseProposal(meal.answer.toUtf8(), &taught, &error), qPrintable(error));
        QCOMPARE(Catalog::typeOf(taught.newMetrics.value(0)), QString("body_composition"));
        QList<Metric> metrics;
        QVERIFY(store.metrics(&metrics, &error));

        // The watch read again later: the new total of the day takes the
        // place of the earlier one. The same from a phone is another
        // source, and is added.
        const auto steps = [&](const char *value, const char *source) {
            useReader(store, dir, QByteArray(R"j({"readings":[{"metric":"steps","value":)j") + value
                + R"j(,"parts":[],"unit":"","text":"","time":"","confidence":0.9,"phrase":"","estimated":false,"span":"day","meal":"","source":")j"
                + source + R"j("}],"foods":[],"new_metrics":[],"note":""})j");
            intake.add("the counter of a device, in words a plain line has not", "text", {}, noon.addSecs(600), &error);
            intake.wait();
        };
        steps("9000", "watch");
        steps("3000", "phone");
        QVERIFY(store.readings(noon.addDays(-1), noon.addDays(1), "steps", &readings, &error));
        QCOMPARE(readings.size(), 2);
        const QList<Catalog::Day> days = Catalog::days(metrics[Catalog::find(metrics, "steps")], readings);
        QCOMPARE(days.last().reading.value, 12000.0);

        // A total of the day holds what came before it; what is entered
        // after it is added.
        const Metric water = metrics[Catalog::find(metrics, "water")];
        Reading glass, total, late;
        glass.metric = total.metric = late.metric = "water";
        glass.hasValue = total.hasValue = late.hasValue = true;
        glass.value = 0.3; glass.time = noon.addSecs(-3600);
        total.value = 1.5; total.time = noon; total.span = "day";
        late.value = 0.25; late.time = noon.addSecs(3600);
        QCOMPARE(Catalog::days(water, {glass, total, late}).last().reading.value, 1.75);
        QCOMPARE(Catalog::days(water, {glass, late}).last().reading.value, 0.55);

        // The day, by kind of data.
        QList<Report::Line> lines;
        QJsonObject day;
        QVERIFY(Report::day(store, QDate::currentDate(), "en", QLocale::c(), &lines, &day, &error));
        QStringList heads;
        for (const Report::Line &line : lines)
            if (line.head && line.indent == 0)
                heads.append(line.label);
        QCOMPARE(heads, QStringList({QDate::currentDate().toString(Qt::ISODate), "Activity", "Food", "Body", "Heart"}));
        QCOMPARE(lines.first().note, QString("records 5 · readings 8"));
        QCOMPARE(day.value("categories").toArray().size(), 4);
        const QJsonObject food = day.value("categories").toArray()[1].toObject();
        QCOMPARE(food.value("records").toArray()[0].toObject().value("name").toString(), QString("Lunch"));

        // A measure that changes its kind takes its readings along; the
        // foods stay with their meal.
        QList<Reading> filed;
        Metric calories = metrics[Catalog::find(metrics, "calories")];
        calories.type = "exercise";
        QVERIFY(store.putMetrics({calories}, &error) && Catalog::refile(store, lunch, &error));
        QVERIFY(store.readingsOf(lunch, &filed, &error) && store.recordsOf(lunch, &records, &error));
        // (Its steps gave way to the later count of the watch.)
        QCOMPARE(records.size(), 2);
        QVERIFY(filed.size() == 2 && filed[0].record != filed[1].record);
        for (const Record &record : records)
            QCOMPARE(record.items.size(), record.type == "nutrition" ? 2 : 0);
        calories.type.clear();
        QVERIFY(store.putMetrics({calories}, &error) && Catalog::refile(store, lunch, &error));

        // An entry read again leaves its old records behind.
        useReader(store, dir, R"j({"readings":[{"metric":"water","value":0.3,"parts":[],"unit":"L","text":"","time":"","confidence":0.9,"phrase":""}],"new_metrics":[],"note":""})j");
        QVERIFY(intake.readAgain(lunch, &error));
        intake.wait();
        QVERIFY(store.records(noon.addDays(-1), noon.addDays(1), &records, &error));
        for (const Record &record : records)
            QVERIFY(record.type != "nutrition");
        QJsonObject all;
        QVERIFY(store.exportAll(false, &all, &error));
        QCOMPARE(all.value("records").toArray().size(), records.size());
    }

    void aLearnedMeasureCanBeForgotten()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Store store(dir.filePath("health"), &keyring);
        QString error;
        QVERIFY(store.open(&error) && Catalog::seed(store, &error));
        useReader(store, dir, Answer);
        Intake intake(&store);
        const QString id = intake.add("iron stores came back at 84, pressure 124 over 81", "text", {}, {}, &error);
        intake.wait();

        QVERIFY(!store.forgetMetric("weight", &error));
        QVERIFY(!store.forgetMetric("no_such", &error));
        // Not while it has readings.
        QVERIFY(!store.forgetMetric("ferritin", &error));
        QVERIFY(store.removeEntry(id, &error));
        QVERIFY2(store.forgetMetric("ferritin", &error), qPrintable(error));
        QList<Metric> metrics;
        QVERIFY(store.metrics(&metrics, &error));
        QVERIFY(Catalog::find(metrics, "ferritin") < 0);
    }

    void aBadAnswerLeavesTheEntryForLater()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Store store(dir.filePath("health"), &keyring);
        QString error;
        QVERIFY(store.open(&error) && Catalog::seed(store, &error));
        Intake intake(&store);

        // No reader at all: the entry is kept, unread.
        QString id = intake.add("felt dizzy after lunch", "text", {}, {}, &error);
        Entry entry;
        QVERIFY(store.entry(id, &entry, &error));
        QCOMPARE(entry.state, QString("unread"));

        // A reader that answers with instructions instead of data.
        useReader(store, dir, R"({"readings":[{"metric":"weight","value":"rm -rf"}],"new_metrics":[],"note":""})");
        QVERIFY(intake.readAgain(id, &error));
        intake.wait();
        QVERIFY(store.entry(id, &entry, &error));
        QCOMPARE(entry.state, QString("failed"));
        QList<Reading> readings;
        QVERIFY(store.readingsOf(id, &readings, &error));
        QVERIFY(readings.isEmpty());

        // A good reader later reads the same entry.
        useReader(store, dir, R"({"readings":[{"metric":"symptom","value":null,"parts":[],"unit":"","text":"dizzy after lunch","time":"","confidence":0.9,"phrase":""}],"new_metrics":[],"note":""})");
        QVERIFY(intake.readAgain(id, &error));
        intake.wait();
        QVERIFY(store.entry(id, &entry, &error) && store.readingsOf(id, &readings, &error));
        QCOMPARE(entry.state, QString("read"));
        QCOMPARE(readings.size(), 1);
        QCOMPARE(readings[0].text, QString("dizzy after lunch"));
    }

    void aCorrectionIsShownToTheModelNextTime()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Store store(dir.filePath("health"), &keyring);
        QString error;
        QVERIFY(store.open(&error) && Catalog::seed(store, &error));
        useReader(store, dir, Answer);
        Intake intake(&store);
        const QString id = intake.add("iron stores came back at 48", "text", {}, {}, &error);
        intake.wait();
        QList<Reading> readings;
        QVERIFY(store.readingsOf(id, &readings, &error));
        QVERIFY(!intake.correct(readings[0].id, "plenty", &error));
        QVERIFY2(intake.correct(readings[0].id, "48", &error), qPrintable(error));
        Reading fixed;
        QVERIFY(store.reading(readings[0].id, &fixed, &error));
        QCOMPARE(fixed.value, 48.0);

        intake.add("something else entirely", "text", {}, {}, &error);
        intake.wait();
        const QByteArray prompt = read(dir.filePath("reader.sh.prompt"));
        QVERIFY(prompt.contains("was read as 84 ng/mL, corrected to 48 ng/mL"));
    }

    void aDeleteIsMarkedAndComesBack()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Store store(dir.filePath("health"), &keyring);
        QString error;
        QVERIFY(store.open(&error) && Catalog::seed(store, &error));
        Intake intake(&store);
        const QString id = intake.add("weight 82.4, pulse 58", "text", {}, {}, &error);
        QList<Reading> readings;
        QVERIFY(store.readingsOf(id, &readings, &error));
        QCOMPARE(readings.size(), 2);
        QCOMPARE(store.whole("readings", readings[0].id.left(8)), readings[0].id);

        QVERIFY(!store.canRestore());
        QVERIFY(store.removeEntry(id, &error));
        Entry entry;
        QVERIFY(!store.entry(id, &entry, &error));
        QVERIFY(store.readingsOf(id, &readings, &error));
        QVERIFY(readings.isEmpty());
        QJsonObject all;
        QVERIFY(store.exportAll(false, &all, &error));
        QVERIFY(all.value("readings").toArray().isEmpty());

        QVERIFY(store.restore(&error));
        QVERIFY(store.entry(id, &entry, &error) && store.readingsOf(id, &readings, &error));
        QCOMPARE(readings.size(), 2);
        QVERIFY(!store.restore(&error));
    }

    void fieldsOfALaterVersionSurviveASave()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Store store(dir.filePath("health"), &keyring);
        QString error;
        QVERIFY(store.open(&error) && Catalog::seed(store, &error));
        Intake intake(&store);
        const QString id = intake.add("weight 82.4", "text", {}, {}, &error);
        QList<Reading> readings;
        QVERIFY(store.readingsOf(id, &readings, &error));
        Reading reading = readings[0];
        reading.raw["device_model"] = "a scale of next year";
        QVERIFY(store.saveReading(reading, &error));
        QVERIFY(intake.correct(reading.id, "82.1", &error));
        QVERIFY(store.reading(reading.id, &reading, &error));
        QCOMPARE(reading.value, 82.1);
        QCOMPARE(reading.toJson().value("device_model").toString(), QString("a scale of next year"));
    }

    void theContextSumsUpTheDays()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Store store(dir.filePath("health"), &keyring);
        QString error;
        QVERIFY(store.open(&error) && Catalog::seed(store, &error));
        Intake intake(&store);
        const QDateTime now = QDateTime::currentDateTime();
        intake.add("weight 83", "text", {}, now.addDays(-2), &error);
        intake.add("weight 82", "text", {}, now.addDays(-1), &error);
        intake.add("steps 4000", "text", {}, now.addSecs(-120), &error);
        intake.add("steps 2500, weight 81", "text", {}, now, &error);
        intake.add("symptom headache", "text", {}, now, &error);
        intake.add("water 0.5", "text", {}, now.addSecs(-60), &error);
        intake.add("water 1", "text", {}, now, &error);
        QVERIFY(store.putDocument("profile", "height", QJsonObject{{"value", "180 cm"}}, &error));

        QJsonObject context;
        QVERIFY2(Report::context(store, 30, &context, &error), qPrintable(error));
        const QString text = Report::text(context);
        QVERIFY2(text.contains("Weight (daily last): last 81 kg"), qPrintable(text));
        QVERIFY(text.contains("7-day average 82 kg"));
        QVERIFY(text.contains("range 81 kg to 83 kg"));
        // What is drunk through a day is added up; steps typed again are
        // the count of the day so far, and take the place of the earlier one.
        QVERIFY2(text.contains("Water (daily total): last 1.5 L") || now.time() < QTime(0, 3), qPrintable(text));
        QVERIFY(text.contains("Steps (daily total): last 2500 steps") || now.time() < QTime(0, 3));
        QVERIFY(text.contains("Symptom: headache"));
        QVERIFY(text.contains("height: 180 cm"));
    }

    void whatIsUsuallyLoggedByNowIsDue()
    {
        const QList<Metric> metrics = Catalog::builtIn();
        const QDateTime now(QDate(2026, 3, 10), QTime(9, 30));
        QList<Reading> readings;
        for (int day = 1; day <= 5; ++day) {
            Reading weight, pulse;
            weight.metric = "weight";
            weight.time = QDateTime(now.date().addDays(-day), QTime(7, 15));
            pulse.metric = "pulse";
            pulse.time = QDateTime(now.date().addDays(-day), QTime(21, 0));
            readings << weight << pulse;
        }
        // Weight is a morning habit; pulse an evening one, not due yet.
        QCOMPARE(Catalog::due(metrics, readings, now), QStringList{"weight"});
        Reading today;
        today.metric = "weight";
        today.time = QDateTime(now.date(), QTime(7, 0));
        readings << today;
        QVERIFY(Catalog::due(metrics, readings, now).isEmpty());
    }

    void backendShowsTheDayAndTheMeasures()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Backend backend(dir.filePath("health"), &keyring);
        QVERIFY2(backend.problem().isEmpty(), qPrintable(backend.problem()));
        QVERIFY(!backend.passphrase().isEmpty());
        backend.putAwayPassphrase();
        QVERIFY(backend.passphrase().isEmpty());

        QVERIFY(backend.submit("weight 82.4, pulse 58", false));
        QVERIFY(backend.submit("weight 82.0", false));
        QVERIFY(!backend.submit("   ", false));
        QCOMPARE(backend.entries().size(), 2);
        QCOMPARE(backend.readings().size(), 3);
        QCOMPARE(backend.measures().size(), 2);
        QCOMPARE(backend.measures()[0].toMap().value("key").toString(), QString("weight"));
        QCOMPARE(backend.measures()[0].toMap().value("last").toString(), QString("82 kg"));

        const QString id = backend.readings()[0].toMap().value("id").toString();
        QCOMPARE(backend.typed(id), QString("82.4 kg"));
        QVERIFY(backend.correct(id, "82.6"));
        QCOMPARE(backend.readings()[0].toMap().value("value").toString(), QString("82.6 kg"));
        backend.removeReading(id);
        QCOMPARE(backend.readings().size(), 2);
        QVERIFY(backend.canRestore());
        backend.restore();
        QCOMPARE(backend.readings().size(), 3);

        backend.setMeasure("weight");
        QCOMPARE(backend.history().value("name").toString(), QString("Weight"));
        QCOMPARE(backend.history().value("points").toList().size(), 1);
        backend.shiftDay(-1);
        QVERIFY(backend.entries().isEmpty() && !backend.today());
        backend.shiftDay(5);
        QVERIFY(!backend.today());
        backend.goToday();
        QCOMPARE(backend.entries().size(), 2);
    }

    void backendFollowsAChangeFromOutside()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Backend backend(dir.filePath("health"), &keyring);
        Store store(dir.filePath("health"), &keyring);
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        Intake intake(&store);
        QVERIFY(!intake.add("pulse 61", "text", {}, {}, &error).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(backend.readings().size(), 1, 5000);
    }

    void zoomIsBoundedAndKept()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        {
            Backend backend(dir.filePath("health"), &keyring);
            backend.setZoom(9);
            QCOMPARE(backend.zoom(), 2.5);
            backend.setZoom(1.3);
            backend.setMeasuresShown(false);
        }
        Backend again(dir.filePath("health"), &keyring);
        QCOMPARE(again.zoom(), 1.3);
        QVERIFY(!again.measuresShown());
    }

    void theWindowLoadsWithoutWarnings()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Backend backend(dir.filePath("health"), &keyring);
        backend.submit("weight 82.4, bp 118/76", false);
        backend.submit("weight 900", false);
        backend.setMeasure("weight");

        QQuickStyle::setStyle("Material");
        warnings.clear();
        const auto before = qInstallMessageHandler(collect);
        {
            QQmlApplicationEngine engine;
            engine.rootContext()->setContextProperty("translator", &translator);
            engine.rootContext()->setContextProperty("theme", &theme);
            engine.rootContext()->setContextProperty("backend", &backend);
            engine.load(QUrl("qrc:/Main.qml"));
            const bool loaded = !engine.rootObjects().isEmpty();
            QCoreApplication::processEvents();
            if (loaded) {
                QObject *window = engine.rootObjects().first();
                // The passphrase of the new database is over everything.
                QVERIFY(window->property("passphraseShown").toBool());
                backend.putAwayPassphrase();
                QVERIFY(!window->property("passphraseShown").toBool());
                QCOMPARE(window->property("rows").toList().size(), 5);
                // The same day as it is stored: the day, the body with two
                // weigh-ins, the heart with one pressure.
                QCOMPARE(backend.structure().size(), 1 + 1 + 2 + 1 + 1);
                QCOMPARE(backend.structure().first().toMap().value("note").toString(), QString("records 3 · readings 3"));
                QCOMPARE(backend.days().size(), 1);
                QVERIFY(backend.days().first().toMap().value("open").toBool());
                QVERIFY(QMetaObject::invokeMethod(window, "toggleStructure"));
                QVERIFY(QMetaObject::invokeMethod(window, "openDays"));
                QCoreApplication::processEvents();
                QVERIFY(window->property("daysVisible").toBool() && window->property("structureShown").toBool());
                // Going to a day: an earlier one opens, a later one than today does not.
                const qint64 dayMs = 24 * 3600 * 1000;
                backend.goToDay(QDateTime::currentMSecsSinceEpoch() + 2 * dayMs);
                QVERIFY(backend.today());
                backend.goToDay(QDateTime::currentMSecsSinceEpoch() - 3 * dayMs);
                QCOMPARE(backend.daysAgo(), 3);
                QCOMPARE(backend.structure().size(), 1);
                QVERIFY(QMetaObject::invokeMethod(window, "pickDay", Q_ARG(QVariant, 0)));
                QCoreApplication::processEvents();
                QVERIFY(backend.today() && !window->property("daysVisible").toBool());
                QVERIFY(QMetaObject::invokeMethod(window, "toggleStructure"));
                backend.setMeasure("");
                QCoreApplication::processEvents();
            }
            qInstallMessageHandler(before);
            QVERIFY2(loaded, qPrintable(warnings.join("\n")));
        }
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join("\n")));
    }

    void theKeysWorkTheDay()
    {
        QTemporaryDir dir;
        MemoryKeyring keyring;
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Backend backend(dir.filePath("health"), &keyring);
        backend.putAwayPassphrase();
        backend.submit("weight 900", false);

        if (QQuickStyle::name() != "Material")
            QQuickStyle::setStyle("Material");
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        QWindow *window = qobject_cast<QWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        const auto field = [window] { return window->property("field").toString(); };

        // The window opens with the line ready; what is typed is added.
        QCOMPARE(field(), QString("entry"));
        for (const QChar c : QString("pulse 58"))
            QTest::keyClick(window, c.toLatin1());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.readings().size(), 2);

        // Out of the line, down to the held reading, and Enter confirms it.
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(field(), QString());
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(window->property("cursorId").toString(), backend.readings()[0].toMap().value("id").toString());
        QVERIFY(backend.readings()[0].toMap().value("held").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QVERIFY(!backend.readings()[0].toMap().value("held").toBool());

        // E types over the value.
        QTest::keyClick(window, Qt::Key_E);
        QCOMPARE(field(), QString("value"));
        QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
        for (const QChar c : QString("90"))
            QTest::keyClick(window, c.toLatin1());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(field(), QString());
        QCOMPARE(backend.readings()[0].toMap().value("value").toString(), QString("90 kg"));

        // D deletes, Ctrl + Z brings back, Tab returns to the line.
        QTest::keyClick(window, Qt::Key_D);
        QCOMPARE(backend.readings().size(), 1);
        QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(backend.readings().size(), 2);
        QTest::keyClick(window, Qt::Key_Tab);
        QCOMPARE(field(), QString("entry"));
    }

    void themeFallsBack()
    {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#FFD60A"));
    }

    void translatorPicksPluralForms()
    {
        QTemporaryDir dir;
        write(dir.filePath("language"), "ru\n");
        Translator translator(dir.filePath("language"));
        QCOMPARE(translator.language(), QString("ru"));
        QCOMPARE(translator.translate("Main", "%n readings", nullptr, 1), QString("%n запись"));
        QCOMPARE(translator.translate("Main", "%n readings", nullptr, 3), QString("%n записи"));
        QCOMPARE(translator.translate("Main", "%n readings", nullptr, 5), QString("%n записей"));
        QCOMPARE(translator.translate("Main", "Today"), QString("Сегодня"));
    }

    void everyWindowStringIsTranslated()
    {
        QFile qml(":/Main.qml");
        QVERIFY(qml.open(QIODevice::ReadOnly));
        const QString source = QString::fromUtf8(qml.readAll());
        const QJsonObject russian = QJsonDocument::fromJson(read(":/i18n/ru.json")).object();
        QVERIFY(!russian.isEmpty());
        QRegularExpression call("qsTr\\(\"([^\"]+)\"");
        auto matches = call.globalMatch(source);
        int count = 0;
        while (matches.hasNext()) {
            const QString text = matches.next().captured(1);
            QVERIFY2(russian.contains(text), qPrintable("No Russian for: " + text));
            ++count;
        }
        QVERIFY(count > 20);
        // Every built-in measure has its Russian name.
        for (const Metric &metric : Catalog::builtIn())
            QVERIFY2(metric.nameIn("ru") != metric.name || metric.name == "VO2 max", qPrintable(metric.key));
    }

private:
    // A reader for the test: a script that keeps the prompt it was given
    // and prints `answer`. No model is ever asked.
    static void useReader(Store &store, const QTemporaryDir &dir, const QByteArray &answer)
    {
        const QString script = dir.filePath("reader.sh");
        QFile::remove(script);
        write(script, "#!/bin/sh\ncat > \"$0.prompt\"\ncat <<'ANSWER'\n" + answer + "\nANSWER\n");
        QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        ReaderChoice choice;
        choice.kind = "command";
        choice.command = script;
        QString error;
        QVERIFY2(Reader::setChoice(store, choice, &error), qPrintable(error));
    }

    static void write(const QString &path, const QByteArray &contents)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(contents);
    }

    static QByteArray read(const QString &path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
};

QTEST_MAIN(HealthbankTests)
#include "healthbank_tests.moc"
