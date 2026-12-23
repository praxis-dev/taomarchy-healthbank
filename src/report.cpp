#include "report.h"

#include <QJsonArray>
#include <QMap>
#include <algorithm>
#include <cmath>

#include "catalog.h"

bool Report::context(Store &store, int days, QJsonObject *context, QString *error) {
    days = qBound(1, days, 3650);
    QList<Metric> metrics;
    QList<Reading> readings;
    QList<QJsonObject> profile;
    const QDateTime now = QDateTime::currentDateTime();
    const QDate today = now.date();
    if (!store.metrics(&metrics, error)
        || !store.readings(QDateTime(today.addDays(1 - days), QTime(0, 0)), now.addDays(1), {}, &readings, error)
        || !store.documents("profile", &profile, error))
        return false;

    QJsonArray facts;
    for (const QJsonObject &fact : profile)
        facts.append(QJsonObject{{"key", fact.value("id")}, {"value", fact.value("value")}, {"since", fact.value("since")}});

    QJsonArray measures, words;
    for (const Metric &metric : metrics) {
        const QList<Catalog::Day> perDay = Catalog::days(metric, readings);
        if (perDay.isEmpty())
            continue;
        if (metric.kind == "text") {
            for (const Reading &reading : readings)
                if (reading.metric == metric.key && !reading.held)
                    words.append(QJsonObject{{"date", reading.time.toLocalTime().date().toString(Qt::ISODate)},
                                             {"measure", metric.name}, {"text", reading.text}});
            continue;
        }
        QJsonObject measure{{"key", metric.key}, {"name", metric.name}, {"unit", metric.displayUnit()},
                            {"daily", metric.daily}, {"days_logged", perDay.size()},
                            {"last", Catalog::format(metric, perDay.last().reading)},
                            {"last_date", perDay.last().date.toString(Qt::ISODate)}};
        Reading average;
        if (Catalog::mean(metric, perDay, today.addDays(-6), today, &average))
            measure["average_7_days"] = Catalog::format(metric, average);
        if (days > 7 && Catalog::mean(metric, perDay, today.addDays(1 - days), today, &average))
            measure["average"] = Catalog::format(metric, average);
        double low = qInf(), high = -qInf();
        for (const Catalog::Day &day : perDay) {
            const double value = Catalog::plotValue(metric, day.reading);
            low = qMin(low, value);
            high = qMax(high, value);
        }
        if (metric.kind != "compound" && perDay.size() > 1) {
            Reading edge;
            edge.hasValue = true;
            double stored = 0;
            metric.toStored(low, metric.displayUnit(), &stored);
            edge.value = stored;
            measure["lowest"] = Catalog::format(metric, edge);
            metric.toStored(high, metric.displayUnit(), &stored);
            edge.value = stored;
            measure["highest"] = Catalog::format(metric, edge);
        }
        measures.append(measure);
    }
    *context = QJsonObject{{"format", "healthbank-context"}, {"date", today.toString(Qt::ISODate)}, {"days", days},
                           {"profile", facts}, {"measures", measures}, {"notes", words}};
    return true;
}

QString Report::text(const QJsonObject &context) {
    const int days = context.value("days").toInt();
    QString text = QString("# Health context, %1\n\nFrom Healthbank: values the person logged themselves. Daily "
                           "values are the last, the average or the total of a day, as each measure says.\n")
                       .arg(context.value("date").toString());
    const QJsonArray profile = context.value("profile").toArray();
    if (!profile.isEmpty()) {
        text += "\n## Profile\n\n";
        for (const auto &value : profile) {
            const QJsonObject fact = value.toObject();
            text += QString("- %1: %2\n").arg(fact.value("key").toString(), fact.value("value").toString());
        }
    }
    text += QString("\n## Measures, last %1 days\n\n").arg(days);
    const QJsonArray measures = context.value("measures").toArray();
    if (measures.isEmpty())
        text += "Nothing logged.\n";
    for (const auto &value : measures) {
        const QJsonObject measure = value.toObject();
        QString line = QString("- %1 (daily %2): last %3 on %4").arg(measure.value("name").toString(),
            measure.value("daily").toString(), measure.value("last").toString(), measure.value("last_date").toString());
        if (measure.contains("average_7_days"))
            line += QString("; 7-day average %1").arg(measure.value("average_7_days").toString());
        if (measure.contains("average"))
            line += QString("; %1-day average %2").arg(days).arg(measure.value("average").toString());
        if (measure.contains("lowest"))
            line += QString("; range %1 to %2").arg(measure.value("lowest").toString(), measure.value("highest").toString());
        line += QString("; logged on %1 days\n").arg(measure.value("days_logged").toInt());
        text += line;
    }
    const QJsonArray notes = context.value("notes").toArray();
    if (!notes.isEmpty()) {
        text += "\n## Notes, symptoms and medication\n\n";
        for (const auto &value : notes) {
            const QJsonObject note = value.toObject();
            text += QString("- %1 %2: %3\n").arg(note.value("date").toString(), note.value("measure").toString(),
                                                note.value("text").toString());
        }
    }
    return text;
}

