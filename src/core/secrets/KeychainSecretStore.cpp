#include "core/secrets/KeychainSecretStore.h"

#include <qtkeychain/keychain.h>

namespace thunderhead::core {

namespace {

// Every job: never fall back to storing secrets in plain text, and delete
// itself when finished.
template <typename Job> Job* makeJob(QObject* parent)
{
    auto* job = new Job(KeychainSecretStore::serviceName(), parent);
    job->setAutoDelete(true);
    job->setInsecureFallback(false);
    return job;
}

// Entry names carry the app's name. On Windows QtKeychain uses the key alone
// as the credential's name, so without this our "provider/openai/api-key"
// could clash with another app's entry, and would be hard to find in
// Credential Manager.
QString entryName(const QString& key)
{
    return KeychainSecretStore::serviceName() + QLatin1Char('/') + key;
}

} // namespace

KeychainSecretStore::KeychainSecretStore(QObject* parent)
    : SecretStore(parent)
{
}

QString KeychainSecretStore::serviceName()
{
    return QStringLiteral("Thunderhead Agent Manager");
}

bool KeychainSecretStore::isAvailable() const
{
    return QKeychain::isAvailable();
}

QString KeychainSecretStore::backendName() const
{
#if defined(Q_OS_WIN)
    return tr("Windows Credential Manager");
#elif defined(Q_OS_MACOS)
    return tr("macOS Keychain");
#else
    return tr("Secret Service (system keyring)");
#endif
}

void KeychainSecretStore::readSecret(const QString& key, ReadCallback done)
{
    auto* job = makeJob<QKeychain::ReadPasswordJob>(this);
    job->setKey(entryName(key));
    connect(job, &QKeychain::Job::finished, this, [done](QKeychain::Job* finished) {
        auto* read = static_cast<QKeychain::ReadPasswordJob*>(finished);
        if (read->error() == QKeychain::NoError)
            done(true, read->textData(), {});
        else
            done(false, {}, read->errorString());
    });
    job->start();
}

void KeychainSecretStore::writeSecret(const QString& key, const QString& value, DoneCallback done)
{
    auto* job = makeJob<QKeychain::WritePasswordJob>(this);
    job->setKey(entryName(key));
    job->setTextData(value);
    connect(job, &QKeychain::Job::finished, this, [done](QKeychain::Job* finished) {
        done(finished->error() == QKeychain::NoError, finished->errorString());
    });
    job->start();
}

void KeychainSecretStore::deleteSecret(const QString& key, DoneCallback done)
{
    auto* job = makeJob<QKeychain::DeletePasswordJob>(this);
    job->setKey(entryName(key));
    connect(job, &QKeychain::Job::finished, this, [done](QKeychain::Job* finished) {
        // Deleting something that is not there counts as done.
        const bool ok = finished->error() == QKeychain::NoError
            || finished->error() == QKeychain::EntryNotFound;
        done(ok, ok ? QString() : finished->errorString());
    });
    job->start();
}

} // namespace thunderhead::core
