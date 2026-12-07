#include "core/providers/ModelCatalog.h"

#include "core/providers/ProviderRegistry.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

namespace thunderhead::core {

namespace {

constexpr int kFormatVersion = 1;

bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

QJsonObject toJson(const ModelInfo& m)
{
    QJsonObject o {
        { QStringLiteral("provider"), m.providerId },
        { QStringLiteral("model"), m.model },
        { QStringLiteral("tier"), m.tier },
        { QStringLiteral("inputPerMTokUsd"), m.inputPerMTokUsd },
        { QStringLiteral("outputPerMTokUsd"), m.outputPerMTokUsd },
        { QStringLiteral("contextTokens"), m.contextTokens },
        { QStringLiteral("tools"), nameOf(m.tools) },
        { QStringLiteral("notes"), m.notes },
        { QStringLiteral("assessment"), m.assessment },
        { QStringLiteral("parameterSize"), m.parameterSize },
        { QStringLiteral("quantization"), m.quantization },
        { QStringLiteral("installed"), m.installed },
    };
    if (m.seenAt.isValid())
        o.insert(QStringLiteral("seenAt"), m.seenAt.toString(Qt::ISODateWithMs));
    return o;
}

ModelInfo fromJson(const QJsonObject& o)
{
    ModelInfo m;
    m.providerId = o.value(QStringLiteral("provider")).toString();
    m.model = o.value(QStringLiteral("model")).toString();
    m.tier = o.value(QStringLiteral("tier")).toString();
    if (!modelTiers().contains(m.tier))
        m.tier.clear();
    m.inputPerMTokUsd = o.value(QStringLiteral("inputPerMTokUsd")).toDouble(-1.0);
    m.outputPerMTokUsd = o.value(QStringLiteral("outputPerMTokUsd")).toDouble(-1.0);
    m.contextTokens = qMax(0, o.value(QStringLiteral("contextTokens")).toInt());
    fromName(o.value(QStringLiteral("tools")).toString(), &m.tools);
    m.notes = o.value(QStringLiteral("notes")).toString();
    m.assessment = o.value(QStringLiteral("assessment")).toString();
    m.parameterSize = o.value(QStringLiteral("parameterSize")).toString();
    m.quantization = o.value(QStringLiteral("quantization")).toString();
    m.installed = o.value(QStringLiteral("installed")).toBool(true);
    m.seenAt
        = QDateTime::fromString(o.value(QStringLiteral("seenAt")).toString(), Qt::ISODateWithMs);
    return m;
}

// "qwen2.5-coder:14b" and "qwen2.5-coder:14b:latest"-style variants, and
// Ollama's implicit ":latest", name the same model.
QString normalized(const QString& model)
{
    QString m = model.trimmed();
    if (m.endsWith(QLatin1String(":latest")))
        m.chop(7);
    return m;
}

} // namespace

double ModelInfo::costUsd(qint64 inputTokens, qint64 outputTokens) const
{
    if (!hasPrice())
        return 0.0;
    return (static_cast<double>(inputTokens) * inputPerMTokUsd
               + static_cast<double>(outputTokens) * outputPerMTokUsd)
        / 1'000'000.0;
}

QString nameOf(ModelInfo::Tools tools)
{
    switch (tools) {
    case ModelInfo::Tools::Yes:
        return QStringLiteral("yes");
    case ModelInfo::Tools::No:
        return QStringLiteral("no");
    case ModelInfo::Tools::Unknown:
        break;
    }
    return QStringLiteral("unknown");
}

bool fromName(const QString& name, ModelInfo::Tools* out)
{
    if (name == QLatin1String("yes"))
        *out = ModelInfo::Tools::Yes;
    else if (name == QLatin1String("no"))
        *out = ModelInfo::Tools::No;
    else if (name == QLatin1String("unknown"))
        *out = ModelInfo::Tools::Unknown;
    else
        return false;
    return true;
}

const QStringList& modelTiers()
{
    static const QStringList tiers = { QStringLiteral("small"), QStringLiteral("medium"),
        QStringLiteral("large"), QStringLiteral("frontier") };
    return tiers;
}

ModelCatalog::ModelCatalog(QObject* parent)
    : QObject(parent)
{
}

QString ModelCatalog::defaultPath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("models.json"));
}

