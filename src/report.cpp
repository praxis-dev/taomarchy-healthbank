#include "report.h"

#include <QJsonArray>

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
