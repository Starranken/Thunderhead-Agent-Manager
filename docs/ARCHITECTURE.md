# Thunderhead Agent Manager — Architecture

Status: **Draft for review** · Applies to: v1 (MVP) and the design hooks needed for later versions.

## 1. What this is

Thunderhead is a desktop application (C++20, Qt 6 Widgets) for directing teams of AI agents.
A central managing agent, **the Thunderhead**, plans work and assigns tasks to agents. Agents
live in **rooms** (one room = one project = one team). Rooms are connected by **hallways**:
two-way data channels for messages, files, and agents moving between rooms.

The GUI shows this as a pixel-art world. The Thunderhead's room sits in the middle, project rooms
branch off it, data visibly moves along the hallways, and each agent is a character whose
animation shows what it is doing. Clicking an agent opens an inspector with its live activity.

### Design principles

1. **The Thunderhead decides; the application enforces.** The Thunderhead chooses assignments and
   permissions, but every agent action passes through a permission check in C++ code. A model's
   promise is never the only safeguard.
2. **The human approves real-world effects.** Spending money, pushing to remote services, sending
   messages, deleting files outside a project, and creating new teams all wait for your approval.
3. **Any provider, mixed freely.** Agents are backed by interchangeable providers: model APIs,
   local models, or existing agent CLIs.
4. **Memory stays small.** Projects keep a running summary (done, next, decisions), not full
   transcripts.
5. **Secrets stay on the machine.** Credentials live in the OS credential store and nowhere else.
6. **The core runs without the GUI.** The GUI is one client of the core, so remote access and an
   external API can be added later without a rewrite.

## 2. v1 scope

**In v1:**

- The world view: the Thunderhead's room, one example project room, a hallway, animated
  placeholder characters, a project board, and an agent inspector.
- The Thunderhead, running on **Claude Code** signed in to your subscription, driven in
  headless mode.
- A chat panel for talking to the Thunderhead.
- An example project: *"write and test a small Python script in a local folder."* The Thunderhead
  plans it, assigns tasks to worker agents, and reports back.
- Worker agents backed by Claude Code, **Ollama**, and **PolyStrata**. The two local servers share
  one OpenAI-compatible adapter.
- Permission enforcement, the approval queue, the spending ledger (central view plus per-provider
  view), and per-project memory.
- Saving and loading a workspace.
- Builds on Windows and Linux.

**After v1** (designed for now, built later): remote control (phone/web), the external API and
MCP endpoint, agents running on other machines, OpenAI/Gemini/Grok/Copilot adapters, browser and
image-generation tools, GitHub-repo and cloud project locations, OS-level sandboxing, and macOS.

## 3. System overview

```
┌──────────────────────────────── Thunderhead process ────────────────────────────────┐
│                                                                                     │
│  GUI (Qt Widgets)                         Core (no GUI dependency)                  │
│  ┌──────────────────────────┐            ┌───────────────────────────────────────┐  │
│  │ WorldView (QGraphicsView)│◄─signals───┤ Workspace                             │  │
│  │  RoomItem / HallwayItem  │            │  ├─ Projects (rooms)  ├─ Tasks/board   │  │
│  │  AgentSprite / Packets   │──commands─►│  ├─ Agents            ├─ Hallways      │  │
│  │ ProjectBoardWidget       │            │  ThunderheadController                │  │
│  │ AgentInspector           │            │  AgentRuntime (one per worker agent)  │  │
│  │ ThunderheadChat          │            │  MessageBus (hallway traffic)         │  │
│  │ ApprovalPanel            │            │  PermissionEnforcer ◄─ every action   │  │
│  │ SpendingView             │            │  ApprovalQueue                        │  │
│  │ Settings / Providers     │            │  SpendLedger      ProjectMemory       │  │
│  └──────────────────────────┘            │  SecretStore      Persistence         │  │
│                                          └──────┬───────────────┬────────────────┘  │
│                                                 │               │                   │
│                                  ┌──────────────▼──┐   ┌────────▼─────────────┐     │
│                                  │ Provider layer  │   │ Local MCP server     │     │
│                                  │ IProvider impls │   │ (127.0.0.1 + token)  │     │
│                                  └──┬──────────┬───┘   │ thunderhead tools,   │     │
│                                     │          │       │ approval hook        │     │
└─────────────────────────────────────┼──────────┼───────┴────────▲─────────────┴─────┘
                                      │          │                │ MCP calls
                     child process    │          │ HTTP           │
                ┌─────────────────────▼──┐   ┌───▼──────────┐     │
                │ Claude Code (headless) │───┼──────────────┼─────┘
                │ Thunderhead / workers  │   │ Ollama,      │
                └────────────────────────┘   │ PolyStrata   │
                                             └──────────────┘
```

