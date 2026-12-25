# Vendored libraries

Unmodified upstream sources; the build downloads nothing for them. Only the files that are
compiled, their headers and the licenses are kept.

| Directory | Upstream | Version | Commit | License | Used on |
|---|---|---|---|---|---|
| `uWebSockets/` | https://github.com/uNetworking/uWebSockets | v20.81.0 | 045bbc11ef4f3ec933c112579d3e8922302a798b | Apache-2.0 | all |
| `uWebSockets/uSockets/` | https://github.com/uNetworking/uSockets | the submodule of the above | 86097c490263ab662d62e8e7b541390bdec7d149 | Apache-2.0 | all |
| `libuv/` | https://github.com/libuv/libuv | v1.51.0 | 5152db2cbfeb5582e9c27c5ea1dba2cd9e10759b | MIT | Windows |
| `nlohmann-json/` | https://github.com/nlohmann/json | v3.12.0 | `json.hpp` of the release, SHA-256 aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63 | MIT | all |

What was copied:

- `uWebSockets/src`, `uWebSockets/uSockets/src` and both `LICENSE` files.
- `libuv/include`, `libuv/src/*.{c,h}`, `libuv/src/win`, `LICENSE`, `LICENSE-extra`.
  `libuv/src/unix` is left out: on Linux and macOS uSockets uses epoll and kqueue itself.
- `nlohmann-json/include/nlohmann/json.hpp` (the single-header release) and `LICENSE.MIT`.

To update, replace those directories with the ones of the new tag, change the table, and run
`tools/run_checks.sh` / `tools\run_checks.bat`. Do not patch the sources here; `.gitattributes`
keeps their bytes as upstream has them. The targets are defined in `CMakeLists.txt`.
