#include "catalog.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace {
const double Unsure = 0.6;
const int MaxItems = 200, MaxNewMetrics = 20, MaxAliases = 60;

using Units = QList<std::tuple<QString, double, double>>;

Metric make(const QString &key, const QString &name, const QString &russian, const QString &kind,
            const QString &unit, const Units &units, const QStringList &aliases, double min, double max,
            const QString &daily = "last", const QStringList &parts = {}) {
    Metric metric;
    metric.key = key;
    metric.name = name;
    metric.names = QJsonObject{{"ru", russian}};
    metric.kind = kind;
    metric.unit = unit;
    for (const auto &[other, factor, offset] : units)
        metric.units[other] = QJsonArray{factor, offset};
    metric.aliases = aliases;
    metric.min = min;
    metric.max = max;
    metric.daily = daily;
    metric.parts = parts;
    metric.origin = "built-in";
    return metric;
}

QString lower(const QString &text) {
    return Store::cleanLine(text, 80).toLower();
}

// "82.4", "36,6", "10,000" and "10 000" as numbers.
bool toNumber(QString text, double *value) {
    static const QRegularExpression thousands("^\\d{1,3}([, \\x{00a0}]\\d{3})+$");
    text = text.trimmed();
    if (thousands.match(text).hasMatch())
        text.remove(QRegularExpression("[, \\x{00a0}]"));
    text.replace(',', '.');
    bool ok = false;
    *value = text.toDouble(&ok);
    return ok && std::isfinite(*value);
}

const QString Number = "[-+]?\\d+(?:[.,]\\d+)?";

bool segment(const QString &text, const QList<Metric> &metrics, Proposal::Item *item) {
    static const QRegularExpression wordsFirst(
        "^(?<words>[^\\d]+?)\\s*[:=]?\\s*(?<a>" + Number + ")(?:\\s*/\\s*(?<b>" + Number + "))?\\s*(?<unit>[^\\d\\s][^\\d]*)?$");
    static const QRegularExpression numberFirst(
        "^(?<a>" + Number + ")(?:\\s*/\\s*(?<b>" + Number + "))?\\s*(?<rest>[^\\d]+)$");

    QString words, unit, a, b;
    int index = -1;
    QRegularExpressionMatch match = wordsFirst.match(text);
    if (match.hasMatch()) {
        words = match.captured("words");
        unit = match.captured("unit").trimmed();
        a = match.captured("a");
        b = match.captured("b");
        index = Catalog::findByWords(metrics, words);
    } else if ((match = numberFirst.match(text)).hasMatch()) {
        a = match.captured("a");
        b = match.captured("b");
        // "58 pulse" or "82.4 kg weight".
        const QString rest = match.captured("rest").trimmed();
        index = Catalog::findByWords(metrics, rest);
        words = rest;
        if (index < 0 && rest.contains(' ')) {
            unit = rest.section(' ', 0, 0);
            words = rest.section(' ', 1).trimmed();
            index = Catalog::findByWords(metrics, words);
        }
    }
    if (index >= 0) {
        const Metric &metric = metrics[index];
        double first = 0, second = 0;
        if (metric.kind == "text" || !toNumber(a, &first))
            return false;
        if (!unit.isEmpty() && metric.findUnit(unit).isEmpty())
            return false;
        item->metric = metric.key;
        item->unit = metric.findUnit(unit);
        item->phrase = lower(words);
        if (metric.kind == "compound") {
            if (metric.parts.size() != 2 || b.isEmpty() || !toNumber(b, &second))
                return false;
            item->parts = QJsonObject{{metric.parts[0], first}, {metric.parts[1], second}};
            return true;
        }
        // "mood 7/10" is seven on a scale of ten.
        if (!b.isEmpty() && !(metric.kind == "scale" && b == "10"))
            return false;
        item->hasValue = true;
        item->value = first;
        return true;
    }

    // A text measure: its name, then the words. The longest name wins.
    const QString low = text.toLower();
    int best = -1, length = 0;
    for (int i = 0; i < metrics.size(); ++i) {
        // What was eaten goes to the reader, which works out its macros.
        if (metrics[i].kind != "text" || metrics[i].key == "food")
            continue;
        QStringList names = metrics[i].aliases;
        names << metrics[i].key << metrics[i].name.toLower();
        for (const QString &name : names) {
            if (name.size() > length && low.startsWith(name) && low.size() > name.size()
                && (low[name.size()] == ':' || low[name.size()].isSpace())) {
                best = i;
                length = name.size();
            }
        }
    }
    if (best < 0)
        return false;
    QString rest = text.mid(length).trimmed();
    if (rest.startsWith(':'))
        rest = rest.mid(1).trimmed();
    if (rest.isEmpty())
        return false;
    item->metric = metrics[best].key;
    item->text = rest;
    return true;
}

QJsonObject property(const QJsonValue &type, const QString &description) {
    return QJsonObject{{"type", type}, {"description", description}};
}

bool isText(const QJsonValue &value) {
    return value.isString() || value.isNull() || value.isUndefined();
}

bool isNumber(const QJsonValue &value) {
    return value.isNull() || value.isUndefined() || (value.isDouble() && std::isfinite(value.toDouble()));
}

QString numberText(double value, const QLocale &locale) {
    QLocale plain = locale;
    plain.setNumberOptions(QLocale::OmitGroupSeparator);
    // At most two decimals, and none that are zero.
    QString text = plain.toString(std::round(value * 100.0) / 100.0, 'f', 2);
    const QString point = plain.decimalPoint();
    if (text.contains(point)) {
        while (text.endsWith('0'))
            text.chop(1);
        if (text.endsWith(point))
            text.chop(point.size());
    }
    return text;
}
}