The **core** is a static library (`thunderhead_core`) linked by the GUI executable and by the
tests. The GUI never touches providers or files directly; it sends commands to the core and
reacts to the core's signals. That boundary is where the later remote API attaches.

## 4. Domain model

| Entity | Key fields | Notes |
|---|---|---|
| **Workspace** | projects, hallways, agents, settings | One file per workspace; the app opens one at a time. |
| **Project / Room** | id, name, location, description, board, memory, layout position | One room = one project = one team. The Thunderhead's room is a special room with no project. |
| **ProjectLocation** | kind (`local` / `github` / `cloud`), path or URL | v1: `local` only. |
| **Agent** | id, name, role, provider binding, current room, state, permission profile, skill tags | Agents are workspace-wide and can move between rooms. |
| **Role** | name, system prompt, default tools | For example *coder*, *tester*, *reviewer*, *researcher*. |
| **Task** | id, project, title, description, assignee, status, result summary | Statuses: `backlog → todo → in_progress → review → done`, plus `blocked`. |
| **Hallway** | id, room A, room B, open/closed | Two-way. Rooms can branch off other rooms (no rooms inside rooms). |
| **HallwayEvent** | from, to, kind (`message` / `artifact` / `agent_transfer`), payload | Logged, shown to the Thunderhead, and animated. |
| **PermissionProfile** | allowed paths, commands, network hosts, git actions, spend limit, approval rules | Set by the Thunderhead; enforced by the app. |
| **ApprovalRequest** | requester, action, reason, estimated cost, status | Shown in the GUI; blocks the action until you decide. |
| **LedgerEntry** | provider, agent, project, tokens in/out, cost, or usage units | Feeds the spending views. |

**Agent states** drive the animations: `idle`, `walking`, `thinking`, `working` (running a
tool), `communicating`, `queued` (waiting for a busy provider), `waiting_approval`, `error`. They
are runtime-only and live in `core::ActivityMonitor`, together with each agent's recent output
(capped at 500 lines) and hallway traffic events. Agent runtimes (M4) and the message bus (M5)
report to it; the world view and the inspector listen. The Thunderhead's own state is reported
under the id `thunderhead`.

## 5. The Thunderhead

### 5.1 How it runs

The Thunderhead is a long-lived **Claude Code process in headless mode**, using your subscription
login. The app launches it with:

- `-p --input-format stream-json --output-format stream-json --verbose` — a persistent,
  bidirectional JSON event stream over stdin/stdout. The app writes user turns and reads
  assistant text, tool calls, and results.
- `--mcp-config <generated file>` and `--strict-mcp-config` — connects it **only** to the app's
  local MCP server (section 8), which exposes the management tools.
- `--allowedTools` limited to the Thunderhead's MCP tools plus read-only built-ins. It does not
  edit files or run commands itself; it delegates.
- `--permission-prompt-tool` set to the app's approval tool, so anything outside the allowed list
  is decided by the app, not answered automatically.
- `--append-system-prompt` containing the Thunderhead's charter (role, rules, approval policy).
- `--model` set to the most capable model your subscription offers, configurable in Settings.
- `--resume <session-id>` on restart, so the conversation continues across app launches.

The working directory is an app-managed folder (`<app data>/thunderhead/`) holding its charter and
generated config, not any project folder.

> **To verify:** this relies on driving your installed Claude Code CLI under your own login. The
> app ships no Anthropic credentials and offers no Claude login of its own. Before release, check
> Anthropic's current terms for Claude Code automation with a subscription. The provider layer
> also supports an API key, so switching is a settings change.

