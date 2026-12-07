#include "core/providers/ProviderRegistry.h"

#include "core/model/Entities.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

namespace thunderhead::core {

namespace {

constexpr int kFormatVersion = 1;

QString tr(const char* text)
{
    return QCoreApplication::translate("ProviderRegistry", text);
}

bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

QJsonObject toJson(const ProviderConfig& p)
{
    return {
        { QStringLiteral("id"), p.id },
        { QStringLiteral("displayName"), p.displayName },
        { QStringLiteral("kind"), nameOf(p.kind) },
        { QStringLiteral("billing"), nameOf(p.billing) },
        { QStringLiteral("baseUrl"), p.baseUrl },
        { QStringLiteral("defaultModel"), p.defaultModel },
        { QStringLiteral("maxConcurrent"), p.maxConcurrent },
        { QStringLiteral("enabled"), p.enabled },
        { QStringLiteral("hasStoredKey"), p.hasStoredKey },
        { QStringLiteral("dailyBudgetUsd"), p.dailyBudgetUsd },
    };
}

bool fromJson(const QJsonObject& o, ProviderConfig* out)
{
    ProviderConfig p;
    p.id = o.value(QStringLiteral("id")).toString();
    p.displayName = o.value(QStringLiteral("displayName")).toString();
    if (!fromName(o.value(QStringLiteral("kind")).toString(), &p.kind))
        return false;
    if (!fromName(o.value(QStringLiteral("billing")).toString(), &p.billing))
        return false;
    p.baseUrl = o.value(QStringLiteral("baseUrl")).toString();
    p.defaultModel = o.value(QStringLiteral("defaultModel")).toString();
    p.maxConcurrent = o.value(QStringLiteral("maxConcurrent")).toInt(1);
    p.enabled = o.value(QStringLiteral("enabled")).toBool(true);
    p.hasStoredKey = o.value(QStringLiteral("hasStoredKey")).toBool(false);
    p.dailyBudgetUsd = qMax(0.0, o.value(QStringLiteral("dailyBudgetUsd")).toDouble(0.0));
    *out = p;
    return true;
}

ProviderConfig make(const char* id, const QString& name, ProviderKind kind, BillingKind billing,
    const char* url, const char* model, int concurrent)
{
    ProviderConfig p;
    p.id = QString::fromLatin1(id);
    p.displayName = name;
    p.kind = kind;
    p.billing = billing;
    p.baseUrl = QString::fromLatin1(url);
    p.defaultModel = QString::fromLatin1(model);
    p.maxConcurrent = concurrent;
    return p;
}

} // namespace

QString nameOf(ProviderKind kind)
{
    switch (kind) {
    case ProviderKind::ClaudeCode:
        return QStringLiteral("claude_code");
    case ProviderKind::OpenAICompatible:
        return QStringLiteral("openai_compatible");
    case ProviderKind::AnthropicApi:
        return QStringLiteral("anthropic_api");
    case ProviderKind::GeminiApi:
        return QStringLiteral("gemini_api");
    }
    return {};
}

bool fromName(const QString& name, ProviderKind* out)
{
    for (ProviderKind k : { ProviderKind::ClaudeCode, ProviderKind::OpenAICompatible,
             ProviderKind::AnthropicApi, ProviderKind::GeminiApi }) {
        if (nameOf(k) == name) {
            *out = k;
            return true;
        }
    }
    return false;
}

QString displayName(ProviderKind kind)
{
    switch (kind) {
    case ProviderKind::ClaudeCode:
        return tr("Claude Code (CLI)");
    case ProviderKind::OpenAICompatible:
        return tr("OpenAI-compatible server");
    case ProviderKind::AnthropicApi:
        return tr("Claude API");
    case ProviderKind::GeminiApi:
        return tr("Gemini API");
    }
    return {};
}

ProviderRegistry::ProviderRegistry(QObject* parent)
    : QObject(parent)
    , m_providers(defaults())
{
}

QList<ProviderConfig> ProviderRegistry::defaults()
{
    // Models are left to each provider's own default where that is sensible;
    // the Thunderhead's model is chosen in its own settings (M5).
    return {
        make("claude-code", tr("Claude Code"), ProviderKind::ClaudeCode, BillingKind::Subscription,
            "", "", 1),
        make("ollama", tr("Ollama"), ProviderKind::OpenAICompatible, BillingKind::Local,
            "http://127.0.0.1:11434/v1", "qwen2.5-coder:14b", 2),
        make("polystrata", tr("PolyStrata"), ProviderKind::OpenAICompatible, BillingKind::Local,
            "http://127.0.0.1:8080/v1", "", 1),
    };
}

QList<ProviderConfig> ProviderRegistry::presets()
{
    // Addresses of each service's OpenAI-compatible API. Models are left
    // empty: each agent names its own (Settings → Models lists them).
    QList<ProviderConfig> list = defaults();
    const auto paid = [](const char* id, const QString& name, const char* url, int concurrent) {
        return make(
            id, name, ProviderKind::OpenAICompatible, BillingKind::ApiKey, url, "", concurrent);
    };
    list << paid(
        "gemini", tr("Google Gemini"), "https://generativelanguage.googleapis.com/v1beta/openai", 4)
         << paid("mistral", tr("Mistral"), "https://api.mistral.ai/v1", 4)
         << paid("nvidia-nim", tr("NVIDIA NIM"), "https://integrate.api.nvidia.com/v1", 4)
         << paid("hyperbolic", tr("Hyperbolic"), "https://api.hyperbolic.xyz/v1", 4)
         << paid("aimlapi", tr("AIML API"), "https://api.aimlapi.com/v1", 4)
         << paid("zai", tr("Z.ai"), "https://api.z.ai/api/paas/v4", 4);
    return list;
}

QString ProviderRegistry::defaultPath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("providers.json"));
}

