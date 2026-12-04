# Native MCP preview

NoeMailer links native/mcp.c into the same native service artifact as SMTP and the SQLite queue. The existing Noqeri entry point calls this C ABI provider. It does not spawn Python, Node, a subprocess, or an inference model. This is not a pure-Noqeri MCP implementation; C providers remain outside Leash's proof boundary. SQLite JSON1 (3.38+ with JSON enabled) is required.

Build:
    NOEMAILER_PROFILE=sqlite ./scripts/build-service.sh loom
    ./build/noemailer mcp-stdio /private/native.sqlite

The existing compatible Noqeri SDK is required. For a C-only diagnostic build:
    NOEMAILER_PROFILE=sqlite ./scripts/build-service.sh standalone

Native tools: mail_capabilities, queue_status, agent_draft, agent_status, agent_submit. Drafts accept one recipient and ASCII plain text, with bounded lines. The native database is separate from the Python reference database. No native inbox read or AI provider inference yet. MCP users may generate their own text using their own model.

Set exact comma-separated NOEMAILER_AGENT_SENDERS and NOEMAILER_AGENT_RECIPIENTS (default deny). The operator reviews and approves immutable drafts using a local trusted shell:
    ./build/noemailer mcp-operator /private/native.sqlite review request_1234567890
    ./build/noemailer mcp-operator /private/native.sqlite approve request_1234567890 REVIEWED_DIGEST

Only then may agent_submit enqueue it. The queue job and draft state share an SQLite write transaction; replay returns the original job ID. A rejected draft cannot submit. Reject can revoke approval until submission. Configure native DKIM environment settings if signing is required; incomplete or failed signing denies submission. Delivery requires a separately configured native worker. Do not give agents access to the operator shell or database write privileges. Use separate databases and server instances per trust boundary. No exactly-once SMTP delivery claim.

Local HTTP MCP:
    export NOEMAILER_MCP_TOKEN=YOUR_RANDOM_TOKEN
    ./build/noemailer mcp-http /private/native.sqlite 8765

Endpoint: http://127.0.0.1:8765/mcp. POST JSON-RPC with Authorization: Bearer TOKEN, Content-Type: application/json, Accept: application/json, text/event-stream. Protocol version is 2025-11-25. This stateless JSON-only Streamable HTTP profile returns JSON or 202 for notifications, rejects GET/DELETE with 405, and does not issue session IDs. Origin is denied unless exactly configured via NOEMAILER_MCP_ORIGIN. Host must be loopback or exact NOEMAILER_MCP_HOST. Use a trusted TLS reverse proxy with strict request rate limits for remote clients. Native listener binds IPv4 loopback only; no native TLS listener, OAuth discovery, SSE or resumption. Proxy must preserve the intended Host header and not expose the token to browsers. It serves one connection at a time with bounded headers/body and request timeouts; no throughput or concurrency qualification claimed. Direct public exposure is not supported.

Run ./scripts/qualify-native.sh standalone sqlite for diagnostic qualification and ./scripts/qualify-loom.sh for actual Noqeri/Loom qualification. Python is used by the test harness only, not by the executable. Tests are source-level additions until executed. Native MCP supports SQLite only even in a full build; PostgreSQL and NoeSQL agent storage remain outstanding.
