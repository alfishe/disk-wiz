# DiskWiz

**Where did the disk space go in the last hour, day or week, who took it, and with what kind of data.**
For people, in a window. For AI agents, over MCP, in one call.

![What took the space](assets/what-took-the-space.png)

*The first screen of the window. All pictures here show a made-up disk.*

A disk analyzer shows what is large. That does not help when a disk fills up overnight: the largest folders are the
same as a month ago, and what filled the disk is fifty thousand small files in places nobody looks at. Package caches,
`node_modules`, build trees, downloaded models, container images, test data in a temporary folder, logs. Builds, test
runs and coding agents leave them behind every day.

DiskWiz answers the question about the **change**:

- **What is new** in a period (last hour, 6 hours, since yesterday, 7 days, 30 days, a year, since a date): how much,
  in how many files, and when it appeared.
- **Who**: the application the data belongs to (Ollama, Docker, Chrome, Xcode, npm, Steam and many more), told by
  where a file lies and what it is called.
- **What**: the kind of data (caches and logs, builds and packages, AI models, containers and VMs, photos, video and
  so on), and whether a program would make it again.
- **Where**: folders that became large *because of many small files*, at any depth. This is what caches and build
  leftovers look like, and no list of the largest files shows them.
- **What grew and what was deleted** between two days, if you let it keep the sizes every day.
- **What a scan cannot see**, by name: the trash, swap, local snapshots, room reserved for growing files, folders that
  could not be read, with what would open them. The sums are not silently short.

It runs on **macOS, Linux and Windows** with a scanner of its own for each (the NTFS file table on Windows, fast
walkers on macOS and Linux), and brings an earlier scan up to date from the change journal of the system (FSEvents,
the USN journal) instead of reading the disk again.

## From the sum down to the file

**Open a folder, and the next one.** Every level says how much is new in it and how much changed. The panel below tells
in words what the selected row is, where most of it lies and what happened to it.

![Folders opened level by level, and what the selected one is](assets/folders.png)

**Insights** sort the whole disk by kind of data, age, extension and size, with a treemap below, and list
the folders that could not be read with what would open them. The
right button on a tile leads to its place in the tree or to the list of its files.

![Insights: by category, age, extension and size](assets/insights.png)

**Click a row, and its files are listed**, the largest first. The list is a search that you can go on typing:
`>=1gb age>1y`, `*.gguf`, `cat:caches`. One more click shows a file in Finder or Explorer.

![The files behind a row of the insights](assets/insight-files.png)

## For AI agents

An agent that filled the disk can find out what it left behind. DiskWiz comes with an MCP server; everything the
window shows can be asked for.

```json
{"mcpServers": {"diskwiz": {"command": "/path/to/wtng-mcp-bridge"}}}
```

With Claude Code: `claude mcp add diskwiz -- /path/to/wtng-mcp-bridge`

`wtng-mcp-bridge` and `wtng-cli` are in the CLI archive of a [release](../../releases); keep them in one folder.
The bridge starts the server (`wtng-cli serve`) when it is needed, and the server exits half an hour after the last
question.

- **Two tools** only, `search` and `invoke`, so the agent's context stays small. `search` finds an operation,
  `invoke` calls it.
- **One call for one question.** "What filled the disk since yesterday, and who?" is one `invoke` of `getSpent`. A
  path that was never scanned is scanned when asked about; a question about a period brings an old snapshot up to
  date by itself.
- **Answers that agree.** All operations read one snapshot. Every answer has `notes` that say what could not be
  read and how old the snapshot is, so the agent does not have to check with a second call.
- The server tells the agent how to use it when it connects; no prompt is needed.

| The question | Operation |
|---|---|
| How full are the disks | `listVolumes` |
| What takes the space in a folder | `getSummary` |
| The largest files or folders, at any depth | `getTop` |
| What kind of data, which programs | `getCategories`, `getUnnamed` |
| What filled the disk lately, and who | `getSpent`, `getRecent` |
| What was deleted, what grew or shrank | `getGrowth` |
| What is this file or folder, can it be made again | `getAbout` |
| How much is old, huge or of one file type | `getInsights` |
| Find files by name, size, age, kind, program | `findFiles` with `*.iso >1g added<6h cat:caches app:docker from:github.com` |
| Why the sums are less than the disk has used | `getDisk`, `getTrash`, `getUnreadable` |

The same API is plain HTTP and WebSocket with an OpenAPI description, on `127.0.0.1` only and behind a token:

```
wtng-cli serve            # the port and the token are in server.json, the path is printed by --help
```

Nothing leaves the machine. There is no telemetry and no network access other than that loopback port.

## Install

Download from [Releases](../../releases). The builds are **not signed**, so each system asks once.

