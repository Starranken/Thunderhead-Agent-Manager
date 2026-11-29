#pragma once

#include <QHash>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>

namespace thunderhead::core {

// Where API keys and other secrets live: the operating system's credential
// store (Windows Credential Manager, the Secret Service on Linux, the macOS
// Keychain). Secrets never go into workspace files, settings or logs.
//
// The OS stores answer asynchronously (and may prompt to unlock), so every
// call reports back through a callback, on the main thread.
class SecretStore : public QObject {
    Q_OBJECT
public:
    using ReadCallback = std::function<void(bool ok, const QString& value, const QString& error)>;
    using DoneCallback = std::function<void(bool ok, const QString& error)>;

    using QObject::QObject;

    // False if no secure store is usable on this system; then nothing can be
    // stored (there is deliberately no plain-text fallback).
    virtual bool isAvailable() const = 0;
    virtual QString backendName() const = 0;

    virtual void readSecret(const QString& key, ReadCallback done) = 0;
    virtual void writeSecret(const QString& key, const QString& value, DoneCallback done) = 0;
    virtual void deleteSecret(const QString& key, DoneCallback done) = 0;

    // The OS store if this build has one, otherwise an unavailable store.
    static std::unique_ptr<SecretStore> createSystemStore(QObject* parent = nullptr);
};

// Keeps secrets in memory only. For tests, and nothing else.
class MemorySecretStore : public SecretStore {
    Q_OBJECT
public:
    using SecretStore::SecretStore;
    bool isAvailable() const override { return true; }
    QString backendName() const override { return QStringLiteral("memory (tests only)"); }
    void readSecret(const QString& key, ReadCallback done) override;
    void writeSecret(const QString& key, const QString& value, DoneCallback done) override;
    void deleteSecret(const QString& key, DoneCallback done) override;

    int count() const { return static_cast<int>(m_secrets.size()); }

private:
    QHash<QString, QString> m_secrets;
};

} // namespace thunderhead::core
