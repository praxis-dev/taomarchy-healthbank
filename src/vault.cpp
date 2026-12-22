#include "vault.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <sodium.h>

namespace {
bool fail(QString *error, const QString &message) {
    if (error)
        *error = message;
    return false;
}

// No 0, O, 1 or I: the passphrase is copied by hand.
const char Alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

bool sodiumReady() {
    static const bool ready = sodium_init() >= 0;
    return ready;
}

// secret-tool, with the secret on standard input or output, never in the
// arguments, where other programs could read it.
bool secretTool(const QStringList &args, const QByteArray &input, QByteArray *output, int *code, QString *error) {
    const QString tool = QStandardPaths::findExecutable("secret-tool");
    if (tool.isEmpty())
        return fail(error, "secret-tool was not found (package libsecret); the keyring cannot be reached");
    QProcess process;
    process.start(tool, args);
    if (!process.waitForStarted(5000))
        return fail(error, "Cannot run secret-tool");
    process.write(input);
    process.closeWriteChannel();
    if (!process.waitForFinished(60000)) {
        process.kill();
        process.waitForFinished(2000);
        return fail(error, "The keyring did not answer");
    }
    if (output)
        *output = process.readAllStandardOutput();
    *code = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
    return true;
}

QStringList attributes(const QString &store, const QString &slot) {
    return {"app", "healthbank", "store", store, "slot", slot};
}

void lockDown(const QString &path, bool folder) {
    QFile::setPermissions(path, folder ? QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner
                                       : QFile::ReadOwner | QFile::WriteOwner);
}
}

QByteArray DesktopKeyring::lookup(const QString &store, const QString &slot, QString *error) {
    QByteArray output;
    int code = 0;
    if (!secretTool(QStringList{"lookup"} + attributes(store, slot), {}, &output, &code, error))
        return {};
    // secret-tool answers 1 both for "no such secret" and for a keyring it
    // cannot reach; with nothing printed, both mean there is no key to use.
    return code == 0 ? output.trimmed() : QByteArray();
}

bool DesktopKeyring::save(const QString &store, const QString &slot, const QByteArray &secret, QString *error) {
    int code = 0;
    const QStringList args = QStringList{"store", "--label", "Healthbank database key"} + attributes(store, slot);
    if (!secretTool(args, secret, nullptr, &code, error))
        return false;
    return code == 0 || fail(error, "The keyring did not take the key; is it unlocked?");
}

bool DesktopKeyring::clear(const QString &store, const QString &slot, QString *error) {
    int code = 0;
    return secretTool(QStringList{"clear"} + attributes(store, slot), {}, nullptr, &code, error);
}

Vault::Vault(const QString &folder, Keyring *keyring)
    : m_folder(QDir::cleanPath(QFileInfo(folder.isEmpty() ? defaultFolder() : folder).absoluteFilePath())),
      m_keyring(keyring) {}

QString Vault::defaultFolder() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/healthbank";
}

Keyring *Vault::ring() {
    return m_keyring ? m_keyring : &m_desktop;
}

QByteArray Vault::randomKey() {
    QByteArray key(KeySize, 0);
    if (sodiumReady())
        randombytes_buf(key.data(), key.size());
    else
        key.clear();
    return key;
}

QString Vault::makePassphrase() {
    if (!sodiumReady())
        return {};
    QString text;
    for (int i = 0; i < 24; ++i) {
        if (i > 0 && i % 4 == 0)
            text += '-';
        text += QChar(Alphabet[randombytes_uniform(32)]);
    }
    return text;
}

QString Vault::normalPassphrase(const QString &typed) {
    QString text;
    for (const QChar c : typed.toUpper())
        if (c.isLetterOrNumber())
            text += c;
    return text;
}

QByteArray Vault::pragmaValue(const QByteArray &key) {
    return "\"x'" + key.toHex() + "'\"";
}