bool Catalog::validKey(const QString &key) {
    static const QRegularExpression shape("^[a-z][a-z0-9_]{0,39}$");
    return shape.match(key).hasMatch();
}

QList<Metric> Catalog::builtIn() {
    const double none = qQNaN();
    return {
        make("weight", "Weight", "Вес", "number", "kg", {{"lb", 0.45359237, 0}, {"lbs", 0.45359237, 0}, {"кг", 1, 0}}, {"weight", "вес"}, 2, 400),
        make("blood_pressure", "Blood pressure", "Давление", "compound", "mmHg", {},
             {"bp", "blood pressure", "pressure", "давление", "ад"}, 30, 300, "last", {"systolic", "diastolic"}),
        make("pulse", "Pulse", "Пульс", "number", "bpm", {}, {"pulse", "heart rate", "hr", "пульс", "чсс"}, 20, 250,
             "average"),
        make("temperature", "Temperature", "Температура", "number", "°C",
             {{"°F", 5.0 / 9.0, -160.0 / 9.0}, {"C", 1, 0}, {"F", 5.0 / 9.0, -160.0 / 9.0}},
             {"temperature", "temp", "температура"}, 30, 45),
        make("glucose", "Glucose", "Глюкоза", "number", "mmol/L", {{"mg/dL", 1.0 / 18.016, 0}},
             {"glucose", "sugar", "blood sugar", "глюкоза", "сахар"}, 1, 40),
        make("spo2", "Blood oxygen", "Кислород в крови", "number", "%", {},
             {"spo2", "oxygen", "blood oxygen", "saturation", "сатурация", "кислород"}, 50, 100),
        make("sleep", "Sleep", "Сон", "number", "h", {{"min", 1.0 / 60.0, 0}, {"hours", 1, 0}, {"ч", 1, 0}}, {"sleep", "slept", "сон", "спал"}, 0,
             24, "total"),
        make("steps", "Steps", "Шаги", "number", "steps", {}, {"steps", "шаги", "шагов"}, 0, 200000, "total"),
        make("water", "Water", "Вода", "number", "L", {{"ml", 0.001, 0}}, {"water", "вода", "воды"}, 0, 15, "total"),
        make("calories", "Calories", "Калории", "number", "kcal", {}, {"calories", "kcal", "калории", "ккал"}, 0,
             15000, "total"),
        make("protein", "Protein", "Белок", "number", "g", {}, {"protein", "белок", "белка"}, 0, 1000, "total"),
        make("carbs", "Carbohydrates", "Углеводы", "number", "g", {},
             {"carbs", "carbohydrates", "углеводы", "углеводов"}, 0, 2000, "total"),
        make("dietary_fat", "Dietary fat", "Жиры", "number", "g", {}, {"dietary fat", "fats", "жиры", "жиров"}, 0,
             1000, "total"),
        make("food", "Food", "Еда", "text", "", {}, {"food", "ate", "meal", "еда", "съел", "съела"}, none, none),
        make("body_fat", "Body fat", "Жир в теле", "number", "%", {}, {"body fat", "fat", "жир"}, 1, 75),
        make("waist", "Waist", "Талия", "number", "cm", {{"in", 2.54, 0}}, {"waist", "талия"}, 30, 250),
        make("height", "Height", "Рост", "number", "cm", {{"in", 2.54, 0}, {"m", 100, 0}}, {"height", "рост"}, 30,
             260),
        make("breathing", "Breathing rate", "Частота дыхания", "number", "/min", {},
             {"breathing", "breathing rate", "respiratory rate", "частота дыхания", "чдд"}, 4, 80, "average"),
        make("hrv", "Heart rate variability", "Вариабельность пульса", "number", "ms", {},
             {"hrv", "вср", "вариабельность"}, 1, 400, "average"),
        make("vo2max", "VO2 max", "МПК", "number", "ml/kg/min", {}, {"vo2max", "vo2 max", "мпк"}, 5, 100),
        make("cholesterol", "Cholesterol", "Холестерин", "number", "mmol/L", {{"mg/dL", 1.0 / 38.67, 0}},
             {"cholesterol", "холестерин"}, 0.5, 20),
        make("exercise", "Exercise", "Тренировка", "number", "min", {{"h", 60, 0}},
             {"exercise", "workout", "training", "тренировка", "спорт"}, 0, 1440, "total"),
        make("distance", "Distance", "Расстояние", "number", "km", {{"mi", 1.609344, 0}, {"m", 0.001, 0}},
             {"distance", "walked", "ran", "расстояние", "прошёл", "пробежал"}, 0, 500, "total"),
        make("alcohol", "Alcohol", "Алкоголь", "number", "drinks", {}, {"alcohol", "drinks", "алкоголь"}, 0, 50,
             "total"),
        make("caffeine", "Caffeine", "Кофеин", "number", "mg", {}, {"caffeine", "кофеин"}, 0, 3000, "total"),
        make("mood", "Mood", "Настроение", "scale", "/10", {}, {"mood", "настроение"}, 1, 10, "average"),
        make("energy", "Energy", "Энергия", "scale", "/10", {}, {"energy", "энергия", "бодрость"}, 1, 10, "average"),
        make("stress", "Stress", "Стресс", "scale", "/10", {}, {"stress", "стресс"}, 1, 10, "average"),
        make("pain", "Pain", "Боль", "scale", "/10", {}, {"pain", "боль"}, 0, 10, "average"),
        make("symptom", "Symptom", "Симптом", "text", "", {}, {"symptom", "симптом"}, none, none),
        make("medication", "Medication", "Лекарство", "text", "", {},
             {"medication", "meds", "took", "лекарство", "принял", "приняла"}, none, none),
        make("note", "Note", "Заметка", "text", "", {}, {"note", "заметка"}, none, none),
    };
}

