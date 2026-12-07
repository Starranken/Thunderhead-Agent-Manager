# Thunderhead Agent Manager

A desktop application (C++20, Qt 6) for directing teams of AI agents. A central managing agent,
**the Thunderhead**, plans work and assigns tasks to agents working in project rooms. Rooms are
connected by hallways where teams exchange data, and the whole system is shown as an animated
pixel-art world.

- Mix agents from different providers: Claude, ChatGPT, Gemini, Grok, Copilot, and local models
  through Ollama or PolyStrata, as well as agent CLIs such as Claude Code.
- The Thunderhead decides assignments and permissions; the application enforces them and asks
  you before any real-world action.
- Secrets stay on your machine, in the operating system's credential store.

**Status:** early development. M0–M5.5 are done: the skeleton, the data model and saving, the
pixel-art world, the safety core (permissions, approvals, spending, secure API keys), agents
working on tasks with Ollama, PolyStrata, Claude Code and paid APIs on your keys, the
Thunderhead itself, which you talk to in its chat, and model routing (it gives each task the
smallest model that can do it, within budgets you set). M6 (the example project end to end, and
a setup wizard) completes v1. See
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) and [docs/ROADMAP.md](docs/ROADMAP.md).

**Talking to the Thunderhead.** It runs on [Claude Code](https://code.claude.com) with your own
subscription, so install Claude Code and sign in first (`claude`, then `/login`). Then write to it
in the Thunderhead panel. It plans the work, creates tasks on the project boards, gives them to
agents and reports back when they finish. New teams, project folders and wider permissions wait
for your approval, as cards in the chat and in the Approvals panel.

Platforms: Windows and Linux first; macOS later.

## Building

Requirements:

- CMake 3.28 or newer, and Ninja (Visual Studio 2022 includes both)
- A C++20 compiler: MSVC 2022 on Windows, GCC 11+ or Clang 14+ on Linux
- Git and internet access on the first configure: CMake downloads
  [QtKeychain](https://github.com/frankosterfeld/qtkeychain) (BSD-3), which stores API keys in the
  system's credential store. On Linux it needs `libsecret` (package `libsecret-1-dev`).
- Qt 6.8 LTS (recommended). Qt 6.4 or newer also builds, which is what Ubuntu 24.04 ships.

### Windows

1. Install **Visual Studio 2022** (Community is fine) with the *Desktop development with C++*
   workload. It includes CMake and Ninja.
2. Install **Qt 6.8** with the [Qt Online Installer](https://www.qt.io/download-qt-installer-oss).
   Under *Qt 6.8.x*, select **MSVC 2022 64-bit**. Qt Creator is optional.
3. Open **x64 Native Tools Command Prompt for VS 2022**, go to the repository folder, and run
   these one after another (adjust the Qt path to where you installed it):

```bash
set CMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64
```

```bash
cmake --preset windows-debug
```

```bash
cmake --build --preset windows-debug
```

```bash
ctest --preset windows-debug
```

To run the app from the build folder, Qt's `bin` folder must be on `PATH`. Alternatively, create
a self-contained folder that runs anywhere (the prefix must be an absolute path):

```bash
cmake --install build/windows-debug --prefix "%CD%\dist\Thunderhead"
```

You can also open the folder in Visual Studio or open `CMakeLists.txt` in Qt Creator; both
understand the presets.

### Linux

With Ubuntu's packages (Qt 6.4):

```bash
sudo apt install build-essential cmake ninja-build git qt6-base-dev qt6-base-dev-tools libqt6sql6-sqlite libsecret-1-dev libgl1-mesa-dev
```

Or install Qt 6.8 with the Qt Online Installer and point CMake at it:

```bash
export CMAKE_PREFIX_PATH=~/Qt/6.8.3/gcc_64
```

Then configure, build, test, and run:

```bash
cmake --preset linux-debug
```

```bash
cmake --build --preset linux-debug
```

```bash
ctest --preset linux-debug
```

```bash
./build/linux-debug/src/app/Thunderhead
```

### Prebuilt Windows builds

Every CI run uploads a ready-to-run Windows build as the `Thunderhead-windows-x64` artifact on its
GitHub Actions page.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

[Apache License 2.0](LICENSE).