QByteArray Vault::wrap(const QByteArray &key, const QString &passphrase, QString *error) {
    const QByteArray secret = normalPassphrase(passphrase).toUtf8();
    if (!sodiumReady() || key.size() != KeySize || secret.isEmpty()) {
        fail(error, "Cannot lock the key");
        return {};
    }
    QByteArray salt(crypto_pwhash_SALTBYTES, 0), nonce(crypto_aead_xchacha20poly1305_ietf_NPUBBYTES, 0);
    randombytes_buf(salt.data(), salt.size());
    randombytes_buf(nonce.data(), nonce.size());
    const unsigned long long ops = crypto_pwhash_OPSLIMIT_MODERATE;
    const size_t memory = crypto_pwhash_MEMLIMIT_MODERATE;
    QByteArray locker(crypto_aead_xchacha20poly1305_ietf_KEYBYTES, 0);
    if (crypto_pwhash(reinterpret_cast<unsigned char *>(locker.data()), locker.size(), secret.constData(),
                      secret.size(), reinterpret_cast<const unsigned char *>(salt.constData()), ops, memory,
                      crypto_pwhash_ALG_ARGON2ID13) != 0) {
        fail(error, "Not enough memory to lock the key");
        return {};
    }
    QByteArray box(key.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES, 0);
    unsigned long long length = 0;
    crypto_aead_xchacha20poly1305_ietf_encrypt(
        reinterpret_cast<unsigned char *>(box.data()), &length,
        reinterpret_cast<const unsigned char *>(key.constData()), key.size(), nullptr, 0, nullptr,
        reinterpret_cast<const unsigned char *>(nonce.constData()),
        reinterpret_cast<const unsigned char *>(locker.constData()));
    sodium_memzero(locker.data(), locker.size());
    box.truncate(int(length));
    const QJsonObject object{{"format", "healthbank-key"}, {"version", 1}, {"kdf", "argon2id"},
                             {"ops", double(ops)}, {"memory", double(memory)},
                             {"salt", QString::fromLatin1(salt.toBase64())},
                             {"nonce", QString::fromLatin1(nonce.toBase64())},
                             {"box", QString::fromLatin1(box.toBase64())}};
    return QJsonDocument(object).toJson(QJsonDocument::Indented);
}

bool Vault::unwrap(const QByteArray &file, const QString &passphrase, QByteArray *key, QString *error) {
    const QJsonObject object = QJsonDocument::fromJson(file).object();
    if (!sodiumReady() || object.value("format").toString() != "healthbank-key")
        return fail(error, "This is not a Healthbank key file");
    const QByteArray salt = QByteArray::fromBase64(object.value("salt").toString().toLatin1());
    const QByteArray nonce = QByteArray::fromBase64(object.value("nonce").toString().toLatin1());
    const QByteArray box = QByteArray::fromBase64(object.value("box").toString().toLatin1());
    const double ops = object.value("ops").toDouble(), memory = object.value("memory").toDouble();
    // The limits come from a file: bounded, so a changed file cannot ask for
    // all the memory of the machine.
    if (object.value("kdf").toString() != "argon2id" || salt.size() != crypto_pwhash_SALTBYTES
        || nonce.size() != crypto_aead_xchacha20poly1305_ietf_NPUBBYTES
        || box.size() != KeySize + int(crypto_aead_xchacha20poly1305_ietf_ABYTES)
        || ops < 1 || ops > 16 || memory < 8 * 1024 * 1024 || memory > 2048.0 * 1024 * 1024)
        return fail(error, "The key file is damaged");
    const QByteArray secret = normalPassphrase(passphrase).toUtf8();
    QByteArray locker(crypto_aead_xchacha20poly1305_ietf_KEYBYTES, 0);
    if (secret.isEmpty()
        || crypto_pwhash(reinterpret_cast<unsigned char *>(locker.data()), locker.size(), secret.constData(),
                         secret.size(), reinterpret_cast<const unsigned char *>(salt.constData()),
                         static_cast<unsigned long long>(ops), size_t(memory), crypto_pwhash_ALG_ARGON2ID13) != 0)
        return fail(error, "The recovery passphrase is not right");
    QByteArray plain(KeySize, 0);
    unsigned long long length = 0;
    const int result = crypto_aead_xchacha20poly1305_ietf_decrypt(
        reinterpret_cast<unsigned char *>(plain.data()), &length, nullptr,
        reinterpret_cast<const unsigned char *>(box.constData()), box.size(), nullptr, 0,
        reinterpret_cast<const unsigned char *>(nonce.constData()),
        reinterpret_cast<const unsigned char *>(locker.constData()));
    sodium_memzero(locker.data(), locker.size());
    if (result != 0 || length != KeySize)
        return fail(error, "The recovery passphrase is not right");
    *key = plain;
    return true;
}