bool Catalog::seed(Store &store, QString *error) {
    QList<Metric> have, missing;
    if (!store.metrics(&have, error))
        return false;
    for (const Metric &metric : builtIn())
        if (find(have, metric.key) < 0)
            missing.append(metric);
    return store.putMetrics(missing, error) && fileOld(store, error);
}

bool Catalog::fileOld(Store &store, QString *error) {
    // Everything, the first time. After that only the last days: what a
    // window of an older version, still open, has written since.
    const QDateTime since = store.filed() ? QDateTime::currentDateTime().addDays(-3) : QDateTime();
    QList<Metric> metrics;
    QList<Reading> old;
    if (!store.metrics(&metrics, error) || !store.unfiled(since, &old, error))
        return false;
    if (old.isEmpty() && store.filed())
        return true;
    // Entry by entry, as they would have been filed when they were read.
    QMap<QString, QList<Reading>> byEntry;
    for (Reading reading : old) {
        const int index = find(metrics, reading.metric);
        if (index >= 0 && type(typeOf(metrics[index])).day)
            reading.span = "day";
        byEntry[reading.entry].append(reading);
    }
    QList<Record> records;
    QList<Reading> filed;
    for (auto it = byEntry.begin(); it != byEntry.end(); ++it) {
        QList<Record> made = file(&it.value(), metrics);
        for (Record &record : made)
            record.entry = it.key();
        records.append(made);
        filed.append(it.value());
    }
    return store.file(records, filed, error);
}

bool Catalog::refile(Store &store, const QString &entryId, QString *error) {
    QList<Metric> metrics;
    QList<Reading> readings;
    QList<Record> before;
    if (!store.metrics(&metrics, error) || !store.readingsOf(entryId, &readings, error)
        || !store.recordsOf(entryId, &before, error))
        return false;
    QList<Record> after = file(&readings, metrics);
    for (Record &record : after)
        for (const Record &old : before)
            if (old.type == record.type && old.meal == record.meal && old.span == record.span && old.time == record.time)
                record.items = old.items;
    return store.refile(entryId, after, readings, error);
}

const QList<Catalog::Type> &Catalog::types() {
    static const QList<Type> all = {
        {"steps", "activity", "Steps", "Шаги", true},
        {"exercise", "activity", "Exercise", "Тренировка"},
        {"fitness", "activity", "Fitness", "Форма"},
        {"nutrition", "food", "Nutrition", "Питание"},
        {"water", "food", "Water", "Вода"},
        {"caffeine", "food", "Caffeine", "Кофеин"},
        {"alcohol", "food", "Alcohol", "Алкоголь"},
        {"body_composition", "body", "Body composition", "Состав тела"},
        {"blood_pressure", "heart", "Blood pressure", "Давление"},
        {"heart_rate", "heart", "Heart rate", "Пульс"},
        {"oxygen", "heart", "Blood oxygen", "Кислород в крови"},
        {"breathing", "heart", "Breathing", "Дыхание"},
        {"sleep", "sleep", "Sleep", "Сон"},
        {"wellbeing", "wellbeing", "Wellbeing", "Самочувствие"},
        {"blood_glucose", "medical", "Blood glucose", "Глюкоза"},
        {"temperature", "medical", "Temperature", "Температура"},
        {"lab", "medical", "Lab result", "Анализ"},
        {"medication", "medical", "Medication", "Лекарство"},
        {"symptom", "medical", "Symptom", "Симптом"},
        {"note", "other", "Note", "Заметка"},
        {"other", "other", "Other", "Другое"},
    };
    return all;
}

QStringList Catalog::categories() {
    return {"activity", "food", "body", "heart", "sleep", "wellbeing", "medical", "other"};
}

QString Catalog::categoryName(const QString &category, const QString &language) {
    static const QMap<QString, QPair<QString, QString>> names = {
        {"activity", {"Activity", "Активность"}}, {"food", {"Food", "Еда"}}, {"body", {"Body", "Тело"}},
        {"heart", {"Heart", "Сердце"}}, {"sleep", {"Sleep", "Сон"}}, {"wellbeing", {"Wellbeing", "Самочувствие"}},
        {"medical", {"Medical", "Медицина"}}, {"other", {"Other", "Другое"}}};
    const auto name = names.value(category, names.value("other"));
    return language.startsWith("ru") ? name.second : name.first;
}

const Catalog::Type &Catalog::type(const QString &key) {
    for (const Type &type : types())
        if (type.key == key)
            return type;
    return types().last();
}

QString Catalog::typeName(const QString &key, const QString &language) {
    const Type &found = type(key);
    return language.startsWith("ru") ? found.russian : found.name;
}

