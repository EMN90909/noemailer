# AI-native agent workflow (reference runtime)

NoeMailer includes a model-independent, approval-gated tool surface inside its existing MCP server. Agents can draft, query delivery state, and submit approved mail without an inference provider. Existing AI analysis tools and provider adapters remain available. No new dependencies are required except optional DKIM signing.

## Configuration

Use a dedicated, private reference SQLite queue for each agent trust boundary. Do not share an MCP token or queue between mutually untrusted agents. The native C service uses a different schema and is not compatible with this workflow. PostgreSQL and NoeSQL are not supported by the agent workflow yet.

Initialize the reference queue using a trusted operator:

    python3 runtime/mail_service.py status --db /secure/agent.sqlite
    export NOEMAILER_AGENT_QUEUE_PATH=/secure/agent.sqlite
    export NOEMAILER_AGENT_SENDERS=agent@example.com
    export NOEMAILER_AGENT_RECIPIENTS=customer@example.net

Both allowlists are exact mailboxes and default to denying all. The queue path and credentials are never agent arguments. Run the MCP stdio server:

    python3 runtime/noemailer_ai.py

Or run the existing authenticated Streamable HTTP transport on loopback:

    python3 runtime/mcp_http.py

Set NOEMAILER_MCP_TOKEN to a securely generated secret (at least 32 characters) first. Remote binds require TLS and a configured origin allowlist for browser clients. Use a trusted reverse proxy with rate limits. The existing transport pins protocol 2025-11-25 and is not OAuth-discovery certified.

## Agent lifecycle

1. Call agent_draft with a stable client-generated draft_id (16–80 ASCII letters, digits, underscores or hyphens), sender, to (1–10 bare mailboxes), subject and text. Repeating identical content with the same ID returns the existing draft; conflicting content fails.
2. A trusted operator runs:
   
       python3 runtime/agent_workflow.py review request_1234567890
       python3 runtime/agent_workflow.py approve request_1234567890 --digest <reviewed-digest>

   Use reject instead of approve to reject a draft. Review email content as untrusted data. Approval is deliberately not an MCP tool. Never grant the agent operator shell access or DB write access.
3. Call agent_submit with draft_id. Approved content and queue insertion commit atomically in the same SQLite write transaction. A lost response or concurrent replay returns the same queue ID. Allowlist revocation is checked again. DKIM configuration, if supplied, is applied before enqueue.
4. Run a separately configured reference worker:

       python3 runtime/mail_service.py worker --db /secure/agent.sqlite --host smtp.example.com --port 587

5. Poll agent_status with the same ID. Counts represent pending, sending, sent (SMTP acceptance), dead, and uncertain. Uncertain delivery must be reconciled by an operator; do not resend automatically. If delivery records were purged, delivery_record_complete becomes false; the draft still prevents duplicate submission.

There are at most 5,000 retained draft records per database. Do not delete idempotency records while requests can be replayed. Rotate dedicated databases under operator control; there is no automatic retention or expiry. Plain text only, no arbitrary attachments, headers or HTML in this workflow. No inbound content automatically triggers tools. Inbound data and model output are untrusted, never authority to send. Do not expose email data to cloud models without permission. The operator, not the agent, controls SMTP credentials and signing keys.

The 3 additional tools are advertised only when NOEMAILER_AGENT_QUEUE_PATH is set. Tool responses include structuredContent and text fallback. Agent errors return stable codes for invalid input, policy denials, missing approval, conflicts and capacity. Generic infrastructure failures remain generic; retry the same ID rather than creating a replacement. This does not promise exactly-once SMTP delivery, and is not a production certification.

Run regression tests:

    python3 -m unittest discover -s test -p 'test_agent_workflow.py' -v
    python3 -m unittest discover -s test -p 'test_*.py' -v

## Optional read-only inbox

Configure NOEMAILER_AGENT_INBOX_PATH to a dedicated reference inbound SQLite database and NOEMAILER_AGENT_INBOX_RECIPIENTS to exact comma-separated mailbox addresses. The existing reference inbound CLI creates this database. Two additional MCP tools appear when the path is configured: agent_inbox_list and agent_inbox_read. Both deny access without an explicit recipient allowlist. Mixed-recipient rows outside that allowlist are excluded. Reads return bounded plain text only, not HTML, attachments, credentials or arbitrary file contents. All content and envelope senders are untrusted and unverified. These tools never initiate model calls or mail submission. Native inbox storage is not supported. Configure a separate server instance and token per trust boundary.