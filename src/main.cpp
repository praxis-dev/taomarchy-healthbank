// healthbank: your health data in one encrypted file on your own machine.
// With no arguments it opens the window; with a command it adds, prints or
// exports data and needs no display, which is how scripts and agents use it.

#include <QCoreApplication>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QKeySequence>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <termios.h>
#include <unistd.h>

#include "backend.h"
#include "catalog.h"
#include "intake.h"
#include "reader.h"
#include "report.h"
#include "store.h"
#include "theme.h"
#include "translator.h"

namespace {
const char *Version = "0.1.0";

const char *Usage =
    "healthbank                              open the window\n"
    "healthbank add [--time <when>] [--voice] [--image <file>] [--] <text>\n"
    "                                        add an entry: \"weight 82.4, bp 118/76\"\n"
    "healthbank list [--day <date> | --days <n>] [--metric <key>]\n"
    "                                        print the readings (today by default)\n"
    "healthbank day [--day <date>]           print a day as it is stored: by kind of data, record by record\n"
    "healthbank metrics [--all]              print the measures in use, or all the catalog knows\n"
    "healthbank metrics type <key> <type>    say which kind of record a measure is a field of\n"
    "healthbank metrics forget <key>         take a learned measure with no readings out of the catalog\n"
    "healthbank edit <reading> [--] <value>  change a reading: \"81.9\", \"120/80\", \"180 lb\"\n"
    "healthbank confirm <reading>            say that a held reading is right\n"
    "healthbank delete <id>                  delete a reading, or an entry with its readings\n"
    "healthbank restore                      put the last delete back\n"
    "healthbank read <entry>                 read an entry again\n"
    "healthbank reader                       print which model reads the entries\n"
    "healthbank reader agent <claude|codex>  let this agent read them\n"
    "healthbank reader command [--vision] -- <command line>\n"
    "                                        let this program read them: prompt on standard input,\n"
    "                                        JSON on standard output; --vision when it can look at\n"
    "                                        the picture in $HEALTHBANK_IMAGE\n"
    "healthbank reader none                  no model: only plain lines are read\n"
    "healthbank profile                      print the profile\n"
    "healthbank profile set <key> [--] <value>\n"
    "healthbank profile unset <key>\n"
    "healthbank context [--days <n>]         the health picture for a model or a person (30 days)\n"
    "healthbank export [--images]            everything, as JSON\n"
    "healthbank status                       where the data is and how much there is\n"
    "healthbank recover                      put the key back into the keyring, with the passphrase\n"
    "healthbank rekey                        a new key and a new recovery passphrase\n"
    "\n"
    "<when> is local time: 2026-03-01T08:30, or 08:30 for today.\n"
    "An id may be cut to its first letters, as list prints it.\n"
    "--file <path> reads the text of add from a file, - from standard input.\n"
    "list, day, metrics, add, reader, profile, context and status take --json.\n"
    "Errors go to stderr with exit code 1.\n";

int fail(const QString &message) {
    QTextStream(stderr) << "healthbank: " << message << "\n";
    return 1;
}

QByteArray pretty(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Indented);
}

void showPassphrase(const QString &passphrase) {
    if (passphrase.isEmpty())
        return;
    QTextStream(stderr)
        << "\nThe health database was made, and its key is in your keyring.\n"
        << "Recovery passphrase (write it down; it is shown only now):\n\n    " << passphrase << "\n\n"
        << "With it and the file health.key the data can be opened on another machine,\n"
        << "or after the keyring is lost. Without it, a lost keyring means lost data.\n\n";
}

// A line from the terminal, not echoed when it is one.
QString ask(const QString &question) {
    QTextStream err(stderr);
    QTextStream in(stdin);
    const bool terminal = isatty(STDIN_FILENO);
    termios before{};
    if (terminal) {
        err << question << Qt::flush;
        tcgetattr(STDIN_FILENO, &before);
        termios quiet = before;
        quiet.c_lflag &= ~tcflag_t(ECHO);
        tcsetattr(STDIN_FILENO, TCSANOW, &quiet);
    }
    const QString line = in.readLine();
    if (terminal) {
        tcsetattr(STDIN_FILENO, TCSANOW, &before);
        err << "\n";
    }
    return line;
}

