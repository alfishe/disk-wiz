// classify_rules.hpp — the tables behind classify(). Adding an application is adding rows.
#pragma once

#include "wtng/classify.hpp"

namespace wtng::rules {

// Order is the AppId, None first; `app()` finds it at compile time.
inline constexpr AppInfo kApps[] = {
    {"", ""},
    // agents and models
    {"claude", "Claude"}, {"codex", "OpenAI Codex"}, {"chatgpt", "ChatGPT"}, {"gemini", "Gemini CLI"},
    {"cursor", "Cursor"}, {"windsurf", "Windsurf"}, {"copilot", "GitHub Copilot"}, {"opencode", "OpenCode"},
    {"aider", "Aider"}, {"continue", "Continue"}, {"ollama", "Ollama"}, {"lmstudio", "LM Studio"},
    {"huggingface", "Hugging Face"}, {"torch", "PyTorch"}, {"keras", "Keras"}, {"whisper", "Whisper"},
    {"gpt4all", "GPT4All"}, {"jan", "Jan"}, {"openwebui", "Open WebUI"}, {"comfyui", "ComfyUI"},
    {"sdwebui", "Stable Diffusion WebUI"}, {"drawthings", "Draw Things"}, {"antigravity", "Google Antigravity"},
    {"trae", "Trae"}, {"qoder", "Qoder"}, {"kiro", "Kiro"}, {"paddlex", "PaddleX"}, {"llamacpp", "llama.cpp"},
    // development
    {"xcode", "Xcode"}, {"node", "Node.js"}, {"yarn", "Yarn"}, {"pnpm", "pnpm"}, {"bun", "Bun"}, {"deno", "Deno"},
    {"cargo", "Rust (Cargo)"}, {"gradle", "Gradle"}, {"maven", "Maven"}, {"go", "Go"}, {"python", "Python"},
    {"conda", "Conda"}, {"uv", "uv"}, {"cocoapods", "CocoaPods"}, {"swiftpm", "Swift Package Manager"},
    {"cmake", "CMake"}, {"bazel", "Bazel"}, {"ccache", "ccache"}, {"dotnet", ".NET"}, {"android", "Android SDK"},
    {"flutter", "Flutter / Dart"}, {"unity", "Unity"}, {"unreal", "Unreal Engine"}, {"visualstudio", "Visual Studio"},
    {"vscode", "VS Code"}, {"jetbrains", "JetBrains IDE"}, {"git", "Git"}, {"homebrew", "Homebrew"},
    {"vcpkg", "vcpkg"}, {"msys2", "MSYS2"}, {"playwright", "Playwright"}, {"puppeteer", "Puppeteer"},
    // containers and virtual machines
    {"docker", "Docker"}, {"podman", "Podman"}, {"orbstack", "OrbStack"}, {"colima", "Colima / Lima"},
    {"containerd", "containerd"}, {"vagrant", "Vagrant"}, {"virtualbox", "VirtualBox"}, {"vmware", "VMware"},
    {"parallels", "Parallels"}, {"utm", "UTM"}, {"libvirt", "libvirt / QEMU"}, {"hyperv", "Hyper-V"}, {"wsl", "WSL"},
    // games
    {"steam", "Steam"}, {"epic", "Epic Games"}, {"gog", "GOG"}, {"battlenet", "Battle.net"}, {"riot", "Riot Games"},
    {"ubisoft", "Ubisoft Connect"}, {"ea", "EA"}, {"rockstar", "Rockstar Games"}, {"xbox", "Xbox"},
    {"minecraft", "Minecraft"}, {"roblox", "Roblox"}, {"heroic", "Heroic"}, {"lutris", "Lutris"},
    // internet
    {"chrome", "Google Chrome"}, {"chromium", "Chromium"}, {"firefox", "Firefox"}, {"safari", "Safari"},
    {"edge", "Microsoft Edge"}, {"brave", "Brave"}, {"opera", "Opera"}, {"vivaldi", "Vivaldi"}, {"arc", "Arc"},
    {"yandex", "Yandex Browser"}, {"telegram", "Telegram"}, {"whatsapp", "WhatsApp"}, {"slack", "Slack"},
    {"discord", "Discord"}, {"zoom", "Zoom"}, {"mail", "Apple Mail"}, {"thunderbird", "Thunderbird"},
    // the rest
    {"photos", "Apple Photos"}, {"icloud", "iCloud"}, {"spotify", "Spotify"}, {"timemachine", "Time Machine"},
    {"spotlight", "Spotlight"}, {"dropbox", "Dropbox"}, {"onedrive", "OneDrive"}, {"imovie", "iMovie"}, {"finalcut", "Final Cut Pro"},
    {"qt", "Qt SDK"}, {"java", "Java"}, {"wtng", "DiskWiz"}, {"wine", "Wine"}, {"perf", "perf"},
    {"vivado", "Xilinx Vivado"}, {"quartus", "Intel Quartus"}, {"kicad", "KiCad"}, {"ida", "IDA"},
    {"cuda", "NVIDIA CUDA"}, {"systemd", "systemd"}, {"apt", "APT"}, {"snap", "Snap"},
    // whose the files of the kind System are that no program claims; no rule names it
    {"os", "Operating system"},
};
inline constexpr std::size_t kAppCount = sizeof(kApps) / sizeof(kApps[0]);

// A name that is not in the table does not compile.
consteval AppId app(std::string_view id) {
    for (std::size_t i = 0; i < kAppCount; ++i) {
        if (id == kApps[i].id) return static_cast<AppId>(i);
    }
    throw "unknown application";
}

enum : std::uint8_t {
    kWhole = 1,   // nothing below can have another category
    kEach = 2,    // a place of its own even inside a place of the same category
    kRoot = 4,    // the root of a disk: what was known above does not count, '/' rules start here
    kNamed = 8,   // the name of the directory is that of a program, unless one is known above
};

// Pattern: lower-case path components. A leading '/' ties it to the root of the disk; "*" is
// any one component. The last one may be "x*" or "*.ext". A last "*" or ".*" gives way to every other
// rule for the same directory.
// Category::Other keeps the category from above and sets the application only.
// Marker: names separated by '|', one of which must be in the directory ("in:") or next to it
// ("by:"). "*.ext" is allowed. Names like `target` mean nothing without one.
struct DirRule {
    const char* pattern;
    Category category;
    AppId app = AppId::None;
    std::uint8_t flags = 0;
    const char* marker = nullptr;
};

using enum Category;

inline constexpr DirRule kDirs[] = {
    // ---- agents and models ----
    {".claude", Ai, app("claude")}, {"application support/claude", Ai, app("claude")}, {"claude-cli-nodejs", Ai, app("claude")},
    {"appdata/roaming/claude", Ai, app("claude")}, {"appdata/local/anthropicclaude", Ai, app("claude")},
    {"share/claude", Ai, app("claude")}, {".config/claude", Ai, app("claude")}, {".cache/claude", Ai, app("claude")},
    {"com.anthropic.*", Ai, app("claude")}, {"tmp/claude-*", Ai, app("claude")},      // what its tools write while it works
    {".codex", Ai, app("codex")}, {"com.openai.codex", Ai, app("codex")},
    {"com.openai.*", Ai, app("chatgpt")}, {"application support/openai", Ai, app("chatgpt")},
    {".gemini", Ai, app("gemini")},
    {".cursor", Ai, app("cursor")}, {"application support/cursor", Ai, app("cursor")}, {"appdata/roaming/cursor", Ai, app("cursor")},
    {".config/cursor", Ai, app("cursor")}, {".cursor-server", Ai, app("cursor")},
    {".windsurf", Ai, app("windsurf")}, {".codeium", Ai, app("windsurf")}, {"application support/windsurf", Ai, app("windsurf")},
    {".copilot", Ai, app("copilot")}, {"github-copilot", Ai, app("copilot")},
    {"github.copilot*", Ai, app("copilot")}, {"anthropic.claude-code*", Ai, app("claude")},
    {"share/opencode", Ai, app("opencode")}, {".config/opencode", Ai, app("opencode")}, {".cache/opencode", Ai, app("opencode")},
    {".opencode", Ai, app("opencode")},
    {".aider*", Ai, app("aider")}, {".continue", Ai, app("continue")},
    {".ollama", Ai, app("ollama"), kWhole}, {"ollama/models", Ai, app("ollama"), kWhole},
    {"application support/ollama", Ai, app("ollama")}, {"appdata/local/ollama", Ai, app("ollama")},
    {"share/ollama", Ai, app("ollama")}, {"models/blobs", Ai, app("ollama"), kWhole, "by:manifests"},
    {".lmstudio", Ai, app("lmstudio"), kWhole}, {".cache/lm-studio", Ai, app("lmstudio"), kWhole},
    {"application support/lm studio", Ai, app("lmstudio")}, {"appdata/roaming/lm studio", Ai, app("lmstudio")},
    {".cache/huggingface", Ai, app("huggingface"), kWhole}, {"huggingface/hub", Ai, app("huggingface"), kWhole},
    {".huggingface", Ai, app("huggingface"), kWhole}, {"models--*", Ai, app("huggingface"), kWhole, "in:snapshots|blobs"},
    {".cache/torch", Ai, app("torch"), kWhole}, {".keras", Ai, app("keras")}, {".cache/whisper", Ai, app("whisper")},
    {".cache/gpt4all", Ai, app("gpt4all")}, {"nomic.ai", Ai, app("gpt4all")},
    {"application support/jan", Ai, app("jan")}, {"appdata/roaming/jan", Ai, app("jan")},
    {".open-webui", Ai, app("openwebui")}, {"open-webui/data", Ai, app("openwebui")},
    {".cache/llama.cpp", Ai, app("llamacpp")}, {"caches/llama.cpp", Ai, app("llamacpp")}, {"appdata/local/llama.cpp", Ai, app("llamacpp")},
    {"com.liuliu.draw-things", Ai, app("drawthings")}, {".paddlex", Ai, app("paddlex")},
    {".antigravity*", Ai, app("antigravity")}, {"application support/antigravity*", Ai, app("antigravity")},
    {"appdata/roaming/antigravity*", Ai, app("antigravity")},
    {".trae", Ai, app("trae")}, {"application support/trae", Ai, app("trae")}, {"appdata/roaming/trae", Ai, app("trae")},
    {".qoder", Ai, app("qoder")}, {"application support/qoder", Ai, app("qoder")}, {"appdata/roaming/qoder", Ai, app("qoder")},
    {".kiro", Ai, app("kiro")}, {"application support/kiro", Ai, app("kiro")}, {"appdata/roaming/kiro", Ai, app("kiro")},
    {"comfyui/models", Ai, app("comfyui"), kWhole}, {"stable-diffusion-webui/models", Ai, app("sdwebui"), kWhole},

    // ---- builds, their tools and package stores ----
    {"node_modules", Build, app("node")}, {".npm", Build, app("node")}, {"npm-cache", Build, app("node")}, {".nvm", Build, app("node")},
    {".yarn", Build, app("yarn")}, {".cache/yarn", Build, app("yarn")}, {"caches/yarn", Build, app("yarn")},
    {".pnpm-store", Build, app("pnpm")}, {"library/pnpm", Build, app("pnpm")}, {"share/pnpm", Build, app("pnpm")},
    {"caches/pnpm", Build, app("pnpm")}, {"appdata/local/pnpm", Build, app("pnpm")},
    {".bun", Build, app("bun")}, {".deno", Build, app("deno")}, {"caches/deno", Build, app("deno")},
    {".next", Build, app("node")}, {".nuxt", Build, app("node")}, {".turbo", Build, app("node")}, {".parcel-cache", Build, app("node")},
    {"dist", Build, app("node"), 0, "by:package.json"}, {"build", Build, app("node"), 0, "by:package.json"},
    {".cargo", Build, app("cargo")}, {".rustup", Build, app("cargo")},
    {"target", Build, app("cargo"), 0, "by:cargo.toml"}, {"target", Build, app("cargo"), 0, "in:.rustc_info.json"},
    {"target", Build, app("maven"), 0, "by:pom.xml"}, {".m2", Build, app("maven")},
    {".gradle", Build, app("gradle")}, {"build", Build, app("gradle"), 0, "by:build.gradle|build.gradle.kts"},
    {"go/pkg", Build, app("go"), 0, "in:mod|sumdb"}, {"caches/go-build", Build, app("go")}, {".cache/go-build", Build, app("go")},
    {"appdata/local/go-build", Build, app("go")},
    {"site-packages", Build, app("python")}, {"__pycache__", Build, app("python")}, {".cache/pip", Build, app("python")},
    {"caches/pip", Build, app("python")}, {"pip/cache", Build, app("python")}, {".tox", Build, app("python")},
    {".venv", Build, app("python")}, {"venv", Build, app("python"), 0, "in:pyvenv.cfg"}, {"env", Build, app("python"), 0, "in:pyvenv.cfg"},
    {".pyenv", Build, app("python")}, {".mypy_cache", Build, app("python")}, {".pytest_cache", Build, app("python")},
    {".ruff_cache", Build, app("python")},
    {".cache/uv", Build, app("uv")}, {"share/uv", Build, app("uv")}, {"appdata/local/uv", Build, app("uv")},
    {"anaconda*", Build, app("conda"), 0, "in:conda-meta"}, {"miniconda*", Build, app("conda"), 0, "in:conda-meta"},
    {"miniforge*", Build, app("conda"), 0, "in:conda-meta"}, {".conda", Build, app("conda")},
    {"pods", Build, app("cocoapods"), 0, "by:podfile"}, {".cocoapods", Build, app("cocoapods")}, {"caches/cocoapods", Build, app("cocoapods")},
    {".build", Build, app("swiftpm"), 0, "by:package.swift"}, {"caches/org.swift.swiftpm", Build, app("swiftpm")},
    {"library/developer", Build, app("xcode")}, {"deriveddata", Build, app("xcode"), kWhole, "in:*.noindex|modulecache.noindex|info.plist"},
    {"developer/xcode/deriveddata", Build, app("xcode"), kWhole}, {"caches/com.apple.dt.*", Build, app("xcode")},
    {"xcode*.app", Build, app("xcode"), kWhole | kEach},
    // The simulators and compilers that Xcode downloads into /System/Library/AssetsV2.
    {"com_apple_mobileasset_iossimulatorruntime", Build, app("xcode"), kWhole}, {"com_apple_mobileasset_xrossimulatorruntime", Build, app("xcode"), kWhole},
    {"com_apple_mobileasset_watchossimulatorruntime", Build, app("xcode"), kWhole}, {"com_apple_mobileasset_appletvsimulatorruntime", Build, app("xcode"), kWhole},
    {"com_apple_mobileasset_metaltoolchain", Build, app("xcode"), kWhole},
    {"*", Build, app("cmake"), 0, "in:cmakecache.txt"},   // whatever its name
    {"cmake-build-*", Build, app("cmake")}, {"cmakefiles", Build, app("cmake")}, {"build*", Build, AppId::None, 0, "in:build.ninja|.ninja_log"},
    {"out*", Build, AppId::None, 0, "in:build.ninja|.ninja_log"},
    {"bazel-*", Build, app("bazel")}, {".cache/bazel", Build, app("bazel")}, {"/private/var/tmp/_bazel*", Build, app("bazel")},
    {".ccache", Build, app("ccache")}, {"ccache", Build, app("ccache")}, {".cache/ccache", Build, app("ccache")}, {"caches/ccache", Build, app("ccache")},
    {"appdata/local/ccache", Build, app("ccache")},
    {"qt", Build, app("qt"), 0, "in:maintenancetool*|6.*|5.*"}, {"library/java/javavirtualmachines", Build, app("java")},
    {"/program files/java", Build, app("java")}, {"/usr/lib/jvm", Build, app("java")}, {".jdks", Build, app("java")},
    {"caches/node-gyp", Build, app("node")}, {".cache/node-gyp", Build, app("node")}, {"share/nuget", Build, app("dotnet")},
    {".nuget", Build, app("dotnet")}, {".dotnet", Build, app("dotnet")}, {"obj", Build, app("dotnet"), 0, "in:project.assets.json"},
    {"bin", Build, app("dotnet"), 0, "by:*.csproj|*.fsproj|*.vbproj"},
    {"android/sdk", Build, app("android")}, {".android", Build, app("android")},
    {".pub-cache", Build, app("flutter")}, {".dart_tool", Build, app("flutter")},
    {"library", Build, app("unity"), 0, "by:projectsettings"},
    {"intermediate", Build, app("unreal"), 0, "by:*.uproject|*.uplugin"}, {"deriveddatacache", Build, app("unreal")},
    {"binaries", Build, app("unreal"), 0, "by:*.uproject|*.uplugin"},
    {"vcpkg", Build, app("vcpkg"), 0, "in:.vcpkg-root"}, {"/msys64", Build, app("msys2")},
    // The tools for programmable chips install themselves at the root of the disk or in the home folder, some tens of GB.
    {"/xilinx", Build, app("vivado")}, {"/tools/xilinx", Build, app("vivado")}, {"/opt/xilinx", Build, app("vivado")},
    {"/intelfpga*", Build, app("quartus")}, {"/altera*", Build, app("quartus")}, {"intelfpga*", Build, app("quartus"), 0, "in:*.*"},
    {"quartus/*", Build, app("quartus"), 0, "in:quartus|modelsim_ae|modelsim_ase|qprogrammer"},
    // What it writes next to a project while it compiles it.
    {"db", Build, app("quartus"), 0, "by:*.qpf|*.qsf"}, {"incremental_db", Build, app("quartus"), 0, "by:*.qpf|*.qsf"},
    {"output_files", Build, app("quartus"), 0, "by:*.qpf|*.qsf"},
    {".vs", Build, app("visualstudio")}, {"microsoft visual studio*", Build, app("visualstudio")}, {"/symcache", Cache, app("visualstudio")}, {"/symbols", Cache, app("visualstudio")},
    {"microsoft/visualstudio", Build, app("visualstudio")}, {"/program files (x86)/windows kits", Build, app("visualstudio")},
    {"ms-playwright*", Build, app("playwright")}, {".cache/puppeteer", Build, app("puppeteer")},
    {".chromium-browser-snapshots", Build, app("puppeteer")},
    {".git", Code, app("git"), kWhole},

    // ---- containers and virtual machines ----
    {"com.docker.*", Container, app("docker"), kWhole}, {"group.com.docker", Container, app("docker"), kWhole},
    {".docker", Container, app("docker"), kWhole}, {"/var/lib/docker", Container, app("docker"), kWhole},
    {"appdata/local/docker", Container, app("docker"), kWhole}, {"/programdata/docker*", Container, app("docker"), kWhole},
    {"/program files/docker", Container, app("docker"), kWhole},
    {"containers/storage", Container, app("podman"), kWhole}, {"share/containers", Container, app("podman"), kWhole},
    {".orbstack", Container, app("orbstack"), kWhole}, {"*.dev.orbstack", Container, app("orbstack"), kWhole},
    {".colima", Container, app("colima"), kWhole}, {".lima", Container, app("colima"), kWhole},
    {"/var/lib/containerd", Container, app("containerd"), kWhole}, {".vagrant.d", Container, app("vagrant"), kWhole},
    {".vagrant", Container, app("vagrant"), kWhole}, {"virtualbox vms", Container, app("virtualbox"), kWhole},
    {"*.vmwarevm", Container, app("vmware"), kWhole | kEach}, {"*.pvm", Container, app("parallels"), kWhole | kEach},
    {"*.utm", Container, app("utm"), kWhole | kEach}, {"com.utmapp.utm", Container, app("utm"), kWhole},
    {"/var/lib/libvirt", Container, app("libvirt"), kWhole}, {"hyper-v", Container, app("hyperv")},
    {"packages/canonicalgroup*", Container, app("wsl"), kWhole}, {"appdata/local/wsl", Container, app("wsl"), kWhole},

    // ---- games ----
    {"steamapps", Game, app("steam")}, {"steamapps/common", Game, app("steam"), kWhole}, {"steamapps/workshop", Game, app("steam"), kWhole},
    {"application support/steam", Game, app("steam")}, {".steam", Game, app("steam")}, {"share/steam", Game, app("steam")},
    {"steamlibrary", Game, app("steam")}, {"program files (x86)/steam", Game, app("steam")},
    {"epic games", Game, app("epic")}, {"gog games", Game, app("gog"), kWhole}, {"gog galaxy", Game, app("gog")},
    {"battle.net", Game, app("battlenet")}, {"riot games", Game, app("riot"), kWhole},
    {"ubisoft game launcher", Game, app("ubisoft"), kWhole}, {"ea games", Game, app("ea"), kWhole}, {"origin games", Game, app("ea"), kWhole},
    {"rockstar games", Game, app("rockstar"), kWhole}, {"xboxgames", Game, app("xbox"), kWhole},
    {".minecraft", Game, app("minecraft")}, {"application support/minecraft", Game, app("minecraft")},
    {"prismlauncher", Game, app("minecraft")}, {"appdata/local/roblox", Game, app("roblox")}, {"library/roblox", Game, app("roblox")},
    {"games/heroic", Game, app("heroic"), kWhole}, {"share/lutris", Game, app("lutris")},
    {"world of warcraft", Game, app("battlenet"), kWhole},
    // Where its games keep what they are made of, wherever they are installed: Data/data/data.001 next to Data/indices.
    {"data/data", Game, app("battlenet"), 0, "by:indices"}, {"data/indices", Game, app("battlenet"), 0, "by:data"},
    {"my games", Game}, {"saved games", Game}, {"/games", Game}, {"users/*/games", Game}, {"home/*/games", Game}, {"applications/games", Game},

    // ---- internet: downloads, browsers, messengers, mail ----
    {"downloads", Internet}, {"\u0417\u0430\u0433\u0440\u0443\u0437\u043a\u0438", Internet}, {"torrents", Internet},
    {"google/chrome", Internet, app("chrome")}, {".config/google-chrome", Internet, app("chrome")}, {".cache/google-chrome", Internet, app("chrome")},
    {"application support/chromium", Internet, app("chromium")}, {".config/chromium", Internet, app("chromium")},
    {".cache/chromium", Internet, app("chromium")}, {"appdata/local/chromium", Internet, app("chromium")},
    {".mozilla", Internet, app("firefox")}, {"application support/firefox", Internet, app("firefox")}, {"caches/firefox", Internet, app("firefox")},
    {"mozilla/firefox", Internet, app("firefox")}, {".cache/mozilla", Internet, app("firefox")},
    {"library/safari", Internet, app("safari")}, {"com.apple.safari", Internet, app("safari")},
    {"microsoft/edge", Internet, app("edge")}, {"microsoft edge", Internet, app("edge")}, {".config/microsoft-edge", Internet, app("edge")},
    {"bravesoftware", Internet, app("brave")}, {"opera software", Internet, app("opera")}, {"com.operasoftware.*", Internet, app("opera")},
    {"application support/vivaldi", Internet, app("vivaldi")}, {"appdata/local/vivaldi", Internet, app("vivaldi")},
    {"application support/arc", Internet, app("arc")}, {"yandex/yandexbrowser", Internet, app("yandex")},
    {"telegram desktop", Internet, app("telegram")}, {"sharesupport/telegramdesktop", Internet, app("telegram")},
    {"share/telegramdesktop", Internet, app("telegram")}, {"*.telegram", Internet, app("telegram")},
    {"*.whatsapp", Internet, app("whatsapp")}, {"net.whatsapp.*", Internet, app("whatsapp")},
    {"application support/slack", Internet, app("slack")}, {"appdata/roaming/slack", Internet, app("slack")},
    {"com.tinyspeck.*", Internet, app("slack")}, {"application support/discord", Internet, app("discord")},
    {"appdata/roaming/discord", Internet, app("discord")}, {".config/discord", Internet, app("discord")},
    {"application support/zoom.us", Internet, app("zoom")}, {"library/mail", Internet, app("mail")},
    {"library/thunderbird", Internet, app("thunderbird")}, {".thunderbird", Internet, app("thunderbird")},

    // ---- media libraries ----
    {"*.imovielibrary", Video, app("imovie"), kWhole | kEach}, {"*.photoslibrary", Image, app("photos"), kWhole | kEach}, {"*.fcpbundle", Video, app("finalcut"), kWhole | kEach},
    {"*.musiclibrary", Audio, AppId::None, kWhole | kEach},

    // ---- trash ----
    {".trash", Trash, AppId::None, kWhole}, {".trashes", Trash, AppId::None, kWhole}, {"$recycle.bin", Trash, AppId::None, kWhole},
    {"share/trash", Trash, AppId::None, kWhole}, {".trash-*", Trash, AppId::None, kWhole},   // Linux: at home; on other disks, by user id
    {"recycler", Trash, AppId::None, kWhole},   // Windows before Vista

    // ---- caches, temporary files and logs ----
    {"library/caches", Cache}, {"library/logs", Cache}, {".cache", Cache}, {"appdata/local/temp", Cache},
    {"inetcache", Cache}, {"/tmp", Cache}, {"/private/tmp", Cache}, {"/private/var/folders", Cache}, {"/private/var/log", Cache},
    {"/private/var/tmp", Cache}, {"/var/tmp", Cache}, {"/var/cache", Cache}, {"/var/log", Cache}, {"/temp", Cache},
    {"/windows/temp", Cache}, {"/windows/softwaredistribution", Cache},
    {".wtng_cache", Cache, app("wtng")}, {"wtng_cache", Cache, app("wtng")}, {"library/caches/homebrew", Cache, app("homebrew")}, {"caches/com.spotify.client", Cache, app("spotify")},

    // ---- applications and what they keep ----
    {"/applications", App}, {"users/*/applications", App}, {"*.app", App, AppId::None, kEach | kNamed},
    {"/program files", App}, {"/program files (x86)", App}, {"/programdata", App}, {"/opt", App}, {"/usr/local", App}, {"/snap", App},
    {"/var/lib/snapd", App, app("snap")}, {"/var/lib/flatpak", App}, {"share/flatpak", App}, {"/usr/local/cuda*", App, app("cuda")},
    {"/opt/homebrew", App, app("homebrew")}, {"/usr/local/cellar", App, app("homebrew")}, {"/usr/local/homebrew", App, app("homebrew")},
    {"/home/linuxbrew", App, app("homebrew")},
    {"users/*/library", App}, {"library/application support", App}, {"users/*/appdata", App}, {".local/share", App},
    {".vscode", Other, app("vscode")}, {".vscode/extensions", App, app("vscode")}, {".vscode-server", App, app("vscode")},
    {"application support/code", App, app("vscode")}, {"appdata/roaming/code", App, app("vscode")}, {".config/code", App, app("vscode")},
    {"application support/jetbrains", App, app("jetbrains")}, {"caches/jetbrains", Cache, app("jetbrains")},
    {".cache/jetbrains", Cache, app("jetbrains")}, {"appdata/local/jetbrains", App, app("jetbrains")},
    {"share/jetbrains", App, app("jetbrains")}, {".idea", Other, app("jetbrains")},
    {"application support/spotify", App, app("spotify")}, {"appdata/local/spotify", App, app("spotify")},
    // One place for each program, not one for all of them.
    {"library/application support/*", App, AppId::None, kEach | kNamed}, {"library/containers/*", App, AppId::None, kEach | kNamed},
    {"library/group containers/*", App, AppId::None, kEach | kNamed}, {"appdata/local/*", App, AppId::None, kEach | kNamed},
    {"appdata/local/programs/*", App, AppId::None, kEach | kNamed}, {"appdata/local/packages/*", App, AppId::None, kEach | kNamed},
    {"appdata/roaming/*", App, AppId::None, kEach | kNamed}, {"appdata/locallow/*", App, AppId::None, kEach | kNamed},
    {".local/share/*", App, AppId::None, kEach | kNamed},
    {"/program files/*", App, AppId::None, kEach | kNamed}, {"/program files (x86)/*", App, AppId::None, kEach | kNamed},
    {"/program files/windowsapps/*", App, AppId::None, kEach | kNamed},
    {"/programdata/*", App, AppId::None, kEach | kNamed}, {"/opt/*", App, AppId::None, kEach | kNamed},
    {"/snap/*", App, AppId::None, kEach | kNamed}, {"/var/lib/*", App, AppId::None, kEach | kNamed},     // Linux: a folder for each program
    {".local/state/*", App, AppId::None, kEach | kNamed}, {".config/*", App, AppId::None, kEach | kNamed},
    {"users/*/.*", App, AppId::None, kEach | kNamed}, {"home/*/.*", App, AppId::None, kEach | kNamed}, {"/root/.*", App, AppId::None, kEach | kNamed},
    {".wine*", App, app("wine")}, {".debug", Cache, app("perf"), 0, "in:.build-id"}, {".nv", Cache},
    {"library/caches/*", Cache, AppId::None, kEach | kNamed}, {".cache/*", Cache, AppId::None, kEach | kNamed},
    {"library/logs/*", Cache, AppId::None, kNamed}, {"appdata/local/cache/*", Cache, AppId::None, kEach | kNamed},
    {"/var/log/journal", Cache, app("systemd")}, {"/var/log/*", Cache, AppId::None, kNamed}, {"/var/cache/*", Cache, AppId::None, kEach | kNamed},
    // macOS: the caches and temporary files of a user, a folder for each program.
    {"var/folders/*/*/c/*", Cache, AppId::None, kEach | kNamed}, {"var/folders/*/*/t/*", Cache, AppId::None, kEach | kNamed},
    {"dropbox", Other, app("dropbox")}, {"onedrive*", Other, app("onedrive")},
    // The user's own files, synchronized: only the application is known.
    {"library/mobile documents", Document, app("icloud")},

    // ---- the operating system ----
    {"/system/volumes/data", Other, AppId::None, kRoot},
    {"/system", System}, {"/library", System}, {"/usr", System}, {"/bin", System}, {"/sbin", System}, {"/lib*", System},
    {"/etc", System}, {"/boot", System}, {"/var", System}, {"/private", System}, {"/cores", System}, {"/nix", System},
    {"/windows", System}, {"/windows.old", System}, {"/system volume information", System}, {"/recovery", System},
    {"/$windows.~bt", System}, {"/$winreagent", System}, {"/$extend", System},
    {".spotlight-v100", System, app("spotlight"), kWhole}, {".fseventsd", System},
    {".mobilebackups", System, app("timemachine"), kWhole}, {"backups.backupdb", System, app("timemachine"), kWhole},
    {".documentrevisions-v100", System}, {".snapshots", System},
};

// Folders that are named otherwise than the application of the table to which they belong. Lower case.
struct AlsoNamed { const char* name; AppId app; };
inline constexpr AlsoNamed kAlsoNamed[] = {
    {"visual studio code", app("vscode")}, {"code", app("vscode")}, {"docker desktop", app("docker")}, {"dockerdesktop", app("docker")},
    {"vmware fusion", app("vmware")}, {"parallels desktop", app("parallels")}, {"virtualbox", app("virtualbox")},
    {"com.microsoft.vscode", app("vscode")}, {"com.google.antigravity", app("antigravity")}, {"antigravity ide", app("antigravity")},
    {"com.microsoft.edgemac", app("edge")}, {"org.mozilla.firefox", app("firefox")}, {"com.spotify.client", app("spotify")},
    {"zoom.us", app("zoom")}, {"nodejs", app("node")}, {"qemu", app("libvirt")}, {"epicgameslauncher", app("epic")}, {"unrealengine", app("unreal")}, {"node-gyp", app("node")},
};

// Folders in the places of programs that are not the name of one: they hold many, or nobody's. Lower case.
inline constexpr const char* kNobody[] = {
    "common files", "crashdumps", "crashreporter", "diagnosticreports", "installshield installation information", "logs", "package cache",
    "packages", "programs", "temp", "uninstall information", "virtualstore", "windowsapps", "modifiablewindowsapps", "applications",
    "application data", "history", "temporary internet files", "fontconfig", "fonts", "icons", "mime", "thumbnails", "desktop", "start menu",
    "bin", "lib", "share", "etc", "data", "config", "local", "cache", "state", "os",
};

// Names separated by blanks: extensions, or whole names if `whole_name`.
// A strong rule also holds inside directories of another category, unless they are kWhole.
struct FileRule {
    const char* names;
    Category category;
    AppId app = AppId::None;
    bool strong = false;
    bool whole_name = false;
    bool big = false;        // only files of kBigFile and more; such a rule comes before the others
};
inline constexpr std::uint64_t kBigFile = 512ull << 20;

// A name that ends in three digits is a part of something that was cut up: of the kind of the name before the number
// (film.mkv.002), and of an archive where that says nothing (data.001).
inline constexpr FileRule kPart{"", Category::Archive};
// A file without an ending that somebody may run, as programs are named on Linux and macOS.
inline constexpr FileRule kProgram{"", Category::App};

inline constexpr FileRule kFiles[] = {
    {"gguf ggml safetensors ckpt onnx pth", Ai, AppId::None, true},
    {"pt h5 model weights mlmodel tflite llamafile pkl", Ai},
    {"vhdx vhd avhdx", Container, app("hyperv"), true}, {"vmdk vmem", Container, app("vmware"), true},
    {"qcow2 qcow", Container, app("libvirt"), true}, {"vdi", Container, app("virtualbox"), true},
    {"raw img", Container, AppId::None, false, false, true},   // a disk, not a photo
    {"docker.raw docker.qcow2 docker.vhdx", Container, app("docker"), true, true},
    {"dockerfile .dockerignore dockerignore", Code, app("docker"), false, true}, {"dockerfile dockerignore", Code, app("docker")},
    {"o obj a lib pdb ilk pch gch rlib rmeta class jar dwo dsym nupkg", Build}, {"pyc pyo", Build, app("python")},
    {"rbf sof pof jic ddb cdb qpg hdb rdb hier_info", Build, app("quartus")}, {"qdz", Archive, app("quartus")}, {"dcp", Build, app("vivado")}, {"jmod", Build, app("java")},
    {"i64 idb id0 id1 id2 nam til", Code, app("ida")},      // what a disassembler keeps of a program
    {"kicad_pcb kicad_sch kicad_pro kicad_mod kicad_sym", Document, app("kicad")}, {"kiface", App, app("kicad")},
    {"uasset umap ubulk", Game, app("unreal")}, {"nsp xci wbfs rvz cso chd gcm cia nds gba mpq vpk bsa ba2", Game}, {"acf", Game, app("steam")},
    {"crdownload torrent part", Internet}, {"emlx mbox pst ost eml", Internet},
    {"log tmp temp etl dmp cache hprof mdmp", Cache},
    {"pagefile.sys hiberfil.sys swapfile.sys sleepimage swap.img", System, AppId::None, true, true},
    {"$mft $mftmirr $logfile $bitmap $boot $volume $attrdef $badclus $secure $upcase", System, AppId::None, true, true},
    {"mp4 mkv avi mov wmv flv webm m4v mpg mpeg m2ts vob", Video},
    {"mp3 flac wav aac ogg wma m4a aiff opus ape sf2", Audio},
    {"jpg jpeg png gif bmp svg webp tiff tif heic raw psd cr2 nef dng arw ppm pgm pbm rgba", Image},
    // Scans and models of things in three dimensions: pictures, for want of a kind of their own.
    {"e57 las laz ply pcd stl step stp fbx glb gltf blend 3ds dae lgsx", Image},
    {"zip tar gz bz2 xz 7z rar zst tgz iso dmg pkg deb rpm cab img run", Archive},
    {"js ts jsx tsx py rs go c cc cpp h hpp java cs php rb swift kt html css json xml yaml yml toml md sh bat ps1 sql", Code},
    {"asm s v sv vhdl tcl qml ipynb cmake mk m mm lua pl r scala dart vue inc po jsonl ndjson", Code},
    {"pdf doc docx xls xlsx ppt pptx txt rtf csv epub fb2 djvu odt rpt brd", Document},
    {"exe dll so dylib app msi apk ipa bin elf appimage", App},
};

// The other names that `cat:` takes.
struct Alias { const char* name; Category category; };
inline constexpr Alias kAliases[] = {
    {"image", Image}, {"photo", Image}, {"photos", Image}, {"archive", Archive}, {"config", Code}, {"docs", Document},
    {"document", Document}, {"bin", App}, {"binary", App}, {"binaries", App}, {"app", App}, {"docker", Container},
    {"container", Container}, {"vm", Container}, {"vms", Container}, {"llm", Ai}, {"build", Build}, {"game", Game},
    {"download", Internet}, {"downloads", Internet}, {"cache", Cache},
};

} // namespace wtng::rules
