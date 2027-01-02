# oh-my-agent-sdk-runtime-bin

Platform wheel containing the self-contained runtime used by
[`oh-my-agent-sdk`](https://pypi.org/project/oh-my-agent-sdk/). It bundles an
official Node.js 24 binary, a pruned `@deepseek-ai/dsh` 0.4.x runtime and
`@deepseek-harness-pi/dsh-pi` with the SDK profile payload, prompts, skills,
SQLite storage and saved provider catalog.

The Python client selects the bundled runtime before falling back to `dsh-pi` on
`PATH`; users need neither Node.js/Bun nor an external DSH installation:

```sh
python -m pip install oh-my-agent-sdk
```

`pip` selects the matching platform wheel from the pinned
`oh-my-agent-sdk-runtime-bin==<sdk version>` dependency. Published targets are
Linux x64/arm64 (manylinux 2.28), macOS arm64/x64 (macOS 14+), and Windows x64.
There is no source distribution; unsupported platforms fail installation instead
of silently falling back to a runtime that is not bundled.

The runtime uses dsh-pi's normal private data directory (`~/.dsh-pi/data` in a
packaged install), so existing sessions, credentials, provider settings and
SQLite state stay compatible with an installed `dsh-pi`. A caller can still
override the host with `DSH_PI_DSH`, or choose an explicit launcher with
`dsh_bin` / `AgentHarnessConfig.dsh_bin`.

## Build

Runtime payloads are native builds; each release platform builds its own
payload before building the wheel:

```sh
cd bindings/python/runtime-bin
python build_runtime.py
python -m build --wheel
python -m twine check dist/*
```

`build_runtime.py` runs `npm ci --ignore-scripts` against the pinned
`closure/package.json`/`closure/package-lock.json`, keeps only packages reachable
from the SDK profile bundles and the dsh-pi host row, prunes files that are not
needed at runtime, and embeds the pinned Node.js 24.22.3 binary. The result is
written to `src/oh_my_agent_sdk_runtime/runtime/` (gitignored). Build hosts need
Node.js/npm and network access to the npm registry and nodejs.org.

Two build-time SDK adjustments keep the payload within PyPI's wheel size limit
without changing dsh-pi's SDK semantics: the bundled `bin/sdk.patch.yml` also
disables dsh-pi's upstream OTLP row (dsh-pi already launches with telemetry
disabled and disables session telemetry), and dsh-pi's terminal-native
`lib/omp-native.js` bridge is replaced with an inert JS stub because SDK mode
only consumes the pure-JS image-dimension helper from `#omp-tui` and never
starts the terminal UI. The Linux Node executable is stripped; macOS/Windows
stay as published.

The wheel build hook validates that the payload target, executable bits, DSH
entrypoint, dsh-pi launcher and manifest match the host platform, and assigns
the `py3-none-<platform tag>` wheel tag. Sdist builds are rejected.

## Runtime layout

```text
oh_my_agent_sdk_runtime/
  runtime/
    manifest.json                 target, wheel tag and pinned component versions
    bin/node[.exe]                pinned Node.js 24.22.3 executable
    bin/dsh[.cmd]                 host command used by dsh-pi's launcher
    third_party/node/LICENSE      Node.js license
    app/node_modules/@deepseek-ai/dsh/...
    app/node_modules/@deepseek-harness-pi/dsh-pi/...
```

The Python module exposes `bundled_runtime_dir()` and
`resolve_bundled_runtime()`; the latter returns the Node/dsh-pi argv prefix and
the host command path without starting a process.
