#pragma once

#include "core/providers/ProviderRegistry.h"
#include "core/runtime/TaskRun.h"

#include <QPointer>
#include <QProcess>
#include <QTemporaryFile>

#include <memory>

namespace thunderhead::core {

class McpServer;
struct Agent;

// A task run on the Claude Code CLI, signed in with the user's own account
// (subscription). Claude Code runs its own tool loop, so the agent's
// permission profile is translated into Claude Code's own permission flags:
//
//  - the project folder is the working directory, plus --add-dir for each
//    allowed path; --permission-mode acceptEdits accepts edits there only;
//  - allowed commands and local git actions become Bash allow rules;
//  - git push, and web access unless hosts are allowed, are denied outright;
//  - only the app's MCP server is loaded (--strict-mcp-config), with a token
//    of the run's own, and nothing is saved to the user's Claude Code
//    session list (--no-session-persistence).
//
// Anything outside those rules goes to the app through the MCP server's
// "approve" tool (--permission-prompt-tool): the PermissionEnforcer decides,
// and asks you in the Approvals panel when needed. Without the server (it
// failed to start) such requests are refused.
//
// The run ends when Claude Code finishes; the agent is told to end with a
// "TASK COMPLETE:" or "TASK BLOCKED:" line, which decides the outcome.
class ClaudeCodeRun : public TaskRun {
    Q_OBJECT
public:
    ClaudeCodeRun(const RunSetup& setup, const ProviderConfig& provider, QObject* parent = nullptr);
    ~ClaudeCodeRun() override;

    void start() override;

    // Exposed for tests.
    // `mcpConfigFile` empty: no MCP server, so nothing can be asked.
    static QStringList buildArguments(const Agent& agent, const QString& projectDir,
        const QString& model, const QString& promptFile, const QString& mcpConfigFile = {});
    // Finds the CLI. On Windows a .cmd/.bat launcher is run through cmd.exe;
    // `wrapped` receives the program and arguments to actually start.
    static bool resolveCommand(const QString& command, const QStringList& args, QString* program,
        QStringList* wrapped, QString* error);
    // The environment for a Claude Code process: on a subscription without
    // API keys (they would be billed instead); long MCP tool calls allowed
    // (approvals wait for you); and never through a proxy to the local server.
    static QProcessEnvironment processEnvironment(BillingKind billing);
    // Reads the outcome from Claude Code's final message.
    static RunOutcome outcomeFrom(const QString& finalText, bool isError, QString* summary);

protected:
    void halt() override;

private:
    void onStdout();
    void handleEvent(const QJsonObject& event);
    void onFinished(int exitCode, QProcess::ExitStatus status);

    ProviderConfig m_provider;
    QPointer<QProcess> m_process;
    std::unique_ptr<QTemporaryFile> m_promptFile;
    std::unique_ptr<QTemporaryFile> m_mcpFile; // holds the run's token
    QPointer<McpServer> m_mcp;
    QString m_token;
    QByteArray m_buffer;
    QByteArray m_stderr;
    QString m_roomId;
    QString m_finalText;
    bool m_sawResult = false;
    bool m_resultIsError = false;
};

} // namespace thunderhead::core