### 5.2 Management tools (exposed over MCP)

| Tool | What it does | Needs your approval |
|---|---|---|
| `list_workspace` | Rooms, agents, hallways, boards, recent events | — |
| `read_project_memory` / `update_project_memory` | Read or update a project's summary | — |
| `create_task` / `update_task` | Edit a project board | — |
| `assign_task` | Give a task to an agent (moves the agent to the room if needed) | — |
| `set_agent_permissions` | Set an agent's permission profile | Only if it widens access beyond the project |
| `create_agent` | Add an agent to an existing team with a role and provider | Yes if the provider costs money |
| `create_team` | Create a new room/project and hallway | **Always** |
| `move_agent` | Send an agent down a hallway to another room | — |
| `send_hallway_message` | Send a message or artifact between rooms | — |
| `veto_hallway_event` | Block or roll back a hallway transfer | — |
| `request_approval` | Ask you for permission for a real-world action | (it *is* the request) |
| `report_to_user` | Post a status update in the chat | — |

### 5.3 What wakes the Thunderhead

To avoid using up subscription limits, the Thunderhead is **driven by events, never polled**. It
receives a new turn only when:

- you send a chat message,
- a task finishes, fails, or becomes blocked,
- an agent asks it for help or hits a permission wall,
- an approval request it raised is answered, or
- it is given a notable hallway event (see 7.2).

Events that arrive close together are **batched** into one turn (debounced over a few seconds).

## 6. Worker agents

### 6.1 Provider layer

Every agent has a **provider binding**. All providers implement one interface:

```cpp
class IProvider : public QObject {
    Q_OBJECT
public:
    virtual ProviderInfo info() const = 0;            // name, kind, billing model
    virtual ProviderCaps caps() const = 0;            // tools? streaming? vision?
    virtual AgentSession* startSession(const SessionConfig&) = 0;
signals:
    void usageReported(const UsageRecord&);           // feeds the SpendLedger
};
```

There are two kinds of provider:

| Kind | Examples | Who runs the tool loop | How permissions are enforced |
|---|---|---|---|
| **CLI agent** | Claude Code (v1); later Codex CLI, Gemini CLI, Copilot CLI | The CLI's own harness | The CLI's allow/deny lists plus the app's approval hook (Claude Code). For CLIs without an equivalent hook, a restricted mode with more approvals. |
| **Model API** | Ollama and PolyStrata (v1, one OpenAI-compatible adapter); later Claude API, OpenAI, Gemini, Grok | The app's `AgentRuntime` | Every tool call goes through `PermissionEnforcer` before it runs. |

**Subscriptions vs. API keys.** A subscription is usable only through its vendor's official CLI,
so subscription-backed agents are CLI agents. API-key agents use the Model API kind. The spending
ledger records dollars for API keys, and usage (turns, tokens where reported, limit warnings) for
subscriptions.

### 6.2 AgentRuntime (model-API agents)

For an API-backed agent, the app runs the tool loop itself:

1. Build the context: role prompt, task, relevant project memory, and the permitted tools.
2. Send it to the provider; stream the reply into the inspector.
3. For each tool call: check `PermissionEnforcer` → allow, deny (the reason goes back to the
   model), or queue an approval → run it → return the result.
4. Repeat until the agent calls `complete_task(summary)` or `block_task(reason)`, or a limit is
   reached (turns, tokens, time, money).
5. Hand the summary to `ProjectMemory` and the board. The raw transcript is kept only in a
   capped in-memory buffer for the inspector.

### 6.3 Tool runtime (v1 tool set)

| Tool | Notes |
|---|---|
| `read_file`, `write_file`, `list_dir` | Paths resolved and confined to the agent's allowed roots |
| `run_command` | Runs in the project folder, with a timeout and output cap; checked against an allowlist; anything else needs approval |
| `git` (local actions only) | `status`, `diff`, `add`, `commit`, `branch`. **`push` always needs approval.** |
| `send_hallway_message` | Through the MessageBus |
| `complete_task`, `block_task`, `ask_thunderhead` | Task lifecycle |

