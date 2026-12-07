# Thunderhead Agent Manager — Roadmap

v1 is done when: **the GUI works, the Thunderhead works, and the example project (write and test a
small Python script in a local folder) is completed by agents from a request in the chat.**

Each milestone ends in a working, testable state and is delivered as its own pull request for
review.

## v1 milestones

### M0 — Project skeleton (done)
- CMake project, presets for Windows (MSVC) and Linux, Qt 6 found and linked.
- Empty `MainWindow` with dock placeholders.
- `thunderhead_core` library and a Qt Test target with one passing test.
- GitHub Actions CI building and testing on Windows and Linux.
- Apache-2.0 license, README with build instructions, CONTRIBUTING.

**Done when:** CI is green on both OSes and the window opens.

### M1 — Domain model and persistence (done)
- Workspace, Project/Room, Agent, Role, Task, Hallway, PermissionProfile.
- Save and load `workspace.json`; board files; project `memory.md`.
- Unit tests for round-tripping and validation.

**Done when:** a workspace with rooms, agents, and tasks survives save → restart → load.

### M2 — The world view (done)
- Pixel-art scene: the Thunderhead's room, project rooms, hallways, generated placeholder sprites.
- Agent sprites with state animations; walking along hallways between rooms.
- Data packets moving along hallways.
- Pan, zoom, drag rooms; click an agent → inspector; click the board → project board.
- A debug panel to fake events (change states, send packets), so the GUI can be tested without
  any AI.

**Done when:** the world reflects the model live and every animation can be triggered from the
debug panel.

Also delivered in M2: the Thunderhead drawn in its room, doorways, right-click menus to create and
edit rooms and hallways, and an editable project board.

### M3 — Safety core (done)
- `PermissionEnforcer` (paths, commands, git actions, spend limits).
- `ApprovalQueue` + approval UI (panel and inline chat cards).
- `SpendLedger` (SQLite) + spending view (central, plus per provider/project/agent).
- `SecretStore` on QtKeychain + provider settings dialog.
- Global pause button.

**Done when:** unit tests cover allow/deny/approve paths, and approvals can be made in the GUI.

Delivered: `PermissionEnforcer` (with path resolution against `..` and symlinks), `ApprovalQueue`
with "Always Allow", `SpendLedger` in SQLite, `ProviderRegistry` (Settings → Providers),
`SecretStore` on QtKeychain with no plain-text fallback, and Pause All Agents. The debug panel can
fake approval requests and model calls.

### M4 — Providers and tools (done)
- `IProvider` interface.
- **OpenAI-compatible** adapter for **Ollama** and **PolyStrata**: streaming chat, tool calling,
  per-provider concurrency limits and request queue, Ollama model listing. Verify PolyStrata's
  tool calling and streaming on the target machine.
- **Claude Code** adapter: headless stream-json process management, session resume, usage
  reporting.
- Tool runtime: file tools, `run_command`, local git, task and hallway tools, all through the
  enforcer.
- `AgentRuntime` tool loop for API-backed agents; inspector shows live output.

**Done when:** a single agent in a room can complete a hand-written task with either provider,
and the inspector shows it working.

Status: built and tested against a scripted fake server and a fake Claude Code CLI on Windows and
Linux, and confirmed on the target machine: an agent completed tasks on both PolyStrata and Claude
Code.

### M5 — The Thunderhead (done)
- Local MCP server (localhost, token) with the management tools and the approval hook.
- Thunderhead process (Claude Code + charter + MCP config + resume).
- Chat panel; event-driven wake-ups with batching.
- `MessageBus` with Thunderhead visibility and veto.
- Project memory updates on task completion; condensing near the cap.

**Done when:** you can ask the Thunderhead in chat to do something, and it creates tasks, assigns
agents, and reports back.

Delivered: the local MCP server (a token per process) with 17 management tools, the Thunderhead
as a resumable Claude Code session with no tools of its own beyond them, the chat panel with
inline approval cards, wake-ups on task results and agents' questions (batched), the message bus
with digest and veto, project memory updated from finished tasks, and Claude Code agents'
permission prompts routed to the Approvals panel. Tested end to end with a stand-in for Claude
Code that calls the real MCP server. To check on the target machine: the Thunderhead on your
subscription, and a Claude Code agent's permission prompt.

### M5.5 — Model routing (done)
The Thunderhead orchestrates; the work goes to the smallest model that can do it.

- Agents on API keys: keys loaded from the OS store into their providers, a daily budget per
  provider and per agent set by you (spending within it needs no approval; beyond it asks), and
  cost recorded per call from a price table.
- Providers for the user's keys: Gemini, AIML API, Hyperbolic, NVIDIA NIM, Z.ai and Mistral
  (most offer OpenAI-compatible endpoints; check each one's tool calling and streaming), and
  Puter (to investigate: it is mainly a browser SDK).
- `list_models` for the Thunderhead, and a model catalog: local or paid, price, context size,
  tool calling, speed. Filled in automatically where providers report it, editable by you.
- Results per model and agent (completed, blocked, failed, turns, cost), shown to the
  Thunderhead so it learns which models suit which tasks.
- Task dependencies, so the app starts the next task in a chain itself and wakes the Thunderhead
  only when a step fails or the chain is done.
- The Thunderhead can define roles and custom agents (its own prompts and tool sets).
- Charter: smallest capable model first; move up to a stronger one only when a task comes back
  blocked or failed.
- Local models checked before use: before the Thunderhead's first turn in a session, and before
  any task starts on an agent whose provider is local (Ollama, PolyStrata), the app checks that
  the server answers and that the agent's model is installed. Results are cached briefly and
  shown in `list_workspace`, with a `check_providers` tool to recheck. An unreachable server
  stops the task from starting (no failed agent run), and the Thunderhead is told why so it can
  pick another agent or ask you to start the server. A server still loading a model (PolyStrata
  takes minutes) is reported as loading, not down.

**Done when:** the Thunderhead picks models from the catalog and their track record, most tasks
run on small or cheap models, paid usage stays within the budgets you set, and no task starts on
a local model that cannot be reached.

Delivered: agents on API keys (keys read from the keychain, per-call budget checks, costs priced
from the catalog), presets for Gemini, Mistral, NVIDIA NIM, Hyperbolic, AIML API and Z.ai,
Settings → Models, run records and track records, `list_models`, `rate_model`,
`check_providers`, `create_role`/`update_role`, chains that run without waking the Thunderhead,
model-server checks before every start and before its first turn, and the new charter. Puter is
not included: it is mainly a browser SDK, and an HTTP API for desktop apps could not be confirmed
(the provider documentation could not be reached from the build environment either; the
presets' addresses are worth a Test Connection).

### M6 — Example project and polish
- Built-in example: "write and test a small Python script in a local folder".
- End-to-end run: chat request → Thunderhead plan → asks approval to create the team → agents
  write code and run tests → board reaches *done* → memory summary written → the Thunderhead
  reports.
- Bug fixing, first-run setup wizard (detect Claude Code and Ollama), docs.

**Done when:** the end-to-end run works on Windows and Linux. **This is v1.**

## After v1 (rough order, to be re-planned at v1)

1. More providers: Claude API (key), OpenAI, Gemini, Grok; Codex, Gemini, and Copilot CLIs.
2. Project locations: GitHub repos and cloud storage.
3. Remote control gateway (WebSocket/REST) and a web client.
4. External MCP endpoint for outside tools.
5. Browser, HTTP, and image-generation tools.
6. OS-level sandboxing for commands.
7. Remote agent nodes.
8. Agent skill tracking for smarter assignments.
9. macOS support.
10. Real pixel art.
