#pragma once

#include <QDate>
#include <QJsonObject>
#include <QList>
#include <QLocale>
#include <QString>

#include "store.h"

// The health picture in a form any model or person can read: the profile,
// and for every measure in use its last value, averages and range. This is
// how the data leaves for another program, and only when the user asks.
namespace Report {
// The same facts as JSON.
bool context(Store &store, int days, QJsonObject *context, QString *error);
// As Markdown.
QString text(const QJsonObject &context);

// One line of a day as it is stored: a kind of data, a record under it, or
// a field of a record.
struct Line {
    int indent = 0;
    QString label, value, note;
    bool head = false;
};
// A day the way a health app keeps it: by kind of data (activity, food,
// body, heart, sleep), each with what the day adds up to and its records:
// a weigh-in, a blood pressure measurement, a meal with its foods. Gives
// the same as lines to show and as JSON; either may be null.
bool day(Store &store, const QDate &date, const QString &language, const QLocale &locale, QList<Line> *lines,
         QJsonObject *json, QString *error);
}