bool parseWhen(const QString &text, QDateTime *when) {
    const QDate today = QDate::currentDate();
    QTime time = QTime::fromString(text, "H:mm");
    if (time.isValid()) {
        *when = QDateTime(today, time);
        return true;
    }
    for (const char *shape : {"yyyy-MM-ddTHH:mm", "yyyy-MM-dd HH:mm", "yyyy-MM-ddTHH:mm:ss"}) {
        *when = QDateTime::fromString(text, shape);
        if (when->isValid())
            return true;
    }
    const QDate date = QDate::fromString(text, "yyyy-MM-dd");
    if (date.isValid()) {
        *when = QDateTime(date, QTime(12, 0));
        return true;
    }
    return false;
}

QString shortId(const QString &id) {
    return id.left(8);
}

QJsonObject publicReading(const Reading &reading, const QList<Metric> &metrics) {
    QJsonObject object = reading.toJson();
    const int index = Catalog::find(metrics, reading.metric);
    if (index >= 0) {
        object["name"] = metrics[index].name;
        object["shown"] = Catalog::format(metrics[index], reading);
    }
    return object;
}

QString readingLine(const Reading &reading, const QList<Metric> &metrics) {
    const int index = Catalog::find(metrics, reading.metric);
    const QString name = index >= 0 ? metrics[index].name : reading.metric;
    const QString value = index >= 0
        ? (reading.estimated ? QString("≈ ") : QString()) + Catalog::format(metrics[index], reading) : QString();
    return QString("%1  %2  %3  %4%5").arg(shortId(reading.id), reading.time.toLocalTime().toString("yyyy-MM-dd HH:mm"),
        name.leftJustified(18), value, reading.held ? "  (held: confirm or edit)" : "");
}

