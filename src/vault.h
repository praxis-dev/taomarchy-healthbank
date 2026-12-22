#pragma once

#include <QByteArray>
#include <QString>

// Where the key of the database is kept. The real one is the desktop keyring
// (libsecret, through secret-tool); tests give a keyring of their own.
class Keyring {
public:
    virtual ~Keyring() = default;
    // An empty answer with no error means there is no such secret.
    virtual QByteArray lookup(const QString &store, const QString &slot, QString *error) = 0;
    virtual bool save(const QString &store, const QString &slot, const QByteArray &secret, QString *error) = 0;
    virtual bool clear(const QString &store, const QString &slot, QString *error) = 0;
};

class DesktopKeyring : public Keyring {
public:
    QByteArray lookup(const QString &store, const QString &slot, QString *error) override;
    bool save(const QString &store, const QString &slot, const QByteArray &secret, QString *error) override;
    bool clear(const QString &store, const QString &slot, QString *error) override;
};

// The key of the health database: 32 random bytes, made on the first run.
// It is kept in the keyring, so the database opens with no typing, and a
// second time in `health.key`, locked with a recovery passphrase that is
// shown once and stored nowhere. This is the only code that touches the key.
class Vault {
public:
    static constexpr int KeySize = 32;

    // An empty folder means $XDG_DATA_HOME/healthbank. The keyring is not
    // owned; a null one means the desktop keyring.
    explicit Vault(const QString &folder = {}, Keyring *keyring = nullptr);

    QString folder() const { return m_folder; }
    QString databasePath() const { return m_folder + "/health.db"; }
    QString keyFilePath() const { return m_folder + "/health.key"; }
    static QString defaultFolder();

    // The key, from the keyring. With no database and no key file yet, a key
    // is made, stored both ways, and *passphrase gets the recovery
    // passphrase to show once. When the keyring cannot give the key, the
    // passphrase in $HEALTHBANK_PASSPHRASE opens the key file instead.
    bool key(QByteArray *key, QString *passphrase, QString *error);

    // The key from the key file, with the recovery passphrase.
    bool keyFromFile(const QString &passphrase, QByteArray *key, QString *error) const;
    // Puts the key from the key file back into the keyring.
    bool recover(const QString &passphrase, QString *error);

    // A change of key in three steps, so that a stop between any two leaves
    // a key that opens the database: prepare (the next key is in the keyring
    // and in health.key.next), then the database is rewritten by the store,
    // then commit. key() finishes or drops a change that was cut short.
    bool prepareNext(QByteArray *next, QString *passphrase, QString *error);
    bool commitNext(QString *error);
    // The next key of a change that did not finish, if there is one.
    QByteArray pendingNext(QString *error);
    bool dropNext(QString *error);

    static QByteArray randomKey();
    // 6 groups of 4 letters and digits, 120 bits.
    static QString makePassphrase();
    // Spaces, dashes and the case of letters do not matter.
    static QString normalPassphrase(const QString &typed);
    static QByteArray wrap(const QByteArray &key, const QString &passphrase, QString *error);
    static bool unwrap(const QByteArray &file, const QString &passphrase, QByteArray *key, QString *error);
    // As SQLCipher takes it: x'…' with 64 hex digits.
    static QByteArray pragmaValue(const QByteArray &key);

private:
    Keyring *ring();
    bool writeKeyFile(const QString &path, const QByteArray &key, const QString &passphrase, QString *error) const;

    QString m_folder;
    Keyring *m_keyring;
    DesktopKeyring m_desktop;
};
