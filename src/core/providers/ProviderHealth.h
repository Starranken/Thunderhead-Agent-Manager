#pragma once

#include "core/providers/OpenAICompatibleProvider.h"
#include "core/secrets/SecretStore.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPointer>

#include <functional>
#include <memory>

namespace thunderhead::core {

class ModelCatalog;
class ProviderRegistry;
class SecretStore;

// Whether a provider can be used right now.
struct ProviderStatus {
    enum class State {
        Unknown, // never checked
        Reachable, // it answered and listed its models
        Loading, // it is up but not ready (busy, or still loading a model)
        Unreachable, // nothing answers at its address
        KeyRefused, // it answered, but not to our key (or none is saved)
        Error, // it answered with an error
    };

    State state = State::Unknown;
    QString detail; // in plain language
    QStringList models; // what it listed
    QDateTime checkedAt; // UTC

    bool usable() const { return state == State::Reachable; }
    // Whether `model` is among the listed ones (":latest" is implied).
    bool hasModel(const QString& model) const;
};

QString nameOf(ProviderStatus::State state);

// Checks that providers answer before agents are sent to them: the app asks
// each server for its model list (with the saved key), and remembers the
// answer for a minute. Listed models go into the model catalog; for Ollama,
// each new model's size, quantization, context length and tool support are
// looked up too.
//
// Claude Code is not checked here (Settings → Providers → Test Connection
// finds the CLI); it is always reported as reachable.
class ProviderHealth : public QObject {
    Q_OBJECT
public:
    static constexpr int kCacheMs = 60 * 1000;
    static constexpr int kTimeoutMs = 10 * 1000;

    ProviderHealth(const ProviderRegistry* providers, SecretStore* secrets, ModelCatalog* catalog,
        QObject* parent = nullptr);
    ~ProviderHealth() override;

    using Done = std::function<void(const ProviderStatus& status)>;
    // Checks a provider (or answers from the last minute's result, unless
    // `force`). Several requests for the same provider share one check.
    void check(const QString& providerId, bool force, Done done);
    // Checks several at once; `done` gets every result.
    void checkAll(const QStringList& providerIds, bool force,
        std::function<void(const QHash<QString, ProviderStatus>& results)> done);

    // Forgets what it knew (providers were edited).
    void forget() { m_status.clear(); }
    void setSecretStore(SecretStore* secrets) { m_secrets = secrets; }

    // The last known status (Unknown if never checked).
    ProviderStatus status(const QString& providerId) const;

    // Whether an agent bound to (provider, model) can start now; empty if
    // so, otherwise why not. Uses the status as checked.
    static QString problemFor(
        const ProviderStatus& status, const QString& providerName, const QString& model);

    // Reads a provider's key from the keychain when a request needs it.
    static OpenAICompatibleProvider::KeyLoader keyLoaderFrom(
        SecretStore* store, const QString& secretKey);

    // Tests point this at other servers.
    using ProviderMaker = std::function<OpenAICompatibleProvider*(const ProviderConfig&)>;
    void setProviderMaker(ProviderMaker maker) { m_maker = std::move(maker); }

signals:
    void statusChanged(const QString& providerId);

private:
    struct Pending;
    void finish(const QString& providerId, const ProviderStatus& status);
    void lookUpOllamaDetails(const ProviderConfig& config, const QStringList& models);

    const ProviderRegistry* m_providers;
    QPointer<SecretStore> m_secrets;
    QPointer<ModelCatalog> m_catalog;
    ProviderMaker m_maker;
    QHash<QString, ProviderStatus> m_status;
    QHash<QString, QList<Done>> m_waiting; // checks in flight
    QNetworkAccessManager m_network; // Ollama details
};

} // namespace thunderhead::core