int command(QStringList args) {
    const bool json = args.removeAll("--json") > 0;
    const QString name = args.takeFirst();

    QString whenText, imagePath, filePath, dayText, daysText, metricKey;
    bool voice = false, all = false, images = false, vision = false;
    QStringList rest;
    for (int i = 0; i < args.size(); ++i) {
        const QString &arg = args[i];
        // "--" ends the options: what follows is text, even with a dash.
        if (arg == "--") {
            rest.append(args.mid(i + 1));
            break;
        }
        QString *target = arg == "--time" ? &whenText : arg == "--image" ? &imagePath : arg == "--file" ? &filePath
                        : arg == "--day" ? &dayText : arg == "--days" ? &daysText : arg == "--metric" ? &metricKey
                        : nullptr;
        if (target) {
            if (i + 1 >= args.size())
                return fail(QString("%1 needs a value").arg(arg));
            *target = args[++i];
        } else if (arg == "--voice") {
            voice = true;
        } else if (arg == "--all") {
            all = true;
        } else if (arg == "--images") {
            images = true;
        } else if (arg == "--vision") {
            vision = true;
        } else if (arg.startsWith("--")) {
            return fail(QString("Unknown option %1").arg(arg));
        } else {
            rest.append(arg);
        }
    }

    QTextStream out(stdout);
    QString error;
    Store store;

    if (name == "recover") {
        QString passphrase = qEnvironmentVariable("HEALTHBANK_PASSPHRASE");
        if (passphrase.isEmpty())
            passphrase = ask("Recovery passphrase: ");
        if (!store.vault().recover(passphrase, &error))
            return fail(error);
        if (!store.open(&error))
            return fail(error);
        out << "The key is back in the keyring.\n";
        return 0;
    }

    if (!store.open(&error))
        return fail(error);
    showPassphrase(store.newPassphrase());
    if (!Catalog::seed(store, &error))
        return fail(error);
    QList<Metric> metrics;
    if (!store.metrics(&metrics, &error))
        return fail(error);

    auto done = [&](bool ok, const QString &id = {}) {
        if (!ok)
            return fail(error);
        if (json)
            out << QJsonDocument(QJsonObject{{"ok", true}, {"id", id}}).toJson(QJsonDocument::Compact) << "\n";
        return 0;
    };
    // A reading or an entry, by the start of its id.
    auto find = [&](const QString &table, const QString &start) { return store.whole(table, start.toLower()); };

    if (name == "status") {
        QJsonObject everything;
        if (!store.exportAll(false, &everything, &error))
            return fail(error);
        const ReaderChoice reader = Reader::choice(store);
        const QJsonObject status{{"folder", store.folder()}, {"entries", everything.value("entries").toArray().size()},
                                 {"readings", everything.value("readings").toArray().size()},
                                 {"measures", everything.value("metrics").toArray().size()},
                                 {"reader", reader.kind == "none" ? "none" : reader.name()}, {"encrypted", true}};
        if (json) {
            out << QJsonDocument(status).toJson(QJsonDocument::Compact) << "\n";
        } else {
            out << "Data:      " << store.folder() << " (encrypted)\n"
                << "Entries:   " << status.value("entries").toInt() << "\n"
                << "Readings:  " << status.value("readings").toInt() << "\n"
                << "Measures:  " << status.value("measures").toInt() << "\n"
                << "Reader:    " << status.value("reader").toString() << "\n";
        }
        return 0;
    }

    if (name == "add") {
        QString text = rest.join(' ');
        if (!filePath.isEmpty()) {
            QFile file(filePath);
            if (!(filePath == "-" ? file.open(stdin, QIODevice::ReadOnly) : file.open(QIODevice::ReadOnly)))
                return fail(QString("Cannot read %1: %2").arg(filePath, file.errorString()));
            text = QString::fromUtf8(file.readAll());
        }
        QByteArray image;
        if (!imagePath.isEmpty()) {
            QFile file(imagePath);
            if (!file.open(QIODevice::ReadOnly))
                return fail(QString("Cannot read %1: %2").arg(imagePath, file.errorString()));
            image = file.read(Store::MaxImage + 1);
        }
        QDateTime when;
        if (!whenText.isEmpty() && !parseWhen(whenText, &when))
            return fail(QString("%1 is not a time; write 2026-03-01T08:30 or 08:30").arg(whenText));

        Intake intake(&store);
        const QString id = intake.add(text, voice ? "voice" : "text", image, when, &error);
        if (id.isEmpty())
            return fail(error);
        intake.wait();

        Entry entry;
        QList<Reading> readings;
        if (!store.entry(id, &entry, &error) || !store.readingsOf(id, &readings, &error) || !store.metrics(&metrics, &error))
            return fail(error);
        if (json) {
            QJsonArray array;
            for (const Reading &reading : readings)
                array.append(publicReading(reading, metrics));
            QJsonObject shown = entry.toJson();
            shown.remove("answer");
            out << QJsonDocument(QJsonObject{{"ok", entry.state == "read"}, {"id", id}, {"entry", shown},
                                             {"readings", array}}).toJson(QJsonDocument::Compact) << "\n";
        } else {
            for (const Reading &reading : readings)
                out << readingLine(reading, metrics) << "\n";
        }
        if (entry.state == "read")
            return 0;
        out.flush();
        QString why = entry.problem;
        if (why == "No reader is chosen")
            why += ". The entry is kept unread. Plain lines such as \"weight 82.4\" need none; for the rest, "
                   "choose one: healthbank reader agent claude";
        return fail(QString("Entry %1 was not read: %2").arg(shortId(id), why));
    }

    if (name == "list") {
        QDate from = QDate::currentDate(), to = from;
        if (!dayText.isEmpty()) {
            from = to = QDate::fromString(dayText, "yyyy-MM-dd");
            if (!from.isValid())
                return fail(QString("%1 is not a date; write 2026-03-01").arg(dayText));
        } else if (!daysText.isEmpty()) {
            from = to.addDays(1 - qBound(1, daysText.toInt(), 36500));
        }
        if (!metricKey.isEmpty()) {
            const int index = Catalog::findByWords(metrics, metricKey);
            if (index < 0)
                return fail(QString("No measure %1; healthbank metrics --all lists them").arg(metricKey));
            metricKey = metrics[index].key;
        }
        QList<Reading> readings;
        if (!store.readings(QDateTime(from, QTime(0, 0)), QDateTime(to.addDays(1), QTime(0, 0)), metricKey, &readings, &error))
            return fail(error);
        QList<Entry> entries;
        store.entries(QDateTime(from, QTime(0, 0)), QDateTime(to.addDays(1), QTime(0, 0)), &entries, nullptr);
        QJsonArray array, unread;
        for (const Reading &reading : readings) {
            if (json)
                array.append(publicReading(reading, metrics));
            else
                out << readingLine(reading, metrics) << "\n";
        }
        for (const Entry &entry : entries) {
            if (entry.state == "read" || !metricKey.isEmpty())
                continue;
            if (json)
                unread.append(QJsonObject{{"id", entry.id}, {"state", entry.state}, {"kind", entry.kind},
                                          {"text", entry.text}, {"problem", entry.problem}});
            else
                out << shortId(entry.id) << "  " << entry.time.toLocalTime().toString("yyyy-MM-dd HH:mm") << "  ("
                    << entry.state << " entry)  " << Store::cleanLine(entry.text, 60) << "\n";
        }
        if (json)
            out << QJsonDocument(QJsonObject{{"readings", array}, {"unread", unread}}).toJson(QJsonDocument::Compact) << "\n";
        return 0;
    }

    if (name == "day") {
        QDate date = QDate::currentDate();
        if (!dayText.isEmpty()) {
            date = QDate::fromString(dayText, "yyyy-MM-dd");
            if (!date.isValid())
                return fail(QString("%1 is not a date; write 2026-03-01").arg(dayText));
        }
        QList<Report::Line> lines;
        QJsonObject day;
        if (!Report::day(store, date, "en", QLocale::c(), &lines, &day, &error))
            return fail(error);
        if (json) {
            out << QJsonDocument(day).toJson(QJsonDocument::Compact) << "\n";
            return 0;
        }
        for (const Report::Line &line : lines) {
            QString text = QString(line.indent * 2, ' ') + line.label;
            if (!line.value.isEmpty())
                text = text.leftJustified(30) + "  " + line.value;
            if (!line.note.isEmpty())
                text = text.leftJustified(52) + "  " + line.note;
            out << text << "\n";
        }
        return 0;
    }

    if (name == "metrics" && rest.value(0) == "type") {
        const int index = rest.size() == 3 ? Catalog::find(metrics, rest[1]) : -1;
        if (rest.size() != 3)
            return fail("Write: healthbank metrics type <key> <type>");
        if (index < 0)
            return fail(QString("No measure %1; healthbank metrics --all lists them").arg(rest[1]));
        if (Catalog::type(rest[2]).key != rest[2]) {
            QStringList keys;
            for (const Catalog::Type &type : Catalog::types())
                keys.append(type.key);
            return fail(QString("No kind of record %1; there are: %2").arg(rest[2], keys.join(", ")));
        }
        metrics[index].type = rest[2];
        if (!store.putMetrics({metrics[index]}, &error))
            return fail(error);
        // Its readings move to records of that kind.
        QList<Reading> its;
        if (!store.readings(QDateTime::fromMSecsSinceEpoch(0), QDateTime::currentDateTime().addYears(1), rest[1], &its, &error))
            return fail(error);
        QStringList entries;
        for (const Reading &reading : its)
            if (!entries.contains(reading.entry))
                entries.append(reading.entry);
        for (const QString &entry : entries)
            if (!Catalog::refile(store, entry, &error))
                return fail(error);
        out << rest[1] << " is a field of " << rest[2] << "\n";
        return 0;
    }

    if (name == "metrics" && rest.value(0) == "forget") {
        if (rest.size() != 2)
            return fail("Write: healthbank metrics forget <key>");
        if (!store.forgetMetric(rest[1], &error))
            return fail(error);
        out << "Forgotten: " << rest[1] << "\n";
        return 0;
    }

    if (name == "metrics") {
        QJsonArray array;
        std::sort(metrics.begin(), metrics.end(), [](const Metric &a, const Metric &b) { return a.uses > b.uses; });
        for (const Metric &metric : metrics) {
            if (!all && metric.uses == 0)
                continue;
            if (json)
                array.append(metric.toJson());
            else
                out << metric.key.leftJustified(18) << "  " << QString::number(metric.uses).rightJustified(5) << "  "
                    << metric.name.leftJustified(24) << "  " << metric.displayUnit().leftJustified(10) << "  "
                    << metric.origin << "\n";
        }
        if (json)
            out << QJsonDocument(QJsonObject{{"metrics", array}}).toJson(QJsonDocument::Compact) << "\n";
        return 0;
    }

    if (name == "edit" || name == "confirm") {
        const QString id = find("readings", rest.value(0));
        if (id.isEmpty())
            return fail(QString("No reading %1; healthbank list shows them").arg(rest.value(0)));
        Intake intake(&store);
        if (name == "confirm")
            return done(intake.confirm(id, &error), id);
        if (rest.size() < 2)
            return fail("edit needs the reading and its new value");
        return done(intake.correct(id, rest.mid(1).join(' '), &error), id);
    }
    if (name == "delete") {
        QString id = find("readings", rest.value(0));
        if (!id.isEmpty())
            return done(store.removeReading(id, &error), id);
        id = find("entries", rest.value(0));
        if (id.isEmpty())
            return fail(QString("No reading or entry %1; healthbank list shows them").arg(rest.value(0)));
        return done(store.removeEntry(id, &error), id);
    }
    if (name == "restore")
        return done(store.restore(&error));
    if (name == "read") {
        const QString id = find("entries", rest.value(0));
        if (id.isEmpty())
            return fail(QString("No entry %1").arg(rest.value(0)));
        Intake intake(&store);
        if (!intake.readAgain(id, &error))
            return fail(error);
        intake.wait();
        Entry entry;
        if (!store.entry(id, &entry, &error))
            return fail(error);
        if (entry.state != "read")
            return fail(QString("Entry %1 was not read: %2").arg(shortId(id), entry.problem));
        QList<Reading> readings;
        store.readingsOf(id, &readings, nullptr);
        store.metrics(&metrics, nullptr);
        for (const Reading &reading : readings)
            out << readingLine(reading, metrics) << "\n";
        return 0;
    }

    if (name == "reader") {
        ReaderChoice choice = Reader::choice(store);
        const QString what = rest.value(0);
        if (what.isEmpty()) {
            if (json) {
                QJsonObject object = choice.toJson();
                object["name"] = choice.name();
                out << QJsonDocument(object).toJson(QJsonDocument::Compact) << "\n";
            } else if (choice.kind == "none") {
                out << "No reader: only plain lines are read.\n";
            } else {
                out << "Entries that are not plain lines are read by " << choice.name()
                    << (choice.kind == "command" ? " (" + choice.command + ")" : QString()) << ".\n";
            }
            return 0;
        }
        choice = ReaderChoice();
        if (what == "agent") {
            choice.kind = "agent";
            choice.agent = rest.value(1);
            bool known = false;
            for (const Reader::Agent &agent : Reader::known())
                known = known || agent.id == choice.agent;
            if (!known)
                return fail("reader agent needs claude or codex; another program goes in with: reader command");
        } else if (what == "command") {
            choice.kind = "command";
            choice.command = rest.mid(1).join(' ');
            choice.vision = vision;
            if (choice.command.trimmed().isEmpty())
                return fail("reader command needs the command line after --");
        } else if (what != "none") {
            return fail("reader takes agent, command or none");
        }
        return done(Reader::setChoice(store, choice, &error));
    }

    if (name == "profile") {
        const QString what = rest.value(0), key = Store::cleanLine(rest.value(1), 60).toLower();
        if (what.isEmpty()) {
            QList<QJsonObject> facts;
            if (!store.documents("profile", &facts, &error))
                return fail(error);
            QJsonArray array;
            for (const QJsonObject &fact : facts) {
                array.append(fact);
                if (!json)
                    out << fact.value("id").toString().leftJustified(18) << "  " << fact.value("value").toString() << "\n";
            }
            if (json)
                out << QJsonDocument(QJsonObject{{"profile", array}}).toJson(QJsonDocument::Compact) << "\n";
            return 0;
        }
        if (key.isEmpty())
            return fail("profile set and unset need a key");
        if (what == "unset")
            return done(store.removeDocument("profile", key, &error), key);
        if (what != "set" || rest.size() < 3)
            return fail("profile set needs a key and a value");
        return done(store.putDocument("profile", key,
                                      QJsonObject{{"value", Store::cleanLine(rest.mid(2).join(' '))},
                                                  {"since", QDate::currentDate().toString(Qt::ISODate)}}, &error), key);
    }

    if (name == "context") {
        QJsonObject context;
        if (!Report::context(store, daysText.isEmpty() ? 30 : daysText.toInt(), &context, &error))
            return fail(error);
        out << (json ? QString::fromUtf8(pretty(context)) : Report::text(context));
        return 0;
    }
    if (name == "export") {
        QJsonObject everything;
        if (!store.exportAll(images, &everything, &error))
            return fail(error);
        out << pretty(everything);
        return 0;
    }
    if (name == "rekey") {
        QString passphrase;
        if (!store.rekey(&passphrase, &error))
            return fail(error);
        showPassphrase(passphrase);
        out << "The database has a new key. The old recovery passphrase no longer works.\n";
        return 0;
    }
    return fail(QString("Unknown command %1; see healthbank --help").arg(name));
}