QString Catalog::typeOf(const Metric &metric) {
    static const QMap<QString, QString> usual = {
        {"steps", "steps"}, {"exercise", "exercise"}, {"distance", "exercise"}, {"vo2max", "fitness"},
        {"food", "nutrition"}, {"calories", "nutrition"}, {"protein", "nutrition"}, {"carbs", "nutrition"},
        {"dietary_fat", "nutrition"}, {"water", "water"}, {"caffeine", "caffeine"}, {"alcohol", "alcohol"},
        {"weight", "body_composition"}, {"body_fat", "body_composition"}, {"waist", "body_composition"},
        {"height", "body_composition"}, {"blood_pressure", "blood_pressure"}, {"pulse", "heart_rate"},
        {"hrv", "heart_rate"}, {"spo2", "oxygen"}, {"breathing", "breathing"}, {"sleep", "sleep"},
        {"mood", "wellbeing"}, {"energy", "wellbeing"}, {"stress", "wellbeing"}, {"pain", "symptom"},
        {"symptom", "symptom"}, {"medication", "medication"}, {"glucose", "blood_glucose"},
        {"temperature", "temperature"}, {"cholesterol", "lab"}, {"note", "note"}};
    if (!metric.type.isEmpty() && type(metric.type).key == metric.type)
        return metric.type;
    return usual.value(metric.key, "other");
}

QString Catalog::mealName(const QString &meal, const QString &language) {
    static const QMap<QString, QPair<QString, QString>> names = {
        {"breakfast", {"Breakfast", "Завтрак"}}, {"lunch", {"Lunch", "Обед"}}, {"dinner", {"Dinner", "Ужин"}},
        {"snack", {"Snack", "Перекус"}}};
    if (!names.contains(meal))
        return {};
    return language.startsWith("ru") ? names.value(meal).second : names.value(meal).first;
}

QString Catalog::mealAt(const QDateTime &time) {
    const int hour = time.toLocalTime().time().hour();
    return hour >= 4 && hour < 11 ? "breakfast" : hour >= 11 && hour < 16 ? "lunch"
        : hour >= 16 && hour < 22 ? "dinner" : "snack";
}

QList<Record> Catalog::file(QList<Reading> *readings, const QList<Metric> &metrics, const QList<Proposal::Food> &foods) {
    QList<Record> records;
    QMap<QString, int> byKey;
    const auto minute = [](const Reading &reading) { return reading.time.toMSecsSinceEpoch() / 60000; };
    for (Reading &reading : *readings) {
        const int index = find(metrics, reading.metric);
        QString kind = index >= 0 ? typeOf(metrics[index]) : QString("other");
        if (reading.metric == "pulse")
            for (const Reading &other : *readings)
                if (other.metric == "blood_pressure" && minute(other) == minute(reading) && other.source == reading.source)
                    kind = "blood_pressure";
        QString meal;
        if (kind == "nutrition" && reading.span != "day")
            meal = mealName(reading.meal, "en").isEmpty() ? mealAt(reading.time) : reading.meal;
        const QString key = QStringList{kind, reading.span, QString::number(minute(reading)), meal, reading.source}.join('|');
        if (!byKey.contains(key)) {
            Record record;
            record.id = Store::newId();
            record.type = kind;
            record.time = reading.time;
            record.day = reading.time.toLocalTime().date().toString(Qt::ISODate);
            record.span = reading.span;
            record.meal = meal;
            record.source = reading.source;
            record.entry = reading.entry;
            byKey[key] = records.size();
            records.append(record);
        }
        reading.record = records[byKey[key]].id;
        reading.meal = meal;
    }
    // Each food goes to its meal; to the first meal when it names none.
    for (const Proposal::Food &food : foods) {
        int target = -1;
        for (int i = 0; i < records.size(); ++i) {
            if (records[i].type != "nutrition")
                continue;
            if (target < 0)
                target = i;
            if (!food.meal.isEmpty() && records[i].meal == food.meal) {
                target = i;
                break;
            }
        }
        // One that names no meal goes where the list of what was eaten
        // names it.
        if (food.meal.isEmpty())
            for (const Reading &reading : *readings)
                if (reading.metric == "food" && reading.text.contains(food.name, Qt::CaseInsensitive))
                    for (int i = 0; i < records.size(); ++i)
                        if (records[i].id == reading.record)
                            target = i;
        if (target < 0 || records[target].items.size() >= MaxItems)
            continue;
        QJsonObject item{{"name", food.name}};
        if (!food.amount.isEmpty()) item["amount"] = food.amount;
        if (std::isfinite(food.calories)) item["calories"] = food.calories;
        if (std::isfinite(food.protein)) item["protein"] = food.protein;
        if (std::isfinite(food.carbs)) item["carbs"] = food.carbs;
        if (std::isfinite(food.fat)) item["fat"] = food.fat;
        records[target].items.append(item);
    }
    return records;
}

int Catalog::find(const QList<Metric> &metrics, const QString &key) {
    for (int i = 0; i < metrics.size(); ++i)
        if (metrics[i].key == key)
            return i;
    return -1;
}

int Catalog::findByWords(const QList<Metric> &metrics, const QString &words) {
    const QString wanted = lower(words);
    if (wanted.isEmpty())
        return -1;
    for (int i = 0; i < metrics.size(); ++i) {
        const Metric &metric = metrics[i];
        if (metric.key == wanted || metric.name.toLower() == wanted || metric.aliases.contains(wanted))
            return i;
        for (const auto &name : metric.names)
            if (name.toString().toLower() == wanted)
                return i;
    }
    return -1;
}

bool Catalog::readLocally(const QString &text, const QList<Metric> &metrics, Proposal *proposal) {
    // Commas, semicolons, line ends and "and" stand between measures; a
    // comma between two digits is a decimal comma.
    static const QRegularExpression between("\\s*(?:[;\\n]|,(?!\\d)|\\s(?:and|и)\\s)\\s*",
                                            QRegularExpression::CaseInsensitiveOption);
    Proposal result;
    const QStringList pieces = Store::cleanText(text).split(between, Qt::SkipEmptyParts);
    for (const QString &piece : pieces) {
        Proposal::Item item;
        if (!segment(piece.trimmed(), metrics, &item))
            return false;
        result.items.append(item);
    }
    if (result.items.isEmpty())
        return false;
    *proposal = result;
    return true;
}

