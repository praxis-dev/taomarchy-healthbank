#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QLocale>
#include <QString>
#include <QStringList>

#include "store.h"

// What a reader says an entry holds, before any of it is trusted. A model
// answers in this shape (Catalog::schema), and so does the local pass.
struct Proposal {
    struct Item {
        QString metric;     // key: of the catalog, or of one of newMetrics
        bool hasValue = false;
        double value = 0;
        QJsonObject parts;
        QString unit;       // as typed; empty means the usual one
        QString text;
        QDateTime time;     // invalid means the time of the entry
        double confidence = 1;
        QString phrase;     // the user's own words for the measure
        bool estimated = false; // worked out by the reader, not stated in the entry
        QString span;       // moment or day; empty means the usual one of the measure
        QString meal;       // of food: breakfast, lunch, dinner, snack; empty when not said
        QString source;     // the device or app the entry names; empty when none
    };
    // One thing eaten or drunk, with what it holds.
    struct Food {
        QString name, amount, meal;
        double calories = qQNaN(), protein = qQNaN(), carbs = qQNaN(), fat = qQNaN();
    };
    QList<Item> items;
    QList<Food> foods;
    QList<Metric> newMetrics;
    QString note;
};

// The measures and everything that follows from them: the starting set,
// reading plain lines without a model, checking what a reader proposes, and
// learning from it. Plain functions over the catalog rows; nothing here
// touches the database except seed().
namespace Catalog {
// The measures every new database starts with.
QList<Metric> builtIn();
// Adds the built-in measures the database does not have yet.
bool seed(Store &store, QString *error);

// Files the readings of an entry anew, after a measure changed its kind.
// The foods of a meal stay with the meal.
bool refile(Store &store, const QString &entryId, QString *error);
// Readings an older version wrote are put into records.
bool fileOld(Store &store, QString *error);

// A kind of record, as a health app keeps them: the measures that are taken
// together are its fields.
struct Type {
    QString key, category, name, russian;
    bool day = false;       // a value is the total of the day unless said otherwise
};
const QList<Type> &types();
// Activity, Food, Body, Heart, Sleep, Wellbeing, Medical, Other: in the
// order a day shows them.
QStringList categories();
QString categoryName(const QString &category, const QString &language);
// The type by its key; the last one ("other") when there is none.
const Type &type(const QString &key);
QString typeName(const QString &key, const QString &language);
// The kind of record a measure belongs to.
QString typeOf(const Metric &metric);
QString mealName(const QString &meal, const QString &language);
// The meal a time of day usually is.
QString mealAt(const QDateTime &time);

// Puts the readings of one entry into records: those of one kind, time,
// meal and source make one record. Sets `record` of every reading. A pulse
// taken with a blood pressure is a field of that measurement.
QList<Record> file(QList<Reading> *readings, const QList<Metric> &metrics, const QList<Proposal::Food> &foods = {});

int find(const QList<Metric> &metrics, const QString &key);
// By key, name, a name in another language or an alias; any case.
int findByWords(const QList<Metric> &metrics, const QString &words);

// Reads lines such as "weight 82.4", "bp 120/80, pulse 58" or "36,6 temp"
// with the catalog alone. False when any part of the text is not understood:
// then nothing of it is taken and the text needs a model.
bool readLocally(const QString &text, const QList<Metric> &metrics, Proposal *proposal);

// The answer of a model: accepted only when all of it has the right shape.
bool parseProposal(const QByteArray &json, Proposal *proposal, QString *error);
// The shape, as a JSON Schema to give to a model.
QJsonObject schema();
// The catalog as lines of text, for the prompt of a model.
QString digest(const QList<Metric> &metrics);

// Turns a proposal into readings. `metrics` gets the new measures; `changed`
// lists every catalog row to save (new, used once more, a new alias, another
// usual unit). A value out of the plausible range, in an unknown unit, or
// that the reader was unsure of is held for the user. What cannot be a
// reading at all is named in `dropped`.
void apply(const Proposal &proposal, QList<Metric> *metrics, const QDateTime &entryTime, QList<Reading> *readings,
           QList<Metric> *changed, QStringList *dropped);


// "82.4 kg", "120/80 mmHg", or the text of a text measure.
QString format(const Metric &metric, const Reading &reading, const QLocale &locale = QLocale::c());
// The number a chart or an average uses: the value, or the first part.
double plotValue(const Metric &metric, const Reading &reading);
// What the user typed over a reading ("82.1", "81 kg", "118/76", words).
bool retype(const Metric &metric, const QString &typed, Reading *reading, QString *error);

// The measures usually logged by this hour that have nothing today: logged
// on at least four of the seven days before today.
QStringList due(const QList<Metric> &metrics, const QList<Reading> &lastDays, const QDateTime &now);

// One day of one measure, summed up the way the measure says (`daily`): the
// last reading, the average, or the total. A total that was given for the
// whole day holds the day up to its time: what was entered before it is
// part of it and is not added again, what is entered after it is added.
// Totals of a day from several sources are added.
struct Day {
    QDate date;
    Reading reading;
    int count = 0;
};
// Oldest first. A text measure gives the last text of each day.
QList<Day> days(const Metric &metric, const QList<Reading> &readings);
// The average of the days from `from` to `to`; false when there is none.
bool mean(const Metric &metric, const QList<Day> &days, const QDate &from, const QDate &to, Reading *average);

bool validKey(const QString &key);
}
