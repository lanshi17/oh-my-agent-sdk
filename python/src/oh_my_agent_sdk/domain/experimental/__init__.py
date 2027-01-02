"""Opt-in experimental domain features outside the stable SDK contract.

Modules in this package follow the domain layer rules: they may depend on
``domain`` modules only and must not perform I/O. Stable layers must never
import from ``domain.experimental``. Experimental APIs may change or be
removed without notice.
"""

__all__: list[str] = []