QJsonObject Catalog::schema() {
    const QJsonArray numberOrNull{"number", "null"};
    QJsonArray typeKeys;
    for (const Type &type : types())
        typeKeys.append(type.key);
    const QJsonObject part{
        {"type", "object"}, {"additionalProperties", false}, {"required", QJsonArray{"name", "value"}},
        {"properties", QJsonObject{{"name", property("string", "Name of the part, as the catalog lists it")},
                                   {"value", property("number", "Its value")}}}};
    const QJsonObject reading{
        {"type", "object"}, {"additionalProperties", false},
        {"required", QJsonArray{"metric", "value", "parts", "unit", "text", "time", "confidence", "phrase", "span",
                                "meal", "source",
                                "estimated"}},
        {"properties", QJsonObject{
            {"metric", property("string", "Key of a measure of the catalog, or of one of new_metrics")},
            {"value", property(numberOrNull, "The number; null for a compound or a text measure")},
            {"parts", QJsonObject{{"type", "array"}, {"items", part},
                                  {"description", "The parts of a compound measure; empty otherwise"}}},
            {"unit", property("string", "The unit of the value, one the measure lists; empty for its usual unit")},
            {"text", property("string", "The words of a text measure; empty otherwise")},
            {"time", property("string", "Local time as YYYY-MM-DDTHH:MM when the entry gives one; else empty")},
            {"confidence", property("number", "0 to 1: how sure you are that this is what was meant")},
            {"phrase", property("string", "The user's own short words for this measure, lower case; else empty")},
            {"span", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"moment", "day"}},
                                 {"description", "day when the value is the total of the whole day; else moment"}}},
            {"meal", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"", "breakfast", "lunch", "dinner", "snack"}},
                                 {"description", "Of food and its nutrients: the meal, when the entry says; else empty"}}},
            {"source", property("string", "The device or app the entry says the value comes from, lower case; "
                                          "else empty")},
            {"estimated", property("boolean", "True when you worked the value out from the food named in the "
                                              "entry; false when the entry states it")}}}};
    const QJsonObject metric{
        {"type", "object"}, {"additionalProperties", false},
        {"required", QJsonArray{"key", "name", "kind", "unit", "min", "max", "daily", "aliases", "type"}},
        {"properties", QJsonObject{
            {"key", property("string", "Lower case letters, digits and underscores, starts with a letter")},
            {"name", property("string", "Short name in English")},
            {"kind", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"number", "scale", "text"}}}},
            {"unit", property("string", "The unit to store values in; empty for text")},
            {"min", property(numberOrNull, "Lowest plausible value in that unit, or null")},
            {"max", property(numberOrNull, "Highest plausible value in that unit, or null")},
            {"daily", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"last", "average", "total"}}}},
            {"aliases", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}}},
            {"type", QJsonObject{{"type", "string"}, {"enum", typeKeys},
                                 {"description", "The kind of record the measure is a field of"}}}}}};
    const QJsonObject food{
        {"type", "object"}, {"additionalProperties", false},
        {"required", QJsonArray{"name", "amount", "meal", "calories", "protein", "carbs", "fat"}},
        {"properties", QJsonObject{
            {"name", property("string", "The food or drink")},
            {"amount", property("string", "How much, as the entry says or the usual serving you took: 200 g")},
            {"meal", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"", "breakfast", "lunch", "dinner", "snack"}}}},
            {"calories", property(numberOrNull, "kcal in that amount")},
            {"protein", property(numberOrNull, "g")},
            {"carbs", property(numberOrNull, "g")},
            {"fat", property(numberOrNull, "g")}}}};
    return QJsonObject{
        {"type", "object"}, {"additionalProperties", false},
        {"required", QJsonArray{"readings", "foods", "new_metrics", "note"}},
        {"properties", QJsonObject{
            {"readings", QJsonObject{{"type", "array"}, {"items", reading}}},
            {"foods", QJsonObject{{"type", "array"}, {"items", food},
                                  {"description", "Every food and drink of the entry, one by one; else empty"}}},
            {"new_metrics", QJsonObject{{"type", "array"}, {"items", metric}}},
            {"note", property("string", "What the entry says that is not a measure; else empty")}}}};
}