bool ProviderRegistry::load(const QString& path, QString* error)
{
    QFile file(path);
    if (!file.exists()) {
        setProviders(defaults());
        return true;
    }
    if (!file.open(QIODevice::ReadOnly))
        return fail(error,
            tr("Cannot read %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return fail(error, tr("%1 is not valid JSON.").arg(QDir::toNativeSeparators(path)));
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("formatVersion")).toInt() > kFormatVersion)
        return fail(error,
            tr("%1 was saved by a newer version of Thunderhead.")
                .arg(QDir::toNativeSeparators(path)));

    QList<ProviderConfig> loaded;
    ProviderRegistry check; // validates against what is loaded so far
    check.m_providers.clear();
    for (const QJsonValue& v : root.value(QStringLiteral("providers")).toArray()) {
        ProviderConfig p;
        if (!fromJson(v.toObject(), &p))
            return fail(error,
                tr("%1 has a provider with an unknown kind or billing.")
                    .arg(QDir::toNativeSeparators(path)));
        if (const QString problem = check.validate(p, true); !problem.isEmpty())
            return fail(error, problem);
        check.m_providers << p;
        loaded << p;
    }
    setProviders(loaded);
    return true;
}

bool ProviderRegistry::save(const QString& path, QString* error) const
{
    QJsonArray list;
    for (const ProviderConfig& p : m_providers)
        list.append(toJson(p));
    const QJsonObject root {
        { QStringLiteral("formatVersion"), kFormatVersion },
        { QStringLiteral("providers"), list },
    };
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    const QByteArray data = QJsonDocument(root).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        return fail(error,
            tr("Cannot write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
    return true;
}

const ProviderConfig* ProviderRegistry::provider(const QString& id) const
{
    for (const ProviderConfig& p : m_providers) {
        if (p.id == id)
            return &p;
    }
    return nullptr;
}

QString ProviderRegistry::displayNameFor(const QString& id) const
{
    const ProviderConfig* p = provider(id);
    return p && !p->displayName.isEmpty() ? p->displayName : id;
}

QString ProviderRegistry::validate(const ProviderConfig& p, bool isNew) const
{
    if (!isValidId(p.id))
        return tr("\"%1\" is not a valid provider id (letters, digits, '-' and '_').").arg(p.id);
    if (isNew && provider(p.id))
        return tr("A provider with id \"%1\" already exists.").arg(p.id);
    if (!isNew && !provider(p.id))
        return tr("There is no provider with id \"%1\".").arg(p.id);
    if (p.displayName.trimmed().isEmpty())
        return tr("A provider needs a name.");
    if (p.maxConcurrent < 1 || p.maxConcurrent > 64)
        return tr("Requests at once must be between 1 and 64.");
    if (!(p.dailyBudgetUsd >= 0.0) || p.dailyBudgetUsd > 100000.0)
        return tr("The daily budget must be between $0 and $100,000.");
    if (p.kind != ProviderKind::ClaudeCode) {
        const QUrl url(p.baseUrl);
        if (!url.isValid()
            || (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))
            || url.host().isEmpty())
            return tr("\"%1\" needs an http or https address.").arg(p.displayName);
        // Keys must not travel in the clear to another machine.
        const bool local = url.host() == QLatin1String("127.0.0.1")
            || url.host() == QLatin1String("localhost") || url.host() == QLatin1String("::1");
        if (p.billing == BillingKind::ApiKey && url.scheme() == QLatin1String("http") && !local)
            return tr("\"%1\" uses an API key, so its address must use https.").arg(p.displayName);
    }
    return {};
}

bool ProviderRegistry::add(const ProviderConfig& config, QString* error)
{
    if (const QString problem = validate(config, true); !problem.isEmpty())
        return fail(error, problem);
    m_providers << config;
    emit changed();
    return true;
}

bool ProviderRegistry::update(const ProviderConfig& config, QString* error)
{
    if (const QString problem = validate(config, false); !problem.isEmpty())
        return fail(error, problem);
    for (ProviderConfig& p : m_providers) {
        if (p.id == config.id)
            p = config;
    }
    emit changed();
    return true;
}

bool ProviderRegistry::remove(const QString& id, QString* error)
{
    for (qsizetype i = 0; i < m_providers.size(); ++i) {
        if (m_providers.at(i).id == id) {
            m_providers.removeAt(i);
            emit changed();
            return true;
        }
    }
    return fail(error, tr("There is no provider with id \"%1\".").arg(id));
}

void ProviderRegistry::setProviders(const QList<ProviderConfig>& providers)
{
    m_providers = providers;
    emit changed();
}

} // namespace thunderhead::core
