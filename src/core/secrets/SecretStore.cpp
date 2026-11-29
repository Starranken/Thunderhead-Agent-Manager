#include "core/secrets/SecretStore.h"

#include <QTimer>

#ifdef THUNDERHEAD_HAVE_QTKEYCHAIN
#include "core/secrets/KeychainSecretStore.h"
#endif

namespace thunderhead::core {

namespace {

// Used when the build has no OS credential store: refuses everything.
class UnavailableSecretStore : public SecretStore {
public:
    using SecretStore::SecretStore;
    bool isAvailable() const override { return false; }
    QString backendName() const override { return tr("none"); }
    void readSecret(const QString&, ReadCallback done) override
    {
        QTimer::singleShot(
            0, this, [done] { done(false, {}, tr("No secure credential store is available.")); });
    }
    void writeSecret(const QString&, const QString&, DoneCallback done) override
    {
        QTimer::singleShot(
            0, this, [done] { done(false, tr("No secure credential store is available.")); });
    }
    void deleteSecret(const QString&, DoneCallback done) override
    {
        QTimer::singleShot(
            0, this, [done] { done(false, tr("No secure credential store is available.")); });
    }
};

} // namespace

std::unique_ptr<SecretStore> SecretStore::createSystemStore(QObject* parent)
{
#ifdef THUNDERHEAD_HAVE_QTKEYCHAIN
    return std::make_unique<KeychainSecretStore>(parent);
#else
    return std::make_unique<UnavailableSecretStore>(parent);
#endif
}

// Answers on the next event-loop turn, like the real stores, so callers
// cannot come to depend on an immediate reply.

void MemorySecretStore::readSecret(const QString& key, ReadCallback done)
{
    const bool found = m_secrets.contains(key);
    const QString value = m_secrets.value(key);
    QTimer::singleShot(0, this, [done, found, value] {
        done(found, value, found ? QString() : tr("No secret is stored under that name."));
    });
}

void MemorySecretStore::writeSecret(const QString& key, const QString& value, DoneCallback done)
{
    m_secrets.insert(key, value);
    QTimer::singleShot(0, this, [done] { done(true, {}); });
}

void MemorySecretStore::deleteSecret(const QString& key, DoneCallback done)
{
    m_secrets.remove(key);
    QTimer::singleShot(0, this, [done] { done(true, {}); });
}

} // namespace thunderhead::core
