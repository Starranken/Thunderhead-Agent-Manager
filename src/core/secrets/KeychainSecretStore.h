#pragma once

#include "core/secrets/SecretStore.h"

namespace thunderhead::core {

// The OS credential store, through QtKeychain. Built only when the project is
// configured with THUNDERHEAD_USE_QTKEYCHAIN (the default).
class KeychainSecretStore : public SecretStore {
    Q_OBJECT
public:
    explicit KeychainSecretStore(QObject* parent = nullptr);

    bool isAvailable() const override;
    QString backendName() const override;
    void readSecret(const QString& key, ReadCallback done) override;
    void writeSecret(const QString& key, const QString& value, DoneCallback done) override;
    void deleteSecret(const QString& key, DoneCallback done) override;

    // The service name entries are filed under in the OS store. Entry names
    // are "<service name>/<key>", e.g. in Windows Credential Manager:
    // "Thunderhead Agent Manager/provider/openai/api-key".
    static QString serviceName();
};

} // namespace thunderhead::core