int window(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("healthbank");
    app.setApplicationVersion(Version);

    // Matches the window to healthbank.desktop, so the compositor (Wayland
    // app_id) and the launcher pick up the installed icon.
    app.setDesktopFileName("healthbank");
    app.setWindowIcon(QIcon::fromTheme("healthbank"));

    QQuickStyle::setStyle("Material");

    // The font picked under Omarchy's Style > Font is the system's monospace
    // font, the one the bar and its panels are set in.
    QFont font = app.font();
    font.setFamily(QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
    app.setFont(font);

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Backend backend;
    QObject::connect(&translator, &Translator::changed, &backend, [&] { backend.setLanguage(translator.language()); });
    backend.setLanguage(translator.language());

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
}

int main(int argc, char *argv[]) {
    QStringList args;
    for (int i = 1; i < argc; ++i)
        args.append(QString::fromLocal8Bit(argv[i]));

    if (args.isEmpty() || args.first() == "open")
        return window(argc, argv);

    // A command: no window libraries are started, so it runs without a display.
    QCoreApplication app(argc, argv);
    app.setApplicationName("healthbank");
    if (args.first() == "--help" || args.first() == "-h" || args.first() == "help") {
        QTextStream(stdout) << Usage;
        return 0;
    }
    if (args.first() == "--version") {
        QTextStream(stdout) << "healthbank " << Version << "\n";
        return 0;
    }
    return command(args);
}
