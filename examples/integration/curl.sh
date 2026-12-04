#!/bin/sh
set -eu
test -n "$NOEMAILER_API_TOKEN"
curl --fail-with-body --max-time 15 \
  -H "Authorization: Bearer $NOEMAILER_API_TOKEN" \
  -H 'Content-Type: application/json' \
  --data '{"draft_id":"request_1234567890","sender":"agent@example.com","to":["recipient@example.net"],"subject":"Hello","text":"Example"}' \
  http://127.0.0.1:8780/v1/drafts
