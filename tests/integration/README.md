# Cross-language integration fixture

`fixture_runtime.py` is a deterministic stdio JSON-RPC runtime shared by the
Python, Java and C++ integration tests. Each binding drives it through the
same C++ core and compares the projected run result against
`expected_run.json`.