Later: HTTP/API calls (host allowlist), a browser (Playwright or Qt WebEngine), image generation,
and remote git hosting.

### 6.4 Local models

Two local servers are supported in v1, both through one **OpenAI-compatible adapter**
(`/v1/chat/completions`). The same adapter later covers other compatible servers (LM Studio,
llama.cpp server) and cloud APIs that offer the same format.

| Server | Strength | Notes for the target machine (12 GB VRAM, 32 GB RAM) |
|---|---|---|
| **Ollama** | Many small and medium models that fit in VRAM; fast; native model listing (`/api/tags`) | Good for parallel, lighter worker tasks. 7–14B tool-calling models fit fully in 12 GB. |
| **PolyStrata** ([simplexai-labs/PolyStrata](https://github.com/simplexai-labs/PolyStrata), MIT) | Runs much larger mixture-of-experts GGUF models by splitting them between VRAM and system RAM; default port 8080 | 32 GB RAM is its minimum, so only its smallest model sizes fit. It answers **one request at a time** by default, so the app queues its agents' requests. It takes 1–3 minutes to load. |

**Routing.** Each local server is a provider with a **concurrency limit** (PolyStrata: 1 by
default). Agents bound to a busy provider wait in that provider's queue, and their character shows
`queued`. That lets the Thunderhead give hard tasks to a PolyStrata-backed agent and parallel,
lighter work to Ollama-backed agents.

**From PolyStrata's documentation:** its `/v1/chat/completions` endpoint supports tool calling and
streaming (SSE), and `"parallel"` defaults to 1. For Qwen3.8-Flash-Next with 32 GB of RAM, only the
"Coder" size fits (about 23 GB of experts in RAM). Running PolyStrata and a large Ollama model at
the same time will not fit on the target machine. Behaviour against a real PolyStrata server is
still to be confirmed.

### 6.5 Implementation (M4)

- `ChatProvider` / `ChatCall` (`src/core/providers`): a provider-neutral chat interface with a
  per-provider concurrency limit. Calls beyond the limit wait in a queue (the agent shows
  `queued`).
- `OpenAICompatibleProvider`: streams `/v1/chat/completions`, assembles tool calls from their
  fragments, reads `usage` when the server reports it, lists `/v1/models`, and allows 5 minutes of
  silence (local models load slowly).
- `ToolRuntime` (`src/core/tools`): `read_file`, `list_dir`, `write_file`, `run_command`, `git`,
  `complete_task`, `block_task`. Every call is checked by the `PermissionEnforcer`; calls that need
  approval wait in the `ApprovalQueue`. Further hardening:
  - writes into `.git` are refused;
  - git runs with hooks disabled, no pager, no editor and no terminal prompts;
  - git options that change the repository or config, write files elsewhere, or run external
    programs are refused;
  - commands run without a shell, with a 120 s timeout and a 64 KB output cap.
- `AgentRun`: the tool loop for Ollama, PolyStrata and other OpenAI-compatible servers, capped at 40
  turns and 2 reminders when the model only talks.
- `ClaudeCodeRun`: one `claude -p --output-format stream-json` process per task, with the task on
  stdin and the system prompt in a temporary file. The agent's profile becomes Claude Code's own
  permission flags:
  - `--permission-mode acceptEdits` in the project folder, plus `--add-dir` for allowed paths;
  - Bash allow rules for allowed commands and local git actions;
  - `git push`, `WebSearch` and (without allowed hosts) `WebFetch` are denied;
  - `--strict-mcp-config` and `--no-session-persistence`.

  Print mode cannot ask, so anything else is refused; routing it to the Approvals panel comes with
  the MCP server (M5). With subscription billing, `ANTHROPIC_API_KEY` is removed from the child's
  environment so the subscription is used. On Windows, an npm `.cmd` launcher is run through
  `cmd.exe` only if no argument contains a character `cmd.exe` would interpret.
- `RuntimeManager`: one run per agent. It moves the board (in progress → done or blocked, back to
  to-do when stopped), records usage in the ledger, stops every run on pause, and refuses to
  start without a project folder, with a disabled or unknown provider, or with pay-per-use API
  keys (after v1).
- GUI:
  - board cards: Run with / Stop;
  - rooms: Set Project Folder;
  - agents: Stop Working;
  - Settings → Providers: Test Connection.

## 7. Hallways and the message bus

### 7.1 Traffic

The `MessageBus` carries every `HallwayEvent`. Each event is:

1. checked by `PermissionEnforcer` (is this agent allowed to send to that room?),
2. delivered at once to the receiving room's agents,
3. logged and emitted to the GUI, which animates a packet along the hallway, and
4. shown to the Thunderhead, which can veto it.

This is option **(b)**: teams talk directly, and the Thunderhead sees everything and can veto.

### 7.2 Keeping the Thunderhead's view affordable

Showing the Thunderhead every message would use up its budget. Instead:

- agent transfers and file transfers are reported individually;
- ordinary messages are rolled into a short digest included in its next turn;
- a veto blocks pending transfers and rolls back files where possible (artifact transfers are
  staged before they are committed into the destination project).

## 8. The local MCP server

The core embeds a small **MCP server over Streamable HTTP** (Qt `QHttpServer`), bound to
`127.0.0.1` on a random port, protected by a bearer token generated at each launch. Claude Code
processes connect to it through the generated `--mcp-config`. It serves:

- the Thunderhead's management tools (5.2),
- the hallway and task tools for CLI-based workers, and
- the **approval tool** used as Claude Code's `--permission-prompt-tool`. Every Claude Code
  action outside its allowed list arrives here, is checked by `PermissionEnforcer`, and is
  allowed, denied, or sent to you.

The same server later becomes the external MCP endpoint (section 12), with real authentication
and off by default.

## 9. Security model

| Concern | v1 approach |
|---|---|
| **Secrets** | OS credential store via **QtKeychain** (Windows Credential Manager, Linux Secret Service). Workspace files hold only references. |
| **File access** | Each agent has allowed roots (its project folder by default). Paths are canonicalised and symlinks resolved before checking. |
| **Commands** | Allowlist per profile. Since a shell command can do anything, commands not on the list **always need approval**; v1 does not claim to sandbox them. |
| **Network** | Model-API agents have no network tool in v1. CLI agents follow their CLI's settings plus the approval hook. |
| **Real-world actions** | Spending money, `git push` or any remote write, sending messages/email, deleting outside a project, creating a team → `ApprovalQueue`. |
| **Spending** | A daily limit per agent (local midnight to midnight; $0 by default, so any paid call asks first); a global pause button stops every agent. |
| **Local server** | Bound to localhost, random port, token per launch. |
| **Untrusted content** | Text from files, web pages, and other agents is treated as data. The charter tells the Thunderhead never to widen permissions because content asks it to; the enforcer blocks it either way. |

**Implemented in M3** (`src/core/safety`, `spending`, `secrets`, `providers`):

- `PermissionEnforcer::check(action)` returns Allow, Deny or NeedsApproval with a reason. Paths
  are made absolute, `..` is removed, and symlinks are resolved for the part that exists before
  the inside-a-root check, so neither `../` nor a symlink can escape. A root is matched on whole
  path components (`/p/project-evil` is not inside `/p/project`).
- Commands must be bare program names (`pytest`, not `./pytest`), run inside the agent's folders.
- `git push` always asks, whatever the profile says. "Always Allow" can remember commands,
  folders, hosts and local git actions, but never push, spending, new teams or outside messages.
- The Thunderhead itself may not touch files, commands or the network; it delegates.
- Changing a profile (`checkProfileChange`) asks whenever it widens access beyond the agent's
  own project folder.
- `ApprovalQueue` never times out or approves by default. Requests from a closed workspace are
  cancelled, so no runtime waits forever.
- API keys go to the OS store through QtKeychain with the insecure plain-text fallback disabled.
  `providers.json` records only whether a key exists.

**Later:** OS-level sandboxing (Linux bubblewrap or namespaces; Windows job objects or
AppContainer), and authenticated, TLS-protected remote access.

## 10. Memory and persistence

### 10.1 Project memory

Each project keeps `memory.md`, capped at a configurable size (default ~8 KB):

```markdown
# <Project name>
## Goal
## Current state          ← what exists now
## Done (recent)          ← one line per finished task, oldest pruned or condensed
## Next                   ← what still needs to happen
## Decisions & constraints
```

It is updated when a task finishes (from the agent's summary) and condensed by the Thunderhead
when it nears the cap. Full transcripts are **not** stored. The inspector keeps a capped
in-memory buffer per agent, with an optional rolling debug log you can turn on for
troubleshooting.

### 10.2 Storage layout

```
<app data>/                        (QStandardPaths::AppDataLocation)
├── providers.json                 provider list (no secrets; keys are in the OS store)
├── workspaces/<name>/
│   ├── workspace.json             rooms, hallways, agents, roles, layout
│   ├── ledger.sqlite              spending ledger + capped event log
│   └── projects/<project-id>/
│       ├── memory.md
│       └── board.json
└── thunderhead/                   Thunderhead's working dir, charter, generated MCP config
```

Project memory is kept in app data rather than inside the project folder, so a GitHub-repo
project is not polluted with app files. Exporting it into the project is an option.

Details (implemented in M1, `src/core/persistence/WorkspaceStore`):

- A workspace folder can live anywhere; `<app data>/workspaces/` is only the default. The app
  reopens the last workspace on start, and creates "My Workspace" on first run.
- Every file is written atomically (temporary file, then rename). `workspace.json` is written
  last, so an interrupted save leaves the previous one intact.
- Each file carries a `formatVersion`. A file from a newer app version is refused with a clear
  message rather than half-read.
- Ids are limited to `[A-Za-z0-9_-]`, 1–64 characters, because room ids become folder names. A
  file with an id such as `../x` is rejected.
- Folders of rooms that were removed are never deleted automatically; they are ignored on load.
- `memory.md` is created once from a template and never overwritten by saving. Only its writers
  (the Thunderhead, from M5) change it.

## 11. GUI

| Component | Qt building blocks | Purpose |
|---|---|---|
| `MainWindow` | `QMainWindow` with dock widgets | Layout: world in the centre, docks around it |
| `WorldView` | `QGraphicsView` | Pan by dragging empty space, stepped zoom with the wheel, nearest-neighbour scaling for crisp pixels |
| `WorldScene` | `QGraphicsScene` | Keeps one item per room, hallway and agent in step with the workspace and the activity monitor; runs the ~30 fps animation clock; right-click menus |
| `RoomItem` | `QGraphicsObject` | Tiled floor, walls with doorways, name plate, the project board with a sticky note per task; drag to move (snaps to tiles, saved to the model) |
| `HallwayItem` | `QGraphicsObject` | L-shaped corridor between doors; packets travel along it (coloured by kind); closed hallways show a barrier and carry nothing; optional ambient traffic |
| `AgentSprite` | `QGraphicsObject` | One animation per state; walks the hallway route when it changes rooms; selection highlight; click to inspect |
| `ThunderheadSprite` | `QGraphicsObject` | The Thunderhead as a storm cloud over its console in the central room; lightning while busy, alerts when it needs you; click to open its chat |
| `ProjectBoardWidget` | dock | Kanban columns for the selected project; add, edit, move and assign tasks |
| `AgentInspector` | dock | Name, state and detail, role, provider and model, room, tasks, permissions, skills, live output |
| `DebugPanel` | dock (hidden; View → Debug) | Drives the world without AI: set states, move agents, send packets, append output, add agents, demo mode |
| `ThunderheadChat` | dock | Chat with the Thunderhead, with inline approval cards (M5) |
| `ApprovalPanel` | dock | A card per pending request (Approve, Always Allow where possible, Deny) and recent decisions; the taskbar entry flashes on a new request |
| `SpendingView` | dock | Total for a period, split by billing (API dollars, subscription and local usage), with tables per provider, project and agent |
| `ProviderSettingsDialog` | dialog (Settings → Providers) | Add, edit and remove providers; save or remove API keys in the OS store |
| Pause All Agents | toolbar action (Ctrl+Shift+P) | Denies every action until resumed; a red banner over the world and in the status bar |

**Editing the world.** Right-click empty space to create a project room (it is connected to the
Thunderhead's room); right-click a room to rename it, edit its goal, connect it to another room,
open its board or delete it; right-click a hallway to open, close or delete it; right-click an
agent to inspect it or send it to another room.

**Assets.** Placeholder art is generated in code (`gui/world/PixelArt`): 16×24 character sprites
with 2–4 frames per state, tinted by role. Everything draws through two functions
(`agentAnimation`, `roleColor`), so real sprite sheets can replace them later without touching
the items.

**Threading.** The GUI and core share the main event loop. All I/O (QProcess, network) is
asynchronous and signal-driven, so no worker threads are needed in v1. CPU-heavy work, if any
appears, moves to `QThreadPool`. Signals cross into the GUI as queued connections, so the core
can move to its own thread later without API changes.

## 12. Designed for later

- **Remote control and API:** a `RemoteGateway` exposing the core's command/event interface over
  authenticated WebSocket + REST, plus a web or mobile client. Off by default; token or
  certificate authentication; optional LAN-only mode.
- **External MCP endpoint:** the local MCP server, published with authentication, so outside
  tools can call individual agents or the Thunderhead.
- **Remote agents:** a headless `thunderhead-node` binary that runs agent sessions on another
  machine and reports to the main app over the same gateway.
- **More providers:** adapters for the OpenAI, Gemini, and xAI APIs, plus the Codex, Gemini, and
  Copilot CLIs, all behind `IProvider`.
- **Project locations:** GitHub (clone, branch, PR through the git tools and approvals) and cloud
  storage.
- **Agent skill tracking:** per-agent results by task type, so the Thunderhead can pick the best
  agent or provider for a job.

## 13. Build, dependencies and repository layout

- **Language/build:** C++20, CMake ≥ 3.28, presets for Windows (MSVC) and Linux (GCC/Clang).
- **Qt 6.8 LTS (LGPL)**, the supported version; 6.4+ also builds (Ubuntu 24.04 packages). Modules:
  Core, Gui, Widgets, Network, HttpServer, Sql, Test. Linked dynamically, which satisfies the LGPL
  for an Apache-2.0 application. (If a later milestone needs a feature newer than 6.4, the
  minimum rises and this note changes.)
- **QtKeychain** 0.15.0 (BSD-3): fetched with CMake `FetchContent`, pinned to its release commit, built static, not installed. Needs `libsecret` on Linux.
- **QtSql with SQLite** for the spending ledger (part of Qt).
- **No other required dependencies in v1.** JSON uses `QJsonDocument`; SQLite comes through QtSql.
- **CI:** GitHub Actions building and testing on `windows-latest` and `ubuntu-latest`.
- **Packaging (later):** `windeployqt` + an installer for Windows; AppImage for Linux.

```
Thunderhead-Agent-Manager/
├── CMakeLists.txt, CMakePresets.json
├── LICENSE, README.md, CONTRIBUTING.md
├── docs/                    ARCHITECTURE.md, ROADMAP.md
├── src/
│   ├── core/                domain model, bus, enforcer, approvals, ledger, memory, persistence
│   ├── providers/           IProvider + claude_code/, ollama/
│   ├── tools/               tool runtime (fs, command, git, hallway, task)
│   ├── mcp/                 local MCP server
│   ├── gui/                 main window, world view, docks, dialogs
│   └── app/                 main.cpp, wiring
├── assets/                  placeholder sprites, atlas JSON, Thunderhead charter
└── tests/                   Qt Test unit tests (core, enforcer, providers with fakes)
```

## 14. Decisions and open questions

Decided: Qt 6.8 LTS, MSVC 2022 on Windows, Apache-2.0, Qt Widgets, the Thunderhead on Claude Code
with a subscription, and Ollama plus PolyStrata for local models (target machine: 12 GB VRAM,
32 GB RAM).

Open:

1. **Which Ollama models** to use for workers (decided in M4, after testing tool calling on the
   target machine).
2. **Which PolyStrata model**, given the 32 GB RAM limit, and whether it supports tool calling
   (M4).
