#pragma once

#include <QJsonObject>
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
}
