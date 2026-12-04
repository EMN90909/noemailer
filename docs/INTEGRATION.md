# Deployment and language integration

The reference and native runtimes have separate storage schemas. Choose one profile per service. Python's REST API and MCP use the reference SQLite agent queue; the native Noqeri engine has its own CLI, SMTP and storage. No automatic cross-runtime migration.

## Python installation

From the repository checkout:

    python3 -m pip install .
    # Optional extras: .[dkim,postgres,mx]
    python3 -m noemailer service status --db ./queue.sqlite
    python3 -m noemailer mcp

Python embedding without HTTP:

    from noemailer import compose, DeliveryQueue
    q = DeliveryQueue("queue.sqlite")
    msg = compose("sender@example.com", ["recipient@example.net"],
                  subject="Hello", text="Example")
    # Trusted application only: enqueue does not deliver immediately.
    queue_id = q.enqueue(msg)

Do not expose the trusted embedded queue API to untrusted agents. Use HTTP/MCP drafts for approval controls.

## Docker

Copy .env.example to .env, set mode 0600, configure sender/recipient allowlists and generate independent random tokens (e.g. openssl rand -hex 32). Never commit secrets.

    docker compose up --build -d
    docker compose --profile mcp up --build -d
    docker compose --profile delivery up --build -d

The API binds to host loopback port 8780 and MCP to host loopback port 8765. The delivery worker is opt-in and requires a real SMTP relay. SMTP credentials are passed only to the worker. API and MCP tokens are separate. Do not publish ports publicly without TLS, network isolation and rate limiting. Compose uses plain HTTP within its private bridge and publishes loopback; --trusted-proxy explicitly opts in, not a TLS tunnel. All services share one local named volume; never mount native queue databases or network filesystems into it. Separate projects, tokens and databases for independent tenants. Configure cloud inference explicitly; a local Ollama instance outside the container is not reached by its loopback address.

Trusted operator review/approval:

    docker compose exec api noemailer-operator review request_1234567890
    docker compose exec api noemailer-operator approve request_1234567890 --digest REVIEWED_DIGEST

## Native Noqeri

With a compatible Noqeri SDK and native dependencies:

    ./scripts/build-service.sh loom
    ./build/noemailer status ./native.sqlite

Alternatively use ./scripts/build-service.sh noqeri or standalone (C diagnostic mode). The native CLI does not require Python. To containerize, first build the Linux binary for the image architecture (prefer a qualified static Loom binary):

    docker build -f Dockerfile.native -t noemailer-native .
    docker run --rm -v noemailer-native-data:/data noemailer-native

Refer to NATIVE_QUALIFICATION.md for build profile limitations. This image does not run Python or REST. Native MCP is available as mcp-stdio and loopback mcp-http commands; see NATIVE_MCP.md. Do not share the database with the Python image. External programs can call the native CLI as a subprocess in trusted deployments or use configured native inbound SMTP; the latter is a sink, not an outbound relay.

## Versioned HTTP API

Every request requires Authorization: Bearer TOKEN. POST requests use Content-Type: application/json. Successful POST responses are {"data": ...}; errors are {"error":{"code":...,"retryable":...}}. GET /v1/health reports process liveness and configuration presence, not SMTP readiness.

POST /v1/drafts: draft_id, sender, to (array), subject, text
POST /v1/drafts/status: draft_id
POST /v1/drafts/submit: draft_id (operator approval required)
POST /v1/inbox/list: optional limit
POST /v1/inbox/read: message_id
POST /v1/mailboxes/validate: address
POST /v1/messages/preview: sender, to, optional subject/text/html/cc/bcc

Start directly:

    export NOEMAILER_API_TOKEN=YOUR_RANDOM_TOKEN
    export NOEMAILER_AGENT_QUEUE_PATH=/absolute/private/queue.sqlite
    export NOEMAILER_AGENT_SENDERS=agent@example.com
    export NOEMAILER_AGENT_RECIPIENTS=recipient@example.net
    noemailer-service status --db "$NOEMAILER_AGENT_QUEUE_PATH"
    noemailer-api

Use HTTPS outside loopback. Never pass tokens in URLs or expose them in frontend JavaScript. The API has no CORS, public OAuth, direct approval, raw SMTP credentials or arbitrary path access.

Python HTTP client:

    from noemailer.client import Client
    import os
    client = Client("http://127.0.0.1:8780", os.environ["NOEMAILER_API_TOKEN"])
    draft = client.draft("request_1234567890","agent@example.com",
                         ["recipient@example.net"],"Hello","Example")
    print(client.status(draft["draft_id"]))

Any language with HTTP/JSON support can call the contract. See examples/integration. Reuse a stable draft ID on retries; do not automatically resend uncertain SMTP outcomes. See AGENT_WORKFLOW.md for approval details.

The Python package is installable from source; no PyPI publication or registry image is claimed. Container and native build qualification, client language tests and interoperability require execution in a suitable environment.