bool Catalog::parseProposal(const QByteArray &json, Proposal *proposal, QString *error) {
    auto bad = [&](const QString &what) {
        if (error)
            *error = QString("The reader's answer was not in the agreed shape (%1)").arg(what);
        return false;
    };
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parse);
    if (!document.isObject())
        return bad("not a JSON object");
    const QJsonObject root = document.object();
    if (!root.value("readings").isArray())
        return bad("readings");
    const QJsonValue metricsValue = root.value("new_metrics");
    if (!metricsValue.isArray() && !metricsValue.isNull() && !metricsValue.isUndefined())
        return bad("new_metrics");
    if (!isText(root.value("note")))
        return bad("note");
    const QJsonArray readings = root.value("readings").toArray(), newMetrics = metricsValue.toArray();
    if (readings.size() > MaxItems || newMetrics.size() > MaxNewMetrics)
        return bad("too many items");

    Proposal result;
    result.note = Store::cleanText(root.value("note").toString(), 2000);
    for (const auto &value : newMetrics) {
        const QJsonObject object = value.toObject();
        Metric metric;
        metric.key = object.value("key").toString();
        metric.name = Store::cleanLine(object.value("name").toString(), 60);
        metric.kind = object.value("kind").toString();
        metric.daily = object.value("daily").toString("last");
        if (!value.isObject() || !validKey(metric.key) || metric.name.isEmpty())
            return bad("new measure");
        if (metric.kind != "number" && metric.kind != "scale" && metric.kind != "text")
            return bad("kind of a new measure");
        if (metric.daily != "last" && metric.daily != "average" && metric.daily != "total")
            return bad("daily of a new measure");
        if (!isText(object.value("unit")) || !isNumber(object.value("min")) || !isNumber(object.value("max")))
            return bad("unit or range of a new measure");
        metric.unit = metric.kind == "text" ? QString() : Store::cleanLine(object.value("unit").toString(), 20);
        metric.min = object.value("min").isDouble() ? object.value("min").toDouble() : qQNaN();
        metric.max = object.value("max").isDouble() ? object.value("max").toDouble() : qQNaN();
        for (const auto &alias : object.value("aliases").toArray()) {
            const QString words = lower(alias.toString());
            if (!words.isEmpty() && !metric.aliases.contains(words) && metric.aliases.size() < 10)
                metric.aliases.append(words);
        }
        metric.origin = "learned";
        const QString kind = object.value("type").toString();
        if (type(kind).key == kind)
            metric.type = kind;
        result.newMetrics.append(metric);
    }
    for (const auto &value : readings) {
        const QJsonObject object = value.toObject();
        Proposal::Item item;
        item.metric = object.value("metric").toString();
        if (!value.isObject() || !validKey(item.metric))
            return bad("measure of a reading");
        if (!isNumber(object.value("value")) || !isText(object.value("unit")) || !isText(object.value("text"))
            || !isText(object.value("time")) || !isText(object.value("phrase")) || !isNumber(object.value("confidence")))
            return bad("a reading");
        const QJsonValue estimated = object.value("estimated");
        if (!estimated.isBool() && !estimated.isNull() && !estimated.isUndefined())
            return bad("estimated of a reading");
        item.estimated = estimated.toBool();
        if (!isText(object.value("span")) || !isText(object.value("meal")) || !isText(object.value("source")))
            return bad("span, meal or source of a reading");
        const QString span = object.value("span").toString();
        item.span = span == "day" || span == "moment" ? span : QString();
        item.meal = mealName(object.value("meal").toString(), "en").isEmpty() ? QString() : object.value("meal").toString();
        item.source = lower(object.value("source").toString()).left(40);
        item.hasValue = object.value("value").isDouble();
        item.value = object.value("value").toDouble();
        item.unit = Store::cleanLine(object.value("unit").toString(), 20);
        item.text = Store::cleanText(object.value("text").toString(), 1000);
        item.phrase = lower(object.value("phrase").toString());
        item.confidence = object.value("confidence").isDouble() ? qBound(0.0, object.value("confidence").toDouble(), 1.0) : 1;
        const QString time = object.value("time").toString().trimmed();
        if (!time.isEmpty())
            item.time = QDateTime::fromString(time.left(16), "yyyy-MM-ddTHH:mm");
        const QJsonValue parts = object.value("parts");
        if (parts.isArray()) {
            for (const auto &part : parts.toArray()) {
                const QJsonObject pair = part.toObject();
                const QString name = pair.value("name").toString();
                if (!validKey(name) || !pair.value("value").isDouble() || !std::isfinite(pair.value("value").toDouble()))
                    return bad("parts of a reading");
                item.parts[name] = pair.value("value").toDouble();
            }
        } else if (!parts.isNull() && !parts.isUndefined()) {
            return bad("parts of a reading");
        }
        result.items.append(item);
    }
    const QJsonValue foods = root.value("foods");
    if (!foods.isArray() && !foods.isNull() && !foods.isUndefined())
        return bad("foods");
    if (foods.toArray().size() > MaxItems)
        return bad("too many foods");
    for (const auto &value : foods.toArray()) {
        const QJsonObject object = value.toObject();
        Proposal::Food food;
        food.name = Store::cleanLine(object.value("name").toString(), 80);
        if (!value.isObject() || food.name.isEmpty() || !isText(object.value("amount")) || !isText(object.value("meal"))
            || !isNumber(object.value("calories")) || !isNumber(object.value("protein"))
            || !isNumber(object.value("carbs")) || !isNumber(object.value("fat")))
            return bad("a food");
        food.amount = Store::cleanLine(object.value("amount").toString(), 40);
        food.meal = mealName(object.value("meal").toString(), "en").isEmpty() ? QString() : object.value("meal").toString();
        const auto amount = [&](const char *name) {
            const QJsonValue number = object.value(QLatin1String(name));
            return number.isDouble() && number.toDouble() >= 0 && number.toDouble() < 100000 ? number.toDouble() : qQNaN();
        };
        food.calories = amount("calories");
        food.protein = amount("protein");
        food.carbs = amount("carbs");
        food.fat = amount("fat");
        result.foods.append(food);
    }
    *proposal = result;
    return true;
}

QString Catalog::digest(const QList<Metric> &metrics) {
    QStringList lines;
    for (const Metric &metric : metrics) {
        QString line = QString("%1 | %2 | %3").arg(metric.key, metric.name, metric.kind);
        if (metric.kind == "compound")
            line += QString(" | parts: %1").arg(metric.parts.join(", "));
        if (!metric.unit.isEmpty()) {
            QStringList others = metric.units.keys();
            line += QString(" | unit: %1").arg(metric.unit);
            if (!others.isEmpty())
                line += QString(" (also: %1)").arg(others.join(", "));
        }
        if (!metric.aliases.isEmpty())
            line += QString(" | called: %1").arg(metric.aliases.mid(0, 12).join(", "));
        lines.append(line);
    }
    return lines.join('\n');
}

