# Third-party notices

`oh-my-agent-sdk-runtime-bin` bundles unmodified third-party runtime components:

- **Node.js 24.22.3** — Copyright Node.js contributors. The full Node.js
  license is included as [`THIRD_PARTY_LICENSE_NODE`](THIRD_PARTY_LICENSE_NODE)
  and in the installed payload at `runtime/third_party/node/LICENSE`.
- **DeepSeek Harness (`@deepseek-ai/dsh` and its npm dependency closure)** —
  Copyright (c) 2026 DeepSeek, licensed under the MIT License. The license text
  is reproduced in
  [`THIRD_PARTY_LICENSE_DEEPSEEK_HARNESS`](THIRD_PARTY_LICENSE_DEEPSEEK_HARNESS);
  individual packages in the payload retain their own `LICENSE` files.
- **dsh-pi (`@deepseek-harness-pi/dsh-pi`)** — Copyright (c) 2026 lanshi17,
  licensed under the MIT License. Its package `LICENSE` and
  `THIRD_PARTY_NOTICES.md` are included in the installed payload under
  `runtime/app/node_modules/@deepseek-harness-pi/dsh-pi/`.

Every other package in the pruned npm closure retains its own license file in
the installed payload. The `oh-my-agent-sdk-runtime-bin` wrapper code and build
scripts are licensed under the repository's MIT License in
[`LICENSE`](LICENSE).
