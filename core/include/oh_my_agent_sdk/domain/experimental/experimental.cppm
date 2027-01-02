// Opt-in experimental domain features outside the stable SDK contract.
//
// Types in this namespace follow the domain layer rules: they may depend on
// domain types only and must not perform I/O. Stable layers must never depend
// on this namespace. Experimental APIs may change or be removed without notice.
export module oh_my_agent_sdk.domain.experimental;

export namespace oh_my_agent_sdk::domain::experimental {}