void Catalog::apply(const Proposal &proposal, QList<Metric> *metrics, const QDateTime &entryTime,
                    QList<Reading> *readings, QList<Metric> *changed, QStringList *dropped) {
    QSet<QString> touched;
    for (Metric metric : proposal.newMetrics) {
        if (find(*metrics, metric.key) >= 0)
            continue;
        // A new measure may not take the words of one that exists.
        QStringList free;
        for (const QString &alias : metric.aliases)
            if (findByWords(*metrics, alias) < 0)
                free.append(alias);
        metric.aliases = free;
        metrics->append(metric);
    }

    for (const Proposal::Item &item : proposal.items) {
        const int index = find(*metrics, item.metric);
        if (index < 0) {
            if (dropped)
                dropped->append(item.metric);
            continue;
        }
        Metric &metric = (*metrics)[index];
        Reading reading;
        reading.metric = metric.key;
        reading.unit = metric.unit;
        reading.confidence = item.confidence;
        reading.held = item.confidence < Unsure;
        reading.estimated = item.estimated && metric.kind != "text";
        reading.span = !item.span.isEmpty() ? item.span : type(typeOf(metric)).day ? "day" : "moment";
        // The list of what was eaten in a day goes with the totals of that day.
        if (metric.kind == "text" && metric.key != "food")
            reading.span = "moment";
        reading.meal = item.meal;
        if (!item.source.isEmpty())
            reading.source = item.source;
        // A time from the entry is taken when it is not in the future.
        reading.time = item.time.isValid() && item.time <= entryTime.addSecs(3600) ? item.time : entryTime;

        // No unit typed means the one this user usually types.
        QString unit = item.unit.isEmpty() ? metric.displayUnit() : metric.findUnit(item.unit);
        const bool unknownUnit = unit.isEmpty() && !item.unit.isEmpty() && metric.kind != "text";
        if (unknownUnit) {
            unit = metric.unit;
            reading.held = true;
            reading.note = QString("unit: %1").arg(item.unit);
        }

        if (metric.kind == "text") {
            reading.text = item.text.isEmpty() && item.hasValue ? QString::number(item.value) : item.text;
            if (reading.text.isEmpty()) {
                if (dropped)
                    dropped->append(item.metric);
                continue;
            }
        } else if (metric.kind == "compound") {
            bool complete = !metric.parts.isEmpty();
            for (const QString &part : metric.parts) {
                double stored = 0;
                if (!item.parts.value(part).isDouble() || !metric.toStored(item.parts.value(part).toDouble(), unit, &stored)) {
                    complete = false;
                    break;
                }
                reading.parts[part] = stored;
                if (!metric.plausible(stored))
                    reading.held = true;
            }
            if (!complete) {
                if (dropped)
                    dropped->append(item.metric);
                continue;
            }
        } else {
            double stored = 0;
            if (!item.hasValue || !metric.toStored(item.value, unit, &stored)) {
                if (dropped)
                    dropped->append(item.metric);
                continue;
            }
            reading.hasValue = true;
            reading.value = stored;
            if (!metric.plausible(stored))
                reading.held = true;
        }

        // Learning: the measure was used once more, in this unit and under
        // these words.
        metric.uses += 1;
        // The usual unit is the one of the first use; after that it takes
        // three uses in a row of another unit to change it, so one odd
        // entry does not turn every value over.
        if (!unknownUnit && !item.unit.isEmpty() && metric.kind != "text") {
            if (unit == metric.displayUnit()) {
                metric.raw.remove("other_unit");
                metric.raw.remove("other_uses");
            } else {
                const int votes = metric.raw.value("other_unit").toString() == unit
                    ? metric.raw.value("other_uses").toInt() + 1 : 1;
                metric.raw["other_unit"] = unit;
                metric.raw["other_uses"] = votes;
                if (metric.uses == 1 || votes >= 3) {
                    metric.shown = unit;
                    metric.raw.remove("other_unit");
                    metric.raw.remove("other_uses");
                }
            }
        }
        static const QRegularExpression letter("\\p{L}");
        const QString phrase = item.phrase;
        if (!phrase.isEmpty() && phrase.size() <= 40 && phrase.count(' ') < 4 && phrase.contains(letter)
            && !reading.held && metric.aliases.size() < MaxAliases && findByWords(*metrics, phrase) < 0)
            metric.aliases.append(phrase);
        touched.insert(metric.key);
        readings->append(reading);
    }

    for (const Metric &metric : *metrics)
        if (touched.contains(metric.key))
            changed->append(metric);
}

double Catalog::plotValue(const Metric &metric, const Reading &reading) {
    if (metric.kind == "compound" && !metric.parts.isEmpty())
        return metric.fromStored(reading.parts.value(metric.parts.first()).toDouble(), metric.displayUnit());
    return reading.hasValue ? metric.fromStored(reading.value, metric.displayUnit()) : qQNaN();
}

QString Catalog::format(const Metric &metric, const Reading &reading, const QLocale &locale) {
    if (metric.kind == "text")
        return reading.text;
    const QString unit = metric.displayUnit();
    QString text;
    if (metric.kind == "compound") {
        QStringList values;
        for (const QString &part : metric.parts)
            values.append(numberText(metric.fromStored(reading.parts.value(part).toDouble(), unit), locale));
        text = values.join('/');
    } else {
        text = numberText(metric.fromStored(reading.value, unit), locale);
    }
    if (unit.isEmpty())
        return text;
    // "7/10" and "97%" read better without a space.
    return unit.startsWith('/') || unit == "%" ? text + unit : text + " " + unit;
}

