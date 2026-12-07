#include "core/providers/ProviderHealth.h"

#include "core/providers/ModelCatalog.h"
#include "core/providers/ProviderRegistry.h"
#include "core/secrets/SecretStore.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>

#include <memory>

namespace thunderhead::core {

namespace {

QString withoutLatest(const QString& model)
{
    QString m = model.trimmed();
    if (m.endsWith(QLatin1String(":latest")))
        m.chop(7);
    return m;
}

bool isOllama(const ProviderConfig& p)
{
    return QUrl(p.baseUrl).port() == 11434
        || p.id.contains(QLatin1String("ollama"), Qt::CaseInsensitive)
        || p.displayName.contains(QLatin1String("ollama"), Qt::CaseInsensitive);
}

} // namespace

bool ProviderStatus::hasModel(const QString& model) const
{
    const QString wanted = withoutLatest(model);
    for (const QString& m : models) {
        if (withoutLatest(m) == wanted)
            return true;
    }
    return false;
}

QString nameOf(ProviderStatus::State state)
{
    switch (state) {
    case ProviderStatus::State::Unknown:
        return QStringLiteral("unknown");
    case ProviderStatus::State::Reachable:
        return QStringLiteral("reachable");
    case ProviderStatus::State::Loading:
        return QStringLiteral("loading");
    case ProviderStatus::State::Unreachable:
        return QStringLiteral("unreachable");
    case ProviderStatus::State::KeyRefused:
        return QStringLiteral("key_refused");
    case ProviderStatus::State::Error:
        return QStringLiteral("error");
    }
    return {};
}

ProviderHealth::ProviderHealth(
    const ProviderRegistry* providers, SecretStore* secrets, ModelCatalog* catalog, QObject* parent)
    : QObject(parent)
    , m_providers(providers)
    , m_secrets(secrets)
    , m_catalog(catalog)
{
}

ProviderHealth::~ProviderHealth() = default;

OpenAICompatibleProvider::KeyLoader ProviderHealth::keyLoaderFrom(
    SecretStore* store, const QString& secretKey)
{
    QPointer<SecretStore> guard(store);
    return [guard, secretKey](OpenAICompatibleProvider::KeyCallback done) {
        if (!guard || !guard->isAvailable()) {
            done(false, {}, tr("no system keychain is available"));
            return;
        }
        guard->readSecret(secretKey, [done](bool ok, const QString& value, const QString& error) {
            if (ok && value.isEmpty())
                done(false, {}, tr("the saved key is empty"));
            else
                done(ok, value, error);
        });
    };
}

ProviderStatus ProviderHealth::status(const QString& providerId) const
{
    return m_status.value(providerId);
}

QString ProviderHealth::problemFor(
    const ProviderStatus& status, const QString& providerName, const QString& model)
{
    switch (status.state) {
    case ProviderStatus::State::Unknown:
        return {};
    case ProviderStatus::State::Reachable:
        if (!model.isEmpty() && !status.models.isEmpty() && !status.hasModel(model)) {
            QStringList some = status.models.mid(0, 8);
            if (status.models.size() > 8)
                some << QStringLiteral("…");
            return tr("%1 does not have the model \"%2\" (it has: %3).")
                .arg(providerName, model, some.join(QStringLiteral(", ")));
        }
        return {};
    case ProviderStatus::State::Loading:
    case ProviderStatus::State::Unreachable:
    case ProviderStatus::State::KeyRefused:
    case ProviderStatus::State::Error:
        break;
    }
    return status.detail;
}

void ProviderHealth::check(const QString& providerId, bool force, Done done)
{
    const ProviderConfig* config = m_providers ? m_providers->provider(providerId) : nullptr;
    if (!config) {
        ProviderStatus s;
        s.state = ProviderStatus::State::Error;
        s.detail = tr("There is no provider \"%1\".").arg(providerId);
        done(s);
        return;
    }
    if (config->kind == ProviderKind::ClaudeCode) {
        ProviderStatus s;
        s.state = ProviderStatus::State::Reachable;
        s.detail = tr("Claude Code runs on this computer (Test Connection checks it).");
        s.checkedAt = QDateTime::currentDateTimeUtc();
        done(s);
        return;
    }
    if (config->kind != ProviderKind::OpenAICompatible) {
        ProviderStatus s;
        s.state = ProviderStatus::State::Error;
        s.detail = tr("%1 providers are not supported yet.").arg(displayName(config->kind));
        done(s);
        return;
    }
    const ProviderStatus cached = m_status.value(providerId);
    if (!force && cached.state != ProviderStatus::State::Unknown && cached.checkedAt.isValid()
        && cached.checkedAt.msecsTo(QDateTime::currentDateTimeUtc()) < kCacheMs) {
        done(cached);
        return;
    }

    const bool inFlight = m_waiting.contains(providerId);
    m_waiting[providerId] << std::move(done);
    if (inFlight)
        return;

    OpenAICompatibleProvider* provider
        = m_maker ? m_maker(*config) : new OpenAICompatibleProvider(*config);
    provider->setParent(this);
    provider->setKeyLoader(keyLoaderFrom(m_secrets, config->secretKey()));
    const ProviderConfig snapshot = *config;
    QPointer<ProviderHealth> self(this);
    provider->fetchModels(
        kTimeoutMs, [self, provider, snapshot](const OpenAICompatibleProvider::ModelsReply& reply) {
            provider->deleteLater();
            if (!self)
                return;
            ProviderStatus s;
            s.checkedAt = QDateTime::currentDateTimeUtc();
            s.models = reply.models;
            const QString name = snapshot.displayName;
            if (reply.keyMissing) {
                s.state = ProviderStatus::State::KeyRefused;
                s.detail = reply.error;
            } else if (reply.httpStatus == 0) {
                switch (reply.networkError) {
                case QNetworkReply::NoError:
                    s.state = ProviderStatus::State::Reachable;
                    break;
                case QNetworkReply::OperationCanceledError:
                case QNetworkReply::TimeoutError:
                    s.state = ProviderStatus::State::Loading;
                    s.detail = tr("%1 did not answer within %2 seconds: it is busy, or still "
                                  "loading a model.")
                                   .arg(name)
                                   .arg(kTimeoutMs / 1000);
                    break;
                default:
                    s.state = ProviderStatus::State::Unreachable;
                    s.detail = tr("Nothing answers at %1 (%2). Is %3 running?")
                                   .arg(snapshot.baseUrl, reply.error, name);
                    break;
                }
            } else if (reply.httpStatus == 401 || reply.httpStatus == 403) {
                s.state = ProviderStatus::State::KeyRefused;
                s.detail = tr("%1 refused the API key (%2). Check it in Settings → Providers.")
                               .arg(name)
                               .arg(reply.httpStatus);
            } else if (reply.httpStatus == 503) {
                s.state = ProviderStatus::State::Loading;
                s.detail = tr("%1 is up but not ready yet (503): probably still loading a model.")
                               .arg(name);
            } else if (reply.httpStatus < 200 || reply.httpStatus >= 300) {
                s.state = ProviderStatus::State::Error;
                s.detail = reply.error;
            } else {
                s.state = ProviderStatus::State::Reachable;
                s.detail = tr("%1 answered and lists %n model(s).", nullptr,
                    static_cast<int>(s.models.size()))
                               .arg(name);
            }
            if (s.state == ProviderStatus::State::Reachable && self->m_catalog) {
                self->m_catalog->mergeListed(snapshot.id, s.models);
                if (isOllama(snapshot))
                    self->lookUpOllamaDetails(snapshot, s.models);
            }
            self->finish(snapshot.id, s);
        });
}

void ProviderHealth::checkAll(const QStringList& providerIds, bool force,
    std::function<void(const QHash<QString, ProviderStatus>& results)> done)
{
    auto results = std::make_shared<QHash<QString, ProviderStatus>>();
    auto remaining = std::make_shared<qsizetype>(providerIds.size());
    if (providerIds.isEmpty()) {
        done({});
        return;
    }
    for (const QString& id : providerIds) {
        check(id, force, [id, results, remaining, done](const ProviderStatus& s) {
            results->insert(id, s);
            if (--*remaining == 0)
                done(*results);
        });
    }
}

void ProviderHealth::finish(const QString& providerId, const ProviderStatus& status)
{
    m_status.insert(providerId, status);
    const QList<Done> waiting = m_waiting.take(providerId);
    emit statusChanged(providerId);
    for (const Done& d : waiting)
        d(status);
}

void ProviderHealth::lookUpOllamaDetails(const ProviderConfig& config, const QStringList& models)
{
    // Ollama's own API sits beside its OpenAI-compatible one.
    QUrl root(config.baseUrl);
    QString path = root.path();
    if (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    if (path.endsWith(QLatin1String("/v1")))
        path.chop(3);
    root.setPath(path + QStringLiteral("/api/show"));

    int asked = 0;
    for (const QString& model : models) {
        const ModelInfo* known = m_catalog ? m_catalog->model(config.id, model) : nullptr;
        if (!known || !known->parameterSize.isEmpty() || ++asked > 30)
            continue;
        QNetworkRequest request(root);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        request.setTransferTimeout(kTimeoutMs);
        QNetworkReply* reply = m_network.post(request,
            QJsonDocument(QJsonObject { { QStringLiteral("model"), model } })
                .toJson(QJsonDocument::Compact));
        QPointer<ModelCatalog> catalog = m_catalog;
        const QString providerId = config.id;
        connect(reply, &QNetworkReply::finished, this, [reply, catalog, providerId, model] {
            reply->deleteLater();
            if (!catalog || reply->error() != QNetworkReply::NoError)
                return;
            const QJsonObject o = QJsonDocument::fromJson(reply->readAll()).object();
            const QJsonObject details = o.value(QStringLiteral("details")).toObject();
            int context = 0;
            const QJsonObject info = o.value(QStringLiteral("model_info")).toObject();
            for (auto it = info.begin(); it != info.end(); ++it) {
                if (it.key().endsWith(QLatin1String(".context_length")))
                    context = it.value().toInt();
            }
            ModelInfo::Tools tools = ModelInfo::Tools::Unknown;
            if (o.contains(QStringLiteral("capabilities"))) {
                tools = o.value(QStringLiteral("capabilities"))
                            .toArray()
                            .contains(QJsonValue(QStringLiteral("tools")))
                    ? ModelInfo::Tools::Yes
                    : ModelInfo::Tools::No;
            }
            catalog->mergeDetails(providerId, model,
                details.value(QStringLiteral("parameter_size")).toString(),
                details.value(QStringLiteral("quantization_level")).toString(), context, tools);
        });
    }
}

} // namespace thunderhead::core
