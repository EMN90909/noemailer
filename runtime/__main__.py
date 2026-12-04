# SPDX-License-Identifier: MIT OR Apache-2.0
import sys
def main():
    from . import mail_service, noemailer_ai, mcp_http, agent_workflow, http_api
    commands = {"service":mail_service.main,"mcp":noemailer_ai.main,"mcp-http":mcp_http.main,
                "api":http_api.main,"operator":agent_workflow.main}
    if len(sys.argv)<2 or sys.argv[1] not in commands:
        print("usage: python -m noemailer {service|mcp|mcp-http|api|operator} ...",file=sys.stderr)
        return 2
    return commands[sys.argv.pop(1)]()
if __name__=="__main__":
    sys.exit(main())
