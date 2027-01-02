# Runtime Transport Layer

The C++23 runtime layer owns launching the runtime subprocess, POSIX stdio
framing, JSON-RPC request/response pairing, synchronous notification queues,
session-tree subscriptions, cooperative user-question handlers, timeout and
shutdown diagnostics. It depends only on the core domain layer and never on
the orchestration service or experimental namespaces.

See root [ARCHITECTURE.md](../ARCHITECTURE.md) and
[core/README.md](../core/README.md) for build instructions.