| System | The window | Command line and MCP server |
|---|---|---|
| macOS 12 or later, Apple silicon | `DiskWiz-macOS-arm64.dmg` | `diskwiz-cli-macOS-arm64.tar.gz` |
| macOS 12 or later, Intel | `DiskWiz-macOS-x86_64.dmg` | `diskwiz-cli-macOS-x86_64.tar.gz` |
| Linux x86_64 | `DiskWiz-Linux-x86_64.deb`, `.AppImage` | `diskwiz-cli-Linux-x86_64.tar.gz` |
| Linux arm64 | `DiskWiz-Linux-arm64.deb`, `.AppImage` | `diskwiz-cli-Linux-arm64.tar.gz` |
| Windows 10 or 11, x64 | `DiskWiz-Windows-x86_64-setup.exe` | `diskwiz-cli-Windows-x86_64.zip` |
| Windows 11, ARM | `DiskWiz-Windows-arm64-setup.exe` | `diskwiz-cli-Windows-arm64.zip` |

`SHA256SUMS.txt` lists the checksums.

**macOS.** Open the `.dmg` and drag DiskWiz to Applications. The first start is refused because the app is not
notarized: allow it in System Settings > Privacy & Security > "Open Anyway", or run
`xattr -dr com.apple.quarantine /Applications/DiskWiz.app`. For the command line tools:
`xattr -d com.apple.quarantine wtng-cli wtng-mcp-bridge`.
macOS closes Mail, Photos, Safari and the folders of other apps in `~/Library` to every program. Give DiskWiz (or, for
the agent, the terminal or app that starts it) **Full Disk Access** in System Settings > Privacy & Security.
Without it the answers are right for the rest and say what is missing. macOS ties this access to the one build: after
an update remove DiskWiz from that list with "−" and add it again with "+"; switching it off and on is not enough.

**Windows.** Run the installer; SmartScreen shows "Windows protected your PC": More info > Run anyway. Started
**as administrator**, DiskWiz reads the file table of NTFS directly, which is much faster and sees every folder.
Without that it walks the folders that the user may read.

**Linux.** `sudo apt install ./DiskWiz-Linux-x86_64.deb`, or make the `.AppImage` executable and run it. The packages
are built on Ubuntu 22.04. DiskWiz reads what its user may read; folders of other users are named as unreadable unless
it runs as root.

## Command line

```
wtng-cli <path> [--top N]     scan and print the largest items
wtng-cli report [<path>]      what took the space in the last days and what could be deleted, on one screen (--json for programs)
wtng-cli volumes              the drives worth a scan
wtng-cli serve [--port N]     answer questions over HTTP and WebSocket (for agents)
wtng-cli daily on <path>      keep the sizes of a folder or a drive every day
wtng-cli daily status
wtng-cli coverage <path>      how much of it is given to a program and a kind of data
```

"What grew and what was deleted" compares the states that `daily` keeps (the window has a checkbox for the same).
Nothing runs in between; the scheduler of the system starts one short run a day.

## What it does not do

- **It deletes nothing.** The server has no operation that changes a file, and the window opens a place in Finder or
  Explorer: what goes is up to you.
- Systems do not record which process wrote a file. "Who" is told by the place and the name of a file, and the
  answers say so. A folder no rule knows is listed as such, not guessed.
- Linux keeps no change journal between runs, so bringing a scan up to date there means reading the disk again
  (seconds for a few million files).
- The history names single files from 10 MB; smaller files that were deleted show as "the folder shrank".

## Build from source

Needs CMake 3.24 or later, a C++20 compiler (Clang 15, GCC 12, MSVC 2022), and for the window Node 22 and Rust.
On Linux also `libwebkit2gtk-4.1-dev librsvg2-dev`.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j 8        # wtng-cli, wtng-mcp-bridge, the engine's library

npm ci --prefix shells/webapp
npm ci --prefix shells/tauri
cd shells/tauri && WTNG_LIB_DIR=$PWD/../../build/capi npm run build     # the window, as a package
```

| Directory | What |
|---|---|
| `core/` | the engine: scanners, snapshots, change journals, what a file is and whose, queries, history |
| `capi/` | the engine as a C library |
| `server/`, `bridge/`, `cli/` | the HTTP and WebSocket server, the MCP bridge, the command line |
| `shells/webapp/`, `shells/tauri/` | the window: React in a Tauri shell |
| `shells/qt/` | a second window in Qt (`-DWTNG_BUILD_QT=ON`), not packaged |
| `3rdparty/` | uWebSockets, libuv, nlohmann/json, unmodified |

This repository holds the code of each release. Development, with the tests and the design documents, happens
elsewhere; issues are welcome here.

## License

[GPL-3.0](LICENSE). The vendored libraries keep their own licenses (Apache-2.0 and MIT), see `3rdparty/README.md`.
