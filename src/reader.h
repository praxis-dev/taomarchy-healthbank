#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTemporaryDir>
#include <QTimer>
#include <memory>

#include "store.h"

// Which model reads the entries the catalog alone cannot. Kept in the
// database (settings, id "reader"); "none" until the user picks one, which
// is also their word that entries may go to it.
struct ReaderChoice {
    QString kind = "none";  // none, agent, command
    QString agent;          // claude, codex
    QString command;        // a command line: the prompt on standard input, the JSON on standard output
    bool vision = false;    // whether the command can look at a picture

    // What the window shows: "Claude Code", or the program of the command.
    QString name() const;
    bool seesPictures() const { return kind == "agent" || (kind == "command" && vision); }
    QJsonObject toJson() const;
    static ReaderChoice fromJson(const QJsonObject &object);
};

// One question to a model, as a program started without a window. The
// prompt goes in on standard input, never as an argument; a picture is put
// into a private folder in memory ($XDG_RUNTIME_DIR) that goes away with the
// job. This is the only code that sends health data anywhere.
class ReaderJob : public QObject {
    Q_OBJECT

public:
    explicit ReaderJob(QObject *parent = nullptr);
    ~ReaderJob() override;

    void start(const ReaderChoice &choice, const QString &prompt, const QByteArray &image);

signals:
    // `answer` is the JSON object found in what the program printed.
    void finished(bool ok, const QByteArray &answer, const QString &error);

private:
    void end(bool ok, const QByteArray &answer, const QString &error);

    QProcess m_process;
    QTimer m_timeout;
    std::unique_ptr<QTemporaryDir> m_folder;
    bool m_done = false;
};

namespace Reader {
struct Agent {
    QString id, name;
};
// The agents this version knows how to run without a window.
QList<Agent> known();
QList<Agent> installed();
// Omarchy's default agent when it is one of installed(), or else the first.
QString suggested();

ReaderChoice choice(Store &store);
bool setChoice(Store &store, const ReaderChoice &choice, QString *error);

// The whole question: the rules, the catalog, earlier corrections, the time
// and the entry. `imageName` is the file of the picture, when there is one;
// `seen` is its text as Tesseract read it, for a model that cannot look.
QString prompt(const QList<Metric> &metrics, const QList<QJsonObject> &examples, const QDateTime &now,
               const QString &text, const QString &imageName, const QString &seen);

// The JSON object in what a program printed: the output itself, the
// `structured_output` or `result` of an agent's report, or the first
// object found in the text. Empty when there is none.
QByteArray answerIn(const QByteArray &output);

// The text of a picture, read on this machine by Tesseract.
bool ocr(const QByteArray &image, QString *text, QString *error);
// png, jpg, webp, gif or bmp, by the first bytes; empty for anything else.
QString imageType(const QByteArray &image);

// Program and arguments for a choice; `folder` holds schema.json and the picture.
bool commandLine(const ReaderChoice &choice, const QString &folder, const QString &imageName, QString *program,
                 QStringList *arguments, QString *error);
}
