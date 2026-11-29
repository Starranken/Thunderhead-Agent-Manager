# Thunderhead Agent Manager

A desktop application (C++20, Qt 6) for directing teams of AI agents. A central managing agent,
**the Thunderhead**, plans work and assigns tasks to agents working in project rooms. Rooms are
connected by hallways where teams exchange data, and the whole system is shown as an animated
pixel-art world.

- Mix agents from different providers: Claude, ChatGPT, Gemini, Grok, Copilot, and local models
  through Ollama, as well as agent CLIs such as Claude Code.
- The Thunderhead decides assignments and permissions; the application enforces them and asks
  you before any real-world action.
- Secrets stay on your machine, in the operating system's credential store.

**Status:** design phase. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) and
[docs/ROADMAP.md](docs/ROADMAP.md).

Platforms: Windows and Linux first; macOS later.

## License

[Apache License 2.0](LICENSE).