bool ModelCatalog::load(const QString& path, QString* error)
{
    m_models.clear();
    QFile file(path);
    if (!file.exists()) {
        emit changed();
        return true;
    }
    if (!file.open(QIODevice::ReadOnly))
        return fail(error,
            tr("Cannot read %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject())
        return fail(error, tr("%1 is not valid JSON.").arg(QDir::toNativeSeparators(path)));
    if (doc.object().value(QStringLiteral("formatVersion")).toInt() > kFormatVersion)
        return fail(error,
            tr("%1 was saved by a newer version of Thunderhead.")
                .arg(QDir::toNativeSeparators(path)));
    for (const QJsonValue& v : doc.object().value(QStringLiteral("models")).toArray()) {
        const ModelInfo m = fromJson(v.toObject());
        if (!m.providerId.isEmpty() && !m.model.isEmpty() && !model(m.providerId, m.model))
            m_models << m;
    }
    emit changed();
    return true;
}

bool ModelCatalog::save(const QString& path, QString* error) const
{
    QJsonArray list;
    for (const ModelInfo& m : m_models)
        list.append(toJson(m));
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    const QByteArray data = QJsonDocument(
        QJsonObject { { QStringLiteral("formatVersion"), kFormatVersion },
            { QStringLiteral("models"),
                list } }).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        return fail(error,
            tr("Cannot write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
    return true;
}

QList<ModelInfo> ModelCatalog::modelsOf(const QString& providerId) const
{
    QList<ModelInfo> list;
    for (const ModelInfo& m : m_models) {
        if (m.providerId == providerId)
            list << m;
    }
    return list;
}

const ModelInfo* ModelCatalog::model(const QString& providerId, const QString& model) const
{
    const QString wanted = normalized(model);
    for (const ModelInfo& m : m_models) {
        if (m.providerId == providerId && normalized(m.model) == wanted)
            return &m;
    }
    return nullptr;
}

ModelInfo* ModelCatalog::find(const QString& providerId, const QString& model)
{
    return const_cast<ModelInfo*>(std::as_const(*this).model(providerId, model));
}

QString ModelCatalog::effectiveModel(const ProviderConfig& provider, const QString& agentModel)
{
    return agentModel.trimmed().isEmpty() ? provider.defaultModel : agentModel.trimmed();
}

double ModelCatalog::costUsd(const ProviderConfig& provider, const QString& model,
    qint64 inputTokens, qint64 outputTokens, bool* known) const
{
    if (provider.billing != BillingKind::ApiKey) {
        if (known)
            *known = true;
        return 0.0;
    }
    const ModelInfo* info = this->model(provider.id, model);
    if (known)
        *known = info && info->hasPrice();
    return info ? info->costUsd(inputTokens, outputTokens) : 0.0;
}

void ModelCatalog::set(const ModelInfo& info)
{
    if (info.providerId.isEmpty() || info.model.trimmed().isEmpty())
        return;
    if (ModelInfo* existing = find(info.providerId, info.model))
        *existing = info;
    else
        m_models << info;
    touched();
}

void ModelCatalog::remove(const QString& providerId, const QString& model)
{
    const QString wanted = normalized(model);
    const auto removed = m_models.removeIf([&](const ModelInfo& m) {
        return m.providerId == providerId && normalized(m.model) == wanted;
    });
    if (removed > 0)
        touched();
}

bool ModelCatalog::setAssessment(const QString& providerId, const QString& model,
    const QString& tier, const QString& assessment, QString* error)
{
    if (!tier.isEmpty() && !modelTiers().contains(tier))
        return fail(error,
            tr("Unknown tier \"%1\"; use %2.").arg(tier, modelTiers().join(QStringLiteral(", "))));
    ModelInfo* m = find(providerId, model);
    if (!m) {
        ModelInfo added;
        added.providerId = providerId;
        added.model = model.trimmed();
        added.installed = false; // not seen at the provider yet
        m_models << added;
        m = &m_models.last();
    }
    if (!tier.isEmpty())
        m->tier = tier;
    m->assessment = assessment.trimmed().left(1000);
    touched();
    return true;
}

void ModelCatalog::mergeListed(const QString& providerId, const QStringList& models)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    QStringList listed;
    for (const QString& name : models) {
        if (name.trimmed().isEmpty())
            continue;
        listed << normalized(name);
        if (ModelInfo* m = find(providerId, name)) {
            m->installed = true;
            m->seenAt = now;
        } else {
            ModelInfo added;
            added.providerId = providerId;
            added.model = name.trimmed();
            added.seenAt = now;
            m_models << added;
        }
    }
    for (ModelInfo& m : m_models) {
        if (m.providerId == providerId && !listed.contains(normalized(m.model)))
            m.installed = false;
    }
    touched();
}

void ModelCatalog::mergeDetails(const QString& providerId, const QString& model,
    const QString& parameterSize, const QString& quantization, int contextTokens,
    ModelInfo::Tools tools)
{
    ModelInfo* m = find(providerId, model);
    if (!m)
        return;
    if (!parameterSize.isEmpty())
        m->parameterSize = parameterSize;
    if (!quantization.isEmpty())
        m->quantization = quantization;
    if (contextTokens > 0 && m->contextTokens == 0)
        m->contextTokens = contextTokens;
    if (tools != ModelInfo::Tools::Unknown && m->tools == ModelInfo::Tools::Unknown)
        m->tools = tools;
    touched();
}

void ModelCatalog::touched()
{
    if (!m_autoSave.isEmpty())
        save(m_autoSave);
    emit changed();
}

} // namespace thunderhead::core