bool Report::day(Store &store, const QDate &date, const QString &language, const QLocale &locale, QList<Line> *lines,
                 QJsonObject *json, QString *error) {
    const bool russian = language.startsWith("ru");
    const QDateTime from(date, QTime(0, 0)), to(date.addDays(1), QTime(0, 0));
    QList<Metric> metrics;
    QList<Reading> readings;
    QList<Record> records;
    if (!store.metrics(&metrics, error) || !store.readings(from, to, {}, &readings, error)
        || !store.records(from, to, &records, error))
        return false;

    // Every reading under its record; one that has none gets a record made
    // for the occasion.
    QMap<QString, QList<Reading>> fields;
    QList<Reading> loose;
    for (const Reading &reading : readings) {
        bool found = false;
        for (const Record &record : records)
            found = found || record.id == reading.record;
        if (found)
            fields[reading.record].append(reading);
        else
            loose.append(reading);
    }
    for (const Record &record : Catalog::file(&loose, metrics))
        records.append(record);
    for (const Reading &reading : loose)
        fields[reading.record].append(reading);
    std::stable_sort(records.begin(), records.end(), [](const Record &a, const Record &b) { return a.time < b.time; });

    const auto shown = [&](const Reading &reading) {
        const int index = Catalog::find(metrics, reading.metric);
        if (index < 0)
            return QString();
        return (reading.estimated ? QString("≈ ") : QString()) + Catalog::format(metrics[index], reading, locale);
    };
    const auto name = [&](const Reading &reading) {
        const int index = Catalog::find(metrics, reading.metric);
        return index < 0 ? reading.metric : metrics[index].nameIn(language);
    };
    const auto number = [&](double value) { return locale.toString(std::round(value * 10.0) / 10.0, 'g', 6); };

    QList<Line> all;
    QJsonArray groups;
    int count = 0;
    for (const QString &category : Catalog::categories()) {
        QList<Line> part;
        QJsonArray totals, list;
        // What the day adds up to, for a measure entered more than once.
        for (const Metric &metric : metrics) {
            if (metric.kind == "text" || metric.daily == "last" || Catalog::type(Catalog::typeOf(metric)).category != category)
                continue;
            const QList<Catalog::Day> days = Catalog::days(metric, readings);
            if (days.isEmpty())
                continue;
            const QString value = Catalog::format(metric, days.last().reading, locale);
            totals.append(QJsonObject{{"metric", metric.key}, {"name", metric.name}, {"daily", metric.daily},
                                      {"shown", value}, {"readings", days.last().count}});
            if (days.last().count > 1)
                part.append({1, metric.nameIn(language), value,
                             metric.daily == "total" ? (russian ? "итог дня" : "day total")
                                                     : (russian ? "среднее за день" : "day average"), false});
        }
        for (const Record &record : records) {
            const QList<Reading> its = fields.value(record.id);
            if (its.isEmpty() || Catalog::type(record.type).category != category)
                continue;
            ++count;
            const QString meal = Catalog::mealName(record.meal, language);
            const QString when = record.span == "day" ? (russian ? "за день" : "whole day")
                                                      : record.time.toLocalTime().toString("HH:mm");
            const QString source = record.source == "manual" ? QString() : record.source;
            QJsonArray values;
            for (const Reading &reading : its)
                values.append(QJsonObject{{"id", reading.id}, {"metric", reading.metric}, {"shown", shown(reading)},
                                          {"estimated", reading.estimated}, {"held", reading.held}});
            QJsonObject object = record.toJson();
            object["name"] = meal.isEmpty() ? Catalog::typeName(record.type, "en") : Catalog::mealName(record.meal, "en");
            object["fields"] = values;
            list.append(object);

            const QString held = russian ? "проверить" : "held";
            if (its.size() == 1 && record.items.isEmpty()) {
                // A record of one field is one line.
                QStringList note{when};
                if (!source.isEmpty()) note.append(source);
                if (its.first().held) note.append(held);
                part.append({1, meal.isEmpty() ? name(its.first()) : meal, shown(its.first()), note.join(" · "), false});
                continue;
            }
            part.append({1, meal.isEmpty() ? Catalog::typeName(record.type, language) : meal, when, source, true});
            for (const Reading &reading : its)
                part.append({2, name(reading), shown(reading), reading.held ? held : reading.note, false});
            for (const auto &value : record.items) {
                const QJsonObject item = value.toObject();
                QStringList holds;
                if (item.contains("calories"))
                    holds.append(number(item.value("calories").toDouble()) + (russian ? " ккал" : " kcal"));
                if (item.contains("protein"))
                    holds.append((russian ? "Б " : "P ") + number(item.value("protein").toDouble()));
                if (item.contains("carbs"))
                    holds.append((russian ? "У " : "C ") + number(item.value("carbs").toDouble()));
                if (item.contains("fat"))
                    holds.append((russian ? "Ж " : "F ") + number(item.value("fat").toDouble()));
                part.append({3, Store::cleanLine(item.value("name").toString(), 80),
                             Store::cleanLine(item.value("amount").toString(), 40), holds.join(" · "), false});
            }
        }
        if (list.isEmpty())
            continue;
        all.append({0, Catalog::categoryName(category, language), {}, {}, true});
        all.append(part);
        groups.append(QJsonObject{{"category", category}, {"name", Catalog::categoryName(category, "en")},
                                  {"totals", totals}, {"records", list}});
    }
    all.prepend({0, date.toString(Qt::ISODate), {},
                 (russian ? QString("записей %1 · значений %2") : QString("records %1 · readings %2"))
                     .arg(count).arg(readings.size()), true});
    if (lines)
        *lines = all;
    if (json)
        *json = QJsonObject{{"format", "healthbank-day"}, {"date", date.toString(Qt::ISODate)}, {"categories", groups}};
    return true;
}
