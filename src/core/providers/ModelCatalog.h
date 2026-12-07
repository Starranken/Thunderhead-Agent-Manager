#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>

namespace thunderhead::core {

class ProviderRegistry;
struct ProviderConfig;

// What is known about one model at one provider: enough for the Thunderhead
// to choose who does what, and for the app to price paid calls.
struct ModelInfo {
    enum class Tools { Unknown, Yes, No };

    QString providerId;
    QString model;

    // Set by you (Settings → Models). Prices decide spending checks, so the
    // Thunderhead can never change them.
    QString tier; // "small", "medium", "large" or "frontier"; empty = not rated
    double inputPerMTokUsd = -1.0; // price per million input tokens; -1 = unknown
    double outputPerMTokUsd = -1.0;
    int contextTokens = 0; // 0 = unknown
    Tools tools = Tools::Unknown; // can it call tools (agents need this)
    QString notes;

    // The Thunderhead's own assessment, from experience (rate_model).
    QString assessment;

    // Found out from the provider (Ollama reports these).
    QString parameterSize; // e.g. "14.8B"
    QString quantization; // e.g. "Q4_K_M"
    bool installed = true; // listed by the provider at the last check
    QDateTime seenAt; // UTC; last time the provider listed it

    bool hasPrice() const { return inputPerMTokUsd >= 0.0 && outputPerMTokUsd >= 0.0; }
    // Cost of a call with these token counts; 0 if the price is unknown.
    double costUsd(qint64 inputTokens, qint64 outputTokens) const;

    bool operator==(const ModelInfo&) const = default;
};

QString nameOf(ModelInfo::Tools tools);
bool fromName(const QString& name, ModelInfo::Tools* out);
// The tiers, smallest first.
const QStringList& modelTiers();

// The models the app knows about, across all providers, saved in
// <app data>/models.json. Models are added when providers list them, and by
// you; nothing here is secret.
class ModelCatalog : public QObject {
    Q_OBJECT
public:
    explicit ModelCatalog(QObject* parent = nullptr);

    static QString defaultPath(); // <app data>/models.json
    bool load(const QString& path, QString* error = nullptr); // missing file = empty
    bool save(const QString& path, QString* error = nullptr) const;
    // Saves to the last loaded path after each change (empty = never).
    void setAutoSavePath(const QString& path) { m_autoSave = path; }

    const QList<ModelInfo>& models() const { return m_models; }
    QList<ModelInfo> modelsOf(const QString& providerId) const;
    const ModelInfo* model(const QString& providerId, const QString& model) const;

    // The model an agent actually uses: its own, or its provider's default.
    static QString effectiveModel(const ProviderConfig& provider, const QString& agentModel);
    // The price of a model, for a provider that bills per use. Local and
    // subscription providers cost nothing; `known` is false when a paid
    // model has no price yet.
    double costUsd(const ProviderConfig& provider, const QString& model, qint64 inputTokens,
        qint64 outputTokens, bool* known = nullptr) const;

    // Adds or replaces an entry (your edits).
    void set(const ModelInfo& info);
    void remove(const QString& providerId, const QString& model);
    // The Thunderhead's notes and rating; nothing else.
    bool setAssessment(const QString& providerId, const QString& model, const QString& tier,
        const QString& assessment, QString* error = nullptr);
    // What a provider reported: listed models become known (and installed),
    // known ones it no longer lists are marked not installed.
    void mergeListed(const QString& providerId, const QStringList& models);
    // Details found for one model (Ollama: size, quantization, context, tools).
    void mergeDetails(const QString& providerId, const QString& model, const QString& parameterSize,
        const QString& quantization, int contextTokens, ModelInfo::Tools tools);

signals:
    void changed();

private:
    ModelInfo* find(const QString& providerId, const QString& model);
    void touched();

    QList<ModelInfo> m_models;
    QString m_autoSave;
};

} // namespace thunderhead::core
