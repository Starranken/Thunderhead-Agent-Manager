# Contributing

Thanks for helping build Thunderhead. Start with [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md),
which explains how the pieces fit together, and [docs/ROADMAP.md](docs/ROADMAP.md) for what is
being worked on now.

## Ground rules

- **`src/core` never depends on the GUI.** It links QtCore (and later QtNetwork/QtSql) only, so
  it can run headless. GUI code talks to the core through its public interface and signals.
- **Every agent action goes through the permission enforcer.** No code path may let an agent
  touch files, run commands, or reach the network without it.
- **No secrets in files.** Credentials go through the secret store (OS keychain), never into
  settings, workspace files, logs, or tests.
- **Asynchronous I/O.** Use signal-driven `QProcess` and `QNetworkAccessManager`; don't block the
  event loop.

## Code style

- C++20, Qt 6. Format with the repository's `.clang-format`.
- Names: `PascalCase` types, `camelCase` functions and variables, `m_` prefix for members,
  `kConstant` for constants. Code lives in the `thunderhead::<module>` namespace.
- Prefer Qt types (`QString`, `QList`, `QJsonObject`) at module boundaries.
- New code builds without warnings. CI uses warnings-as-errors.

## Tests

- Each test is a Qt Test executable in `tests/`, registered in `tests/CMakeLists.txt` with
  `thunderhead_add_test`.
- GUI tests run with the `offscreen` platform, so they need no display.
- Run all tests with `ctest --preset <your preset>`.

## Pull requests

- One topic per pull request. Roadmap milestones are delivered as one or more pull requests.
- CI must pass on Windows and Linux.
- Contributions are licensed under the Apache License 2.0.
