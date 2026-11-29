#pragma once

#include <QString>

#include <memory>

namespace thunderhead::core {

class Workspace;

// A small, ready-made workspace: the Thunderhead room, one project room for
// the v1 example ("write and test a small Python script"), a research room
// branching off it, a few agents and a starting board. Used by
// File → New Example Workspace, by tests, and later by the M2 world view.
std::unique_ptr<Workspace> createExampleWorkspace(const QString& name);

} // namespace thunderhead::core