bool Vault::writeKeyFile(const QString &path, const QByteArray &key, const QString &passphrase, QString *error) const {
    const QByteArray contents = wrap(key, passphrase, error);
    if (contents.isEmpty())
        return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return fail(error, QString("Cannot write %1: %2").arg(path, file.errorString()));
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    file.write(contents);
    if (!file.commit())
        return fail(error, QString("Cannot write %1: %2").arg(path, file.errorString()));
    lockDown(path, false);
    return true;
}

bool Vault::keyFromFile(const QString &passphrase, QByteArray *key, QString *error) const {
    QFile file(keyFilePath());
    if (!file.open(QIODevice::ReadOnly))
        return fail(error, QString("There is no key file at %1").arg(keyFilePath()));
    return unwrap(file.readAll(), passphrase, key, error);
}

bool Vault::recover(const QString &passphrase, QString *error) {
    QByteArray key;
    if (!keyFromFile(passphrase, &key, error))
        return false;
    return ring()->save(m_folder, "key", key.toHex(), error);
}

bool Vault::key(QByteArray *key, QString *passphrase, QString *error) {
    if (passphrase)
        passphrase->clear();
    QString problem;
    const QByteArray stored = QByteArray::fromHex(ring()->lookup(m_folder, "key", &problem));
    if (stored.size() == KeySize) {
        *key = stored;
        return true;
    }

    const bool hasDatabase = QFileInfo::exists(databasePath()), hasKeyFile = QFileInfo::exists(keyFilePath());
    if (hasDatabase || hasKeyFile) {
        // The keyring has no key for data that exists: never make a new
        // one, it could not open anything.
        const QString typed = qEnvironmentVariable("HEALTHBANK_PASSPHRASE");
        if (!typed.isEmpty() && hasKeyFile)
            return keyFromFile(typed, key, error);
        return fail(error, hasKeyFile
            ? "The keyring has no key for the health database. Run: healthbank recover"
            : "The keyring has no key for the health database, and there is no key file to recover it from");
    }
    if (!problem.isEmpty())
        return fail(error, problem);

    // The first run.
    if (!QDir().mkpath(m_folder))
        return fail(error, QString("Cannot make the folder %1").arg(m_folder));
    lockDown(m_folder, true);
    const QByteArray fresh = randomKey();
    const QString words = makePassphrase();
    if (fresh.size() != KeySize || words.isEmpty())
        return fail(error, "Cannot make a key");
    // The keyring first: a key that cannot be kept must not lock anything.
    if (!ring()->save(m_folder, "key", fresh.toHex(), error))
        return false;
    if (!writeKeyFile(keyFilePath(), fresh, words, error)) {
        ring()->clear(m_folder, "key", nullptr);
        return false;
    }
    *key = fresh;
    if (passphrase)
        *passphrase = words;
    return true;
}

bool Vault::prepareNext(QByteArray *next, QString *passphrase, QString *error) {
    const QByteArray fresh = randomKey();
    const QString words = makePassphrase();
    if (fresh.size() != KeySize || words.isEmpty())
        return fail(error, "Cannot make a key");
    if (!ring()->save(m_folder, "next", fresh.toHex(), error))
        return false;
    if (!writeKeyFile(keyFilePath() + ".next", fresh, words, error))
        return false;
    *next = fresh;
    *passphrase = words;
    return true;
}

QByteArray Vault::pendingNext(QString *error) {
    const QByteArray next = QByteArray::fromHex(ring()->lookup(m_folder, "next", error));
    return next.size() == KeySize ? next : QByteArray();
}

bool Vault::commitNext(QString *error) {
    const QByteArray next = pendingNext(error);
    if (next.isEmpty())
        return fail(error, "There is no new key to switch to");
    if (!ring()->save(m_folder, "key", next.toHex(), error))
        return false;
    const QString nextFile = keyFilePath() + ".next";
    if (QFileInfo::exists(nextFile)) {
        QFile::remove(keyFilePath());
        if (!QFile::rename(nextFile, keyFilePath()))
            return fail(error, QString("Cannot put the new key file at %1").arg(keyFilePath()));
    }
    return ring()->clear(m_folder, "next", error);
}

bool Vault::dropNext(QString *error) {
    QFile::remove(keyFilePath() + ".next");
    return ring()->clear(m_folder, "next", error);
}
