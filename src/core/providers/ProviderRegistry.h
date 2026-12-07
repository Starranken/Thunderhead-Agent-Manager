#pragma once

#include "core/spending/SpendLedger.h"

#include <QList>
#include <QObject>
#include <QString>

namespace thunderhead::core {

// How the app talks to a provider (adapters arrive in M4).
enum class ProviderKind {
    ClaudeCode, // the Claude Code CLI, signed in with the user's account
    OpenAICompatible, // /v1/chat/completions: Ollama, PolyStrata, OpenAI, xAI, ...
    AnthropicApi, // the Claude API with an API key
    GeminiApi, // the Gemini API with an API key
};

QString nameOf(ProviderKind kind);
bool fromName(const QString& name, ProviderKind* out);
QString displayName(ProviderKind kind);

struct ProviderConfig {
    QString id; // e.g. "ollama"; agents refer to providers by this id
    QString displayName;
    ProviderKind kind = ProviderKind::OpenAICompatible;
    BillingKind billing = BillingKind::Local;
    QString baseUrl; // OpenAI-compatible and API providers
    QString defaultModel;
    int maxConcurrent = 1; // requests at once; PolyStrata handles 1
    bool enabled = true;
    // Whether an API key has been saved in the OS keychain. The key itself is
    // never stored here and never read back except to make requests.
    bool hasStoredKey = false;
    // Paid usage per day (local time) through this provider that agents may
    // spend without asking; 0 = every paid call asks. Set by you, never by
    // the Thunderhead.
    double dailyBudgetUsd = 0.0;

    bool needsApiKey() const { return billing == BillingKind::ApiKey; }
    // The keychain entry name for this provider's key.
    QString secretKey() const { return QStringLiteral("provider/%1/api-key").arg(id); }

    bool operator==(const ProviderConfig&) const = default;
};

// The providers this app knows about, saved in <app data>/providers.json.
// Contains no secrets.
class ProviderRegistry : public QObject {
    Q_OBJECT
public:
    explicit ProviderRegistry(QObject* parent = nullptr);

    // The starting list: Claude Code (subscription), Ollama and PolyStrata (local).
    static QList<ProviderConfig> defaults();
    static QString defaultPath(); // <app data>/providers.json
    // Ready-made settings for services you may have keys for (Gemini, Mistral,
    // ...): pick one in Settings → Providers → Add and save your key.
    static QList<ProviderConfig> presets();

    // Loads from a file; a missing file gives the defaults.
    bool load(const QString& path, QString* error = nullptr);
    bool save(const QString& path, QString* error = nullptr) const;

    const QList<ProviderConfig>& providers() const { return m_providers; }
    const ProviderConfig* provider(const QString& id) const;
    QString displayNameFor(const QString& id) const; // falls back to the id

    bool add(const ProviderConfig& config, QString* error = nullptr);
    bool update(const ProviderConfig& config, QString* error = nullptr);
    bool remove(const QString& id, QString* error = nullptr);
    void setProviders(const QList<ProviderConfig>& providers);

    // Empty if valid; otherwise why not. `isNew` also checks the id is unused.
    QString validate(const ProviderConfig& config, bool isNew) const;

signals:
    void changed();

private:
    QList<ProviderConfig> m_providers;
};

} // namespace thunderhead::core