bool Catalog::retype(const Metric &metric, const QString &typed, Reading *reading, QString *error) {
    auto bad = [&](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    const QString text = Store::cleanLine(typed, 1000);
    if (text.isEmpty())
        return bad("Nothing was typed");
    if (metric.kind == "text") {
        reading->text = text;
        reading->held = false;
        return true;
    }
    static const QRegularExpression shape(
        "^(?<a>" + Number + ")(?:\\s*/\\s*(?<b>" + Number + "))?\\s*(?<unit>[^\\d\\s].*)?$");
    const QRegularExpressionMatch match = shape.match(text);
    double first = 0, second = 0;
    if (!match.hasMatch() || !toNumber(match.captured("a"), &first))
        return bad("That is not a number");
    QString unit = match.captured("unit").trimmed();
    if (unit == "/10" || unit == "%")
        unit.clear();
    unit = unit.isEmpty() ? metric.displayUnit() : metric.findUnit(unit);
    if (unit.isEmpty())
        return bad(QString("%1 is not kept in that unit").arg(metric.name));
    if (metric.kind == "compound") {
        if (metric.parts.size() != 2 || match.captured("b").isEmpty() || !toNumber(match.captured("b"), &second))
            return bad("Two numbers are needed, like 120/80");
        double a = 0, b = 0;
        metric.toStored(first, unit, &a);
        metric.toStored(second, unit, &b);
        reading->parts = QJsonObject{{metric.parts[0], a}, {metric.parts[1], b}};
    } else {
        if (!match.captured("b").isEmpty())
            return bad("One number is needed");
        double stored = 0;
        metric.toStored(first, unit, &stored);
        reading->hasValue = true;
        reading->value = stored;
    }
    reading->unit = metric.unit;
    // The user typed it: it is what they mean.
    reading->held = false;
    reading->confidence = 1;
    reading->note.clear();
    return true;
}

QStringList Catalog::due(const QList<Metric> &metrics, const QList<Reading> &lastDays, const QDateTime &now) {
    QMap<QString, QSet<QDate>> days;
    QMap<QString, QList<int>> hours;
    QSet<QString> today;
    for (const Reading &reading : lastDays) {
        const QDateTime local = reading.time.toLocalTime();
        const qint64 ago = local.date().daysTo(now.date());
        if (ago == 0)
            today.insert(reading.metric);
        else if (ago >= 1 && ago <= 7) {
            days[reading.metric].insert(local.date());
            hours[reading.metric].append(local.time().hour());
        }
    }
    QStringList keys;
    for (const Metric &metric : metrics) {
        if (today.contains(metric.key) || days.value(metric.key).size() < 4)
            continue;
        QList<int> when = hours.value(metric.key);
        std::sort(when.begin(), when.end());
        if (when[when.size() / 2] <= now.time().hour())
            keys.append(metric.key);
    }
    return keys;
}

namespace {
// Adds `from` into `sum`, value or parts.
void addInto(const Metric &metric, Reading *sum, const Reading &from) {
    if (metric.kind == "compound") {
        for (const QString &part : metric.parts)
            sum->parts[part] = sum->parts.value(part).toDouble() + from.parts.value(part).toDouble();
    } else {
        sum->value += from.value;
        sum->hasValue = true;
    }
}

void divide(const Metric &metric, Reading *sum, int by) {
    if (metric.kind == "compound") {
        for (const QString &part : metric.parts)
            sum->parts[part] = sum->parts.value(part).toDouble() / by;
    } else {
        sum->value /= by;
    }
}
}

QList<Catalog::Day> Catalog::days(const Metric &metric, const QList<Reading> &readings) {
    QMap<QDate, QList<Reading>> byDate;
    for (const Reading &reading : readings)
        if (reading.metric == metric.key && !reading.held)
            byDate[reading.time.toLocalTime().date()].append(reading);
    QList<Day> result;
    for (auto it = byDate.begin(); it != byDate.end(); ++it) {
        Day day;
        day.date = it.key();
        day.count = it.value().size();
        if (metric.kind == "text" || metric.daily == "last") {
            day.reading = it.value().last();
        } else {
            day.reading.metric = metric.key;
            day.reading.unit = metric.unit;
            day.reading.time = it.value().last().time;
            // A total given for the day holds all of the day up to then:
            // what was entered before it is part of it, what comes after
            // is added.
            QDateTime upTo;
            if (metric.daily == "total")
                for (const Reading &reading : it.value())
                    if (reading.span == "day" && (!upTo.isValid() || reading.time > upTo))
                        upTo = reading.time;
            for (const Reading &reading : it.value())
                if (!upTo.isValid() || reading.span == "day" || reading.time > upTo)
                    addInto(metric, &day.reading, reading);
            if (metric.daily == "average")
                divide(metric, &day.reading, day.count);
        }
        result.append(day);
    }
    return result;
}

bool Catalog::mean(const Metric &metric, const QList<Day> &days, const QDate &from, const QDate &to, Reading *average) {
    if (metric.kind == "text")
        return false;
    Reading sum;
    sum.metric = metric.key;
    sum.unit = metric.unit;
    int count = 0;
    for (const Day &day : days) {
        if (day.date < from || day.date > to)
            continue;
        addInto(metric, &sum, day.reading);
        ++count;
    }
    if (count == 0)
        return false;
    divide(metric, &sum, count);
    *average = sum;
    return true;
}
