#pragma once

#include <QColor>
#include <QFileSystemWatcher>
#include <QObject>
#include <QProcess>
#include <QTimer>

class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString accent READ accent NOTIFY changed)
    Q_PROPERTY(QString accentForeground READ accentForeground NOTIFY changed)
    Q_PROPERTY(QColor background READ background NOTIFY changed)
    Q_PROPERTY(QColor foreground READ foreground NOTIFY changed)
    Q_PROPERTY(QColor dim READ dim NOTIFY changed)
    Q_PROPERTY(QColor surface READ surface NOTIFY changed)
    Q_PROPERTY(QColor line READ line NOTIFY changed)
    Q_PROPERTY(QColor urgent READ urgent NOTIFY changed)
    Q_PROPERTY(bool dark READ dark NOTIFY changed)
    Q_PROPERTY(int radius READ radius NOTIFY changed)

public:
    explicit Theme(const QString &currentDirectory = {}, QObject *parent = nullptr, const QString &hyprctl = {});
    ~Theme() override;

    QString accent() const { return m_accent; }
    QString accentForeground() const;
    int radius() const { return m_radius; }

    // The window takes its colors from the Omarchy theme: the theme's
    // background and text, and three shades between them for quiet text,
    // raised surfaces and thin lines.
    QColor background() const { return m_background; }
    QColor foreground() const { return m_foreground; }
    QColor dim() const { return mix(m_foreground, m_background, 0.38); }
    QColor surface() const { return mix(m_background, m_foreground, 0.07); }
    QColor line() const { return mix(m_background, m_foreground, 0.18); }
    QColor urgent() const { return m_urgent; }
    bool dark() const { return m_background.lightnessF() < 0.5; }

    static QString readAccent(const QString &path);
    static QColor readColor(const QString &path, const QString &key, const QColor &fallback);
    static QColor mix(const QColor &from, const QColor &to, double share);

signals:
    void changed();

private:
    void reload();
    void refreshRounding();

    QString m_directory;
    QString m_accent = "#FFD60A";
    QColor m_background = QColor("#0e0e10");
    QColor m_foreground = QColor("#f2f2f4");
    QColor m_urgent = QColor("#ff8a80");
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QString m_hyprctl;
    int m_radius = 0;
    QProcess m_roundingProcess;
    QTimer m_roundingPoll, m_roundingTimeout;
};
